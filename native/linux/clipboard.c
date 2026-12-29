#include "clipboard.h"
#include "desktop.h"
#include "window.h"
#include "wayland-protocols.h"
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>
#include <xcb/xfixes.h>

#define HOST(name) __wrap_blood_ui_##name

#define TEXT "text/plain;charset=utf-8"
#define PNG "image/png"
#define LINKS "text/uri-list"
// What Nautilus, and the file managers after it, look for.
#define FILES "x-special/gnome-copied-files"
// Password managers set it, so that nobody keeps what they copy.
#define SECRET "x-kde-passwordManagerHint"

// --- What is ours

typedef struct { char *kind; uint8_t *bytes; size_t len; } Part;
static Part parts[6];
static size_t part_count;
static bool ours;

static int64_t changes = 1;
static bool secret;
// Whether what is on it, or was last, is a secret. Our own is too when it is marked.
static bool marked;

static void drop_parts(void) {
    for (size_t i = 0; i < part_count; i++) free(parts[i].kind), free(parts[i].bytes);
    part_count = 0;
}

static void add_part(const char *kind, const void *bytes, size_t len) {
    uint8_t *copy = part_count < 6 ? malloc(len + 1) : NULL;
    if (!copy) return;
    if (len) memcpy(copy, bytes, len);
    parts[part_count++] = (Part){ strdup(kind), copy, len };
}

static bool is_text(const char *kind) {
    static const char *const names[] = { TEXT, "UTF8_STRING", "text/plain", "TEXT", "STRING", "text/plain;charset=UTF-8" };
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) if (!strcmp(kind, names[i])) return true;
    return false;
}

static const Part *part_for(const char *kind) {
    for (size_t i = 0; i < part_count; i++) if (!strcmp(parts[i].kind, kind) || (is_text(kind) && is_text(parts[i].kind))) return &parts[i];
    return NULL;
}

// --- X11

static uint8_t fixes_event;
static xcb_atom_t clipboard;
static xcb_timestamp_t owned_at;
static xcb_window_t owner;

// Whatever others copy arrives through a property of our helper window, large things in pieces.
static uint8_t *x_read(xcb_atom_t from, xcb_atom_t kind, size_t most, size_t *len, bool *too_much);
static void x_kinds(char ***out, size_t *count);
static void free_kinds(char **all, size_t n);

// What programs call plain text, the best first.
enum { TEXTS = 5 };
static const char *const text_kinds[TEXTS] = { TEXT, "text/plain;charset=UTF-8", "UTF8_STRING", "text/plain", "STRING" };

static bool any_of(char *const *all, size_t n, const char *kind) {
    for (size_t i = 0; i < n; i++) if (!strcmp(all[i], kind)) return true;
    return false;
}

typedef struct { xcb_window_t to; xcb_atom_t property, kind; uint8_t *bytes; size_t len, at; uint64_t since; } Slow;
static Slow slow[8]; // pieces under way to other apps

static size_t piece(void) {
    size_t most = (size_t)xcb_get_maximum_request_length(bloodcast_x()) * 4 - 1024;
    return most < 262144 ? most : 262144;
}

