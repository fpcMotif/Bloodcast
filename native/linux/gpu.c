#include "gpu.h"
#include "behind.h"
#include "gl.h"
#include "glass.h"
#include "text.h"
#include <dlfcn.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct { float x0, y0, x1, y1; } Box;

// --- What all windows share

typedef enum { P_QUAD, P_TRIANGLE, P_IMAGE, P_STROKE, P_GLYPH, P_GLASS_SHADOW, P_GLASS, P_GLASS_PLAIN, P_SMALLER, P_SOFTER, P_LAYER, P_WINDOW, PROGRAMS } Pass;
static const char *const PASS_NAMES[PROGRAMS] = {"QUAD", "TRIANGLE", "IMAGE", "STROKE", "GLYPH", "GLASS_SHADOW", "GLASS", "GLASS_PLAIN", "SMALLER", "SOFTER", "LAYER", "WINDOW"};

#define UNIFORMS(X) X(view) X(clips) X(image) X(atlas) X(pictures) X(cast) X(to) X(from) X(part) X(blur) X(optics) X(sharp) X(soft) X(at) X(panel) X(behind) X(shade)
typedef struct {
    GLuint id;
    bool   tried;
#define FIELD(name) GLint name;
    UNIFORMS(FIELD)
#undef FIELD
} Program;

typedef struct {
    float    box[4];   // points
    float    place[4]; // pixels
    uint16_t cell[4];  // texels
    H4       ink;
    uint32_t info[2];
} GlyphInst;
_Static_assert(sizeof(GlyphInst) == 56, "GlyphInst");

typedef struct { GLint size; GLenum type; uint8_t offset; } Lane;
typedef struct { uint32_t stride; Lane lanes[8]; } Layout;
static const Layout LAYOUTS[] = {
    [P_QUAD] = {sizeof(QuadInst), {{4, GL_FLOAT, 0}, {4, GL_FLOAT, 16}, {2, GL_UNSIGNED_INT, 32}, {4, GL_HALF_FLOAT, 40}, {4, GL_HALF_FLOAT, 48}, {4, GL_HALF_FLOAT, 56}, {4, GL_HALF_FLOAT, 64}, {4, GL_HALF_FLOAT, 72}}},
    [P_TRIANGLE] = {sizeof(TriInst), {{4, GL_FLOAT, 0}, {2, GL_FLOAT, 16}, {4, GL_HALF_FLOAT, 24}, {4, GL_HALF_FLOAT, 32}, {4, GL_HALF_FLOAT, 40}, {4, GL_UNSIGNED_INT, 48}}},
    [P_IMAGE] = {sizeof(ImageInst), {{4, GL_FLOAT, 0}, {4, GL_FLOAT, 16}, {4, GL_FLOAT, 32}, {4, GL_HALF_FLOAT, 48}, {2, GL_UNSIGNED_INT, 56}}},
    [P_STROKE] = {sizeof(StrokeInst), {{4, GL_FLOAT, 0}, {4, GL_FLOAT, 16}, {4, GL_HALF_FLOAT, 32}, {4, GL_HALF_FLOAT, 40}, {4, GL_UNSIGNED_INT, 48}}},
    [P_GLYPH] = {sizeof(GlyphInst), {{4, GL_FLOAT, 0}, {4, GL_FLOAT, 16}, {4, GL_UNSIGNED_SHORT, 32}, {4, GL_HALF_FLOAT, 40}, {2, GL_UNSIGNED_INT, 48}}},
};

typedef struct {
    uint64_t key; // 0 is free
    uint32_t gid;
    uint16_t x, y, w, h;
    int16_t  left, top;
    bool     color;
} Glyph;

typedef struct {
    GLuint   tex;
    uint32_t size, x, y, row; // where the next one goes, and how high its row is
} Atlas;

#define GLYPHS 4096u // slots, a power of two

typedef struct {
    Gl      *gl;
    uint32_t windows;
    Program  programs[PROGRAMS];
    GLuint   vao, stream, clips;
    uint32_t clip_rows;
    Atlas    letters, pictures;
    uint32_t glyph_count;
    Glyph    glyphs[GLYPHS];
} Shared;

static Shared *g_shared[3];

typedef struct { GLuint tex, fbo; int w, h; } Picture;
#define SOFT_LEVELS 4
typedef struct { Picture level[SOFT_LEVELS], turn; } Softened; // level n is 2^n times smaller; 0 stays empty

typedef struct { uint32_t id; GLuint tex; } Image;

struct BloodcastGpu {
    Shared          *s;
    BloodcastSurface on;
    BloodcastLook    look;
    EGLSurface       surface;
    void            *wl_window;
    Behind          *behind;
    GLuint           desktop;           // what lies behind the window
    int              desktop_w, desktop_h;
    Picture          scene, under, layer, grab, shot;
    bool             in_layer;          // something was drawn on `layer` that `scene` lacks
    Softened         soft;
    bool             under_stale, drew;
    Image           *images;
    uint32_t         image_count, image_cap;
};

static int pixels(float pt, float scale) { return (int)lroundf(pt * scale); }
static int frame_w(const BloodcastGpu *g) { return pixels(g->on.w_pt, g->on.scale); }
static int frame_h(const BloodcastGpu *g) { return pixels(g->on.h_pt, g->on.scale); }
static int margin(const BloodcastGpu *g) { return pixels(g->on.margin_pt, g->on.scale); }

// --- Programs and pictures

static const Program *use(Shared *s, Pass pass, float w, float h, float scale) {
    Program *p = &s->programs[pass];
    if (!p->tried) {
        p->tried = true;
        if (!(p->id = bloodcast_gl_program(PASS_NAMES[pass]))) return NULL;
        p_glUseProgram(p->id);
#define FIND(name) p->name = p_glGetUniformLocation(p->id, "u_" #name);
        UNIFORMS(FIND)
#undef FIND
        // Unit 0 is what a pass reads, 1 the clips, 2 and 3 the letters, 4 a second picture.
        p_glUniform1i(p->image, 0); p_glUniform1i(p->from, 0); p_glUniform1i(p->sharp, 0);
        p_glUniform1i(p->clips, 1); p_glUniform1i(p->atlas, 2); p_glUniform1i(p->pictures, 3);
        p_glUniform1i(p->soft, 4); p_glUniform1i(p->behind, 4);
    }
    if (!p->id) return NULL;
    p_glUseProgram(p->id);
    p_glUniform4f(p->view, w, h, scale, 0.0f);
    return p;
}

static void bind(int unit, GLuint tex) {
    p_glActiveTexture(GL_TEXTURE0 + (GLenum)unit);
    p_glBindTexture(GL_TEXTURE_2D, tex);
}

static GLuint texture(GLint filter) {
    GLuint t;
    p_glGenTextures(1, &t);
    bind(0, t);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter == GL_NEAREST ? GL_NEAREST : GL_LINEAR);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return t;
}

static void drop(Picture *p) {
    if (p->fbo) p_glDeleteFramebuffers(1, &p->fbo);
    if (p->tex) p_glDeleteTextures(1, &p->tex);
    *p = (Picture){0};
}

static void drop_soft(Softened *s) {
    for (int i = 0; i < SOFT_LEVELS; i++) drop(&s->level[i]);
    drop(&s->turn);
}

// Blending happens in linear light, as the picture is sRGB.
static bool picture(Picture *p, int w, int h, GLint format) {
    if (p->fbo && p->w == w && p->h == h) return true;
    drop(p);
    if (w < 1 || h < 1) return false;
    p->tex = texture(GL_LINEAR);
    p_glTexImage2D(GL_TEXTURE_2D, 0, format, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    p_glGenFramebuffers(1, &p->fbo);
    p_glBindFramebuffer(GL_FRAMEBUFFER, p->fbo);
    p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, p->tex, 0);
    p->w = w;
    p->h = h;
    if (p_glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) return true;
    drop(p);
    return false;
}

