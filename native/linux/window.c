// Blood's window host on Linux. Blood 0.0.23 has one of its own there, but it knows no panels, no shortcuts and no
// glass, and wants a graphics library of 30 MB beside it. `scripts/cc-linux.sh` has the linker send all calls to
// that one here.
#include "settings.h"
#include "window.h"
#include <math.h>
#include <unistd.h>

#define HOST(name) __wrap_blood_ui_##name

static Window *windows[17];
static uint32_t opened;

Window **bloodcast_windows(void) { return windows; }

static Window *window_of(uint64_t handle) {
    for (int i = 0; windows[i]; i++) if (windows[i]->handle == handle) return windows[i];
    return NULL;
}

// --- Events

void bloodcast_push(Window *w, HostEvent ev) {
    if (!ev.t_ns) ev.t_ns = bloodcast_now_ns();
    if (w->head != w->tail) {
        HostEvent *last = &w->events[(w->tail + 255) % 256];
        // The newest of these stands for those before it.
        if (last->kind == ev.kind && last->mods == ev.mods && (ev.kind == EV_RESIZE || ev.kind == EV_MOVE || ev.kind == EV_TICK)) {
            *last = ev;
            return;
        }
    }
    uint32_t next = (w->tail + 1) % 256;
    if (next == w->head) {
        // Nobody took them for a long time. What the pointer did then matters least.
        uint32_t k = w->head;
        while (k != w->tail && w->events[k].kind != EV_MOVE && w->events[k].kind != EV_TICK && w->events[k].kind != EV_SCROLL) k = (k + 1) % 256;
        if (k == w->tail) k = w->head;
        for (uint32_t from = (k + 1) % 256; from != w->tail; from = (from + 1) % 256) {
            w->events[k] = w->events[from];
            k = from;
        }
        w->tail = k;
        next = (w->tail + 1) % 256;
    }
    w->events[w->tail] = ev;
    w->tail = next;
}

static int32_t sixteenth(float v) { return (int32_t)lroundf(fmaxf(-1e6f, fminf(v, 1e6f)) * 16.0f); }

static int64_t right_at = -1;

// Where the palette was right-clicked since the last call, as x * 65536 + y in whole points from its top left, or
// -1. Blood has no message for the right button.
int64_t bloodcast_right_click(void) {
    int64_t at = right_at;
    right_at = -1;
    return at;
}

void bloodcast_push_point(Window *w, uint32_t kind, uint32_t mods, float x, float y) {
    bool inside = x >= 0 && y >= 0 && x < w->w_pt && y < w->h_pt;
    if (kind == EV_DOWN) bloodcast_pressed_in(w);
    if (kind == EV_DOWN && mods & BUTTON_RIGHT && inside && (w->kind & WINDOW_KIND_MASK) == WINDOW_PANEL) right_at = (int64_t)x * 65536 + (int64_t)y;
    bloodcast_push(w, (HostEvent){ .kind = kind, .mods = mods, .a = sixteenth(x), .b = sixteenth(y) });
}

void bloodcast_push_wheel(Window *w, uint32_t mods, float dx, float dy) {
    bloodcast_push(w, (HostEvent){ .kind = EV_SCROLL, .mods = mods, .a = sixteenth(dx), .b = sixteenth(dy) });
}

void bloodcast_set_focus(Window *w, bool on) {
    if (w->focused == on) return;
    w->focused = on;
    if (!on) bloodcast_record_ends();
    bloodcast_push(w, (HostEvent){ .kind = on ? EV_FOCUS : EV_BLUR });
    bloodcast_reader_windows();
}

void bloodcast_window_sized(Window *w, float w_pt, float h_pt, float scale) {
    bool sized = w_pt != w->w_pt || h_pt != w->h_pt;
    if (!sized && scale == w->scale) return;
    w->w_pt = w_pt;
    w->h_pt = h_pt;
    w->scale = scale;
    if (w->gpu) bloodcast_gpu_resize(w->gpu, w_pt, h_pt, scale, w->margin_pt);
    bloodcast_draw_again(w);
}

void bloodcast_tick(Window *w) {
    if (w->tick_timer) bloodcast_cancel(w->tick_timer);
    w->tick_timer = 0;
    if (w->active && w->visible) bloodcast_push(w, (HostEvent){ .kind = EV_TICK });
}

static void tick_due(void *window) {
    ((Window *)window)->tick_timer = 0;
    bloodcast_tick(window);
}

