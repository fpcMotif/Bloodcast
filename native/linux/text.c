#define _GNU_SOURCE
// Fonts and shaping on Linux: Fontconfig finds a file for each face and for each letter that face lacks, HarfBuzz
// shapes, FreeType draws. Everything is kept by its size in pixels, so windows of different scales share it.
#include "gpu.h"
#include "host.h"
#include "text.h"
#include <dlfcn.h>
#include <fontconfig/fontconfig.h>
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MULTIPLE_MASTERS_H
#include FT_OUTLINE_H
#include FT_TRUETYPE_TABLES_H
#include <hb-ft.h>
#include <hb.h>
#include <math.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define FT_CALLS(X) X(FT_Init_FreeType) X(FT_New_Face) X(FT_Done_Face) X(FT_Set_Char_Size) X(FT_Select_Size) \
    X(FT_Load_Glyph) X(FT_Render_Glyph) X(FT_Set_Transform) X(FT_Get_Char_Index) X(FT_Get_Sfnt_Table) \
    X(FT_Get_MM_Var) X(FT_Done_MM_Var) X(FT_Set_Var_Design_Coordinates) \
    X(FT_Outline_EmboldenXY) X(FT_Outline_Translate)
#define HB_CALLS(X) X(hb_buffer_create) X(hb_buffer_clear_contents) X(hb_buffer_add_utf8) X(hb_buffer_guess_segment_properties) \
    X(hb_buffer_set_direction) X(hb_buffer_get_glyph_infos) X(hb_buffer_get_glyph_positions) X(hb_shape) \
    X(hb_ft_font_create_referenced) X(hb_ft_font_set_load_flags) X(hb_font_destroy)
#define FC_CALLS(X) X(FcInit) X(FcPatternCreate) X(FcPatternDestroy) X(FcPatternAddString) X(FcPatternAddInteger) \
    X(FcPatternAddCharSet) X(FcCharSetCreate) X(FcCharSetAddChar) X(FcCharSetDestroy) X(FcCharSetHasChar) \
    X(FcConfigSubstitute) X(FcDefaultSubstitute) X(FcFontMatch) X(FcPatternGetString) X(FcPatternGetInteger) X(FcPatternGetCharSet)

#define POINTER(name) static typeof(&name) p_##name;
FT_CALLS(POINTER) HB_CALLS(POINTER) FC_CALLS(POINTER)

static bool g_ready;
static FT_Library g_ft;
static hb_buffer_t *g_buf;

