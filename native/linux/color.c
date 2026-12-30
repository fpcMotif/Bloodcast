// Choosing a color from the screen. On X11 Bloodcast shows a magnifier of its own, and on Wayland, where no app sees the
// screen, the desktop's portal does it.
#include "window.h"
#include <pthread.h>
#include <unistd.h>
#include <xcb/xfixes.h>

enum { GAVE_UP = -1, NOTHING_NEW = -2 };
static bool picking;
static int64_t picked = NOTHING_NEW;

bool bloodcast_picks_color(void) { return picking; }

static void chosen(void *rgb) {
    picking = false;
    picked = (intptr_t)rgb;
    bloodcast_wake_loop();
}

// --- X11

// The magnifier shows so many pixels across, each so large, in a circle.
enum { SEEN = 15, CELL = 9, RIM = 4, AWAY = 22 };
// Keys by their place on the keyboard, which is the same on every one.
enum { AT_ESC = 9, AT_RETURN = 36, AT_SPACE = 65, AT_UP = 111, AT_LEFT = 113, AT_RIGHT = 114, AT_DOWN = 116 };

typedef struct {
    xcb_connection_t *x;
    xcb_screen_t *screen;
    xcb_window_t glass;
    xcb_gcontext_t gc;
    xcb_cursor_t cross;
    // In pixels: each of those shown, the whole circle, a line, and the way from the pointer.
    int cell, across, line, away;
    uint32_t *px;
} Picker;

// The pixels around a point, black where the screen ends.
static bool look(Picker *p, int x, int y, uint32_t out[SEEN * SEEN]) {
    int w = p->screen->width_in_pixels, h = p->screen->height_in_pixels, half = SEEN / 2;
    int left = x - half < 0 ? 0 : x - half, top = y - half < 0 ? 0 : y - half;
    int right = x + half >= w ? w - 1 : x + half, bottom = y + half >= h ? h - 1 : y + half;
    memset(out, 0, SEEN * SEEN * sizeof *out);
    if (right < left || bottom < top) return false;
    xcb_get_image_reply_t *r = xcb_get_image_reply(p->x, xcb_get_image(p->x, XCB_IMAGE_FORMAT_Z_PIXMAP, p->screen->root, (int16_t)left, (int16_t)top, (uint16_t)(right - left + 1), (uint16_t)(bottom - top + 1), ~0u), NULL);
    // Four bytes for each, as every screen of the last twenty years has it.
    bool ok = r && xcb_get_image_data_length(r) == (right - left + 1) * (bottom - top + 1) * 4;
    if (ok) for (int row = top; row <= bottom; row++)
        memcpy(out + (row - y + half) * SEEN + (left - x + half), xcb_get_image_data(r) + (row - top) * (right - left + 1) * 4, (size_t)(right - left + 1) * 4);
    free(r);
    return ok;
}

static int64_t color_of(const Picker *p, uint32_t pixel) {
    if (xcb_get_setup(p->x)->image_byte_order == XCB_IMAGE_ORDER_MSB_FIRST) pixel = __builtin_bswap32(pixel);
    return p->screen->root_depth == 30 ? (pixel >> 22 & 255) << 16 | (pixel >> 12 & 255) << 8 | (pixel >> 2 & 255) : pixel & 0xffffff;
}