void bloodcast_tick_in(Window *w, uint32_t ms) {
    if (w->tick_timer) return;
    w->tick_timer = bloodcast_after(ms, tick_due, w);
}

static uint64_t take_events(Window *w, HostEvent *out, uint64_t cap) {
    uint64_t n = 0;
    while (n < cap && w->head != w->tail) {
        out[n++] = w->events[w->head];
        w->head = (w->head + 1) % 256;
    }
    return n;
}

static bool events_wait(void) {
    for (int i = 0; windows[i]; i++) if (windows[i]->head != windows[i]->tail) return true;
    return false;
}

uint64_t HOST(poll_live)(uint64_t handle, uint64_t wait_ms, HostEvent *out, uint64_t cap, LiveEventFn live, uint64_t ctx) {
    (void)live, (void)ctx; // Nothing here ever holds up the loop while a window is resized.
    uint64_t until = bloodcast_now_ns() + wait_ms * 1000000;
    for (;;) {
        // Also with events left from last time, so that none of the other sources starves.
        uint64_t now = bloodcast_now_ns();
        bloodcast_pump(events_wait() || now >= until ? 0 : (uint32_t)((until - now + 999999) / 1000000));
        if (bloodcast_take_wake() || events_wait() || bloodcast_now_ns() >= until) break;
    }
    Window *w = window_of(handle);
    return w ? take_events(w, out, cap) : 0;
}

uint64_t HOST(poll)(uint64_t handle, uint64_t wait_ms, HostEvent *out, uint64_t cap) {
    return HOST(poll_live)(handle, wait_ms, out, cap, NULL, 0);
}

// The wait without a window, while Bloodcast rests. Whoever rang is looked after next, so the bell is off again: left on,
// no wait would ever wait.
void HOST(wait)(uint64_t wait_ms) {
    bloodcast_pump(wait_ms > 2000 ? 2000 : (uint32_t)wait_ms);
    bloodcast_take_wake();
}

uint64_t HOST(post_event)(uint64_t handle, uint64_t kind, uint64_t mods, int64_t a, int64_t b) {
    Window *w = window_of(handle);
    if (!w) return 0;
    bloodcast_push(w, (HostEvent){ .kind = (uint32_t)kind, .mods = (uint32_t)mods, .a = (int32_t)a, .b = (int32_t)b });
    bloodcast_wake_loop();
    return 1;
}

uint64_t HOST(now_ns)(void) { return bloodcast_now_ns(); }

// --- Windows

uint64_t HOST(capabilities)(void) {
    return CAP_TRIS | CAP_GLASS | CAP_HOTKEYS | CAP_PANEL_ORIGIN | CAP_LAYER_OVERLAY | CAP_HIDE_TO_APP | CAP_A11Y | CAP_IME;
}

uint64_t HOST(open)(uint64_t w_pt, uint64_t h_pt, const uint8_t *title, uint64_t title_len, uint64_t kind) {
    int slot = 0;
    while (windows[slot]) slot++;
    if (slot == 16 || !w_pt || !h_pt) return 0;
    Window *w = calloc(1, sizeof *w);
    if (!w) return 0;
    *w = (Window){
        .handle = ((uint64_t)++opened << 32) | (uint64_t)(slot + 1), .kind = kind, .title = bloodcast_text_of(title, title_len),
        .w_pt = (float)w_pt, .h_pt = (float)h_pt, .scale = 1.0f, .look = { .panel_radius = -1.0f, .light = kind & WINDOW_LIGHT },
        .on = { .kind = BLOODCAST_GPU_OFFSCREEN, .alpha = true },
    };
    if (kind & WINDOW_HEADLESS) {
        w->scale = kind & WINDOW_SCALE_1X ? 1.0f : 2.0f;
        w->visible = true;
    } else {
        w->with = bloodcast_wl_places() ? &bloodcast_wayland : &bloodcast_x11;
        if (!w->with->open(w)) {
            free(w->title);
            free(w);
            return 0;
        }
    }
    windows[slot] = w;
    bloodcast_push(w, (HostEvent){ .kind = EV_RESIZE, .a = sixteenth(w->w_pt), .b = sixteenth(w->h_pt) });
    if (w->with && !(kind & WINDOW_START_HIDDEN)) {
        w->visible = true;
        w->with->show(w);
    }
    return w->handle;
}