static void load_libraries(void) {
    void *ft = dlopen("libfreetype.so.6", RTLD_NOW | RTLD_LOCAL);
    void *hb = dlopen("libharfbuzz.so.0", RTLD_NOW | RTLD_LOCAL);
    void *fc = dlopen("libfontconfig.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!ft || !hb || !fc) return;
#define FROM_FT(name) if (!(p_##name = (typeof(&name))dlsym(ft, #name))) return;
#define FROM_HB(name) if (!(p_##name = (typeof(&name))dlsym(hb, #name))) return;
#define FROM_FC(name) if (!(p_##name = (typeof(&name))dlsym(fc, #name))) return;
    FT_CALLS(FROM_FT) HB_CALLS(FROM_HB) FC_CALLS(FROM_FC)
    if (p_FT_Init_FreeType(&g_ft) != 0 || !p_FcInit()) return;
    g_buf = p_hb_buffer_create();
    g_ready = true;
}

static pthread_once_t g_once = PTHREAD_ONCE_INIT;

static bool open_libraries(void) {
    pthread_once(&g_once, load_libraries);
    return g_ready;
}

static void *open_beside(void *none) {
    open_libraries();
    return none;
}

// A window is about to open: the libraries load while OpenGL does.
void bloodcast_hurry(void) {
    static bool began;
    pthread_t thread;
    if (!began && pthread_create(&thread, NULL, open_beside, NULL) == 0) pthread_detach(thread);
    began = true;
}

// --- Font files

typedef struct {
    char *path;
    char *variations; // such as "wght=500", or NULL
    int   index;
} FontFile;

static FontFile *g_files;
static uint32_t  g_file_count, g_file_cap;
static int32_t   g_faces[FACE_SLOTS]; // file + 1, 0 not looked for yet, -1 none

static int32_t keep_file(const char *path, int index, const char *variations) {
    for (uint32_t i = 0; i < g_file_count; i++) {
        const FontFile *f = &g_files[i];
        if (f->index == index && strcmp(f->path, path) == 0 && strcmp(f->variations ? f->variations : "", variations ? variations : "") == 0) return (int32_t)i;
    }
    if (g_file_count == g_file_cap) {
        uint32_t cap = g_file_cap ? g_file_cap * 2 : 16;
        FontFile *grown = realloc(g_files, cap * sizeof *grown);
        if (!grown) return -1;
        g_files = grown;
        g_file_cap = cap;
    }
    FontFile f = {strdup(path), variations && *variations ? strdup(variations) : NULL, index};
    if (!f.path) return -1;
    g_files[g_file_count] = f;
    return (int32_t)g_file_count++;
}

static bool is_named(FcPattern *m, const char *object, const char *name) {
    FcChar8 *got = NULL;
    for (int i = 0; p_FcPatternGetString(m, object, i, &got) == FcResultMatch; i++) if (strcasecmp((const char *)got, name) == 0) return true;
    return false;
}

// The file for a family (or a PostScript name) at a weight. With `exact` only that family counts, as Fontconfig
// always answers something. With `letter` it has to have that one.
static int32_t find_file(const char *object, const char *name, int weight, bool exact, uint32_t letter) {
    FcPattern *want = p_FcPatternCreate();
    if (!want) return -1;
    p_FcPatternAddString(want, object, (const FcChar8 *)name);
    p_FcPatternAddInteger(want, FC_WEIGHT, weight);
    p_FcPatternAddInteger(want, FC_SLANT, FC_SLANT_ROMAN);
    if (letter) {
        FcCharSet *set = p_FcCharSetCreate();
        p_FcCharSetAddChar(set, letter);
        p_FcPatternAddCharSet(want, FC_CHARSET, set);
        p_FcCharSetDestroy(set);
    }
    p_FcConfigSubstitute(NULL, want, FcMatchPattern);
    p_FcDefaultSubstitute(want);
    FcResult how = FcResultNoMatch;
    FcPattern *m = p_FcFontMatch(NULL, want, &how);
    int32_t file = -1;
    FcChar8 *path = NULL, *variations = NULL;
    FcCharSet *has = NULL;
    int index = 0;
    if (m && p_FcPatternGetString(m, FC_FILE, 0, &path) == FcResultMatch && (!exact || is_named(m, object, name))
        && (!letter || (p_FcPatternGetCharSet(m, FC_CHARSET, 0, &has) == FcResultMatch && p_FcCharSetHasChar(has, letter)))) {
        if (p_FcPatternGetInteger(m, FC_INDEX, 0, &index) != FcResultMatch) index = 0;
        if (p_FcPatternGetString(m, FC_FONT_VARIATIONS, 0, &variations) != FcResultMatch) variations = NULL;
        file = keep_file((const char *)path, index, (const char *)variations);
    }
    if (m) p_FcPatternDestroy(m);
    p_FcPatternDestroy(want);
    return file;
}

static int weight_of(uint32_t w) {
    return w == 0 ? FC_WEIGHT_REGULAR : w == 1 ? FC_WEIGHT_MEDIUM : w == 2 ? FC_WEIGHT_SEMIBOLD : FC_WEIGHT_BOLD;
}

// Inter as it comes with Bloodcast, beside it or in the folder it is built in, or NULL.
static const char *own_letters(void) {
    static char path[4200]; // empty without it
    static bool looked;
    if (!looked) {
        looked = true;
        char self[4096];
        ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
        char *end = n > 0 ? (self[n] = 0, strrchr(self, '/')) : NULL;
        if (!end) return NULL;
        *end = 0;
        const char *const places[][2] = {{self, "/../share/bloodcast"}, {bloodcast_data_home(), "/bloodcast"}, {self, "/assets/linux"}};
        for (size_t i = 0; i < sizeof places / sizeof *places; i++) {
            snprintf(path, sizeof path, "%s%s/Inter.ttf", places[i][0], places[i][1]);
            if (access(path, R_OK) == 0) return path;
        }
        path[0] = 0;
    }
    return path[0] ? path : NULL;
}

// The interface's own letters: Inter is the closest free font to that of macOS, and GNOME's is made from it.
static int32_t find_sans(uint32_t face) {
    int weight = weight_of(face);
    static const char *const heavy[] = {"wght=400", "wght=500", "wght=600", "wght=700"};
    if (own_letters()) return keep_file(own_letters(), 0, heavy[face < 4 ? face : 0]);
    static const char *const names[] = {"Inter", "Inter Variable", "Adwaita Sans"};
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) {
        int32_t f = find_file(FC_FAMILY, names[i], weight, true, 0);
        if (f >= 0) return f;
    }
    return find_file(FC_FAMILY, "sans-serif", weight, false, 0);
}

static int32_t file_of_face(uint32_t face) {
    if (face >= FACE_SLOTS) face = 0;
    if (g_faces[face] == 0) {
        int32_t f = -1;
        if (face < FACE_MONO) f = find_sans(face);
        else if (face == FACE_MONO || face == FACE_TABULAR) f = find_file(FC_FAMILY, "monospace", FC_WEIGHT_REGULAR, false, 0);
        g_faces[face] = f >= 0 ? f + 1 : -1;
    }
    return g_faces[face] > 0 ? g_faces[face] - 1 : face ? file_of_face(0) : -1;
}

// --- Sized fonts

#define FONTS 64

typedef struct {
    uint32_t   file, px_4; // size in quarter pixels
    FT_Face    ft;
    hb_font_t *hb;
    float      ascent, descent, line, cap;
    float      zoom;       // of colour bitmaps, which come in one size only
    uint64_t   used;       // 0 free
} Font;

static Font     g_fonts[FONTS];
static uint64_t g_clock;
static void     forget_lines(int32_t font);