static void x_answer(xcb_selection_request_event_t *r) {
    xcb_connection_t *x = bloodcast_x();
    xcb_atom_t property = r->property ? r->property : r->target, targets = bloodcast_x_atom("TARGETS");
    bool ok = false;
    if (!ours) property = XCB_ATOM_NONE;
    else if (r->target == targets) {
        xcb_atom_t all[16] = { targets, bloodcast_x_atom("TIMESTAMP"), bloodcast_x_atom("SAVE_TARGETS") };
        uint32_t n = 3;
        for (size_t i = 0; i < part_count; i++) {
            all[n++] = bloodcast_x_atom(parts[i].kind);
            if (is_text(parts[i].kind)) all[n++] = bloodcast_x_atom("UTF8_STRING"), all[n++] = bloodcast_x_atom("text/plain"), all[n++] = XCB_ATOM_STRING;
        }
        xcb_change_property(x, XCB_PROP_MODE_REPLACE, r->requestor, property, XCB_ATOM_ATOM, 32, n, all);
        ok = true;
    } else if (r->target == bloodcast_x_atom("TIMESTAMP")) {
        xcb_change_property(x, XCB_PROP_MODE_REPLACE, r->requestor, property, XCB_ATOM_INTEGER, 32, 1, &owned_at);
        ok = true;
    } else {
        const Part *p = NULL;
        for (size_t i = 0; i < part_count && !p; i++) if (bloodcast_x_atom(parts[i].kind) == r->target) p = &parts[i];
        static const char *const words[] = { "UTF8_STRING", "text/plain", "STRING", "TEXT", TEXT };
        for (int i = 0; i < 5 && !p; i++) if (bloodcast_x_atom(words[i]) == r->target) p = part_for(TEXT);
        if (p && p->len <= piece()) {
            xcb_change_property(x, XCB_PROP_MODE_REPLACE, r->requestor, property, r->target, 8, (uint32_t)p->len, p->bytes);
            ok = true;
        } else if (p) {
            int k = 0;
            while (k < 8 && slow[k].bytes && bloodcast_now_ns() - slow[k].since < 10000000000ull) k++;
            uint8_t *copy = k < 8 ? malloc(p->len) : NULL;
            if (copy) {
                memcpy(copy, p->bytes, p->len);
                free(slow[k].bytes);
                slow[k] = (Slow){ r->requestor, property, r->target, copy, p->len, 0, bloodcast_now_ns() };
                uint32_t events = XCB_EVENT_MASK_PROPERTY_CHANGE, size = (uint32_t)p->len;
                xcb_change_window_attributes(x, r->requestor, XCB_CW_EVENT_MASK, &events);
                xcb_change_property(x, XCB_PROP_MODE_REPLACE, r->requestor, property, bloodcast_x_atom("INCR"), 32, 1, &size);
                ok = true;
            }
        }
    }
    xcb_selection_notify_event_t done = {
        .response_type = XCB_SELECTION_NOTIFY, .time = r->time, .requestor = r->requestor, .selection = r->selection, .target = r->target, .property = ok ? property : XCB_ATOM_NONE,
    };
    xcb_send_event(x, 0, r->requestor, 0, (const char *)&done);
    xcb_flush(x);
}

static void x_next_piece(xcb_property_notify_event_t *p) {
    for (int i = 0; i < 8; i++) {
        Slow *s = &slow[i];
        if (!s->bytes || s->to != p->window || s->property != p->atom) continue;
        size_t n = s->len - s->at < piece() ? s->len - s->at : piece();
        xcb_change_property(bloodcast_x(), XCB_PROP_MODE_REPLACE, s->to, s->property, s->kind, 8, (uint32_t)n, s->bytes + s->at);
        xcb_flush(bloodcast_x());
        s->at += n;
        s->since = bloodcast_now_ns();
        if (n) continue;
        free(s->bytes);
        s->bytes = NULL;
    }
}

// GNOME goes on offering what was copied when the app is gone, or we are, but only in one kind and without a mark.
static bool kept_by_desktop(void) {
    char **all = NULL;
    size_t n = 0, real = 0;
    if (!bloodcast_wl()) return false;
    x_kinds(&all, &n);
    for (size_t i = 0; i < n; i++) real += strchr(all[i], '/') != NULL;
    free_kinds(all, n);
    return real == 1;
}

// What a mark says. One that can't be read is a mark all the same: some toolkits offer it and then can't hand it over.
static bool says_secret(uint8_t *mark, size_t len) {
    bool is = !mark || !len || (len >= 6 && !memcmp(mark, "secret", 6));
    free(mark);
    return is;
}

static bool x_secret(void) {
    size_t len = 0;
    xcb_atom_t mark = bloodcast_x_atom(SECRET), *all = (xcb_atom_t *)x_read(clipboard, bloodcast_x_atom("TARGETS"), 65536, &len, NULL);
    bool is = false;
    for (size_t i = 0; all && i < len / 4; i++) is |= all[i] == mark;
    free(all);
    uint8_t *read = is ? x_read(clipboard, mark, 64, &len, NULL) : NULL;
    return (is && says_secret(read, len)) || (marked && kept_by_desktop());
}

static bool x_heard(xcb_generic_event_t *ev) {
    uint8_t type = ev->response_type & 0x7F;
    if (type == fixes_event + XCB_XFIXES_SELECTION_NOTIFY) {
        xcb_xfixes_selection_notify_event_t *s = (void *)ev;
        if (s->selection != clipboard) return true;
        owner = s->owner;
        // Of our own changes we know already.
        if (s->owner == bloodcast_x_helper()) return true;
        changes++;
        secret = false;
        if (s->owner) marked = secret = x_secret();
        bloodcast_wake_loop();
        return true;
    }
    if (type == XCB_SELECTION_REQUEST) return x_answer((void *)ev), true;
    if (type == XCB_SELECTION_CLEAR) {
        if (((xcb_selection_clear_event_t *)ev)->selection == clipboard) ours = false, drop_parts();
        return true;
    }
    if (type == XCB_PROPERTY_NOTIFY && ((xcb_property_notify_event_t *)ev)->state == XCB_PROPERTY_DELETE) x_next_piece((void *)ev);
    return false;
}