static void show(Picker *p, int x, int y) {
    uint32_t seen[SEEN * SEEN];
    if (!look(p, x, y, seen)) return;
    int across = p->across, cell = p->cell, line = p->line, first = SEEN / 2 * cell, last = first + cell - 1;
    double middle = (across - 1) / 2.0;
    for (int row = 0; row < across; row++) for (int col = 0; col < across; col++) {
        double off = __builtin_sqrt((row - middle) * (row - middle) + (col - middle) * (col - middle));
        // The one that a click takes has a frame, black inside white, that shows on every color.
        bool in = row >= first - line && row <= last + line && col >= first - line && col <= last + line, edge = row < first || row > last || col < first || col > last;
        bool inner = !edge && (row < first + line || row > last - line || col < first + line || col > last - line);
        // A white rim, and a grey line around it for when all is white.
        p->px[row * across + col] = off > across / 2.0 - line ? 0xff8e8e93 : off > across / 2.0 - RIM * line || (in && edge) ? 0xffffffff : inner ? 0xff000000 : seen[row / cell * SEEN + col / cell];
    }
    // On the other side of the pointer where the screen ends.
    int left = x + p->away + across > p->screen->width_in_pixels ? x - p->away - across : x + p->away, top = y + p->away + across > p->screen->height_in_pixels ? y - p->away - across : y + p->away;
    xcb_configure_window(p->x, p->glass, XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y | XCB_CONFIG_WINDOW_STACK_MODE, (uint32_t[]){ (uint32_t)left, (uint32_t)top, XCB_STACK_MODE_ABOVE });
    xcb_map_window(p->x, p->glass);
    xcb_put_image(p->x, XCB_IMAGE_FORMAT_Z_PIXMAP, p->glass, p->gc, (uint16_t)across, (uint16_t)across, 0, 0, 0, p->screen->root_depth, (uint32_t)(across * across) * 4, (uint8_t *)p->px);
    xcb_flush(p->x);
}

static void make_round(Picker *p) {
    free(xcb_xfixes_query_version_reply(p->x, xcb_xfixes_query_version(p->x, 5, 0), NULL));
    xcb_rectangle_t rows[p->across];
    double r = p->across / 2.0;
    for (int i = 0; i < p->across; i++) {
        double up = i + 0.5 - r, half = __builtin_sqrt(r * r - up * up);
        rows[i] = (xcb_rectangle_t){ (int16_t)(r - half + 0.5), (int16_t)i, (uint16_t)(2 * half), 1 };
    }
    xcb_xfixes_region_t region = xcb_generate_id(p->x), none = xcb_generate_id(p->x);
    xcb_xfixes_create_region(p->x, region, (uint32_t)p->across, rows);
    xcb_xfixes_create_region(p->x, none, 0, NULL);
    xcb_xfixes_set_window_shape_region(p->x, p->glass, XCB_SHAPE_SK_BOUNDING, 0, 0, region);
    xcb_xfixes_set_window_shape_region(p->x, p->glass, XCB_SHAPE_SK_INPUT, 0, 0, none);
}

// Takes the pointer and the keyboard. The palette may still have them.
static bool take_input(Picker *p) {
    for (int i = 0; i < 40; i++, usleep(25000)) {
        xcb_grab_pointer_reply_t *a = xcb_grab_pointer_reply(p->x, xcb_grab_pointer(p->x, false, p->screen->root, XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_POINTER_MOTION, XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC, XCB_NONE, p->cross, XCB_CURRENT_TIME), NULL);
        xcb_grab_keyboard_reply_t *b = xcb_grab_keyboard_reply(p->x, xcb_grab_keyboard(p->x, false, p->screen->root, XCB_CURRENT_TIME, XCB_GRAB_MODE_ASYNC, XCB_GRAB_MODE_ASYNC), NULL);
        bool have = a && b && a->status == XCB_GRAB_STATUS_SUCCESS && b->status == XCB_GRAB_STATUS_SUCCESS;
        free(a), free(b);
        if (have) return true;
    }
    return false;
}