uint64_t HOST(close)(uint64_t handle) {
    Window *w = window_of(handle);
    if (!w) return 0;
    if (w->tick_timer) bloodcast_cancel(w->tick_timer);
    if (w->gpu) {
        int fd = bloodcast_gpu_backdrop_fd(w->gpu);
        if (fd >= 0) bloodcast_unwatch(fd);
        if (w->visible) bloodcast_gpu_after_hide(w->gpu);
        bloodcast_gpu_destroy(w->gpu);
    }
    if (w->with) w->with->close(w);
    int slot = 0;
    while (windows[slot] != w) slot++;
    for (; windows[slot]; slot++) windows[slot] = windows[slot + 1];
    bloodcast_reader_windows();
    bloodcast_access_free(w);
    free(w->title);
    free(w);
    return 0;
}

uint64_t HOST(adopt)(uint64_t handle) { return window_of(handle) ? handle : 0; }

void bloodcast_draw_again(Window *w) {
    w->missed = false;
    bloodcast_push(w, (HostEvent){ .kind = EV_RESIZE, .a = sixteenth(w->w_pt), .b = sixteenth(w->h_pt) });
    bloodcast_wake_loop();
}

static void backdrop_ready(void *window) {
    Window *w = window;
    // The next frame shows it, and nothing else would bring one.
    if (bloodcast_gpu_backdrop_changed(w->gpu) && w->visible) bloodcast_draw_again(w);
}

// Whoever draws. NULL when this computer has nothing that can.
static BloodcastGpu *gpu_of(Window *w) {
    if (w->gpu || w->gpu_failed) return w->gpu;
    w->on.w_pt = w->w_pt;
    w->on.h_pt = w->h_pt;
    w->on.scale = w->scale;
    w->on.margin_pt = w->margin_pt;
    w->on.roams = (w->kind & WINDOW_KIND_MASK) != WINDOW_PANEL;
    const char *why = "";
    w->gpu = bloodcast_gpu_create(&w->on, &why);
    w->gpu_failed = !w->gpu;
    if (w->gpu_failed) fprintf(stderr, "bloodcast: can't draw: %s\n", why);
    else {
        bloodcast_gpu_look(w->gpu, &w->look);
        int fd = bloodcast_gpu_backdrop_fd(w->gpu);
        if (fd >= 0) bloodcast_watch(fd, backdrop_ready, w);
    }
    return w->gpu;
}

uint64_t HOST(set_visible)(uint64_t handle, uint64_t visible) {
    Window *w = window_of(handle);
    if (!w) return 0;
    if (!w->with) return 1;
    // It has a look at the screen before the window is on it.
    if (visible && !gpu_of(w)) {
        // An empty box that keeps the keyboard would be worse than nothing.
        static const char text[] = "Bloodcast can't draw. This computer has no driver for OpenGL ES 3, which Mesa brings";
        bloodcast_tell((const uint8_t *)text, sizeof text - 1);
        return 0;
    }
    if (visible) {
        bool was = w->visible;
        w->visible = true;
        w->look.more_contrast = bloodcast_more_contrast();
        if (w->gpu) bloodcast_gpu_look(w->gpu, &w->look);
        w->with->show(w);
        if (w->missed && w->with->ready(w)) bloodcast_draw_again(w);
        // Ticks that were due while it was away.
        if (!was && w->active) bloodcast_tick_in(w, 1);
        bloodcast_reader_windows();
    } else if (w->visible) {
        w->visible = false;
        w->with->hide(w);
        bloodcast_set_focus(w, false);
        if (w->gpu) bloodcast_gpu_after_hide(w->gpu);
        bloodcast_reader_windows();
    }
    return 1;
}

// Hides the palette and gives the keyboard to the window the user came from. The desktop does so by itself, unless
// Settings is open too, which `target` then says.
uint64_t HOST(hide_to_app)(uint64_t handle, int32_t target) {
    HOST(set_visible)(handle, 0);
    if (target) bloodcast_to_target();
    return 1;
}

uint64_t HOST(set_title)(uint64_t handle, const uint8_t *title, uint64_t len) {
    Window *w = window_of(handle);
    if (!w) return 0;
    free(w->title);
    w->title = bloodcast_text_of(title, len);
    if (w->with) w->with->rename(w);
    return 1;
}

uint64_t HOST(set_theme)(uint64_t handle, uint64_t light) {
    Window *w = window_of(handle);
    if (!w) return 0;
    w->look.light = light;
    if (w->gpu) bloodcast_gpu_look(w->gpu, &w->look);
    return 1;
}

