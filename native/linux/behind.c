#define _GNU_SOURCE
#include "behind.h"
#include <dlfcn.h>
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <unistd.h>
#include "window.h"

// --- The wallpaper, for desktops that show an app nothing else: GNOME, Cinnamon and Budgie on Wayland. It is read
// small and on another thread, as decoding a large one takes a while.

#define WALLPAPER_MOST 512

typedef struct {
    uint8_t *rgba;
    int      w, h;
} Small;

static struct {
    pthread_mutex_t lock;
    Small    small;
    char     from[1100]; // what it was made of: when the file changed, and its path or a colour
    _Atomic uint32_t made;
    bool     busy;
    int      fd;         // readable when there is a new one
} g_wall = {.lock = PTHREAD_MUTEX_INITIALIZER, .fd = -1};

static const char *wallpaper_settings(void) {
    static const char *const names[][2] = {
        {"X-Cinnamon", "org.cinnamon.desktop.background"}, {"GNOME", "org.gnome.desktop.background"}, {"Budgie", "org.gnome.desktop.background"},
    };
    const char *desktop = getenv("XDG_CURRENT_DESKTOP");
    for (size_t i = 0; desktop && i < sizeof names / sizeof *names; i++) if (strstr(desktop, names[i][0])) return names[i][1];
    return NULL;
}

static void setting(const char *schema, const char *key, char *out, size_t cap) {
    char ask[160];
    out[0] = 0;
    snprintf(ask, sizeof ask, "exec gsettings get %s %s 2>/dev/null", schema, key);
    FILE *f = popen(ask, "re");
    if (!f) return;
    char line[1024] = "";
    if (!fgets(line, sizeof line, f)) line[0] = 0;
    pclose(f);
    char *from = strchr(line, '\''), *to = strrchr(line, '\'');
    if (from && to > from) snprintf(out, cap, "%.*s", (int)(to - from - 1), from + 1);
}

static void path_of(const char *uri, char *out, size_t cap) {
    size_t n = 0;
    if (strncmp(uri, "file://", 7) == 0) uri += 7;
    for (; *uri && n + 1 < cap; uri++) {
        unsigned v;
        if (*uri == '%' && sscanf(uri + 1, "%2x", &v) == 1) { out[n++] = (char)v; uri += 2; }
        else out[n++] = *uri;
    }
    out[n] = 0;
}

// A wallpaper that changes over the day is a list of pictures. The first will do.
static void first_in_list(char *path, size_t cap) {
    size_t n = strlen(path);
    if (n < 4 || strcmp(path + n - 4, ".xml") != 0) return;
    FILE *f = fopen(path, "re");
    if (!f) return;
    char text[4096];
    text[fread(text, 1, sizeof text - 1, f)] = 0;
    fclose(f);
    char *from = strstr(text, "<file>");
    from = from ? strchr(from, '/') : NULL;
    char *to = from ? strchr(from, '<') : NULL;
    if (to) snprintf(path, cap, "%.*s", (int)(to - from), from);
}

static Small read_small(const char *path) {
    Small s = {0};
    void *lib = dlopen("libgdk_pixbuf-2.0.so.0", RTLD_NOW | RTLD_LOCAL);
    if (!lib) return s;
    void *(*read)(const char *, int, int, int, void *) = (typeof(read))dlsym(lib, "gdk_pixbuf_new_from_file_at_scale");
    int (*width)(void *) = (typeof(width))dlsym(lib, "gdk_pixbuf_get_width"), (*height)(void *) = (typeof(height))dlsym(lib, "gdk_pixbuf_get_height");
    int (*stride)(void *) = (typeof(stride))dlsym(lib, "gdk_pixbuf_get_rowstride"), (*channels)(void *) = (typeof(channels))dlsym(lib, "gdk_pixbuf_get_n_channels");
    const uint8_t *(*pixels)(void *) = (typeof(pixels))dlsym(lib, "gdk_pixbuf_get_pixels");
    void (*unref)(void *) = (typeof(unref))dlsym(lib, "g_object_unref");
    void *p = read && width && height && stride && channels && pixels && unref ? read(path, WALLPAPER_MOST, WALLPAPER_MOST, 1, NULL) : NULL;
    if (!p) return s;
    s = (Small){.w = width(p), .h = height(p)};
    int step = channels(p);
    if ((s.rgba = malloc((size_t)s.w * (size_t)s.h * 4))) {
        for (int y = 0; y < s.h; y++) {
            const uint8_t *from = pixels(p) + (size_t)y * (size_t)stride(p);
            uint8_t *to = s.rgba + (size_t)y * (size_t)s.w * 4;
            for (int x = 0; x < s.w; x++, from += step, to += 4) { to[0] = from[0]; to[1] = from[1]; to[2] = from[2]; to[3] = 255; }
        }
    }
    unref(p);
    return s;
}

