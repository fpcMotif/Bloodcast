// Windows on X11, through the hints that window managers agreed on (EWMH), and the size of each display from RandR.
#include "windows.h"
#include <time.h>
#include <unistd.h>
#include <xcb/randr.h>

#define ATOM(name) bloodcast_x_atom(name)
#define SOURCE_PAGER 2

static void nap(long ms) { nanosleep(&(struct timespec){ms / 1000, ms % 1000 * 1000000}, NULL); }

// The first `most` numbers of a property, and how many there were.
static uint32_t numbers(xcb_window_t w, xcb_atom_t name, uint32_t *out, uint32_t most) {
    size_t len = 0;
    void *p = bloodcast_x_property(w, name, XCB_GET_PROPERTY_TYPE_ANY, &len);
    uint32_t n = len / 4 < most ? (uint32_t)(len / 4) : most;
    if (p) memcpy(out, p, n * sizeof *out);
    free(p);
    return n;
}

static bool has_atom(xcb_window_t w, const char *list, const char *atom) {
    uint32_t all[64], n = numbers(w, ATOM(list), all, 64);
    for (uint32_t i = 0; i < n; i++) if (all[i] == ATOM(atom)) return true;
    return false;
}

static void text_prop(xcb_window_t w, char *out, size_t cap, const char *first, const char *second) {
    char *t = bloodcast_x_property(w, ATOM(first), XCB_GET_PROPERTY_TYPE_ANY, NULL);
    if (!t) t = bloodcast_x_property(w, ATOM(second), XCB_GET_PROPERTY_TYPE_ANY, NULL);
    snprintf(out, cap, "%s", t ? t : "");
    free(t);
}

// What to add around the client to get what the user sees as the window: the frame the window manager draws, less the
// shadow that some programs draw around themselves.
struct edges { int32_t left, right, top, bottom; };
static struct edges edges_of(xcb_window_t w) {
    uint32_t f[4] = {0}, s[4] = {0};
    if (numbers(w, ATOM("_NET_FRAME_EXTENTS"), f, 4) != 4) memset(f, 0, sizeof f);
    if (numbers(w, ATOM("_GTK_FRAME_EXTENTS"), s, 4) != 4) memset(s, 0, sizeof s);
    return (struct edges){(int32_t)f[0] - (int32_t)s[0], (int32_t)f[1] - (int32_t)s[1], (int32_t)f[2] - (int32_t)s[2], (int32_t)f[3] - (int32_t)s[3]};
}

static bool frame_of(xcb_window_t w, struct box *out) {
    xcb_connection_t *x = bloodcast_x();
    xcb_get_geometry_cookie_t size = xcb_get_geometry(x, w);
    xcb_translate_coordinates_cookie_t at = xcb_translate_coordinates(x, w, bloodcast_x_root(), 0, 0);
    xcb_get_geometry_reply_t *g = xcb_get_geometry_reply(x, size, NULL);
    xcb_translate_coordinates_reply_t *t = xcb_translate_coordinates_reply(x, at, NULL);
    bool ok = g && t;
    if (ok) {
        struct edges e = edges_of(w);
        *out = (struct box){t->dst_x - e.left, t->dst_y - e.top, g->width + e.left + e.right, g->height + e.top + e.bottom};
    }
    free(g);
    free(t);
    return ok;
}

static bool is_fixed(xcb_window_t w) {
    uint32_t h[18];
    // The least and the most size are both given, and the same.
    return numbers(w, XCB_ATOM_WM_NORMAL_HINTS, h, 18) >= 9 && (h[0] & 48) == 48 && h[5] == h[7] && h[6] == h[8] && h[5];
}

// A window that people know as such, and not a panel or a menu.
static bool is_window(xcb_window_t w) {
    uint32_t kind[8], n = numbers(w, ATOM("_NET_WM_WINDOW_TYPE"), kind, 8);
    if (n && kind[0] != ATOM("_NET_WM_WINDOW_TYPE_NORMAL") && kind[0] != ATOM("_NET_WM_WINDOW_TYPE_DIALOG")) return false;
    if (has_atom(w, "_NET_WM_STATE", "_NET_WM_STATE_SKIP_TASKBAR")) return false;
    uint32_t pid = 0;
    return !numbers(w, ATOM("_NET_WM_PID"), &pid, 1) || pid != (uint32_t)getpid();
}

static void cut(struct box *room, int64_t left, int64_t top, int64_t right, int64_t bottom) {
    int64_t x = room->x > left ? room->x : left, y = room->y > top ? room->y : top;
    int64_t r = room->x + room->w < right ? room->x + room->w : right, b = room->y + room->h < bottom ? room->y + room->h : bottom;
    if (r - x > 100 && b - y > 100) *room = (struct box){x, y, r - x, b - y};
}