static xcb_window_t owner_of(xcb_atom_t selection) {
    xcb_get_selection_owner_reply_t *got = xcb_get_selection_owner_reply(bloodcast_x(), xcb_get_selection_owner(bloodcast_x(), selection), NULL);
    xcb_window_t who = got ? got->owner : 0;
    free(got);
    return who;
}

static bool x_open(void) {
    static int is = -1;
    if (is >= 0) return is;
    is = 0;
    if (!bloodcast_x()) return false;
    const xcb_query_extension_reply_t *fixes = xcb_get_extension_data(bloodcast_x(), &xcb_xfixes_id);
    if (!fixes || !fixes->present) return false;
    fixes_event = fixes->first_event;
    clipboard = bloodcast_x_atom("CLIPBOARD");
    bloodcast_x_listen(x_heard);
    xcb_xfixes_select_selection_input(bloodcast_x(), bloodcast_x_helper(), clipboard, XCB_XFIXES_SELECTION_EVENT_MASK_SET_SELECTION_OWNER | XCB_XFIXES_SELECTION_EVENT_MASK_SELECTION_WINDOW_DESTROY | XCB_XFIXES_SELECTION_EVENT_MASK_SELECTION_CLIENT_CLOSE);
    owner = owner_of(clipboard);
    xcb_flush(bloodcast_x());
    return is = 1;
}

// Waits for one of two events that concern `property`, letting all others through.
static bool x_wait(uint8_t want, xcb_atom_t property, uint64_t until, xcb_atom_t *got) {
    xcb_connection_t *x = bloodcast_x();
    for (;;) {
        for (xcb_generic_event_t *ev; (ev = xcb_poll_for_event(x)); free(ev)) {
            uint8_t type = ev->response_type & 0x7F;
            if (type == XCB_SELECTION_NOTIFY && want == type && ((xcb_selection_notify_event_t *)ev)->requestor == bloodcast_x_helper()) {
                *got = ((xcb_selection_notify_event_t *)ev)->property;
                free(ev);
                return true;
            }
            xcb_property_notify_event_t *p = (void *)ev;
            if (type == XCB_PROPERTY_NOTIFY && want == type && p->window == bloodcast_x_helper() && p->atom == property && p->state == XCB_PROPERTY_NEW_VALUE) {
                free(ev);
                return true;
            }
            bloodcast_x_event(ev);
        }
        uint64_t now = bloodcast_now_ns();
        struct pollfd on = { xcb_get_file_descriptor(x), POLLIN, 0 };
        if (now >= until || xcb_connection_has_error(x) || poll(&on, 1, (int)((until - now) / 1000000) + 1) < 0) return false;
    }
}

static uint8_t *x_read(xcb_atom_t from, xcb_atom_t kind, size_t most, size_t *len, bool *too_much) {
    static bool busy; // An app that hangs must not have us wait inside of a wait.
    *len = 0;
    if (busy) return NULL;
    busy = true;
    xcb_connection_t *x = bloodcast_x();
    xcb_atom_t property = bloodcast_x_atom("BLOODCAST_CLIP"), got = 0;
    uint8_t *out = NULL;
    xcb_delete_property(x, bloodcast_x_helper(), property);
    xcb_convert_selection(x, bloodcast_x_helper(), from, kind, property, XCB_CURRENT_TIME);
    xcb_flush(x);
    if (x_wait(XCB_SELECTION_NOTIFY, 0, bloodcast_now_ns() + 700000000, &got) && got) {
        xcb_get_property_reply_t *about = xcb_get_property_reply(x, xcb_get_property(x, 0, bloodcast_x_helper(), property, XCB_GET_PROPERTY_TYPE_ANY, 0, 0), NULL);
        bool pieces = about && about->type == bloodcast_x_atom("INCR");
        size_t size = about ? about->bytes_after : 0;
        free(about);
        if (!pieces) {
            if (size <= most) out = bloodcast_x_property(bloodcast_x_helper(), property, XCB_GET_PROPERTY_TYPE_ANY, len);
            else if (too_much) *too_much = true;
        } else {
            Text all = {};
            bloodcast_add(&all, "");
            uint64_t until = bloodcast_now_ns() + 4000000000ull;
            // Each piece comes once the one before is deleted, and an empty one ends it.
            xcb_delete_property(x, bloodcast_x_helper(), property);
            xcb_flush(x);
            bool whole = false;
            while (x_wait(XCB_PROPERTY_NOTIFY, property, until, &got)) {
                size_t n = 0;
                uint8_t *part = bloodcast_x_property(bloodcast_x_helper(), property, XCB_GET_PROPERTY_TYPE_ANY, &n);
                if (all.len + n <= most && n) bloodcast_add_bytes(&all, part, n);
                else if (n && too_much) *too_much = true;
                free(part);
                xcb_delete_property(x, bloodcast_x_helper(), property);
                xcb_flush(x);
                if (!n) { whole = true; break; }
                if (too_much && *too_much) break;
            }
            if (whole) out = (uint8_t *)all.data, *len = all.len;
            else free(all.data);
        }
        xcb_delete_property(x, bloodcast_x_helper(), property);
        xcb_flush(x);
    }
    busy = false;
    return out;
}