static void *find_wallpaper(void *unused) {
    (void)unused;
    const char *schema = wallpaper_settings();
    char how[32], scheme[32], uri[1024], path[1024], from[1100];
    Small s = {0};
    unsigned colour;
    setting(schema, "picture-options", how, sizeof how);
    // GNOME has one more for its dark style, whatever ours is.
    setting("org.gnome.desktop.interface", "color-scheme", scheme, sizeof scheme);
    setting(schema, strcmp(scheme, "prefer-dark") ? "picture-uri" : "picture-uri-dark", uri, sizeof uri);
    if (!uri[0]) setting(schema, "picture-uri", uri, sizeof uri);
    path_of(uri, path, sizeof path);
    first_in_list(path, sizeof path);
    struct stat st = {0};
    bool plain = strcmp(how, "none") == 0 || stat(path, &st) != 0;
    if (plain) setting(schema, "primary-color", path, sizeof path);
    snprintf(from, sizeof from, "%lld %s", (long long)st.st_mtime, path);
    pthread_mutex_lock(&g_wall.lock);
    bool same = strcmp(from, g_wall.from) == 0;
    pthread_mutex_unlock(&g_wall.lock);
    if (!same) {
        if (!plain) s = read_small(path);
        else if (sscanf(path, "#%6x", &colour) == 1 && (s.rgba = malloc(4))) {
            memcpy(s.rgba, (uint8_t[]){(uint8_t)(colour >> 16), (uint8_t)(colour >> 8), (uint8_t)colour, 255}, 4);
            s.w = s.h = 1;
        }
    }
    pthread_mutex_lock(&g_wall.lock);
    if (s.rgba) {
        free(g_wall.small.rgba);
        g_wall.small = s;
        g_wall.made++;
        memcpy(g_wall.from, from, sizeof from);
        eventfd_write(g_wall.fd, 1);
    }
    g_wall.busy = false;
    pthread_mutex_unlock(&g_wall.lock);
    return NULL;
}

// Looks whether the wallpaper is still the same.
static void ask_wallpaper(void) {
    if (!wallpaper_settings()) return;
    pthread_mutex_lock(&g_wall.lock);
    if (g_wall.fd < 0) g_wall.fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    bool start = !g_wall.busy && g_wall.fd >= 0;
    if (start) g_wall.busy = true;
    pthread_mutex_unlock(&g_wall.lock);
    pthread_t thread;
    if (!start) return;
    if (pthread_create(&thread, NULL, find_wallpaper, NULL) == 0) pthread_detach(thread);
    else g_wall.busy = false;
}

// --- Which of them it is

struct Behind {
    BloodcastGpuKind kind;
    Seer         *seer;
    BehindPlace   at;
    BehindPicture picture;
    uint8_t      *own;
    enum { NOTHING, SCREEN, WALLPAPER } from;
    uint32_t      wall_made;
};

Behind *bloodcast_behind_open(BloodcastGpuKind kind, void *wayland) {
    Behind *b = calloc(1, sizeof *b);
    if (!b) return NULL;
    b->kind = kind;
    b->at = (BehindPlace){.x = UNTOLD, .y = UNTOLD, .scale = 1.0f};
    if (kind == BLOODCAST_GPU_WAYLAND) b->seer = bloodcast_wayland_open(wayland);
    return b;
}

static void drop(Behind *b) {
    free(b->own);
    b->own = NULL;
    b->picture = (BehindPicture){0};
    b->from = NOTHING;
}

void bloodcast_behind_close(Behind *b) {
    if (!b) return;
    drop(b);
    bloodcast_wayland_close(b->seer);
    free(b);
}

// The wallpaper covers the screen and is cut where it is too long.
static void lay_wallpaper(Behind *b) {
    int w = 0, h = 0;
    float to_pt = 1.0f / b->at.scale;
    if (b->kind == BLOODCAST_GPU_X11) bloodcast_x11_size(&w, &h);
    else if (!bloodcast_wayland_size(b->seer, b->at.output, &w, &h)) return;
    if (w < 1 || h < 1 || b->picture.w < 1) return;
    float all_w = (float)w * to_pt, all_h = (float)h * to_pt, x = b->at.x, y = b->at.y;
    if (b->kind == BLOODCAST_GPU_X11) { x *= to_pt; y *= to_pt; }
    if (b->at.x <= UNTOLD) x = (all_w - b->at.w) / 2.0f;
    if (b->at.y <= UNTOLD) y = (all_h - b->at.h) / 2.0f;
    float each = fmaxf(all_w / (float)b->picture.w, all_h / (float)b->picture.h);
    b->picture.scale = 1.0f / each;
    b->picture.x = (x + ((float)b->picture.w * each - all_w) / 2.0f) / each;
    b->picture.y = (y + ((float)b->picture.h * each - all_h) / 2.0f) / each;
}

static bool take_wallpaper(Behind *b) {
    pthread_mutex_lock(&g_wall.lock);
    const Small *s = &g_wall.small;
    size_t size = (size_t)s->w * (size_t)s->h * 4;
    uint8_t *own = s->rgba ? malloc(size) : NULL;
    if (own) {
        memcpy(own, s->rgba, size);
        drop(b);
        b->own = own;
        b->picture = (BehindPicture){.pixels = own, .w = s->w, .h = s->h, .scale = 1.0f};
        b->from = WALLPAPER;
        b->wall_made = g_wall.made;
    }
    pthread_mutex_unlock(&g_wall.lock);
    if (own) lay_wallpaper(b);
    return own;
}