static int32_t load_flags(const Font *f) {
    // Letters keep their shape, as on macOS.
    return FT_HAS_COLOR(f->ft) ? FT_LOAD_COLOR : FT_LOAD_NO_HINTING;
}

static void vary(FT_Face ft, const char *spec, float pt) {
    FT_MM_Var *mm = NULL;
    if (!FT_HAS_MULTIPLE_MASTERS(ft) || p_FT_Get_MM_Var(ft, &mm) != 0) return;
    FT_Fixed at[16];
    FT_UInt n = mm->num_axis < 16 ? mm->num_axis : 16;
    for (FT_UInt i = 0; i < n; i++) {
        at[i] = mm->axis[i].def;
        char tag[5] = {(char)(mm->axis[i].tag >> 24), (char)(mm->axis[i].tag >> 16), (char)(mm->axis[i].tag >> 8), (char)mm->axis[i].tag, 0};
        const char *p = spec ? strstr(spec, tag) : NULL;
        if (p && p[4] == '=') at[i] = (FT_Fixed)(strtod(p + 5, NULL) * 65536.0);
        // Large letters get the tighter shapes for headlines as soon as they do on macOS.
        else if (strcmp(tag, "opsz") == 0) at[i] = (FT_Fixed)((pt > 17.0f ? pt * 6.0f - 85.0f : pt) * 65536.0f);
        else if (ft->face_index >> 16 && (FT_UInt)(ft->face_index >> 16) <= mm->num_namedstyles) at[i] = mm->namedstyle[(ft->face_index >> 16) - 1].coords[i];
        if (at[i] < mm->axis[i].minimum) at[i] = mm->axis[i].minimum;
        if (at[i] > mm->axis[i].maximum) at[i] = mm->axis[i].maximum;
    }
    p_FT_Set_Var_Design_Coordinates(ft, n, at);
    p_FT_Done_MM_Var(g_ft, mm);
}

static int32_t font_at(int32_t file, uint32_t px_4, float pt) {
    if (file < 0) return -1;
    int32_t spare = 0;
    for (int32_t i = 0; i < FONTS; i++) {
        Font *f = &g_fonts[i];
        if (f->used && f->file == (uint32_t)file && f->px_4 == px_4) { f->used = ++g_clock; return i; }
        if (f->used < g_fonts[spare].used) spare = i;
    }
    Font *f = &g_fonts[spare];
    if (f->used) {
        forget_lines(spare);
        p_hb_font_destroy(f->hb);
        p_FT_Done_Face(f->ft);
    }
    *f = (Font){.file = (uint32_t)file, .px_4 = px_4, .zoom = 1.0f};
    const FontFile *ff = &g_files[file];
    if (p_FT_New_Face(g_ft, ff->path, ff->index, &f->ft) != 0) return -1;
    vary(f->ft, ff->variations, pt);
    if (!FT_IS_SCALABLE(f->ft) && f->ft->num_fixed_sizes > 0) {
        int best = 0;
        float px = (float)px_4 / 4.0f;
        for (int i = 1; i < f->ft->num_fixed_sizes; i++) if (fabsf(f->ft->available_sizes[i].y_ppem / 64.0f - px) < fabsf(f->ft->available_sizes[best].y_ppem / 64.0f - px)) best = i;
        p_FT_Select_Size(f->ft, best);
        f->zoom = px / (f->ft->available_sizes[best].y_ppem / 64.0f);
        if (f->zoom == 1.0f) f->zoom = 0.9999f;
    } else if (p_FT_Set_Char_Size(f->ft, 0, (FT_F26Dot6)(px_4 * 16), 72, 72) != 0) {
        p_FT_Done_Face(f->ft);
        return -1;
    }
    f->hb = p_hb_ft_font_create_referenced(f->ft);
    p_hb_ft_font_set_load_flags(f->hb, load_flags(f));
    const FT_Size_Metrics *m = &f->ft->size->metrics;
    f->ascent = m->ascender / 64.0f;
    f->descent = -m->descender / 64.0f;
    if (FT_IS_SCALABLE(f->ft)) {
        // FreeType rounds these to whole pixels, which would move every line a little with the size.
        f->ascent = (float)f->ft->ascender * m->y_scale / 65536.0f / 64.0f;
        f->descent = -(float)f->ft->descender * m->y_scale / 65536.0f / 64.0f;
    }
    f->line = fmaxf(m->height / 64.0f, f->ascent + f->descent);
    const TT_OS2 *os2 = p_FT_Get_Sfnt_Table(f->ft, FT_SFNT_OS2);
    if (os2 && os2->version >= 2 && os2->version != 0xFFFF && os2->sCapHeight > 0) f->cap = (float)os2->sCapHeight * m->y_scale / 65536.0f / 64.0f;
    else f->cap = f->ascent * 0.74f;
    f->used = ++g_clock;
    return spare;
}

static uint32_t quarter_pixels(uint32_t size_16, float scale) {
    float pt = fmaxf(size_16 / 16.0f, 6.0f);
    float q = roundf(pt * scale * 4.0f);
    return q < 24.0f ? 24u : q > 4000.0f ? 4000u : (uint32_t)q;
}