static void draw_into(const Picture *p) {
    p_glBindFramebuffer(GL_FRAMEBUFFER, p->fbo);
    p_glViewport(0, 0, p->w, p->h);
}

static void copy(const Picture *from, const Picture *to, Box b) {
    int x0 = (int)fmaxf(floorf(b.x0), 0.0f), y0 = (int)fmaxf(floorf(b.y0), 0.0f), x1 = (int)fminf(ceilf(b.x1), (float)from->w), y1 = (int)fminf(ceilf(b.y1), (float)from->h);
    if (x1 <= x0 || y1 <= y0) return;
    p_glBindFramebuffer(GL_READ_FRAMEBUFFER, from->fbo);
    p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, to->fbo);
    p_glBlitFramebuffer(x0, y0, x1, y1, x0, y0, x1, y1, GL_COLOR_BUFFER_BIT, GL_NEAREST);
}

static void fill(const Program *p, Box b) {
    p_glUniform4f(p->to, b.x0, b.y0, b.x1 - b.x0, b.y1 - b.y0);
    p_glDrawArrays(GL_TRIANGLES, 0, 6);
}

static Box grown(Box b, float by) { return (Box){b.x0 - by, b.y0 - by, b.x1 + by, b.y1 + by}; }

static Box scaled(Box b, float k, const Picture *in) {
    return (Box){fmaxf(floorf(b.x0 * k), 0.0f), fmaxf(floorf(b.y0 * k), 0.0f), fminf(ceilf(b.x1 * k), (float)in->w), fminf(ceilf(b.y1 * k), (float)in->h)};
}

// A Gaussian blur of `sigma` pixels in each of `boxes`, in pixels of `from`. Returns the level it is in: wide ones are
// made on a smaller picture, and drawing them smoothly out of it again adds what the first steps left out.
static int soften(Shared *s, Softened *soft, GLuint from, int w, int h, const Box *boxes, int n, float sigma, float *reach) {
    int level = 0;
    while (level < SOFT_LEVELS - 1 && sigma / (float)(1 << level) > 2.8f) level++;
    if (level == 0) level = 1;
    float left = sigma * sigma;
    for (int i = 0; i < level; i++) left -= 0.75f * (float)(1 << (2 * i));
    float one = (float)(1 << level);
    left = left / (one * one) - 1.0f / 3.0f;
    float width = sqrtf(fmaxf(left, 0.09f));
    *reach = 3.0f * width * one + 4.0f * one;
    p_glDisable(GL_BLEND);
    GLuint tex = from;
    int tw = w, th = h;
    for (int i = 1; i <= level; i++) {
        Picture *to = &soft->level[i];
        if (!picture(to, (tw + 1) / 2, (th + 1) / 2, GL_RGBA8)) return 0;
        const Program *p = use(s, P_SMALLER, (float)to->w, (float)to->h, 1.0f);
        if (!p) return 0;
        draw_into(to);
        bind(0, tex);
        p_glUniform4f(p->part, (float)tw, (float)th, (float)tw, (float)th);
        for (int k = 0; k < n; k++) fill(p, scaled(grown(boxes[k], *reach), 1.0f / (float)(1 << i), to));
        tex = to->tex;
        tw = to->w;
        th = to->h;
    }
    Picture *last = &soft->level[level];
    if (!picture(&soft->turn, last->w, last->h, GL_RGBA8)) return 0;
    const Program *p = use(s, P_SOFTER, (float)last->w, (float)last->h, 1.0f);
    if (!p) return 0;
    p_glUniform4f(p->part, (float)last->w, (float)last->h, (float)last->w, (float)last->h);
    for (int turn = 0; turn < 2; turn++) {
        draw_into(turn ? last : &soft->turn);
        bind(0, turn ? soft->turn.tex : last->tex);
        p_glUniform4f(p->blur, turn ? 0.0f : 1.0f, turn ? 1.0f : 0.0f, width, 0.0f);
        for (int k = 0; k < n; k++) {
            Box b = grown(boxes[k], 3.0f * one);
            if (!turn) { b.y0 -= 3.0f * width * one; b.y1 += 3.0f * width * one; }
            fill(p, scaled(b, 1.0f / one, last));
        }
    }
    return level;
}

// --- Letters

static bool atlas_make(Atlas *a, uint32_t size, bool color) {
    if (a->tex) p_glDeleteTextures(1, &a->tex);
    a->tex = texture(GL_LINEAR);
    a->size = size;
    a->x = a->y = a->row = 0;
    uint8_t *none = calloc(size, (size_t)size * (color ? 4 : 1)); // the room between letters has to be empty
    p_glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    p_glTexImage2D(GL_TEXTURE_2D, 0, color ? GL_SRGB8_ALPHA8 : GL_R8, (GLsizei)size, (GLsizei)size, 0, color ? GL_RGBA : GL_RED, GL_UNSIGNED_BYTE, none);
    free(none);
    return none != NULL;
}

static bool atlas_take(Atlas *a, uint32_t w, uint32_t h, uint32_t *x, uint32_t *y) {
    if (w + 2 > a->size) return false;
    if (a->x + w + 2 > a->size) { a->x = 0; a->y += a->row; a->row = 0; }
    if (a->y + h + 2 > a->size) return false;
    *x = a->x + 1;
    *y = a->y + 1;
    a->x += w + 2;
    if (h + 2 > a->row) a->row = h + 2;
    return true;
}

static void forget_glyphs(Shared *s) {
    memset(s->glyphs, 0, sizeof s->glyphs);
    s->glyph_count = 0;
}

// NULL when the atlas is full: then it grows, and the frame's letters start over.
static const Glyph *glyph(Shared *s, uint16_t font, uint32_t gid, uint32_t quarter, bool heavy, bool *full) {
    uint64_t key = bloodcast_text_key(font) << 3 | (heavy ? 4u : 0u) | quarter | 1ull << 63;
    uint64_t hash = (key ^ (uint64_t)gid << 40) * 0x9E3779B97F4A7C15ull;
    uint32_t at = (uint32_t)(hash >> 40) & (GLYPHS - 1);
    while (s->glyphs[at].key) {
        if (s->glyphs[at].key == key && s->glyphs[at].gid == gid) return &s->glyphs[at];
        at = (at + 1) & (GLYPHS - 1);
    }
    if (s->glyph_count > GLYPHS * 3 / 4) { *full = true; return NULL; }
    Raster r;
    if (!bloodcast_text_raster(font, gid, quarter, heavy, &r)) r = (Raster){0};
    Glyph g = {.key = key, .gid = gid, .left = (int16_t)r.left, .top = (int16_t)r.top, .color = r.color};
    if (r.w) {
        Atlas *a = r.color ? &s->pictures : &s->letters;
        if (!a->tex && !atlas_make(a, 512, r.color)) return NULL;
        uint32_t x, y;
        if (!atlas_take(a, r.w, r.h, &x, &y)) {
            uint32_t size = a->size < 2048 ? a->size * 2 : a->size;
            forget_glyphs(s);
            atlas_make(a, size, r.color);
            if (a == &s->letters && s->pictures.tex) atlas_make(&s->pictures, s->pictures.size, true);
            else if (a == &s->pictures && s->letters.tex) atlas_make(&s->letters, s->letters.size, false);
            *full = true;
            return NULL;
        }
        bind(0, a->tex);
        p_glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        p_glTexSubImage2D(GL_TEXTURE_2D, 0, (GLint)x, (GLint)y, (GLsizei)r.w, (GLsizei)r.h, r.color ? GL_RGBA : GL_RED, GL_UNSIGNED_BYTE, r.pixels);
        g.x = (uint16_t)x; g.y = (uint16_t)y; g.w = (uint16_t)r.w; g.h = (uint16_t)r.h;
    }
    s->glyphs[at] = g;
    s->glyph_count++;
    return &s->glyphs[at];
}