uint64_t HOST(set_window_level)(uint64_t handle, uint64_t level) { (void)level; return window_of(handle) != NULL; }

void HOST(set_logical_size)(uint64_t handle, uint32_t w_pt, uint32_t h_pt) {
    Window *w = window_of(handle);
    if (!w || (w->w_pt == (float)w_pt && w->h_pt == (float)h_pt)) return;
    bloodcast_window_sized(w, (float)w_pt, (float)h_pt, w->scale);
    if (w->with) w->with->resize(w);
}

uint64_t HOST(set_min_size)(uint64_t handle, float min_w, float min_h) {
    Window *w = window_of(handle);
    if (!w) return 0;
    w->min_w = min_w;
    w->min_h = min_h;
    if (w->with) w->with->resize(w);
    return 1;
}

uint64_t HOST(set_overlay_hits)(uint64_t handle, const ClipRect *rects, uint64_t len, uint64_t blocking) {
    (void)rects, (void)len, (void)blocking; // For views of the system's between the layers, which there are none of.
    return window_of(handle) != NULL;
}

uint64_t HOST(toggle_fullscreen)(uint64_t handle) { (void)handle; return 0; }

// Blood counts from the bottom, as a Mac does. Turned over around zero, the same sums come out.
static uint64_t display(uint64_t handle, bool at_pointer, DisplayMetrics *out, uint64_t cap) {
    Window *w = window_of(handle);
    if (!w || !w->with || !cap || !w->with->display(w, at_pointer, out)) return 0;
    out->frame.y = -(out->frame.y + out->frame.w);
    out->visible.y = -(out->visible.y + out->visible.w);
    return 1;
}

uint64_t HOST(display_at_pointer)(uint64_t handle, DisplayMetrics *out, uint64_t cap) { return display(handle, true, out, cap); }
uint64_t HOST(window_display)(uint64_t handle, DisplayMetrics *out, uint64_t cap) { return display(handle, false, out, cap); }

uint64_t HOST(panel_origin)(uint64_t handle, float *out, uint64_t cap) {
    Window *w = window_of(handle);
    if (!w || !w->with || cap < 2) return 0;
    out[0] = w->x;
    out[1] = -(w->y + w->h_pt);
    return 1;
}

uint64_t HOST(set_panel_origin)(uint64_t handle, float x, float y) {
    Window *w = window_of(handle);
    if (!w || !w->with) return 0;
    w->x = x;
    w->y = -(y + w->h_pt);
    w->placed = true;
    w->with->move(w);
    return 1;
}

uint64_t HOST(panel_has_key_focus)(uint64_t handle) {
    Window *w = window_of(handle);
    return w && w->focused;
}

// --- Drawing

static uint64_t present(Window *w, const BloodcastFrame *frame, uint64_t flags) {
    BloodcastGpu *gpu = gpu_of(w);
    if (!gpu) return 0;
    bool shown = w->with && !(flags & PRESENT_OFFSCREEN);
    w->active = flags & PRESENT_ACTIVE;
    if (shown && !w->with->ready(w)) {
        w->missed = true;
        return 1;
    }
    if (shown) w->with->before_frame(w);
    uint64_t us = bloodcast_gpu_present(gpu, frame);
    if (shown) w->with->after_frame(w);
    else if (w->active) bloodcast_tick_in(w, 8);
    return us ? us : 1;
}

uint64_t HOST(present_frame)(uint64_t handle, const QuadInst *quads, uint64_t quad_count, const TriInst *tris, uint64_t tri_count,
        const IconRun *icons, uint64_t icon_count, const TextRun *runs, uint64_t run_count, const uint8_t *text, uint64_t text_len,
        const StrokeInst *strokes, uint64_t stroke_count, const ImageInst *images, uint64_t image_count, const ClipRect *clips, uint64_t clip_count,
        uint64_t flags, uint64_t sidebar) {
    (void)icons, (void)icon_count, (void)sidebar; // Bloodcast draws its icons itself.
    Window *w = window_of(handle);
    if (!w) return 0;
    return present(w, &(BloodcastFrame){ quads, quad_count, tris, tri_count, runs, run_count, text, text_len, strokes, stroke_count, images, image_count, clips, clip_count }, flags);
}

uint64_t HOST(gpu_fence)(uint64_t handle, uint64_t token) { (void)handle, (void)token; return 0; }