// The displays without what panels keep for themselves.
static size_t rooms_of(struct box *rooms, size_t most, uint32_t desk) {
    xcb_connection_t *x = bloodcast_x();
    xcb_window_t root = bloodcast_x_root();
    size_t n = 0;
    struct box all;
    if (!frame_of(root, &all)) return 0;
    xcb_randr_get_monitors_reply_t *m = xcb_randr_get_monitors_reply(x, xcb_randr_get_monitors(x, root, 1), NULL);
    if (m) for (xcb_randr_monitor_info_iterator_t i = xcb_randr_get_monitors_monitors_iterator(m); i.rem && n < most; xcb_randr_monitor_info_next(&i)) {
        if (i.data->width && i.data->height) rooms[n++] = (struct box){i.data->x, i.data->y, i.data->width, i.data->height};
    }
    free(m);
    if (!n) rooms[n++] = all;
    // Mutter tells it for each display.
    char name[40];
    snprintf(name, sizeof name, "_GTK_WORKAREAS_D%u", desk);
    uint32_t v[MAX_ROOMS * 4], got = numbers(root, ATOM(name), v, MAX_ROOMS * 4);
    if (got == n * 4) {
        for (size_t i = 0; i < n; i++) rooms[i] = (struct box){(int32_t)v[i * 4], (int32_t)v[i * 4 + 1], v[i * 4 + 2], v[i * 4 + 3]};
        return n;
    }
    size_t len = 0;
    xcb_window_t *windows = bloodcast_x_property(root, ATOM("_NET_CLIENT_LIST"), XCB_ATOM_WINDOW, &len);
    for (size_t i = 0; i < len / 4; i++) {
        uint32_t s[12];
        if (numbers(windows[i], ATOM("_NET_WM_STRUT_PARTIAL"), s, 12) != 12) continue;
        for (size_t k = 0; k < n; k++) {
            struct box r = rooms[k];
            bool over_x = s[8] < r.x + r.w && s[9] >= r.x, under_x = s[10] < r.x + r.w && s[11] >= r.x;
            bool left_y = s[4] < r.y + r.h && s[5] >= r.y, right_y = s[6] < r.y + r.h && s[7] >= r.y;
            cut(&rooms[k], left_y ? s[0] : 0, over_x ? s[2] : 0, all.w - (right_y ? s[1] : 0), all.h - (under_x ? s[3] : 0));
        }
    }
    free(windows);
    // With one display the window manager's own sum is right for sure. With more it is one box around all of them.
    uint32_t areas[256], a = numbers(root, ATOM("_NET_WORKAREA"), areas, 256);
    if (n == 1 && a >= (desk + 1) * 4) cut(&rooms[0], areas[desk * 4], areas[desk * 4 + 1], areas[desk * 4] + areas[desk * 4 + 2], areas[desk * 4 + 1] + areas[desk * 4 + 3]);
    return n;
}

static size_t look(struct window *windows, size_t most, struct box *rooms, size_t *room_count) {
    xcb_window_t root = bloodcast_x_root();
    uint32_t desk = 0;
    size_t len = 0;
    numbers(root, ATOM("_NET_CURRENT_DESKTOP"), &desk, 1);
    *room_count = rooms_of(rooms, *room_count, desk);
    // From the bottom to the top.
    xcb_window_t *all = bloodcast_x_property(root, ATOM("_NET_CLIENT_LIST_STACKING"), XCB_ATOM_WINDOW, &len), first = bloodcast_target_window();
    if (!all) all = bloodcast_x_property(root, ATOM("_NET_CLIENT_LIST"), XCB_ATOM_WINDOW, &len);
    size_t count = 0, n = len / 4;
    for (size_t i = 0; i <= n && count < most; i++) {
        // The one the palette was opened over leads, even when another lies on top of it.
        xcb_window_t w = i == 0 ? first : all[n - i];
        struct window *o = &windows[count];
        if (!w || (i > 0 && w == first) || !is_window(w) || !frame_of(w, &o->at)) continue;
        o->id = w;
        o->fixed = is_fixed(w);
        o->full = has_atom(w, "_NET_WM_STATE", "_NET_WM_STATE_FULLSCREEN");
        o->small = has_atom(w, "_NET_WM_STATE", "_NET_WM_STATE_HIDDEN");
        uint32_t on = desk;
        numbers(w, ATOM("_NET_WM_DESKTOP"), &on, 1);
        o->away = on != desk && on != UINT32_MAX;
        text_prop(w, o->title, sizeof o->title, "_NET_WM_NAME", "WM_NAME");
        size_t size = 0;
        char *class = bloodcast_x_property(w, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, &size);
        // Two words, each with a zero after it. The second one is the app's.
        size_t skip = class ? strlen(class) + 1 : 0;
        snprintf(o->app, sizeof o->app, "%s", class && skip < size ? class + skip : class ? class : "");
        free(class);
        count++;
    }
    free(all);
    return count;
}