typedef struct { uint8_t *bytes; size_t len, cap; } Bytes;

static void *more(Bytes *b, size_t size) {
    if (b->len + size > b->cap) {
        size_t cap = b->cap ? b->cap : 65536;
        while (cap < b->len + size) cap *= 2;
        uint8_t *grown_bytes = realloc(b->bytes, cap);
        if (!grown_bytes) return NULL;
        b->bytes = grown_bytes;
        b->cap = cap;
    }
    void *at = b->bytes + b->len;
    b->len += size;
    return at;
}

// One run of text on its way to glyphs.
typedef struct {
    Shared   *s;
    Bytes    *out;
    GlyphInst base;
    float     shift_x, shift_y, loose, zoom_x, zoom_y;
    bool      heavy, full;
} Pen;

static void put(Pen *p, const Shaped *g, float x, float base) {
    if (p->full || !isfinite(x) || !isfinite(base)) return;
    bool large = bloodcast_text_large(g->font);
    float at = large ? roundf(x) : floorf(x);
    uint32_t quarter = large ? 0 : (uint32_t)floorf((x - at) * 4.0f) & 3u;
    const Glyph *e = glyph(p->s, g->font, g->gid, quarter, p->heavy, &p->full);
    if (!e || !e->w) return;
    // At rest a letter stands on a whole pixel, in one of four shapes for the part of one. In motion it moves on
    // smoothly from there, and lets go of what the rounding took by as much as the run is `loose`.
    float line = roundf(base - g->dy);
    float px = at + e->left + p->shift_x + p->loose * (x - at - 0.25f * (float)quarter);
    float py = line - e->top + p->shift_y + p->loose * (base - g->dy - line);
    GlyphInst *i = more(p->out, sizeof *i);
    if (!i) return;
    *i = p->base;
    i->place[0] = px * p->zoom_x; i->place[1] = py * p->zoom_y;
    i->place[2] = e->w * p->zoom_x; i->place[3] = e->h * p->zoom_y;
    i->cell[0] = e->x; i->cell[1] = e->y; i->cell[2] = e->w; i->cell[3] = e->h;
    if (e->color) i->info[1] |= 4u;
}

static void put_range(Pen *p, const Shaped *g, uint32_t from, uint32_t to, float x, float base) {
    for (uint32_t i = from; i < to; i++) {
        put(p, &g[i], x + g[i].dx, base);
        x += g[i].adv;
    }
}

// How far a line that leaves `room` in its box starts from the left.
static float aside(const TextRun *r, float room) {
    uint32_t align = r->align & 3u;
    return room > 0.0f && align ? room * (align == 1 ? 0.5f : 1.0f) : 0.0f;
}

static void put_line(Pen *p, const TextRun *r, const uint8_t *s, float scale, const FontMetrics *m) {
    uint32_t n, keep;
    float width, box = r->rect.z * scale, x = r->rect.x * scale, dots_w = 0.0f;
    const Shaped *g = bloodcast_text_shape(r->face, r->size_milli, scale, s, r->byte_len, &n, &width);
    Shaped dots;
    keep = n;
    if (width > box + scale && r->rect.z > 20.0f && bloodcast_text_ellipsis(r->face, r->size_milli, scale, &dots)) {
        dots_w = dots.adv;
        width = 0.0f;
        for (keep = 0; keep < n && width + g[keep].adv <= box - dots_w; keep++) width += g[keep].adv;
        width += dots_w;
    }
    x += aside(r, box - width);
    float up = r->align & RUN_TRIM_CAP ? m->cap : m->ascent - m->descent;
    float base = r->rect.y * scale + (r->rect.w * scale + up) * 0.5f;
    put_range(p, g, 0, keep, x, base);
    if (keep < n) put(p, &dots, x + width - dots_w, base);
}

// A paragraph with words that run from right to left. It breaks in the order in which it is read, and each line is put in
// order by itself. `base` is where its first line stands, and then the line after it.
static void put_turned(Pen *p, const TextRun *r, const uint8_t *s, uint32_t len, Runs runs, float scale, const FontMetrics *m, float *base) {
    float x = r->rect.x * scale, box = r->rect.z * scale, bottom = (r->rect.y + r->rect.w) * scale, width;
    uint32_t n;
    const Shaped *g = bloodcast_text_shape(r->face, r->size_milli, scale, s, len, &n, &width);
    // How much room the letters from each byte on take.
    float *room = calloc(len, sizeof *room);
    if (!room) return;
    for (uint32_t i = 0; i < n; i++) room[g[i].cluster] += g[i].adv;
    for (uint32_t start = 0, next; start < len && *base + m->descent <= bottom + 0.5f; start = next, *base += m->line) {
        uint32_t i = start, gap = UINT32_MAX;
        float w = 0.0f;
        for (; i < len; i++) {
            bool space = s[i] == ' ' || s[i] == '\t';
            if (room[i] > 0.0f && w + room[i] > box && i > start) {
                if (space && gap != i - 1) gap = i;
                break;
            }
            if (space) gap = i;
            w += room[i];
        }
        uint32_t end = next = i;
        if (i < len && gap != UINT32_MAX && gap > start) { end = gap; next = gap + 1; }
        g = bloodcast_text_shape_piece(r->face, r->size_milli, scale, s + start, end - start, runs, &n, &width);
        put_range(p, g, 0, n, x + aside(r, box - width), *base);
    }
    free(room);
}

// More than two lines high: each paragraph breaks at its spaces.
static void put_wrapped(Pen *p, const TextRun *r, const uint8_t *s, float scale, const FontMetrics *m) {
    float x = r->rect.x * scale, box = r->rect.z * scale, bottom = (r->rect.y + r->rect.w) * scale;
    float base = r->rect.y * scale + m->line - m->descent;
    for (uint32_t from = 0, to; from <= r->byte_len; from = to + 1) {
        for (to = from; to < r->byte_len && s[to] != '\n'; to++) {}
        uint32_t n = 0, start = 0;
        float width;
        Runs runs;
        if (bloodcast_text_turns(s + from, to - from, &runs)) {
            put_turned(p, r, s + from, to - from, runs, scale, m, &base);
            if (base + m->descent > bottom + 0.5f) return;
            continue;
        }
        const Shaped *g = to > from ? bloodcast_text_shape(r->face, r->size_milli, scale, s + from, to - from, &n, &width) : NULL;
        do {
            if (base + m->descent > bottom + 0.5f) return;
            uint32_t i = start, gap = UINT32_MAX;
            float w = 0.0f;
            for (; i < n; i++) {
                bool space = s[from + g[i].cluster] == ' ' || s[from + g[i].cluster] == '\t';
                if (w + g[i].adv > box && i > start) {
                    if (space && gap != i - 1) gap = i;
                    break;
                }
                if (space) gap = i;
                w += g[i].adv;
            }
            uint32_t end = i, next = i;
            if (i < n && gap != UINT32_MAX && gap > start) { end = gap; next = gap + 1; }
            for (w = 0.0f, i = start; i < end; i++) w += g[i].adv;
            put_range(p, g, start, end, x + aside(r, box - w), base);
            base += m->line;
            start = next;
        } while (start < n);
    }
}

static float linear(uint8_t c) {
    static float table[256];
    if (!table[255]) for (int i = 0; i < 256; i++) table[i] = i <= 10 ? (float)i / 255.0f / 12.92f : powf(((float)i / 255.0f + 0.055f) / 1.055f, 2.4f);
    return table[c];
}