uint64_t HOST(image)(uint64_t handle, uint64_t id, const uint8_t *rgba, uint64_t len, uint64_t w_px, uint64_t h_px) {
    Window *w = window_of(handle);
    BloodcastGpu *gpu = w ? gpu_of(w) : NULL;
    return gpu ? bloodcast_gpu_image(gpu, (uint32_t)id, rgba, len, (uint32_t)w_px, (uint32_t)h_px) : 0;
}

uint64_t HOST(image_release)(uint64_t handle, uint64_t id) {
    Window *w = window_of(handle);
    if (!w || !w->gpu) return 0;
    bloodcast_gpu_image_release(w->gpu, (uint32_t)id);
    return 1;
}

uint64_t HOST(set_glass)(uint64_t handle, const GlassKnobs *knobs, uint64_t len) {
    Window *w = window_of(handle);
    if (!w || !len) return 0;
    w->look.panel_radius = knobs->corner_radius;
    for (int i = 0; i < 3; i++) w->look.scrim[i] = (float)(knobs->tint_rgb >> (16 - 8 * i) & 255) / 255.0f;
    w->look.scrim[3] = knobs->tint_alpha;
    w->look.backdrop = true;
    if (w->gpu) bloodcast_gpu_look(w->gpu, &w->look);
    return 1;
}

// The palette's own glass. That of its controls comes with their quads.
uint64_t bloodcast_glass_sync(float scrim_alpha, float fade_h, const float *rects, size_t count) {
    (void)rects, (void)count;
    for (int i = 0; windows[i]; i++) {
        Window *w = windows[i];
        if ((w->kind & WINDOW_KIND_MASK) != WINDOW_PANEL) continue;
        w->look.scrim[3] = scrim_alpha;
        w->look.fade_pt = fade_h;
        if (w->gpu) bloodcast_gpu_look(w->gpu, &w->look);
    }
    return 0;
}

uint64_t HOST(upload_external_pixels)(uint64_t handle, uint64_t slot, const uint8_t *pixels, uint64_t len, uint64_t w, uint64_t h, uint64_t row, uint64_t order) {
    (void)handle, (void)slot, (void)pixels, (void)len, (void)w, (void)h, (void)row, (void)order;
    return 0;
}
uint64_t HOST(clear_external_texture)(uint64_t handle, uint64_t slot) { (void)handle, (void)slot; return 0; }
uint64_t HOST(evict_icon)(uint64_t handle, const uint8_t *key, uint64_t len) { (void)handle, (void)key, (void)len; return 0; }
uint64_t HOST(reload_shaders)(uint64_t handle, const uint8_t *text, uint64_t len) { (void)handle, (void)text, (void)len; return 0; }
uint64_t HOST(shader_reload_status)(uint64_t handle, uint8_t *out, uint64_t cap) { (void)handle, (void)out, (void)cap; return 0; }

// The last frame without the room around it, straight RGBA. To free.
static uint8_t *picture_of(Window *w, uint32_t *width, uint32_t *height) {
    BloodcastGpu *gpu = gpu_of(w);
    if (!gpu) return NULL;
    size_t cap = (size_t)((w->w_pt + 2 * w->margin_pt) * w->scale + 2) * (size_t)((w->h_pt + 2 * w->margin_pt) * w->scale + 2) * 4;
    uint8_t *all = malloc(cap);
    uint32_t full_w = 0, full_h = 0;
    if (!all || !bloodcast_gpu_read(gpu, all, cap, &full_w, &full_h)) {
        free(all);
        return NULL;
    }
    uint32_t edge = (uint32_t)lroundf(w->margin_pt * w->scale);
    *width = full_w - 2 * edge;
    *height = full_h - 2 * edge;
    for (uint32_t y = 0; edge && y < *height; y++) memmove(all + (size_t)y * *width * 4, all + ((size_t)(y + edge) * full_w + edge) * 4, (size_t)*width * 4);
    return all;
}

uint64_t HOST(read_pixels)(uint64_t handle, uint8_t *out, uint64_t cap) {
    Window *w = window_of(handle);
    uint32_t width = 0, height = 0;
    uint8_t *all = w ? picture_of(w, &width, &height) : NULL;
    size_t need = (size_t)width * height * 4;
    if (!all || (out && cap < need)) {
        free(all);
        return 0;
    }
    for (size_t i = 0; out && i < need; i += 4) {
        out[i] = all[i + 2];
        out[i + 1] = all[i + 1];
        out[i + 2] = all[i];
        out[i + 3] = all[i + 3];
    }
    free(all);
    return ((uint64_t)width << 32) | height;
}

