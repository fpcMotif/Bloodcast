// Windows on labwc, Wayfire and other Wayland desktops that tell what is open. They take the orders that a window's own
// buttons give, but say nothing of where a window is.
#include "windows.h"
#include "desktop.h"
#include "wayland-protocols.h"
#include "window.h"

static size_t look(struct window *windows, size_t most, struct box *rooms, size_t *room_count) {
    struct toplevel all[MAX_WINDOWS];
    size_t n = bloodcast_toplevels(all, most < MAX_WINDOWS ? most : MAX_WINDOWS);
    (void)rooms;
    *room_count = 0;
    for (size_t i = 0; i < n; i++) {
        struct window *w = &windows[i];
        *w = (struct window){.id = all[i].id, .full = all[i].full_screen, .small = all[i].minimized};
        snprintf(w->app, sizeof w->app, "%s", all[i].app ? all[i].app : "");
        snprintf(w->title, sizeof w->title, "%s", all[i].title ? all[i].title : "");
    }
    return n;
}

static bool move(uint64_t id, struct box *to) { (void)id; (void)to; return false; }

static bool act(uint64_t id, enum act what) {
    struct toplevel all[MAX_WINDOWS];
    size_t n = bloodcast_toplevels(all, MAX_WINDOWS), i = 0;
    while (i < n && all[i].id != id) i++;
    if (i == n) return false;
    struct zwlr_foreign_toplevel_handle_v1 *w = all[i].handle;
    switch (what) {
    case ACT_RAISE:
        if (all[i].minimized) zwlr_foreign_toplevel_handle_v1_unset_minimized(w);
        zwlr_foreign_toplevel_handle_v1_activate(w, bloodcast_wl_seat());
        break;
    case ACT_CLOSE: zwlr_foreign_toplevel_handle_v1_close(w); break;
    case ACT_MINIMIZE: zwlr_foreign_toplevel_handle_v1_set_minimized(w); break;
    case ACT_SHOW: zwlr_foreign_toplevel_handle_v1_unset_minimized(w); break;
    case ACT_FULL:
        if (all[i].full_screen) zwlr_foreign_toplevel_handle_v1_unset_fullscreen(w);
        else zwlr_foreign_toplevel_handle_v1_set_fullscreen(w, NULL);
        break;
    case ACT_MAXIMIZE: zwlr_foreign_toplevel_handle_v1_set_maximized(w); break;
    case ACT_BACK: zwlr_foreign_toplevel_handle_v1_unset_maximized(w); break;
    default: return false;
    }
    wl_display_flush(bloodcast_wl());
    return true;
}

const struct desktop bloodcast_on_wlr = {2 | 8 | 16, look, move, act}, bloodcast_on_wlr_tiled = {2 | 16, look, move, act};

// Others take the same orders and may leave out some of them without a word.
bool bloodcast_has_buttons(void) { return getenv("LABWC_PID") || bloodcast_desktop_is("labwc") || bloodcast_desktop_is("wayfire"); }