static bool is_box(F4 b) { return b.x != 0.0f || b.y != 0.0f || b.z != 0.0f || b.w != 0.0f; }
static bool is_finite(F4 b) { return isfinite(b.x) && isfinite(b.y) && isfinite(b.z) && isfinite(b.w); }

static void put_run(Pen *p, const TextRun *r, const BloodcastFrame *f, float scale) {
    if (r->size_milli == 0 || r->byte_len == 0 || (uint64_t)r->byte_off + r->byte_len > f->text_len || r->rgba[3] == 0) return;
    if (!is_finite(r->rect) || !(r->rect.z > 1.0f) || !(r->rect.w > 1.0f)) return;
    float sx = isfinite(r->shift.x) ? r->shift.x : 0.0f, sy = isfinite(r->shift.y) ? r->shift.y : 0.0f;
    uint32_t lanes[4];
    memcpy(lanes, &r->clip, sizeof lanes);
    bool indexed = r->align & RUN_CLIP_INDEX, banded = indexed && (r->align & RUN_BANDED);
    F4 clip = indexed ? (F4){0} : r->clip;
    uint32_t slot = NO_CLIP;
    p->zoom_x = p->zoom_y = 1.0f;
    if (indexed && !(banded && lanes[0] == NO_CLIP)) {
        if (lanes[0] >= f->clip_count) return;
        slot = lanes[0];
        clip = f->clips[slot].rect;
    }
    if (banded) {
        float zoom[2];
        memcpy(zoom, &lanes[2], sizeof zoom);
        if (isfinite(zoom[0]) && zoom[0] > 0.0f) p->zoom_x = p->zoom_y = zoom[0];
        if (isfinite(zoom[1]) && zoom[1] > 0.0f) p->zoom_y = zoom[1];
    }
    if (!is_finite(clip)) return;
    Box box = {r->rect.x + sx, r->rect.y + sy, r->rect.x + sx + r->rect.z, r->rect.y + sy + r->rect.w};
    if (is_box(clip)) box = (Box){fmaxf(box.x0, clip.x), fmaxf(box.y0, clip.y), fminf(box.x1, clip.x + clip.z), fminf(box.y1, clip.y + clip.w)};
    if (box.x1 - box.x0 <= 0.5f || box.y1 - box.y0 <= 0.5f) return;
    FontMetrics m;
    if (!bloodcast_text_font(r->face, r->size_milli, scale, &m)) return;
    float a = (float)r->rgba[3] / 255.0f;
    uint32_t how = r->align & RUN_ON_LIGHT ? 1u : r->align & RUN_ON_DARK ? 2u : 0u;
    if (r->fade_y > 0.0f && slot != NO_CLIP) how |= (uint32_t)lrintf(fminf(r->fade_y, 255.0f) * 64.0f) << 16;
    p->base = (GlyphInst){
        .box = {box.x0, box.y0, box.x1, box.y1},
        .ink = {(_Float16)(linear(r->rgba[0]) * a), (_Float16)(linear(r->rgba[1]) * a), (_Float16)(linear(r->rgba[2]) * a), (_Float16)a},
        .info = {slot, how},
    };
    p->shift_x = sx * scale / p->zoom_x;
    p->shift_y = sy * scale / p->zoom_y;
    p->loose = isfinite(r->loose) ? fminf(fmaxf(r->loose, 0.0f), 1.0f) : 0.0f;
    TextRun rest = *r;
    if (p->zoom_x != 1.0f || p->zoom_y != 1.0f) {
        rest.rect = r->rect / (F4){p->zoom_x, p->zoom_y, p->zoom_x, p->zoom_y};
        p->loose = 1.0f;
    }
    const uint8_t *s = f->text + r->byte_off;
    if (!(r->align & RUN_TRIM_CAP) && rest.rect.w > (float)r->size_milli / 16.0f * 2.2f) put_wrapped(p, &rest, s, scale, &m);
    else put_line(p, &rest, s, scale, &m);
}

// --- A frame's parts in the order they are drawn: by layer, by band, then quads, triangles, images, strokes, letters

#define KEYS 512u // the base layer's 256 bands, then the overlay's

typedef struct { size_t at; uint32_t first[KEYS + 1]; } Sorted;

static uint32_t key_of(uint32_t flags) { return (flags & FLAG_OVERLAY ? 256u : 0u) | FLAG_BAND(flags); }
static uint32_t quad_key(const void *p) { return key_of(((const QuadInst *)p)->flags); }
static uint32_t tri_key(const void *p) { return key_of(((const TriInst *)p)->meta.y); }
static uint32_t image_key(const void *p) { return key_of(((const ImageInst *)p)->flags); }
static uint32_t stroke_key(const void *p) { return key_of(((const StrokeInst *)p)->meta.z); }
static uint32_t run_key(const void *p) {
    const TextRun *r = p;
    uint32_t lanes[4];
    memcpy(lanes, &r->clip, sizeof lanes);
    return (r->align & RUN_OVERLAY ? 256u : 0u) | ((r->align & (RUN_BANDED | RUN_CLIP_INDEX)) == (RUN_BANDED | RUN_CLIP_INDEX) ? lanes[1] & 255u : 0u);
}

static bool sort(Bytes *out, Sorted *to, const void *items, uint64_t count, size_t size, uint32_t (*key)(const void *)) {
    memset(to->first, 0, sizeof to->first);
    out->len = (out->len + 15) & ~(size_t)15;
    to->at = out->len;
    if (!count) return true;
    uint8_t *room = more(out, count * size);
    if (!room) return false;
    const uint8_t *from = items;
    for (uint64_t i = 0; i < count; i++) to->first[key(from + i * size) + 1]++;
    for (uint32_t k = 0; k < KEYS; k++) to->first[k + 1] += to->first[k];
    uint32_t next[KEYS];
    memcpy(next, to->first, sizeof next);
    for (uint64_t i = 0; i < count; i++) memcpy(room + next[key(from + i * size)]++ * size, from + i * size, size);
    return true;
}

// Blood marks the control that has the keyboard with a thin line in the color of the text, 3.5 points outside of it. On
// macOS it is a wide one in the accent color, right at its edge, and half clear. It is mixed with what is under it here,
// because half clear is not the same on the window's glass as on the page.
static void color_rings(const BloodcastGpu *g, QuadInst *quads, uint64_t count) {
    uint32_t rgb = g->look.light ? 0x0076F6u : 0x2D7CFCu;
    float ink[3];
    for (int c = 0; c < 3; c++) {
        uint8_t full = (uint8_t)(rgb >> (16 - 8 * c));
        ink[c] = g->look.more_contrast ? linear(full) : g->look.light ? linear((uint8_t)((full + 250) / 2)) : (linear(full) + linear(30)) / 2;
    }
    for (uint64_t i = 0; i < count; i++) {
        QuadInst *q = quads + i;
        if (q->kind != QUAD_RECT || q->border.x != 1.5f || q->fill.w != 0.0f || fabsf((float)q->second_ink.w - 0.8f) > 0.01f) continue;
        q->border.x = 3.5f;
        q->second_ink = (typeof(q->second_ink)){(_Float16)ink[0], (_Float16)ink[1], (_Float16)ink[2], (_Float16)1.0f};
    }
}