static int32_t font_of(uint32_t face, uint32_t size_16, float scale) {
    if (size_16 == 0 || !(scale > 0.0f) || !open_libraries()) return -1;
    return font_at(file_of_face(face), quarter_pixels(size_16, scale), size_16 / 16.0f);
}

uint64_t bloodcast_text_key(uint16_t font) { return (uint64_t)g_fonts[font].file << 16 | g_fonts[font].px_4; }
bool bloodcast_text_large(uint16_t font) { return g_fonts[font].px_4 > 128 * 4 || g_fonts[font].zoom != 1.0f; }

bool bloodcast_text_font(uint32_t face, uint32_t size_16, float scale, FontMetrics *out) {
    int32_t i = font_of(face, size_16, scale);
    if (i < 0) return false;
    const Font *f = &g_fonts[i];
    *out = (FontMetrics){f->ascent, f->descent, f->line, f->cap};
    return true;
}

// --- Which font has a letter

static uint32_t next_letter(const uint8_t *s, uint32_t len, uint32_t *at) {
    uint32_t i = *at;
    uint8_t c = s[i++];
    int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    uint32_t u = more == 3 ? c & 7u : more == 2 ? c & 15u : more == 1 ? c & 31u : c;
    while (more-- > 0 && i < len && (s[i] & 0xC0) == 0x80) u = u << 6 | (s[i++] & 63u);
    *at = i;
    return u;
}

// Joiners and marks stay with the letter before them, whatever font has them.
static bool follows(uint32_t u) {
    return u == 0x200D || (u >= 0xFE00 && u <= 0xFE0F) || (u >= 0x1F3FB && u <= 0x1F3FF) || (u >= 0x300 && u <= 0x36F) || u == 0x20E3 || (u >= 0xE0020 && u <= 0xE007F);
}

// Signs that are pictures without being told so, as Unicode has it (Emoji_Presentation). All of the newest planes count,
// as hardly any other font has them.
static bool is_picture(uint32_t u) {
    static const uint16_t from_to[][2] = {
        {0x231A, 0x231B}, {0x23E9, 0x23EC}, {0x23F0, 0x23F0}, {0x23F3, 0x23F3}, {0x25FD, 0x25FE}, {0x2614, 0x2615}, {0x2648, 0x2653},
        {0x267F, 0x267F}, {0x2693, 0x2693}, {0x26A1, 0x26A1}, {0x26AA, 0x26AB}, {0x26BD, 0x26BE}, {0x26C4, 0x26C5}, {0x26CE, 0x26CE},
        {0x26D4, 0x26D4}, {0x26EA, 0x26EA}, {0x26F2, 0x26F3}, {0x26F5, 0x26F5}, {0x26FA, 0x26FA}, {0x26FD, 0x26FD}, {0x2705, 0x2705},
        {0x270A, 0x270B}, {0x2728, 0x2728}, {0x274C, 0x274C}, {0x274E, 0x274E}, {0x2753, 0x2755}, {0x2757, 0x2757}, {0x2795, 0x2797},
        {0x27B0, 0x27B0}, {0x27BF, 0x27BF}, {0x2B1B, 0x2B1C}, {0x2B50, 0x2B50}, {0x2B55, 0x2B55},
    };
    if (u >= 0x1F000 && u <= 0x1FAFF) return true;
    for (size_t i = 0; u >= 0x231A && i < sizeof from_to / sizeof *from_to; i++) if (u >= from_to[i][0] && u <= from_to[i][1]) return true;
    return false;
}

static bool is_rtl(uint32_t u) {
    return (u >= 0x590 && u <= 0x8FF) || (u >= 0xFB1D && u <= 0xFDFF) || (u >= 0xFE70 && u <= 0xFEFE) || (u >= 0x10800 && u <= 0x10FFF) || (u >= 0x1E800 && u <= 0x1EFFF);
}