static char *x_atom_name(xcb_atom_t atom) {
    xcb_get_atom_name_reply_t *got = xcb_get_atom_name_reply(bloodcast_x(), xcb_get_atom_name(bloodcast_x(), atom), NULL);
    char *name = got ? strndup(xcb_get_atom_name_name(got), (size_t)xcb_get_atom_name_name_length(got)) : NULL;
    free(got);
    return name;
}

static void x_kinds(char ***out, size_t *count) {
    size_t len;
    xcb_atom_t *all = (xcb_atom_t *)x_read(clipboard, bloodcast_x_atom("TARGETS"), 65536, &len, NULL);
    *count = 0;
    *out = calloc(len / 4 + 1, sizeof **out);
    for (size_t i = 0; all && i < len / 4 && i < 128; i++) {
        char *name = x_atom_name(all[i]);
        if (name) (*out)[(*count)++] = name;
    }
    free(all);
}

static bool x_own(void) {
    owned_at = bloodcast_x_time();
    xcb_set_selection_owner(bloodcast_x(), bloodcast_x_helper(), clipboard, owned_at);
    return owner_of(clipboard) == bloodcast_x_helper();
}

// --- Wayland. wlroots had it first, and the protocol all agreed on later has the same messages under other names.

static struct zwlr_data_control_manager_v1 *manager;
static struct zwlr_data_control_device_v1 *device;
static struct zwlr_data_control_offer_v1 *offer, *coming, *selected;
static char *offered[64], *coming_kinds[64];
static size_t offered_count, coming_count;
static const char *selected_kind; // of the selected text
static struct zwlr_data_control_source_v1 *source;
static bool first_offer = true;

static void drop_offer(struct zwlr_data_control_offer_v1 **o, char **kinds, size_t *count) {
    if (*o) zwlr_data_control_offer_v1_destroy(*o);
    *o = NULL;
    while (*count) free(kinds[--*count]);
}

static void on_kind(void *data, struct zwlr_data_control_offer_v1 *o, const char *kind) {
    (void)data;
    if (o == coming && coming_count < 64) coming_kinds[coming_count++] = strdup(kind);
}
static const struct zwlr_data_control_offer_v1_listener offer_events = { on_kind };

static void on_offer(void *data, struct zwlr_data_control_device_v1 *d, struct zwlr_data_control_offer_v1 *o) {
    (void)data, (void)d;
    drop_offer(&coming, coming_kinds, &coming_count);
    coming = o;
    zwlr_data_control_offer_v1_add_listener(o, &offer_events, NULL);
}

static uint8_t *wl_read(struct zwlr_data_control_offer_v1 *from, const char *kind, size_t most, size_t *len, bool *too_much) {
    *len = 0;
    int ends[2];
    if (!from || pipe2(ends, O_CLOEXEC)) return NULL;
    zwlr_data_control_offer_v1_receive(from, kind, ends[1]);
    wl_display_flush(bloodcast_wl());
    close(ends[1]);
    fcntl(ends[0], F_SETFL, O_NONBLOCK);
    Text all = {};
    bloodcast_add(&all, "");
    uint64_t until = bloodcast_now_ns() + 1000000000ull;
    bool whole = false;
    char part[65536];
    for (;;) {
        ssize_t n = read(ends[0], part, sizeof part);
        if (n == 0) { whole = true; break; }
        if (n > 0) {
            if (all.len + (size_t)n > most) {
                if (too_much) *too_much = true;
                break;
            }
            bloodcast_add_bytes(&all, part, (size_t)n);
            until = bloodcast_now_ns() + 1000000000ull;
            continue;
        }
        if (errno == EINTR) continue;
        uint64_t now = bloodcast_now_ns();
        struct pollfd on = { ends[0], POLLIN, 0 };
        if (errno != EAGAIN || now >= until || poll(&on, 1, (int)((until - now) / 1000000) + 1) <= 0) break;
    }
    close(ends[0]);
    if (whole) {
        *len = all.len;
        return (uint8_t *)all.data;
    }
    free(all.data);
    return NULL;
}