static void draw(Shared *s, Pass layout, size_t at, uint32_t count) {
    const Layout *l = &LAYOUTS[layout];
    (void)s;
    if (!count) return;
    for (GLuint i = 0; i < 8; i++) {
        const Lane *n = &l->lanes[i];
        if (!n->size) { p_glEnableVertexAttribArray(i); p_glVertexAttribPointer(i, 4, GL_FLOAT, GL_FALSE, (GLsizei)l->stride, (void *)at); p_glVertexAttribDivisor(i, 1); continue; }
        p_glEnableVertexAttribArray(i);
        if (n->type == GL_UNSIGNED_INT) p_glVertexAttribIPointer(i, n->size, n->type, (GLsizei)l->stride, (void *)(at + n->offset));
        else p_glVertexAttribPointer(i, n->size, n->type, GL_FALSE, (GLsizei)l->stride, (void *)(at + n->offset));
        p_glVertexAttribDivisor(i, 1);
    }
    p_glDrawArraysInstanced(GL_TRIANGLES, 0, 6, (GLsizei)count);
}

static Box quad_box(const QuadInst *q, float scale) { return (Box){q->rect.x * scale, q->rect.y * scale, (q->rect.x + q->rect.z) * scale, (q->rect.y + q->rect.w) * scale}; }
static bool touch(Box a, Box b) { return a.x0 < b.x1 && b.x0 < a.x1 && a.y0 < b.y1 && b.y0 < a.y1; }

static const Program *use_glass(BloodcastGpu *g, Pass pass, GlassKind kind, bool panel) {
    const Program *p = use(g->s, pass, g->on.w_pt, g->on.h_pt, g->on.scale);
    if (!p) return NULL;
    Optics o = bloodcast_optics(kind, g->look.light, g->look.more_contrast);
    p_glUniform4fv(p->optics, sizeof o / 16, (const GLfloat *)&o);
    p_glUniform4f(p->cast, o.cast_blur, 0.0f, 0.0f, 0.0f);
    p_glUniform1f(p->panel, panel ? 1.0f : 0.0f);
    return p;
}

#define TOGETHER 16

// What was drawn of a layer goes on the rest, and the next one begins.
static void lay_down(BloodcastGpu *g, float fade) {
    if (!g->in_layer) return;
    g->in_layer = false;
    const Program *p = use(g->s, P_LAYER, (float)g->scene.w, (float)g->scene.h, g->on.scale);
    draw_into(&g->scene);
    if (!p) return;
    bind(0, g->layer.tex);
    p_glUniform4f(p->part, (float)g->scene.h - fade, fade, 0.0f, 0.0f);
    fill(p, (Box){0.0f, 0.0f, (float)g->scene.w, (float)g->scene.h});
}

static void in_layer(BloodcastGpu *g) {
    if (g->in_layer) return;
    g->in_layer = true;
    draw_into(&g->layer);
    p_glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    p_glClear(GL_COLOR_BUFFER_BIT);
}

// Pieces of glass that don't lie on each other. What is under them is drawn already: they bend a copy of it.
static void draw_glass(BloodcastGpu *g, const QuadInst *q, size_t at, uint32_t count, GlassKind kind) {
    float scale = g->on.scale;
    lay_down(g, 0.0f);
    Optics o = bloodcast_optics(kind, g->look.light, g->look.more_contrast);
    if ((o.cast > 0.0f || o.side > 0.0f) && use_glass(g, P_GLASS_SHADOW, kind, false)) draw(g->s, P_QUAD, at, count);
    if (!picture(&g->grab, g->scene.w, g->scene.h, GL_RGBA8)) return;
    Box boxes[TOGETHER];
    for (uint32_t i = 0; i < count; i++) boxes[i] = grown(quad_box(&q[i], scale), 2.0f);
    float reach = 0.0f;
    int level = 0;
    if (o.soft > 0.0f) {
        reach = 4.0f * o.soft * scale + 24.0f;
        for (uint32_t i = 0; i < count; i++) copy(&g->scene, &g->grab, grown(boxes[i], reach));
        level = soften(g->s, &g->soft, g->grab.tex, g->grab.w, g->grab.h, boxes, (int)count, o.soft * scale, &reach);
    } else for (uint32_t i = 0; i < count; i++) copy(&g->scene, &g->grab, grown(boxes[i], 40.0f * scale));
    const Program *p = use_glass(g, P_GLASS, kind, false);
    draw_into(&g->scene);
    if (p) {
        p_glDisable(GL_BLEND);
        bind(0, g->grab.tex);
        const Picture *soft = level ? &g->soft.level[level] : &g->grab;
        bind(4, soft->tex);
        p_glUniform4f(p->at, 0.0f, 0.0f, scale, scale);
        p_glUniform4f(p->part, (float)g->grab.w, (float)g->grab.h, level ? 1.0f / (float)(1 << level) : 0.0f, 0.0f);
        draw(g->s, P_QUAD, at, count);
    }
    p_glEnable(GL_BLEND);
}

// The edge of a pane that something else fills.
static void draw_rim(BloodcastGpu *g, size_t at) {
    lay_down(g, 0.0f);
    if (use_glass(g, P_GLASS_SHADOW, GLASS_RIM, false)) draw(g->s, P_QUAD, at, 1);
    if (use_glass(g, P_GLASS_PLAIN, GLASS_RIM, false)) draw(g->s, P_QUAD, at, 1);
}

static void draw_quads(BloodcastGpu *g, const QuadInst *q, size_t at, uint32_t count) {
    float w = g->on.w_pt, h = g->on.h_pt, scale = g->on.scale;
    for (uint32_t i = 0; i < count;) {
        uint32_t n = i;
        if (q[i].kind != QUAD_GLASS && q[i].kind != QUAD_GLASS_PILL) {
            while (n < count && q[n].kind != QUAD_GLASS && q[n].kind != QUAD_GLASS_PILL) n++;
            in_layer(g);
            if (use(g->s, P_QUAD, w, h, scale)) draw(g->s, P_QUAD, at + i * sizeof *q, n - i);
        } else {
            float kind = q[i].border.y;
            if (kind == GLASS_RIM) {
                draw_rim(g, at + i++ * sizeof *q);
                continue;
            }
            for (n = i + 1; n < count && n - i < TOGETHER && (q[n].kind == QUAD_GLASS || q[n].kind == QUAD_GLASS_PILL) && (float)q[n].border.y == kind; n++) {
                bool apart = true;
                for (uint32_t k = i; k < n && apart; k++) apart = !touch(quad_box(&q[k], scale), quad_box(&q[n], scale));
                if (!apart) break;
            }
            draw_glass(g, &q[i], at + i * sizeof *q, n - i, kind >= 0.0f && kind < GLASS_KINDS ? (GlassKind)kind : GLASS_REGULAR);
        }
        i = n;
    }
}

static const Image *find_image(const BloodcastGpu *g, uint32_t id) {
    for (uint32_t i = 0; i < g->image_count; i++) if (g->images[i].id == id) return &g->images[i];
    return NULL;
}

static void draw_images(BloodcastGpu *g, const ImageInst *all, size_t at, uint32_t count) {
    for (uint32_t i = 0, n; i < count; i = n) {
        for (n = i + 1; n < count && all[n].image == all[i].image; n++) {}
        const Image *image = find_image(g, all[i].image);
        if (!image || !use(g->s, P_IMAGE, g->on.w_pt, g->on.h_pt, g->on.scale)) continue;
        bind(0, image->tex);
        draw(g->s, P_IMAGE, at + i * sizeof *all, n - i);
    }
}

// --- The panel's glass, kept until what lies behind the window changes