// Letters of a script that runs from left to right.
static bool is_strong(uint32_t u) {
    if (u < 0xC0) return (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z');
    return !is_rtl(u) && !(u >= 0x2000 && u <= 0x2BFF) && !(u >= 0x3000 && u <= 0x3004) && u < 0x1F000;
}

// Files found for letters that the face lacks. A miss is kept too.
#define MISSES 256
static struct { uint32_t letter; int32_t file; } g_missing[MISSES];
static uint32_t g_miss_count;

static bool has_letter(int32_t file, uint32_t u) {
    int32_t font = file < 0 ? -1 : font_at(file, 64, 16.0f);
    return font >= 0 && p_FT_Get_Char_Index(g_fonts[font].ft, u);
}

// The font with colour pictures, or -1.
static int32_t picture_file(void) {
    static int32_t file = -2;
    if (file == -2) {
        file = find_file(FC_FAMILY, "emoji", FC_WEIGHT_REGULAR, false, 0x1F600);
        int32_t font = file < 0 ? -1 : font_at(file, 64, 16.0f);
        if (font < 0 || !FT_HAS_COLOR(g_fonts[font].ft)) file = -1;
    }
    return file;
}

static int32_t file_with(uint32_t u, uint32_t face) {
    for (uint32_t i = 0; i < g_miss_count; i++) if (g_missing[i].letter == u) return g_missing[i].file;
    // Asking Fontconfig takes a while, and a font that was needed already often has this letter as well.
    int32_t file = is_picture(u) && has_letter(picture_file(), u) ? picture_file() : -1;
    for (uint32_t i = 0; i < g_miss_count && file < 0; i++) {
        if ((i == 0 || g_missing[i].file != g_missing[i - 1].file) && g_missing[i].file != picture_file() && has_letter(g_missing[i].file, u)) file = g_missing[i].file;
    }
    if (file < 0) file = find_file(FC_FAMILY, face == FACE_MONO || face == FACE_TABULAR ? "monospace" : "sans-serif", weight_of(face < 4 ? face : 0), false, u);
    // Unifont has a box with a number in it for every letter there is.
    if (file >= 0 && strcasestr(g_files[file].path, "unifont")) file = -1;
    uint32_t slot = g_miss_count < MISSES ? g_miss_count++ : u % MISSES;
    g_missing[slot].letter = u;
    g_missing[slot].file = file;
    return file;
}

// --- Shaping

#define KEPT 256
#define KEPT_BYTES 256

typedef struct {
    uint64_t hash, used;
    uint32_t face, px_4, len, count;
    Runs     runs;
    float    width;
    uint8_t *bytes; // the text, after the glyphs
    Shaped  *glyphs;
} Line;

static Line     g_lines[KEPT];
static Shaped  *g_shaped;
static uint32_t g_shaped_cap;

typedef struct { uint32_t from, to; int32_t font; bool rtl; } Part;

// Lines shaped with a font that makes room for another.
static void forget_lines(int32_t font) {
    for (int i = 0; i < KEPT; i++) {
        Line *l = &g_lines[i];
        for (uint32_t k = 0; l->used && k < l->count; k++) if (l->glyphs[k].font == font) l->used = 0;
    }
}

static uint32_t shape_part(const Part *p, const uint8_t *s, uint32_t len, uint32_t n) {
    p_hb_buffer_clear_contents(g_buf);
    p_hb_buffer_add_utf8(g_buf, (const char *)s, (int)len, p->from, (int)(p->to - p->from));
    p_hb_buffer_guess_segment_properties(g_buf);
    p_hb_buffer_set_direction(g_buf, p->rtl ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
    Font *f = &g_fonts[p->font];
    p_hb_shape(f->hb, g_buf, NULL, 0);
    unsigned count = 0;
    const hb_glyph_info_t *info = p_hb_buffer_get_glyph_infos(g_buf, &count);
    const hb_glyph_position_t *pos = p_hb_buffer_get_glyph_positions(g_buf, &count);
    if (n + count > g_shaped_cap) {
        uint32_t cap = g_shaped_cap ? g_shaped_cap : 512;
        while (cap < n + count) cap *= 2;
        Shaped *grown = realloc(g_shaped, cap * sizeof *grown);
        if (!grown) return n;
        g_shaped = grown;
        g_shaped_cap = cap;
    }
    for (unsigned i = 0; i < count; i++) {
        g_shaped[n] = (Shaped){
            .gid = info[i].codepoint, .cluster = info[i].cluster, .font = (uint16_t)p->font,
            .adv = pos[i].x_advance / 64.0f * f->zoom, .dx = pos[i].x_offset / 64.0f * f->zoom, .dy = pos[i].y_offset / 64.0f * f->zoom,
        };
        // Fonts have a box for these. A tab is as wide as four spaces, and the others take no room.
        uint8_t c = s[info[i].cluster];
        if (c < 32 || c == 127) {
            FT_UInt gid = p_FT_Get_Char_Index(f->ft, ' ');
            g_shaped[n].gid = gid;
            g_shaped[n].adv = c == '\t' && gid && p_FT_Load_Glyph(f->ft, gid, load_flags(f)) == 0 ? f->ft->glyph->linearHoriAdvance / 65536.0f * f->zoom * 4.0f : 0.0f;
        }
        n++;
    }
    return n;
}

static bool begins_rtl(const uint8_t *s, uint32_t len) {
    for (uint32_t i = 0; i < len;) {
        uint32_t u = next_letter(s, len, &i);
        if (is_rtl(u)) return true;
        if (is_strong(u)) return false;
    }
    return false;
}

bool bloodcast_text_turns(const uint8_t *s, uint32_t len, Runs *runs) {
    for (uint32_t i = 0; i < len;) {
        // Hebrew is the first of those scripts, and most texts have nothing from there on.
        if (s[i] < 0xD6) { i++; continue; }
        if (!is_rtl(next_letter(s, len, &i))) continue;
        *runs = begins_rtl(s, len) ? RUNS_LEFT : RUNS_RIGHT;
        return true;
    }
    return false;
}

const Shaped *bloodcast_text_shape(uint32_t face, uint32_t size_16, float scale, const uint8_t *s, uint32_t len, uint32_t *count, float *width) {
    return bloodcast_text_shape_piece(face, size_16, scale, s, len, RUNS_AS_IT_BEGINS, count, width);
}

const Shaped *bloodcast_text_shape_piece(uint32_t face, uint32_t size_16, float scale, const uint8_t *s, uint32_t len, Runs runs, uint32_t *count, float *width) {
    *count = 0;
    *width = 0.0f;
    if (!s || len == 0 || len > 1u << 24) return NULL;
    int32_t own = font_of(face, size_16, scale);
    if (own < 0) return NULL;
    uint32_t px_4 = g_fonts[own].px_4;
    Line *line = NULL;
    uint64_t hash = 0xcbf29ce484222325u ^ ((uint64_t)runs << 48 | (uint64_t)face << 32 | px_4);
    if (len <= KEPT_BYTES) {
        for (uint32_t i = 0; i < len; i++) hash = (hash ^ s[i]) * 0x100000001b3u;
        Line *set = &g_lines[(hash >> 7) % (KEPT / 4) * 4];
        for (int i = 0; i < 4; i++) {
            Line *l = &set[i];
            if (l->used && l->hash == hash && l->runs == runs && l->face == face && l->px_4 == px_4 && l->len == len && memcmp(l->bytes, s, len) == 0) {
                l->used = ++g_clock;
                // The fonts it was shaped with stay as well.
                for (uint32_t k = 0; k < l->count; k++) g_fonts[l->glyphs[k].font].used = g_clock;
                *count = l->count;
                *width = l->width;
                return l->glyphs;
            }
            if (!line || l->used < line->used) line = l;
        }
    }
    // Parts of one font and one direction each.
    enum { PARTS = 64 };
    Part parts[PARTS];
    uint32_t n = 0;
    bool line_rtl = runs == RUNS_LEFT || (runs == RUNS_AS_IT_BEGINS && begins_rtl(s, len)), rtl = line_rtl;
    for (uint32_t i = 0; i < len;) {
        uint32_t at = i, u = next_letter(s, len, &i);
        int32_t font = own;
        // A sign can be told to be a picture (U+FE0F) or a letter (U+FE0E).
        uint32_t peek = i, then = i < len ? next_letter(s, len, &peek) : 0;
        int32_t file = -1;
        if (n && follows(u)) font = parts[n - 1].font;
        else if (then == 0xFE0F && has_letter(picture_file(), u)) file = picture_file();
        else if (u > 126 && !p_FT_Get_Char_Index(g_fonts[own].ft, u)) file = file_with(u, face);
        if (file >= 0) {
            int32_t other = font_at(file, px_4, size_16 / 16.0f);
            if (other >= 0) font = other;
        }
        if (is_rtl(u)) rtl = true;
        else if (is_strong(u) || (u >= '0' && u <= '9')) rtl = false;
        else if (rtl != line_rtl && !follows(u)) {
            // A space or a sign goes with the words around it only when they run the same way.
            uint32_t next = i, v = u;
            while (next < len && !is_strong(v) && !is_rtl(v)) v = next_letter(s, len, &next);
            if (is_rtl(v) != rtl || !(is_rtl(v) || is_strong(v))) rtl = line_rtl;
        }
        if (n && parts[n - 1].font == font && parts[n - 1].rtl == rtl) parts[n - 1].to = i;
        else if (n < PARTS) parts[n++] = (Part){at, i, font, rtl};
        else parts[n - 1].to = i;
    }
    uint32_t total = 0;
    for (uint32_t k = 0; k < n; k++) total = shape_part(&parts[line_rtl ? n - 1 - k : k], s, len, total);
    float w = 0.0f;
    for (uint32_t i = 0; i < total; i++) w += g_shaped[i].adv;
    *count = total;
    *width = w;
    if (line && total <= KEPT_BYTES * 2) {
        Shaped *copy = malloc(total * sizeof *copy + len);
        if (copy) {
            free(line->glyphs);
            memcpy(copy, g_shaped, total * sizeof *copy);
            memcpy(copy + total, s, len);
            *line = (Line){hash, ++g_clock, face, px_4, len, total, runs, w, (uint8_t *)(copy + total), copy};
            return copy;
        }
    }
    return g_shaped;
}

bool bloodcast_text_ellipsis(uint32_t face, uint32_t size_16, float scale, Shaped *out) {
    int32_t i = font_of(face, size_16, scale);
    if (i < 0) return false;
    Font *f = &g_fonts[i];
    FT_UInt gid = p_FT_Get_Char_Index(f->ft, 0x2026);
    if (!gid || p_FT_Load_Glyph(f->ft, gid, load_flags(f)) != 0) return false;
    *out = (Shaped){.gid = gid, .adv = f->ft->glyph->linearHoriAdvance / 65536.0f, .font = (uint16_t)i};
    return true;
}

// --- Drawing glyphs

static uint8_t *g_room;
static size_t   g_room_size;

static bool make_room(size_t size) {
    if (size <= g_room_size) return true;
    free(g_room);
    g_room = malloc(size);
    g_room_size = g_room ? size : 0;
    return g_room != NULL;
}

// Colour bitmaps come in one size, mostly far larger than the text: each pixel is the mean of what it covers.
static bool shrink(const FT_Bitmap *b, float zoom, Raster *out) {
    uint32_t w = (uint32_t)ceilf(b->width * zoom), h = (uint32_t)ceilf(b->rows * zoom);
    if (!w || !h || w > 1000 || h > 1000 || !make_room((size_t)w * h * 4)) return false;
    float step = 1.0f / zoom;
    for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) {
        float x0 = x * step, y0 = y * step, x1 = x0 + step, y1 = y0 + step, sum[4] = {0};
        for (uint32_t v = (uint32_t)y0; v < b->rows && v < y1; v++) {
            const uint8_t *row = b->buffer + (ptrdiff_t)v * b->pitch;
            float wy = fminf(y1, v + 1.0f) - fmaxf(y0, v);
            for (uint32_t u = (uint32_t)x0; u < b->width && u < x1; u++) {
                float k = wy * (fminf(x1, u + 1.0f) - fmaxf(x0, u));
                for (int c = 0; c < 4; c++) sum[c] += k * row[u * 4 + (uint32_t)c];
            }
        }
        uint8_t *to = g_room + ((size_t)y * w + x) * 4;
        for (int c = 0; c < 4; c++) to[c] = (uint8_t)lroundf(sum[c == 3 ? 3 : 2 - c] / (step * step)); // BGRA
    }
    out->w = w;
    out->h = h;
    out->color = true;
    out->pixels = g_room;
    return true;
}

// How much wider and higher heavy strokes are, in 64ths of a pixel.
#define WIDER  34
#define HIGHER 14

bool bloodcast_text_raster(uint16_t font, uint32_t gid, uint32_t quarter, bool heavy, Raster *out) {
    Font *f = &g_fonts[font];
    *out = (Raster){0};
    FT_Vector by = {(FT_Pos)(quarter * 16), 0};
    p_FT_Set_Transform(f->ft, NULL, &by);
    FT_Error bad = p_FT_Load_Glyph(f->ft, gid, load_flags(f));
    FT_GlyphSlot slot = f->ft->glyph;
    if (!bad && heavy && slot->format == FT_GLYPH_FORMAT_OUTLINE && p_FT_Outline_EmboldenXY(&slot->outline, WIDER, HIGHER) == 0) p_FT_Outline_Translate(&slot->outline, -WIDER / 2, -HIGHER / 2);
    if (!bad && slot->format != FT_GLYPH_FORMAT_BITMAP) bad = p_FT_Render_Glyph(slot, FT_RENDER_MODE_NORMAL);
    p_FT_Set_Transform(f->ft, NULL, NULL);
    if (bad) return false;
    const FT_Bitmap *b = &slot->bitmap;
    if (!b->width || !b->rows || !b->buffer || b->width > 1000 || b->rows > 1000 || b->pitch < 0) return true;
    out->left = (int32_t)lroundf(slot->bitmap_left * f->zoom);
    out->top = (int32_t)lroundf(slot->bitmap_top * f->zoom);
    if (b->pixel_mode == FT_PIXEL_MODE_BGRA) return shrink(b, f->zoom, out);
    if (b->pixel_mode != FT_PIXEL_MODE_GRAY) return true;
    if (!make_room((size_t)b->width * b->rows)) return false;
    for (uint32_t y = 0; y < b->rows; y++) memcpy(g_room + (size_t)y * b->width, b->buffer + (ptrdiff_t)y * b->pitch, b->width);
    out->w = b->width;
    out->h = b->rows;
    out->pixels = g_room;
    return true;
}

// --- Emoji as pictures

bool bloodcast_text_has(const uint8_t *text, uint32_t len) {
    if (!text || !len || !open_libraries()) return false;
    for (uint32_t i = 0; i < len;) {
        uint32_t u = next_letter(text, len, &i);
        if (!follows(u) && !has_letter(file_of_face(0), u) && !has_letter(file_with(u, 0), u)) return false;
    }
    return true;
}

bool bloodcast_text_emoji(const uint8_t *text, uint32_t len, uint32_t px, uint8_t *out) {
    if (!text || !len || (out && (px < 1 || px > 1000)) || !open_libraries() || picture_file() < 0) return false;
    int32_t font = font_at(picture_file(), 64, 16.0f);
    if (font < 0) return false;
    uint32_t count = shape_part(&(Part){0, len, font, false}, text, len, 0);
    const Shaped *g = NULL;
    for (uint32_t i = 0; i < count; i++) {
        if (g_shaped[i].adv <= 0.0f) continue;
        if (g || !g_shaped[i].gid) return false; // in pieces, or not there
        g = &g_shaped[i];
    }
    if (!g) return false;
    Font *f = &g_fonts[font];
    if (!out && FT_HAS_FIXED_SIZES(f->ft)) return true;
    if (p_FT_Load_Glyph(f->ft, g->gid, FT_LOAD_COLOR) != 0) return false;
    FT_GlyphSlot slot = f->ft->glyph;
    if (slot->format != FT_GLYPH_FORMAT_BITMAP && FT_IS_SCALABLE(f->ft)) {
        // Layers of flat colours: drawn at the size asked for. Newer outlines with gradients draw nothing.
        if (p_FT_Set_Char_Size(f->ft, 0, (FT_F26Dot6)((out ? px : 16) * 64 * 4 / 5), 72, 72) != 0) return false;
        bool drawn = p_FT_Load_Glyph(f->ft, g->gid, FT_LOAD_COLOR) == 0 && p_FT_Render_Glyph(slot, FT_RENDER_MODE_NORMAL) == 0;
        p_FT_Set_Char_Size(f->ft, 0, (FT_F26Dot6)(f->px_4 * 16), 72, 72);
        if (!drawn) return false;
    }
    const FT_Bitmap *b = &slot->bitmap;
    if (b->pixel_mode != FT_PIXEL_MODE_BGRA || !b->width || !b->rows || !b->buffer || b->pitch < 0) return false;
    if (!out) return true;
    Raster r = {0};
    uint32_t most = b->width > b->rows ? b->width : b->rows;
    if (!shrink(b, fminf((float)px / (float)most, 1.0f), &r)) return false;
    memset(out, 0, (size_t)px * px * 4);
    uint32_t w = r.w < px ? r.w : px, h = r.h < px ? r.h : px, x0 = (px - w) / 2, y0 = (px - h) / 2;
    for (uint32_t y = 0; y < h; y++) for (uint32_t x = 0; x < w; x++) {
        const uint8_t *from = r.pixels + ((size_t)y * r.w + x) * 4;
        uint8_t *to = out + ((size_t)(y0 + y) * px + x0 + x) * 4;
        to[3] = from[3];
        for (int c = 0; c < 3 && from[3]; c++) to[c] = (uint8_t)(from[c] >= from[3] ? 255 : (from[c] * 255 + from[3] / 2) / from[3]);
    }
    return true;
}

// --- Measuring

static uint32_t sixteenths(float pt) { return pt > 0.0f && pt < 4000.0f ? (uint32_t)lroundf(pt * 16.0f) : 0u; }

// A family by name, or a font file by path, in one of the slots an app can fill.
bool bloodcast_text_face(uint32_t face, const uint8_t *spec, uint64_t len, uint32_t weight) {
    if (face < FACE_USER || face >= FACE_SLOTS || !spec || len == 0 || len > 1000 || memchr(spec, 0, len) || !open_libraries()) return false;
    char name[1001];
    memcpy(name, spec, len);
    name[len] = 0;
    int32_t file = -1;
    if (strchr(name, '/')) {
        FT_Face probe = NULL;
        if (p_FT_New_Face(g_ft, name, 0, &probe) == 0) { p_FT_Done_Face(probe); file = keep_file(name, 0, NULL); }
    } else {
        file = find_file(FC_FAMILY, name, weight_of(weight), true, 0);
        if (file < 0) file = find_file(FC_POSTSCRIPT_NAME, name, weight_of(weight), true, 0);
    }
    g_faces[face] = file >= 0 ? file + 1 : -1;
    for (int i = 0; i < KEPT; i++) if (g_lines[i].used && g_lines[i].face == face) g_lines[i].used = 0;
    return file >= 0;
}

float bloodcast_text_measure(float scale, const uint8_t *text, uint64_t len, float size_pt, uint32_t face, const uint8_t *family, uint64_t family_len) {
    // A family by name takes the last slot, and stays there until another one is asked for.
    static char last[256];
    if (family && family_len && family_len < sizeof last) {
        if (strlen(last) != family_len || memcmp(last, family, family_len) != 0) {
            if (!bloodcast_text_face(FACE_SLOTS - 1, family, family_len, face)) return 0.0f;
            memcpy(last, family, family_len);
            last[family_len] = 0;
        }
        face = FACE_SLOTS - 1;
    }
    uint32_t n;
    float w;
    if (len > UINT32_MAX) return 0.0f;
    bloodcast_text_shape(face, sixteenths(size_pt), scale, text, (uint32_t)len, &n, &w);
    return w / scale;
}

bool bloodcast_text_metrics(float scale, float size_pt, uint32_t face, float out[4]) {
    FontMetrics m;
    if (!bloodcast_text_font(face, sixteenths(size_pt), scale, &m)) return false;
    out[0] = m.ascent / scale;
    out[1] = fmaxf(m.descent / scale, 0.0f);
    out[2] = fmaxf((m.line - m.ascent - m.descent) / scale, 0.0f);
    out[3] = m.cap / scale;
    return true;
}

uint64_t bloodcast_text_offsets(float scale, const uint8_t *text, uint64_t len, float size_pt, uint32_t face, const uint64_t *at, uint64_t count, float *out) {
    uint32_t n;
    float w;
    if (len > UINT32_MAX) return 0;
    const Shaped *g = bloodcast_text_shape(face, sixteenths(size_pt), scale, text, (uint32_t)len, &n, &w);
    for (uint64_t k = 0; k < count; k++) {
        float x = 0.0f;
        // Before the first glyph that belongs to this byte or a later one. A glyph for several letters is shared out.
        for (uint32_t i = 0; i < n; i++) {
            uint32_t from = g[i].cluster, to = i + 1 < n ? g[i + 1].cluster : (uint32_t)len;
            if (at[k] <= from) break;
            if (at[k] < to && to > from) { x += g[i].adv * (float)(at[k] - from) / (float)(to - from); break; }
            x += g[i].adv;
        }
        out[k] = x / scale;
    }
    return count;
}