static void on_selection(void *data, struct zwlr_data_control_device_v1 *d, struct zwlr_data_control_offer_v1 *o) {
    (void)data, (void)d;
    drop_offer(&offer, offered, &offered_count);
    if (o && o == coming) {
        offer = coming;
        coming = NULL;
        memcpy(offered, coming_kinds, coming_count * sizeof *offered);
        offered_count = coming_count;
        coming_count = 0;
    }
    if (source) return; // It is ours, and counted.
    // What was there before us is not news.
    if (first_offer) first_offer = false;
    else changes++;
    secret = false;
    if (any_of(offered, offered_count, SECRET)) {
        size_t len;
        uint8_t *mark = wl_read(offer, SECRET, 64, &len, NULL);
        secret = says_secret(mark, len);
    }
    bloodcast_wake_loop();
}
static void on_primary(void *data, struct zwlr_data_control_device_v1 *d, struct zwlr_data_control_offer_v1 *o) {
    (void)data, (void)d;
    if (selected) zwlr_data_control_offer_v1_destroy(selected);
    selected = NULL;
    selected_kind = NULL;
    if (!o || o != coming) return;
    for (int i = 0; i < TEXTS && !selected_kind; i++) if (any_of(coming_kinds, coming_count, text_kinds[i])) selected_kind = text_kinds[i];
    selected = coming;
    coming = NULL;
    drop_offer(&coming, coming_kinds, &coming_count);
}
static void on_finished(void *data, struct zwlr_data_control_device_v1 *d) {
    (void)data;
    zwlr_data_control_device_v1_destroy(d);
    if (d == device) device = NULL;
}
static const struct zwlr_data_control_device_v1_listener device_events = { on_offer, on_selection, on_finished, on_primary };

typedef struct { int fd; uint8_t *bytes; size_t len; } Sent;

static void send_part(void *data) {
    Sent *s = data;
    for (size_t at = 0; at < s->len;) {
        ssize_t n = write(s->fd, s->bytes + at, s->len - at);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        at += (size_t)n;
    }
    close(s->fd);
    free(s->bytes);
    free(s);
}

static void on_send(void *data, struct zwlr_data_control_source_v1 *from, const char *kind, int32_t fd) {
    (void)data;
    const Part *p = from == source ? part_for(kind) : NULL;
    Sent *s = p ? malloc(sizeof *s) : NULL;
    if (s) *s = (Sent){ fd, malloc(p->len + 1), p->len };
    if (!s || !s->bytes) {
        free(s);
        close(fd);
        return;
    }
    memcpy(s->bytes, p->bytes, p->len);
    // Whoever pastes may be slow, or be waiting for us.
    if (s->len <= 4096) send_part(s);
    else bloodcast_in_background(send_part, s);
}

static void on_cancelled(void *data, struct zwlr_data_control_source_v1 *from) {
    (void)data;
    zwlr_data_control_source_v1_destroy(from);
    if (from != source) return;
    source = NULL;
    ours = false;
    drop_parts();
}
static const struct zwlr_data_control_source_v1_listener source_events = { on_send, on_cancelled };

static bool wl_open(void) {
    static int is = -1;
    if (is >= 0) return is;
    is = 0;
    if (!bloodcast_wl()) return false;
    manager = bloodcast_wl_bind_as("ext_data_control_manager_v1", &zwlr_data_control_manager_v1_interface, 1);
    if (!manager) manager = bloodcast_wl_bind(&zwlr_data_control_manager_v1_interface, 2);
    if (!manager || !bloodcast_wl_seat()) return false;
    device = zwlr_data_control_manager_v1_get_data_device(manager, bloodcast_wl_seat());
    zwlr_data_control_device_v1_add_listener(device, &device_events, NULL);
    // An app that is gone before it has read all must not take us with it.
    signal(SIGPIPE, SIG_IGN);
    wl_display_roundtrip(bloodcast_wl());
    first_offer = false;
    return is = 1;
}

static bool wl_own(void) {
    if (!device) return false;
    // The one before is told that it is over, and goes then.
    source = zwlr_data_control_manager_v1_create_data_source(manager);
    zwlr_data_control_source_v1_add_listener(source, &source_events, NULL);
    for (size_t i = 0; i < part_count; i++) {
        zwlr_data_control_source_v1_offer(source, parts[i].kind);
        if (is_text(parts[i].kind)) for (const char *const *also = (const char *const[]){ "text/plain", "UTF8_STRING", "STRING", "TEXT", NULL }; *also; also++) zwlr_data_control_source_v1_offer(source, *also);
    }
    zwlr_data_control_device_v1_set_selection(device, source);
    wl_display_roundtrip(bloodcast_wl());
    return true;
}