static void draw_under(BloodcastGpu *g) {
    if (!g->under_stale && g->under.fbo && g->under.w == g->scene.w && g->under.h == g->scene.h) return;
    if (!picture(&g->under, g->scene.w, g->scene.h, GL_RGBA8)) return;
    g->under_stale = false;
    const BloodcastLook *l = &g->look;
    float a = l->scrim[3];
    QuadInst q = {.rect = {0.0f, 0.0f, g->on.w_pt, g->on.h_pt}, .kind = QUAD_GLASS, .flags = FLAG_SQUIRCLE};
    float r = fmaxf(l->panel_radius, 0.0f);
    q.radii = (H4){(_Float16)r, (_Float16)r, (_Float16)r, (_Float16)r};
    q.border = (H4){1.0f, GLASS_REGULAR, 0.0f, 1.0f};
    for (int i = 0; i < 3; i++) q.fill[i] = (_Float16)(linear((uint8_t)lroundf(fminf(fmaxf(l->scrim[i], 0.0f), 1.0f) * 255.0f)) * a);
    q.fill.w = (_Float16)a;
    p_glBufferData(GL_ARRAY_BUFFER, sizeof q, &q, GL_STREAM_DRAW);
    const BehindPicture *b = l->backdrop ? bloodcast_behind_picture(g->behind) : NULL;
    Softened soft = {0};
    int level = 0;
    Optics o = bloodcast_optics(GLASS_REGULAR, l->light, l->more_contrast);
    if (g->on.roams) {
        // The side of a window is a flat pane. Only what stands out has edges that bend and shine.
        o.bend = 0.0f;
        if (!l->more_contrast) o.glow = o.line = 0.0f;
    }
    if (b && g->desktop) {
        Box all = {b->x, b->y, b->x + g->on.w_pt * b->scale, b->y + g->on.h_pt * b->scale};
        float reach;
        level = soften(g->s, &soft, g->desktop, g->desktop_w, g->desktop_h, &all, 1, o.soft * b->scale, &reach);
    }
    p_glDisable(GL_BLEND);
    const Program *p = use_glass(g, level ? P_GLASS : P_GLASS_PLAIN, GLASS_REGULAR, true);
    draw_into(&g->under);
    if (p) {
        if (!level && l->blurs && !l->more_contrast) {
            // The compositor lays this over what it blurred, which comes to nearly the same colours.
            float through = (o.white - o.black) * o.ceiling_large * (1.0f - o.fill), flat = (o.black * (1.0f - o.fill) + o.fill) / (1.0f - through);
            o.face[0] = o.face[1] = o.face[2] = fminf(flat, 1.0f);
            o.face[3] = 1.0f - through;
        }
        p_glUniform4fv(p->optics, sizeof o / 16, (const GLfloat *)&o);
        if (level) {
            bind(0, g->desktop);
            bind(4, soft.level[level].tex);
            p_glUniform4f(p->at, b->x, b->y, b->scale, b->scale);
            p_glUniform4f(p->part, (float)g->desktop_w, (float)g->desktop_h, 1.0f / (float)(1 << level), 0.0f);
        }
        draw(g->s, P_QUAD, 0, 1);
    }
    drop_soft(&soft);
}

// --- Frames

static bool upload_clips(Shared *s, const BloodcastFrame *f) {
    uint32_t rows = (uint32_t)((f->clip_count + 255) / 256);
    if (!s->clips) s->clips = texture(GL_NEAREST);
    bind(1, s->clips);
    p_glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    if (rows > s->clip_rows || !s->clip_rows) {
        uint32_t want = rows > 4 ? rows * 2 : 4;
        p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 512, (GLsizei)want, 0, GL_RGBA, GL_FLOAT, NULL);
        s->clip_rows = want;
    }
    uint32_t whole = (uint32_t)(f->clip_count / 256), rest = (uint32_t)(f->clip_count % 256);
    if (whole) p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 512, (GLsizei)whole, GL_RGBA, GL_FLOAT, f->clips);
    if (rest) p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, (GLint)whole, (GLsizei)rest * 2, 1, GL_RGBA, GL_FLOAT, f->clips + whole * 256);
    return true;
}

static bool draw_scene(BloodcastGpu *g, const BloodcastFrame *f) {
    static Bytes stream, letters;
    static Sorted quads, tris, images, strokes, runs;
    static uint32_t glyph_first[KEYS + 1];
    Shared *s = g->s;
    if (!picture(&g->scene, frame_w(g), frame_h(g), GL_RGBA8) || !picture(&g->layer, frame_w(g), frame_h(g), GL_SRGB8_ALPHA8)) return false;
    p_glBindVertexArray(s->vao);
    p_glBindBuffer(GL_ARRAY_BUFFER, s->stream);
    draw_under(g);

    stream.len = 0;
    if (!sort(&stream, &runs, f->runs, f->run_count, sizeof *f->runs, run_key)) return false;
    for (int again = 0; again < 4; again++) {
        // macOS draws light words on dark with wider strokes, in windows. The palette has its own way with them there.
        Pen pen = {.s = s, .out = &letters, .heavy = g->on.roams && !g->look.light};
        letters.len = 0;
        for (uint32_t k = 0, i = 0; k < KEYS; k++) {
            glyph_first[k] = (uint32_t)(letters.len / sizeof(GlyphInst));
            for (; i < runs.first[k + 1] && !pen.full; i++) put_run(&pen, (const TextRun *)(stream.bytes + runs.at) + i, f, g->on.scale);
        }
        glyph_first[KEYS] = (uint32_t)(letters.len / sizeof(GlyphInst));
        if (!pen.full) break;
        if (s->glyph_count) forget_glyphs(s); // the table is full, not the atlas
    }
    stream.len = 0;
    if (!sort(&stream, &quads, f->quads, f->quad_count, sizeof *f->quads, quad_key) || !sort(&stream, &tris, f->tris, f->tri_count, sizeof *f->tris, tri_key)
        || !sort(&stream, &images, f->images, f->image_count, sizeof *f->images, image_key) || !sort(&stream, &strokes, f->strokes, f->stroke_count, sizeof *f->strokes, stroke_key)) return false;
    color_rings(g, (QuadInst *)(stream.bytes + quads.at), f->quad_count);
    size_t letters_at = stream.len = (stream.len + 15) & ~(size_t)15;
    if (letters.len) {
        void *to = more(&stream, letters.len);
        if (!to) return false;
        memcpy(to, letters.bytes, letters.len);
    }
    p_glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(stream.len ? stream.len : 1), stream.bytes, GL_STREAM_DRAW);
    upload_clips(s, f);

    copy(&g->under, &g->scene, (Box){0.0f, 0.0f, (float)g->scene.w, (float)g->scene.h});
    draw_into(&g->scene);
    p_glEnable(GL_BLEND);
    p_glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    if (s->letters.tex) bind(2, s->letters.tex);
    if (s->pictures.tex) bind(3, s->pictures.tex);
    float w = g->on.w_pt, h = g->on.h_pt, scale = g->on.scale;
    for (uint32_t k = 0; k < KEYS; k++) {
        if (k == KEYS / 2) lay_down(g, g->look.fade_pt * scale);
        uint32_t n = quads.first[k + 1] - quads.first[k], from = quads.first[k];
        if (n) draw_quads(g, (const QuadInst *)(stream.bytes + quads.at) + from, quads.at + from * sizeof(QuadInst), n);
        if (tris.first[k + 1] + images.first[k + 1] + strokes.first[k + 1] + glyph_first[k + 1] > tris.first[k] + images.first[k] + strokes.first[k] + glyph_first[k]) in_layer(g);
        n = tris.first[k + 1] - tris.first[k];
        if (n && use(s, P_TRIANGLE, w, h, scale)) draw(s, P_TRIANGLE, tris.at + tris.first[k] * sizeof(TriInst), n);
        n = images.first[k + 1] - (from = images.first[k]);
        if (n) draw_images(g, (const ImageInst *)(stream.bytes + images.at) + from, images.at + from * sizeof(ImageInst), n);
        n = strokes.first[k + 1] - strokes.first[k];
        if (n && use(s, P_STROKE, w, h, scale)) draw(s, P_STROKE, strokes.at + strokes.first[k] * sizeof(StrokeInst), n);
        n = glyph_first[k + 1] - glyph_first[k];
        if (n && use(s, P_GLYPH, w, h, scale)) draw(s, P_GLYPH, letters_at + glyph_first[k] * sizeof(GlyphInst), n);
    }
    lay_down(g, 0.0f);
    p_glDisable(GL_BLEND);
    return true;
}