uint64_t HOST(screenshot)(uint64_t handle, const uint8_t *path, uint64_t len) {
    Window *w = window_of(handle);
    uint32_t width = 0, height = 0;
    uint8_t *all = w ? picture_of(w, &width, &height) : NULL;
    if (!all) return 0;
    char *name = bloodcast_text_of(path, len);
    bool ok = bloodcast_write_png(name, all, width, height);
    free(name);
    free(all);
    return ok;
}

// --- Text

static float scale_of(uint64_t handle) {
    Window *w = window_of(handle);
    return w ? w->scale : 1.0f;
}

uint64_t HOST(font)(uint64_t handle, uint64_t face, const uint8_t *spec, uint64_t len, uint64_t weight) {
    (void)handle;
    return bloodcast_text_face((uint32_t)face, spec, len, (uint32_t)weight);
}
uint64_t HOST(field_offsets)(uint64_t handle, const uint8_t *text, uint64_t len, float size, uint64_t face, const uint64_t *at, uint64_t count, float *out, uint64_t cap) {
    return cap < count ? 0 : bloodcast_text_offsets(scale_of(handle), text, len, size, (uint32_t)face, at, count, out);
}
float HOST(measure_text)(uint64_t handle, const uint8_t *text, uint64_t len, float size, uint64_t face, const uint8_t *family, uint64_t family_len) {
    return bloodcast_text_measure(scale_of(handle), text, len, size, (uint32_t)face, family, family_len);
}
uint64_t HOST(font_metrics)(uint64_t handle, float size, uint64_t face, float *out, uint64_t cap) {
    return cap >= 4 && bloodcast_text_metrics(scale_of(handle), size, (uint32_t)face, out) ? 4 : 0;
}
uint64_t HOST(font_features)(uint64_t handle, uint64_t face, const uint8_t *text, uint64_t len) { (void)handle, (void)face, (void)text, (void)len; return 0; }
uint64_t HOST(set_ui_scale)(uint64_t handle, uint64_t milli) { (void)handle, (void)milli; return 0; }
float HOST(ui_scale)(uint64_t handle) { (void)handle; return 1.0f; }

uint64_t HOST(set_ime_cursor)(uint64_t handle, const ImeCursor *at, uint64_t len) {
    Window *w = window_of(handle);
    if (!w || !len) return 0;
    bool moved = w->ime.sel_start != at->sel_start || w->ime.sel_end != at->sel_end;
    w->ime = *at;
    if (moved) bloodcast_reader_caret(w);
    return 1;
}
uint64_t HOST(ime_preedit)(uint64_t handle, uint8_t *out, uint64_t cap) {
    Window *w = window_of(handle);
    return w ? bloodcast_put_text(w->preedit, out, cap) : 0;
}
uint64_t HOST(ime_commit)(uint64_t handle, uint8_t *out, uint64_t cap) {
    Window *w = window_of(handle);
    return w ? bloodcast_put_text(w->commit, out, cap) : 0;
}

// --- What Linux has no use for

uint64_t HOST(set_cursor)(uint64_t handle, uint32_t kind) { (void)handle, (void)kind; return 0; } // see access.c
uint64_t HOST(haptic)(uint64_t handle, uint64_t kind) { (void)handle, (void)kind; return 0; }
uint64_t HOST(set_screen_share_private)(uint64_t handle, uint64_t hidden) { (void)handle, (void)hidden; return 0; }
uint64_t HOST(set_dock_icon_visible)(uint64_t handle, uint64_t visible) { (void)handle, (void)visible; return 1; }
int32_t HOST(launch_prev_pid)(uint64_t handle) { (void)handle; return 0; }
uint64_t HOST(a11y_announce)(uint64_t handle, const uint8_t *text, uint64_t len, uint64_t polite) { (void)handle, (void)text, (void)len, (void)polite; return 0; }
uint64_t HOST(watch_fd)(uint64_t handle, int32_t fd, uint32_t kind) { (void)handle, (void)fd, (void)kind; return 0; }
uint64_t HOST(rearm_fd)(uint64_t watch) { (void)watch; return 0; }
uint64_t HOST(unwatch_fd)(uint64_t watch) { (void)watch; return 0; }