// --- Both

static bool open_any(void) { return wl_open() || x_open(); }

static uint8_t *read_kind(const char *kind, size_t most, size_t *len, bool *too_much) {
    const Part *p = ours ? part_for(kind) : NULL;
    if (ours) {
        uint8_t *copy = p && p->len <= most ? malloc(p->len + 1) : NULL;
        *len = copy ? p->len : 0;
        if (copy) memcpy(copy, p->bytes, p->len), copy[p->len] = 0;
        return copy;
    }
    if (device) return wl_read(offer, kind, most, len, too_much);
    return owner ? x_read(clipboard, bloodcast_x_atom(kind), most, len, too_much) : (*len = 0, NULL);
}

static bool own(void) {
    if (!open_any()) return false;
    bool ok = device ? wl_own() : x_own();
    if (ok) {
        ours = true;
        secret = false;
        marked = part_for(SECRET) != NULL;
        changes++;
    }
    return ok;
}

// Puts the text of ours on the other clipboard too, the one the middle button pastes. False when there is no text.
bool bloodcast_own_primary(void) {
    if (!ours || device || !part_for(TEXT)) return false;
    xcb_set_selection_owner(bloodcast_x(), bloodcast_x_helper(), XCB_ATOM_PRIMARY, owned_at);
    xcb_flush(bloodcast_x());
    return true;
}

// The kinds of things on it. The names are to be freed, and the list.
static size_t kinds(char ***out) {
    size_t n = 0;
    if (device) {
        *out = calloc(offered_count + 1, sizeof **out);
        for (; n < offered_count; n++) (*out)[n] = strdup(offered[n]);
    } else if (owner) x_kinds(out, &n);
    else *out = NULL;
    return n;
}

static void free_kinds(char **all, size_t n) {
    for (size_t i = 0; i < n; i++) free(all[i]);
    free(all);
}

// Counts the changes of the clipboard. Negative while its owner marks the content as secret.
int64_t bloodcast_clipboard_stamp(void) {
    open_any();
    return secret ? -changes : changes;
}

// The clipboard's text, to be freed. NULL when there is none or it is longer than `most`.
static uint8_t *text_there(size_t most, size_t *len) {
    char **all = NULL;
    size_t n = ours ? 0 : kinds(&all);
    uint8_t *text = NULL;
    *len = 0;
    for (int i = 0; i < TEXTS && !text; i++) if (ours ? i == 0 : any_of(all, n, text_kinds[i])) text = read_kind(text_kinds[i], most, len, NULL);
    free_kinds(all, n);
    // Some count the zero at the end.
    while (text && *len && !text[*len - 1]) --*len;
    return text;
}

// Copies the clipboard's text, for a `stamp` just returned by `bloodcast_clipboard_stamp`. Returns its byte count, 0
// when there is none or it does not fit, or -1 when the clipboard changed while being read.
int64_t bloodcast_clipboard_text(int64_t stamp, uint8_t *out, size_t cap) {
    if (!open_any()) return 0;
    size_t len;
    uint8_t *text = text_there(cap, &len);
    if (bloodcast_clipboard_stamp() != stamp) {
        free(text);
        return -1;
    }
    if (text) memcpy(out, text, len);
    free(text);
    return text ? (int64_t)len : 0;
}

// Copies the text that is selected, which programs on Linux offer by itself, without a copy. Returns its byte count, 0
// when there is none, or -2 when it is longer than `cap`.
int64_t bloodcast_selected_text(uint8_t *out, size_t cap) {
    if (!open_any()) return 0;
    size_t len = 0;
    bool too_much = false;
    uint8_t *text = NULL;
    if (device) {
        wl_display_roundtrip(bloodcast_wl());
        if (selected_kind) text = wl_read(selected, selected_kind, cap, &len, &too_much);
    } else {
        xcb_window_t from = owner_of(XCB_ATOM_PRIMARY);
        // It is ours after a paste, and then nothing is selected.
        if (!from || from == bloodcast_x_helper()) return 0;
        for (int i = 0; i < 2 && !text && !too_much; i++) text = x_read(XCB_ATOM_PRIMARY, i ? XCB_ATOM_STRING : bloodcast_x_atom("UTF8_STRING"), cap, &len, &too_much);
    }
    while (len && !text[len - 1]) len--;
    if (text) memcpy(out, text, len);
    free(text);
    return too_much ? -2 : (int64_t)len;
}

uint64_t bloodcast_clipboard_denied(void) { return !open_any(); }

// --- Copied pictures, kept in memory alone