// The arrow keys move the pointer by one pixel, or ten with Shift, and Return takes the color.
static int64_t choose(Picker *p) {
    xcb_query_pointer_reply_t *at = xcb_query_pointer_reply(p->x, xcb_query_pointer(p->x, p->screen->root), NULL);
    int x = at ? at->root_x : 0, y = at ? at->root_y : 0;
    free(at);
    show(p, x, y);
    for (xcb_generic_event_t *e; (e = xcb_wait_for_event(p->x)); free(e)) {
        bool take = false, stop = false;
        switch (e->response_type & 127) {
            case XCB_MOTION_NOTIFY: {
                x = ((xcb_motion_notify_event_t *)e)->root_x, y = ((xcb_motion_notify_event_t *)e)->root_y;
                // Only where it is now counts.
                xcb_generic_event_t *more = NULL;
                while ((more = xcb_poll_for_queued_event(p->x)) && (more->response_type & 127) == XCB_MOTION_NOTIFY) {
                    x = ((xcb_motion_notify_event_t *)more)->root_x, y = ((xcb_motion_notify_event_t *)more)->root_y;
                    free(more);
                }
                show(p, x, y);
                if (!more) continue;
                free(e);
                e = more;
                if ((e->response_type & 127) != XCB_BUTTON_PRESS) continue;
                [[fallthrough]];
            }
            case XCB_BUTTON_PRESS: {
                xcb_button_press_event_t *b = (xcb_button_press_event_t *)e;
                if (b->detail > 3) continue;
                take = b->detail == 1, stop = !take;
                x = b->root_x, y = b->root_y;
                break;
            }
            case XCB_KEY_PRESS: {
                xcb_key_press_event_t *k = (xcb_key_press_event_t *)e;
                int by = k->state & XCB_MOD_MASK_SHIFT ? 10 : 1;
                take = k->detail == AT_RETURN || k->detail == AT_SPACE, stop = k->detail == AT_ESC;
                int to_x = k->detail == AT_LEFT ? -by : k->detail == AT_RIGHT ? by : 0, to_y = k->detail == AT_UP ? -by : k->detail == AT_DOWN ? by : 0;
                if (to_x || to_y) xcb_warp_pointer(p->x, XCB_NONE, XCB_NONE, 0, 0, 0, 0, (int16_t)to_x, (int16_t)to_y), xcb_flush(p->x);
                break;
            }
        }
        if (!take && !stop) continue;
        free(e);
        uint32_t seen[SEEN * SEEN];
        return take && look(p, x, y, seen) ? color_of(p, seen[SEEN / 2 * SEEN + SEEN / 2]) : GAVE_UP;
    }
    return GAVE_UP;
}

static void *choose_on_x(void *picker) {
    int number = 0;
    int64_t rgb = GAVE_UP;
    Picker *p = picker;
    // A connection of its own, so that the loop goes on meanwhile.
    p->x = xcb_connect(NULL, &number);
    if (!xcb_connection_has_error(p->x)) {
        xcb_screen_iterator_t screens = xcb_setup_roots_iterator(xcb_get_setup(p->x));
        while (number-- > 0 && screens.rem > 1) xcb_screen_next(&screens);
        p->screen = screens.data;
        p->glass = xcb_generate_id(p->x), p->gc = xcb_generate_id(p->x);
        xcb_create_window(p->x, XCB_COPY_FROM_PARENT, p->glass, p->screen->root, 0, 0, (uint16_t)p->across, (uint16_t)p->across, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT, p->screen->root_visual, XCB_CW_OVERRIDE_REDIRECT, (uint32_t[]){ 1 });
        xcb_create_gc(p->x, p->gc, p->glass, 0, NULL);
        make_round(p);
        if (take_input(p)) rgb = choose(p);
    }
    xcb_disconnect(p->x);
    free(p->px);
    free(p);
    bloodcast_on_main(chosen, (void *)(intptr_t)rgb);
    return NULL;
}

static bool start_on_x(void) {
    float scale = bloodcast_x_scale();
    Picker *p = calloc(1, sizeof *p);
    if (!p) return false;
    p->cell = (int)(CELL * scale + 0.5f), p->line = (int)(scale + 0.25f), p->away = (int)(AWAY * scale), p->across = SEEN * p->cell;
    p->px = malloc((size_t)(p->across * p->across) * 4);
    p->cross = bloodcast_x_pointer(POINTER_CROSS);
    // The other connection must find it there.
    free(xcb_get_input_focus_reply(bloodcast_x(), xcb_get_input_focus(bloodcast_x()), NULL));
    pthread_t thread;
    if (!p->px || pthread_create(&thread, NULL, choose_on_x, p)) return free(p->px), free(p), false;
    pthread_detach(thread);
    return true;
}

// --- The portal

static char *awaited;