static void send(xcb_window_t w, const char *type, uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e) {
    xcb_client_message_event_t m = {.response_type = XCB_CLIENT_MESSAGE, .format = 32, .window = w, .type = ATOM(type), .data.data32 = {a, b, c, d, e}};
    xcb_send_event(bloodcast_x(), 0, bloodcast_x_root(), XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY, (const char *)&m);
    xcb_flush(bloodcast_x());
}

static bool same(struct box a, struct box b) { return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; }

// Waits until the window is where it should be, or has moved and stands still, for at most a third of a second.
static bool settle(xcb_window_t w, struct box goal, struct box *now) {
    struct box start = {0}, last = {0};
    int still = 0;
    for (int i = 0; i < 40; i++) {
        if (!frame_of(w, now)) return false;
        if (same(*now, goal)) return true;
        if (!i) start = *now;
        still = same(*now, last) ? still + 1 : 0;
        if (still >= (same(*now, start) ? 15 : 4)) return true;
        last = *now;
        nap(8);
    }
    return true;
}

static bool is_maximized(xcb_window_t w) { return has_atom(w, "_NET_WM_STATE", "_NET_WM_STATE_MAXIMIZED_HORZ") || has_atom(w, "_NET_WM_STATE", "_NET_WM_STATE_MAXIMIZED_VERT"); }

static void set_maximized(xcb_window_t w, bool on) { send(w, "_NET_WM_STATE", on, ATOM("_NET_WM_STATE_MAXIMIZED_HORZ"), ATOM("_NET_WM_STATE_MAXIMIZED_VERT"), SOURCE_PAGER, 0); }

static bool move(uint64_t id, struct box *to) {
    xcb_window_t w = (xcb_window_t)id;
    struct box now, goal = *to;
    if (is_maximized(w)) {
        set_maximized(w, false);
        for (int i = 0; i < 20 && is_maximized(w); i++) nap(10);
        settle(w, goal, &now);
    }
    // A maximized window can have another frame, so this comes after.
    struct edges e = edges_of(w);
    int64_t cw = goal.w - e.left - e.right, ch = goal.h - e.top - e.bottom;
    if (cw < 1 || ch < 1) return false;
    // The place is that of the client, whose size and place are both given, for "static" gravity.
    uint32_t what = XCB_GRAVITY_STATIC | 15 << 8 | SOURCE_PAGER << 12;
    int32_t x = (int32_t)goal.x + e.left, y = (int32_t)goal.y + e.top;
    for (int again = 0; again < 2; again++) {
        send(w, "_NET_MOVERESIZE_WINDOW", what, (uint32_t)x, (uint32_t)y, (uint32_t)cw, (uint32_t)ch);
        if (!settle(w, goal, &now)) return false;
        if (now.x == goal.x && now.y == goal.y) break;
        // Some window managers take the place for that of their frame.
        x += (int32_t)(goal.x - now.x);
        y += (int32_t)(goal.y - now.y);
    }
    *to = now;
    return true;
}

static bool act(uint64_t id, enum act what) {
    xcb_window_t w = (xcb_window_t)id;
    struct box now;
    if (what == ACT_DESKTOP) {
        uint32_t bare = 0;
        numbers(bloodcast_x_root(), ATOM("_NET_SHOWING_DESKTOP"), &bare, 1);
        send(bloodcast_x_root(), "_NET_SHOWING_DESKTOP", !bare, 0, 0, 0, 0);
        return true;
    }
    if (!frame_of(w, &now)) return false;
    switch (what) {
    case ACT_RAISE: send(w, "_NET_ACTIVE_WINDOW", SOURCE_PAGER, XCB_CURRENT_TIME, 0, 0, 0); return true;
    case ACT_CLOSE: send(w, "_NET_CLOSE_WINDOW", XCB_CURRENT_TIME, SOURCE_PAGER, 0, 0, 0); return true;
    case ACT_MINIMIZE: send(w, "WM_CHANGE_STATE", 3, 0, 0, 0, 0); return true;
    case ACT_SHOW:
        xcb_map_window(bloodcast_x(), w);
        xcb_flush(bloodcast_x());
        for (int i = 0; i < 10; i++, nap(5)) if (!has_atom(w, "_NET_WM_STATE", "_NET_WM_STATE_HIDDEN")) return true;
        // GNOME shows it only together with the keyboard.
        send(w, "_NET_ACTIVE_WINDOW", SOURCE_PAGER, XCB_CURRENT_TIME, 0, 0, 0);
        return true;
    case ACT_FULL: send(w, "_NET_WM_STATE", 2, ATOM("_NET_WM_STATE_FULLSCREEN"), 0, SOURCE_PAGER, 0); return true;
    case ACT_MAXIMIZE:
        set_maximized(w, true);
        for (int i = 0; i < 20; i++, nap(10)) if (is_maximized(w)) return settle(w, (struct box){0}, &now);
        return false;
    default: return false;
    }
}

const struct desktop bloodcast_on_x11 = {1 | 2 | 8 | 16 | 32, look, move, act};