typedef struct { uint64_t id; uint8_t *bytes; size_t len; } Picture;
static Picture *pictures;
static size_t picture_count;

static uint32_t big(const uint8_t *b) { return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3]; }

static uint64_t id_of(const uint8_t *bytes, size_t len) {
    uint64_t h = 14695981039346656037ull;
    for (size_t i = 0; i < len; i++) h = (h ^ bytes[i]) * 1099511628211ull;
    return h >> 1 ? h >> 1 : 1; // It has to fit where Blood keeps signed numbers.
}

const uint8_t *bloodcast_picture(uint64_t id, size_t *len) {
    for (size_t i = 0; i < picture_count; i++) {
        if (pictures[i].id != id) continue;
        *len = pictures[i].len;
        return pictures[i].bytes;
    }
    return NULL;
}

// Takes over `bytes`.
static uint64_t keep_picture(uint8_t *bytes, size_t len) {
    uint64_t id = id_of(bytes, len);
    size_t had;
    if (bloodcast_picture(id, &had)) {
        free(bytes);
        return id;
    }
    Picture *more = realloc(pictures, (picture_count + 1) * sizeof *more);
    if (!more) {
        free(bytes);
        return 0;
    }
    pictures = more;
    pictures[picture_count++] = (Picture){ id, bytes, len };
    return id;
}

// Keeps the picture on the clipboard when it is at most `most` bytes. Writes its number, width, height and bytes.
// Returns the length, 0 when there is none, or -1 when the clipboard changed meanwhile.
int64_t bloodcast_clipboard_picture(int64_t stamp, uint64_t most, uint8_t *out, size_t cap) {
    if (!open_any()) return 0;
    char **all = NULL;
    size_t n = ours ? 0 : kinds(&all), len = 0;
    // A copied file is no picture, though its file manager may add one.
    uint8_t *png = any_of(all, n, LINKS) || any_of(all, n, FILES) || !(ours || any_of(all, n, PNG)) ? NULL : read_kind(PNG, most, &len, NULL);
    free_kinds(all, n);
    if (bloodcast_clipboard_stamp() != stamp) {
        free(png);
        return -1;
    }
    if (len < 33 || memcmp(png, "\211PNG\r\n\032\n", 8) || !big(png + 16) || !big(png + 20)) {
        free(png);
        return 0;
    }
    uint32_t w = big(png + 16), h = big(png + 20);
    uint64_t id = keep_picture(png, len);
    if (!id) return 0;
    char *about = bloodcast_format("%llu\t%u\t%u\t%zu", (unsigned long long)id, w, h, len);
    int64_t size = (int64_t)bloodcast_put_text(about, out, cap);
    free(about);
    return size;
}

// Puts a kept picture back on the clipboard. Returns 0 when it is gone.
uint64_t bloodcast_picture_copy(uint64_t id) {
    size_t len;
    const uint8_t *bytes = bloodcast_picture(id, &len);
    if (!bytes) return 0;
    drop_parts();
    add_part(PNG, bytes, len);
    return own();
}

// Lets go of every picture but those in `keep`, numbers separated by spaces.
void bloodcast_pictures_keep(const uint8_t *keep, size_t len) {
    if (!picture_count) return;
    char *names = bloodcast_format(" %.*s ", (int)len, keep);
    size_t left = 0;
    for (size_t i = 0; i < picture_count; i++) {
        char *name = bloodcast_format(" %llu ", (unsigned long long)pictures[i].id);
        if (strstr(names, name)) pictures[left++] = pictures[i];
        else free(pictures[i].bytes);
        free(name);
    }
    picture_count = left;
    free(names);
}

// Puts a file on the clipboard, and for an image also what is in it, so that it can be pasted as either.
uint64_t bloodcast_file_copy(const uint8_t *path, size_t len) {
    char *name = bloodcast_text_of(path, len);
    if (access(name, F_OK)) {
        free(name);
        return 0;
    }
    char *uri = bloodcast_uri_of(name), *links = bloodcast_format("%s\r\n", uri), *files = bloodcast_format("copy\n%s", uri);
    drop_parts();
    add_part(LINKS, links, strlen(links));
    add_part(FILES, files, strlen(files));
    add_part(TEXT, name, strlen(name));
    if (!strcmp(bloodcast_kind_of(name), PNG)) {
        size_t size;
        struct stat st;
        char *png = stat(name, &st) == 0 && st.st_size <= 64000000 ? bloodcast_read_file(name, &size) : NULL;
        if (png) add_part(PNG, png, size);
        free(png);
    }
    free(name), free(uri), free(links), free(files);
    return own();
}

// --- For Blood's text field