static DBusHandlerResult portal_said(DBusConnection *bus, DBusMessage *m, void *unused) {
    (void)bus, (void)unused;
    const char *name, *before, *after;
    // It went away with the question. It comes the same way when the question starts it.
    if (awaited && dbus_message_is_signal(m, DBUS_INTERFACE_DBUS, "NameOwnerChanged") && dbus_message_get_args(m, NULL, DBUS_TYPE_STRING, &name, DBUS_TYPE_STRING, &before, DBUS_TYPE_STRING, &after, DBUS_TYPE_INVALID)
        && !strcmp(name, "org.freedesktop.portal.Desktop") && !*after) {
        free(awaited);
        awaited = NULL;
        chosen((void *)(intptr_t)GAVE_UP);
        return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    }
    DBusMessageIter rest, value, parts;
    uint32_t said;
    if (!bloodcast_portal_said(m, &awaited, &said, &rest)) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    int64_t rgb = GAVE_UP;
    if (said == 0 && bloodcast_option(&rest, "color", DBUS_TYPE_STRUCT, &value)) {
        rgb = 0;
        for (dbus_message_iter_recurse(&value, &parts); dbus_message_iter_get_arg_type(&parts) == DBUS_TYPE_DOUBLE; dbus_message_iter_next(&parts)) {
            double part = 0;
            dbus_message_iter_get_basic(&parts, &part);
            rgb = rgb << 8 | (int64_t)((part < 0 ? 0 : part > 1 ? 1 : part) * 255 + 0.5);
        }
        rgb &= 0xffffff;
    }
    chosen((void *)(intptr_t)rgb);
    return DBUS_HANDLER_RESULT_HANDLED;
}

static void portal_answered(DBusMessage *answer, void *unused) {
    (void)unused;
    if (answer || !awaited) return;
    free(awaited);
    awaited = NULL;
    chosen((void *)(intptr_t)GAVE_UP);
}

static bool ask_portal(void) {
    DBusConnection *bus = bloodcast_bus();
    if (!bus) return false;
    static bool listens;
    if (bloodcast_portal_listen(&listens, portal_said)) dbus_bus_add_match(bus, "type='signal',sender='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.freedesktop.portal.Desktop'", NULL);
    static unsigned last;
    char *name = bloodcast_format("bloodcast_color%u", ++last);
    awaited = bloodcast_portal_request(name);
    const char *no_window = "";
    DBusMessage *call = dbus_message_new_method_call("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop", "org.freedesktop.portal.Screenshot", "PickColor");
    DBusMessageIter all, list;
    dbus_message_iter_init_append(call, &all);
    dbus_message_iter_append_basic(&all, DBUS_TYPE_STRING, &no_window);
    dbus_message_iter_open_container(&all, DBUS_TYPE_ARRAY, "{sv}", &list);
    bloodcast_add_option(&list, "handle_token", DBUS_TYPE_STRING, &name);
    dbus_message_iter_close_container(&all, &list);
    bloodcast_ask(bus, call, 10000, portal_answered, NULL);
    free(name);
    return true;
}

// --- For Blood

static bool on_x(void) { return !bloodcast_wl() && !getenv("WAYLAND_DISPLAY") && bloodcast_x(); }

static bool lacking;

static void portal_known(DBusMessage *answer, void *unused) {
    (void)unused;
    uint32_t version = 0;
    bloodcast_variant(answer, DBUS_TYPE_UINT32, &version);
    lacking = version < 2;
}

// Whether there is a way to do it. The portal is asked once, and trusted until it answers.
bool bloodcast_can_pick(void) {
    static bool asked;
    if (on_x()) return true;
    if (!bloodcast_bus()) return false;
    if (!asked) {
        asked = true;
        bloodcast_ask_version("org.freedesktop.portal.Screenshot", portal_known);
    }
    return !lacking;
}

uint64_t bloodcast_pick_color(void) {
    if (picking) return 1;
    picking = on_x() ? start_on_x() : ask_portal();
    return picking;
}

// The color that was chosen since the last call as 0xRRGGBB, -1 when the user gave up, or -2.
int64_t bloodcast_picked_color(void) {
    int64_t rgb = picked;
    picked = NOTHING_NEW;
    return rgb;
}