// The frame with its round corners and its shadow, as the screen wants it: not linear, and top row last.
static void draw_window(BloodcastGpu *g, GLuint fbo, bool flip) {
    int m = margin(g), w = frame_w(g) + 2 * m, h = frame_h(g) + 2 * m;
    const Program *p = use(g->s, P_WINDOW, (float)w, (float)h, g->on.scale);
    p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    p_glViewport(0, 0, w, h);
    if (!p) return;
    p_glDisable(GL_BLEND);
    bind(0, g->scene.tex);
    const BehindPicture *b = g->desktop && !g->on.alpha ? bloodcast_behind_picture(g->behind) : NULL;
    if (b) bind(4, g->desktop);
    p_glUniform4f(p->part, (float)g->scene.w, (float)g->scene.h, (float)m, g->look.panel_radius);
    p_glUniform4f(p->shade, 30.0f, g->look.light ? 0.30f : 0.46f, g->look.light ? 0.14f : 0.45f, 0.0f);
    p_glUniform4f(p->at, b ? b->x : 0.0f, b ? b->y : 0.0f, b ? b->scale / g->on.scale : 0.0f, flip ? 1.0f : 0.0f);
    fill(p, (Box){0.0f, 0.0f, (float)w, (float)h});
}

static bool current(BloodcastGpu *g) {
    Gl *gl = g->s->gl;
    return p_eglMakeCurrent(gl->display, g->surface, g->surface, gl->context);
}

uint64_t bloodcast_gpu_present(BloodcastGpu *g, const BloodcastFrame *f) {
    if (!g || !f || !current(g)) return 0;
    struct timespec from, to;
    clock_gettime(CLOCK_MONOTONIC, &from);
    if (!draw_scene(g, f)) return 0;
    g->drew = true;
    if (g->surface != EGL_NO_SURFACE) {
        draw_window(g, 0, true);
        if (!p_eglSwapBuffers(g->s->gl->display, g->surface)) return 0;
    }
    clock_gettime(CLOCK_MONOTONIC, &to);
    uint64_t us = (uint64_t)((to.tv_sec - from.tv_sec) * 1000000 + (to.tv_nsec - from.tv_nsec) / 1000);
    return us ? us : 1;
}

uint64_t bloodcast_gpu_read(BloodcastGpu *g, uint8_t *out, uint64_t cap, uint32_t *w, uint32_t *h) {
    if (!g || !g->drew || !current(g)) return 0;
    int m = margin(g), pw = frame_w(g) + 2 * m, ph = frame_h(g) + 2 * m;
    uint64_t size = (uint64_t)pw * (uint64_t)ph * 4;
    *w = (uint32_t)pw;
    *h = (uint32_t)ph;
    if (size > cap || !out || !picture(&g->shot, pw, ph, GL_RGBA8)) return 0;
    p_glBindVertexArray(g->s->vao);
    draw_window(g, g->shot.fbo, false);
    p_glPixelStorei(GL_PACK_ALIGNMENT, 4);
    p_glReadPixels(0, 0, pw, ph, GL_RGBA, GL_UNSIGNED_BYTE, out);
    drop(&g->shot);
    for (uint64_t i = 0; i < size; i += 4) {
        uint32_t a = out[i + 3];
        if (a && a < 255) for (int c = 0; c < 3; c++) { uint32_t v = (out[i + (uint64_t)c] * 255u + a / 2) / a; out[i + (uint64_t)c] = (uint8_t)(v > 255 ? 255 : v); }
    }
    return size;
}

// --- Images

static const uint8_t *premultiplied(const uint8_t *rgba, uint64_t len) {
    static uint8_t back[4097];
    uint64_t first = 3;
    while (first < len && rgba[first] == 255) first += 4;
    if (first >= len) return rgba;
    if (!back[4096]) for (int i = 0; i <= 4096; i++) { float l = (float)i / 4096.0f; back[i] = (uint8_t)lroundf(255.0f * (l <= 0.0031308f ? l * 12.92f : 1.055f * powf(l, 1.0f / 2.4f) - 0.055f)); }
    uint8_t *to = malloc(len);
    if (!to) return NULL;
    for (uint64_t i = 0; i < len; i += 4) {
        float a = (float)rgba[i + 3] / 255.0f;
        for (uint64_t c = 0; c < 3; c++) to[i + c] = rgba[i + 3] == 255 ? rgba[i + c] : back[(int)(linear(rgba[i + c]) * a * 4096.0f + 0.5f)];
        to[i + 3] = rgba[i + 3];
    }
    return to;
}

uint64_t bloodcast_gpu_image(BloodcastGpu *g, uint32_t id, const uint8_t *rgba, uint64_t len, uint32_t w, uint32_t h) {
    if (!g || !rgba || !w || !h || w > 4096 || h > 4096 || len < (uint64_t)w * h * 4 || !current(g)) return 0;
    len = (uint64_t)w * h * 4;
    // 0 asks for a new one, by the first number that is free.
    if (!id) do id++; while (find_image(g, id));
    Image *i = (Image *)find_image(g, id);
    if (!i) {
        if (g->image_count == g->image_cap) {
            uint32_t cap = g->image_cap ? g->image_cap * 2 : 64;
            Image *all = realloc(g->images, cap * sizeof *all);
            if (!all) return 0;
            g->images = all;
            g->image_cap = cap;
        }
        i = &g->images[g->image_count++];
        *i = (Image){.id = id, .tex = texture(GL_LINEAR_MIPMAP_LINEAR)};
    }
    const uint8_t *ready = premultiplied(rgba, len);
    if (!ready) return 0;
    bind(0, i->tex);
    p_glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    p_glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, (GLsizei)w, (GLsizei)h, 0, GL_RGBA, GL_UNSIGNED_BYTE, ready);
    p_glGenerateMipmap(GL_TEXTURE_2D);
    if (ready != rgba) free((void *)ready);
    return id;
}

void bloodcast_gpu_image_release(BloodcastGpu *g, uint32_t id) {
    Image *i = g ? (Image *)find_image(g, id) : NULL;
    if (!i || !current(g)) return;
    p_glDeleteTextures(1, &i->tex);
    *i = g->images[--g->image_count];
}

// --- Windows

static struct wl_egl_window *(*wl_create)(void *surface, int w, int h);
static void (*wl_resize)(struct wl_egl_window *, int w, int h, int dx, int dy);
static void (*wl_destroy)(struct wl_egl_window *);