uint64_t HOST(clipboard_write)(uint64_t window, const uint8_t *text, uint64_t len) {
    (void)window;
    drop_parts();
    add_part(TEXT, text, len);
    return own();
}

// Marks what Bloodcast just copied as a secret, so that apps that keep copies leave it alone.
void bloodcast_mark_secret(void) {
    if (!ours) return;
    add_part(SECRET, "secret", 6);
    own();
}

// Asked without room for how long the text is, and then for the text, which is the same one also when it changed in between.
uint64_t HOST(clipboard_read)(uint64_t window, uint8_t *out, uint64_t cap) {
    (void)window;
    static uint8_t *text;
    static size_t len;
    if (!cap || !text) {
        free(text);
        text = open_any() ? text_there(1 << 24, &len) : NULL;
    }
    uint64_t n = text ? len : 0;
    if (cap && n) memcpy(out, text, n < cap ? n : cap);
    if (cap || !n) free(text), text = NULL;
    return n;
}

// --- From one Bloodcast to the next

static void pack_bytes(Text *out, const void *bytes, uint64_t len) {
    bloodcast_add_bytes(out, &len, sizeof len);
    bloodcast_add_bytes(out, bytes, len);
}

static const uint8_t *cut(const uint8_t **at, const uint8_t *end, uint64_t *len) {
    if (end - *at < (ptrdiff_t)sizeof *len) return NULL;
    memcpy(len, *at, sizeof *len);
    if (*len > (uint64_t)(end - *at) - sizeof *len) return NULL;
    const uint8_t *bytes = *at + sizeof *len;
    *at = bytes + *len;
    return bytes;
}

void bloodcast_clipboard_pack(Text *out) {
    int64_t stamp = marked ? -changes : changes;
    bloodcast_add_bytes(out, &stamp, sizeof stamp);
    uint64_t count = ours ? part_count : 0;
    bloodcast_add_bytes(out, &count, sizeof count);
    for (size_t i = 0; i < count; i++) {
        pack_bytes(out, parts[i].kind, strlen(parts[i].kind));
        pack_bytes(out, parts[i].bytes, parts[i].len);
    }
    for (size_t i = 0; i < picture_count; i++) pack_bytes(out, pictures[i].bytes, pictures[i].len);
}

void bloodcast_clipboard_unpack(const uint8_t *bytes, size_t len) {
    const uint8_t *at = bytes, *end = bytes + len;
    uint64_t count, kind_len, part_len;
    if (len < 16) return;
    memcpy(&changes, at, 8);
    memcpy(&count, at + 8, 8);
    marked = changes < 0;
    changes = llabs(changes);
    at += 16;
    drop_parts();
    for (uint64_t i = 0; i < count && i < 6; i++) {
        const uint8_t *kind = cut(&at, end, &kind_len), *part = kind ? cut(&at, end, &part_len) : NULL;
        if (!part) return;
        char *name = bloodcast_text_of(kind, kind_len);
        add_part(name, part, part_len);
        free(name);
    }
    for (const uint8_t *png; (png = cut(&at, end, &part_len));) {
        uint8_t *copy = malloc(part_len + 1);
        if (copy) memcpy(copy, png, part_len), keep_picture(copy, part_len);
    }
    if (!open_any()) return;
    // Unless somebody copied something in between, it is ours again.
    if (part_count && !(device ? offer != NULL : owner != 0 && !kept_by_desktop()) && own()) changes--;
    else drop_parts();
    if (!device && !ours && owner && marked) secret = x_secret();
}

void bloodcast_clipboard_leave(void) {
    if (!ours || device || !bloodcast_x()) return;
    if (marked) {
        // A secret goes with us. GNOME would go on offering it, and nobody could tell any more what it is.
        if (!bloodcast_wl()) return;
        drop_parts();
        add_part(TEXT, "", 0);
        own();
        for (uint64_t end = bloodcast_now_ns() + 150000000u, now; (now = bloodcast_now_ns()) < end;) bloodcast_pump((uint32_t)((end - now) / 1000000u) + 1);
        return;
    }
    if (!owner_of(bloodcast_x_atom("CLIPBOARD_MANAGER"))) return;
    xcb_atom_t got, property = bloodcast_x_atom("BLOODCAST_SAVE");
    xcb_convert_selection(bloodcast_x(), bloodcast_x_helper(), bloodcast_x_atom("CLIPBOARD_MANAGER"), bloodcast_x_atom("SAVE_TARGETS"), property, bloodcast_x_time());
    xcb_flush(bloodcast_x());
    x_wait(XCB_SELECTION_NOTIFY, 0, bloodcast_now_ns() + 1000000000, &got);
}