void bloodcast_behind_place(Behind *b, const BehindPlace *at) {
    if (!b) return;
    // A window that moves takes its glass over what was there before.
    if (b->from == SCREEN && b->at.x > UNTOLD && at->x > UNTOLD) {
        float to_px = b->kind == BLOODCAST_GPU_X11 ? b->picture.scale / b->at.scale : b->picture.scale;
        b->picture.x += (at->x - b->at.x) * to_px;
        b->picture.y += (at->y - b->at.y) * to_px;
    }
    b->at = *at;
    if (b->from == WALLPAPER) lay_wallpaper(b);
}

// --- A window of ours that has just gone. A compositor lets it fade, and what was below it draws itself anew, so for
// a moment a look at the screen still shows it. What lay behind it is known.

#define GONE_MS 500

static struct {
    BehindPicture picture;
    uint8_t *own;
    char     output[64];
    unsigned timer;
} g_gone;

static void gone(void *unused) {
    (void)unused;
    free(g_gone.own);
    g_gone.own = NULL;
    g_gone.timer = 0;
}

void bloodcast_behind_leave(Behind *b, uint8_t *own) {
    if (!own) return;
    if (g_gone.timer) bloodcast_cancel(g_gone.timer);
    gone(NULL);
    if (b->from != SCREEN) { free(own); return; }
    g_gone.picture = b->picture;
    g_gone.own = own;
    memcpy(g_gone.output, b->at.output, sizeof g_gone.output);
    g_gone.timer = bloodcast_after(GONE_MS, gone, NULL);
}

static void mend(Behind *b) {
    const BehindPicture *from = &g_gone.picture, *to = &b->picture;
    if (!g_gone.own || from->bgr != to->bgr || strcmp(g_gone.output, b->at.output) != 0) return;
    float each = from->scale / to->scale;
    int wide = (int)fmaxf(lroundf(each), 1.0f);
    for (int y = 0; y < to->h; y++) {
        int at_y = (int)lroundf((to->top + (float)y) * each - from->top);
        if (at_y < 0 || at_y + wide > from->h) continue;
        for (int x = 0; x < to->w; x++) {
            int at_x = (int)lroundf((to->left + (float)x) * each - from->left);
            if (at_x < 0 || at_x + wide > from->w) continue;
            unsigned sum[3] = {0};
            for (int j = 0; j < wide; j++) {
                const uint8_t *p = g_gone.own + ((size_t)(at_y + j) * (size_t)from->w + (size_t)at_x) * 4;
                for (int i = 0; i < wide; i++, p += 4) for (int k = 0; k < 3; k++) sum[k] += p[k];
            }
            uint8_t *out = b->own + ((size_t)y * (size_t)to->w + (size_t)x) * 4;
            for (int k = 0; k < 3; k++) out[k] = (uint8_t)(sum[k] / (unsigned)(wide * wide));
        }
    }
}

// The window comes later. Where only the wallpaper can be had, that is read now.
void bloodcast_behind_expect(Behind *b) {
    bool sees = b->kind == BLOODCAST_GPU_X11 ? bloodcast_x11_sees() : bloodcast_wayland_sees(b->seer);
    if (b->kind != BLOODCAST_GPU_OFFSCREEN && !sees) ask_wallpaper();
}

bool bloodcast_behind_look(Behind *b) {
    if (!b) return false;
    drop(b);
    if (b->kind == BLOODCAST_GPU_OFFSCREEN) return false;
    bool seen = b->kind == BLOODCAST_GPU_X11 ? bloodcast_x11_take(&b->at, &b->picture, &b->own) : bloodcast_wayland_take(b->seer, &b->at, &b->picture, &b->own);
    if (seen) { b->from = SCREEN; mend(b); return true; }
    bool have = take_wallpaper(b);
    if (!have) ask_wallpaper();
    return have;
}

void bloodcast_behind_forget(Behind *b) {
    if (!b) return;
    bool wall = b->from == WALLPAPER;
    drop(b);
    // It may be another one the next time.
    if (wall) ask_wallpaper();
}

bool bloodcast_behind_changed(Behind *b) {
    if (!b || b->from == SCREEN || g_wall.fd < 0) return false;
    eventfd_t count;
    eventfd_read(g_wall.fd, &count);
    return b->wall_made != g_wall.made && take_wallpaper(b);
}

int bloodcast_behind_fd(Behind *b) { (void)b; return g_wall.fd; }
const BehindPicture *bloodcast_behind_picture(Behind *b) { return b && b->from != NOTHING ? &b->picture : NULL; }

void bloodcast_behind_taken(Behind *b) {
    free(b->own);
    b->own = NULL;
    b->picture.pixels = NULL;
}