static bool open_wayland(void) {
    if (wl_destroy) return true;
    void *lib = dlopen("libwayland-egl.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!lib) return false;
    wl_create = (typeof(wl_create))dlsym(lib, "wl_egl_window_create");
    wl_resize = (typeof(wl_resize))dlsym(lib, "wl_egl_window_resize");
    wl_destroy = (typeof(wl_destroy))dlsym(lib, "wl_egl_window_destroy");
    return wl_create && wl_resize && wl_destroy;
}

static Shared *share(GlPlatform on, void *native, const char **why) {
    Shared *s = g_shared[on];
    if (!s) {
        s = calloc(1, sizeof *s);
        if (!s) return NULL;
        bloodcast_hurry();
        if (!(s->gl = bloodcast_gl(on, native, why))) { free(s); return NULL; }
        p_glGenVertexArrays(1, &s->vao);
        p_glGenBuffers(1, &s->stream);
        g_shared[on] = s;
    }
    s->windows++;
    return s;
}

static void let_go(Shared *s) {
    if (--s->windows) return;
    for (int i = 0; i < 3; i++) if (g_shared[i] == s) g_shared[i] = NULL;
    bloodcast_gl_close(s->gl);
    free(s);
}

BloodcastGpu *bloodcast_gpu_create(const BloodcastSurface *on, const char **why) {
    static const char *nobody;
    if (!why) why = &nobody;
    *why = "out of memory";
    BloodcastGpu *g = calloc(1, sizeof *g);
    if (!g) return NULL;
    g->on = *on;
    g->look = (BloodcastLook){.panel_radius = 0.0f};
    g->under_stale = true;
    g->behind = bloodcast_behind_open(on->kind, on->display);
    GlPlatform platform = on->kind == BLOODCAST_GPU_X11 ? ON_X11 : on->kind == BLOODCAST_GPU_WAYLAND ? ON_WAYLAND : ON_NOTHING;
    void *native = platform == ON_X11 ? bloodcast_x11_display() : on->display;
    if (platform == ON_X11 && !native) { *why = "no X display"; goto failed; }
    if (!(g->s = share(platform, native, why))) goto failed;
    if (platform != ON_NOTHING) {
        void *window = NULL;
        unsigned long xid = on->window;
        if (platform == ON_X11) window = &xid;
        else if (open_wayland()) window = g->wl_window = wl_create(on->surface, frame_w(g) + 2 * margin(g), frame_h(g) + 2 * margin(g));
        if (!window) { *why = "no libwayland-egl"; goto failed; }
        g->surface = bloodcast_gl_surface(g->s->gl, platform == ON_X11 ? (void *)xid : window, on->visual, on->alpha);
        if (g->surface == EGL_NO_SURFACE || !current(g)) { *why = "no surface to draw on"; goto failed; }
        p_eglSwapInterval(g->s->gl->display, 0);
    }
    *why = NULL;
    return g;
failed:
    bloodcast_gpu_destroy(g);
    return NULL;
}

static void drop_pictures(BloodcastGpu *g) {
    drop(&g->scene);
    drop(&g->layer);
    drop(&g->under);
    drop(&g->grab);
    drop_soft(&g->soft);
    if (g->desktop) p_glDeleteTextures(1, &g->desktop);
    g->desktop = 0;
    g->under_stale = true;
}

void bloodcast_gpu_destroy(BloodcastGpu *g) {
    if (!g) return;
    if (g->s) {
        Gl *gl = g->s->gl;
        if (p_eglMakeCurrent(gl->display, EGL_NO_SURFACE, EGL_NO_SURFACE, gl->context)) {
            drop_pictures(g);
            for (uint32_t i = 0; i < g->image_count; i++) p_glDeleteTextures(1, &g->images[i].tex);
        }
        if (g->surface != EGL_NO_SURFACE) p_eglDestroySurface(gl->display, g->surface);
        if (g->wl_window) wl_destroy(g->wl_window);
        let_go(g->s);
    }
    bloodcast_behind_close(g->behind);
    free(g->images);
    free(g);
}

void bloodcast_gpu_resize(BloodcastGpu *g, float w_pt, float h_pt, float scale, float margin_pt) {
    if (!g) return;
    g->on.w_pt = w_pt;
    g->on.h_pt = h_pt;
    g->on.scale = scale;
    g->on.margin_pt = margin_pt;
    g->under_stale = true;
    if (g->wl_window) wl_resize(g->wl_window, frame_w(g) + 2 * margin(g), frame_h(g) + 2 * margin(g), 0, 0);
}

uint32_t bloodcast_gpu_x11_visual(void) {
    void *display = bloodcast_x11_display();
    const char *why;
    Shared *s = display ? share(ON_X11, display, &why) : NULL;
    // The window that asked comes next, and shares what is open now.
    uint32_t visual = s ? bloodcast_gl_visual(s->gl, bloodcast_x11_depth, display) : 0;
    if (s) s->windows--;
    return visual;
}

void bloodcast_gpu_look(BloodcastGpu *g, const BloodcastLook *look) {
    if (!g || memcmp(&g->look, look, sizeof *look) == 0) return;
    if (look->backdrop && !g->look.backdrop) bloodcast_behind_expect(g->behind);
    g->look = *look;
    g->under_stale = true;
}

// --- What lies behind the window

static void take_behind(BloodcastGpu *g) {
    const BehindPicture *b = bloodcast_behind_picture(g->behind);
    if (!b || !b->pixels || !current(g)) return;
    if (!g->desktop || g->desktop_w != b->w || g->desktop_h != b->h) {
        if (g->desktop) p_glDeleteTextures(1, &g->desktop);
        g->desktop = texture(GL_LINEAR);
        p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, b->w, b->h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        g->desktop_w = b->w;
        g->desktop_h = b->h;
    }
    bind(0, g->desktop);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_R, b->bgr ? GL_BLUE : GL_RED);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_B, b->bgr ? GL_RED : GL_BLUE);
    p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_SWIZZLE_A, GL_ONE);
    p_glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    p_glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, b->w, b->h, GL_RGBA, GL_UNSIGNED_BYTE, b->pixels);
    bloodcast_behind_taken(g->behind);
    g->under_stale = true;
}

void bloodcast_gpu_place(BloodcastGpu *g, const char *output, float x, float y) {
    if (!g) return;
    BehindPlace at = {.x = x, .y = y, .w = g->on.w_pt, .h = g->on.h_pt, .scale = g->on.scale, .margin = g->on.margin_pt, .roams = g->on.roams};
    snprintf(at.output, sizeof at.output, "%s", output ? output : "");
    bloodcast_behind_place(g->behind, &at);
    g->under_stale = true;
}

void bloodcast_gpu_before_show(BloodcastGpu *g) {
    if (g && g->look.backdrop && bloodcast_behind_look(g->behind)) take_behind(g);
}

// Hands on what lay behind the window, for the next one that opens in its place.
static void leave_behind(BloodcastGpu *g) {
    uint8_t *own = g->desktop && bloodcast_behind_picture(g->behind) ? malloc((size_t)g->desktop_w * (size_t)g->desktop_h * 4) : NULL;
    GLuint fbo = 0;
    if (!own) return;
    p_glGenFramebuffers(1, &fbo);
    p_glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    p_glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g->desktop, 0);
    p_glPixelStorei(GL_PACK_ALIGNMENT, 4);
    p_glReadPixels(0, 0, g->desktop_w, g->desktop_h, GL_RGBA, GL_UNSIGNED_BYTE, own);
    p_glBindFramebuffer(GL_FRAMEBUFFER, 0);
    p_glDeleteFramebuffers(1, &fbo);
    bloodcast_behind_leave(g->behind, own);
}

void bloodcast_gpu_after_hide(BloodcastGpu *g) {
    if (!g) return;
    if (current(g)) leave_behind(g);
    bloodcast_behind_forget(g->behind);
    if (current(g)) drop_pictures(g);
}

bool bloodcast_gpu_backdrop_changed(BloodcastGpu *g) {
    if (!g || !g->look.backdrop || !bloodcast_behind_changed(g->behind)) return false;
    take_behind(g);
    return true;
}

int bloodcast_gpu_backdrop_fd(BloodcastGpu *g) { return g ? bloodcast_behind_fd(g->behind) : -1; }
bool bloodcast_gpu_wants_blur(BloodcastGpu *g) { return g && g->look.backdrop && !bloodcast_behind_picture(g->behind); }
Behind *bloodcast_gpu_behind(BloodcastGpu *g) { return g->behind; }
