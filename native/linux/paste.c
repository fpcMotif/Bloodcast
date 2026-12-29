// Presses the keys for Paste in the app the user came from. Every desktop lets a program do so in its own way, or not
// at all; then a chosen copy is only copied.
#include "window.h"
#include "hotkeys.h"
#include "wayland-protocols.h"
#include <dirent.h>
#include <errno.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <xcb/xtest.h>

// Keys as the kernel numbers them.
enum { CODE_CTRL = 29, CODE_SHIFT = 42, CODE_V = 47, CODE_LEFT = 105, CODE_RIGHT = 106, CODE_INSERT = 110 };
// X counts from 8.
#define X_CODES 8

static uint64_t under_way;
uint64_t bloodcast_pasting(void) { return under_way; }

typedef enum { NO_WAY, BY_X, BY_KEYBOARD, BY_KDE, BY_PORTAL } Way;

// The key that types `sym` in the layout in use, as the kernel numbers it.
static uint32_t key_for(const Keyboard *k, uint32_t sym, uint32_t fallback) {
    if (!k || !k->map || !k->state) return fallback;
    xkb_layout_index_t now = xkb_state_serialize_layout(k->state, XKB_STATE_LAYOUT_EFFECTIVE);
    // Apps look for the letter in the other layouts when the one in use has none, as the Russian one.
    for (xkb_layout_index_t turn = 0; turn <= xkb_keymap_num_layouts(k->map); turn++) {
        xkb_layout_index_t layout = turn ? turn - 1 : now;
        for (xkb_keycode_t key = xkb_keymap_min_keycode(k->map); key <= xkb_keymap_max_keycode(k->map); key++) {
            const xkb_keysym_t *syms;
            if (layout < xkb_keymap_num_layouts_for_key(k->map, key) && xkb_keymap_key_get_syms_by_level(k->map, key, layout, 0, &syms) == 1 && syms[0] == sym) return key - X_CODES;
        }
    }
    return fallback;
}

typedef struct { uint32_t codes[8]; bool down[8]; int count; } Keys;

static void press(Keys *k, uint32_t code, bool down) {
    k->codes[k->count] = code;
    k->down[k->count++] = down;
}

// Where nobody tells whether the app is a terminal, or it is an old one. Shift+Insert pastes text everywhere, but in a
// terminal it is that of the other clipboard.
static bool by_insert;

static Keys keys_for_paste(const Keyboard *board) {
    Keys k = {};
    if (by_insert) {
        press(&k, CODE_SHIFT, true);
        press(&k, CODE_INSERT, true);
        press(&k, CODE_INSERT, false);
        press(&k, CODE_SHIFT, false);
        return k;
    }
    uint32_t v = key_for(board, XKB_KEY_v, CODE_V);
    // In a terminal, Ctrl+V types a character of its own.
    bool shift = bloodcast_target_is_terminal();
    press(&k, CODE_CTRL, true);
    if (shift) press(&k, CODE_SHIFT, true);
    press(&k, v, true);
    press(&k, v, false);
    if (shift) press(&k, CODE_SHIFT, false);
    press(&k, CODE_CTRL, false);
    return k;
}

// How many characters the cursor goes back into what was pasted: left, or right in text that runs from right to left.
static int64_t back;
// The most of them. Farther away, it stays at the end.
#define MOST_BACK 2000

static Keys keys_for_arrow(void) {
    Keys k = {};
    press(&k, back < 0 ? CODE_RIGHT : CODE_LEFT, true);
    press(&k, back < 0 ? CODE_RIGHT : CODE_LEFT, false);
    return k;
}

// --- X11

static bool x_can(void) {
    static int can = -1;
    if (can < 0) {
        xcb_test_get_version_reply_t *is = xcb_test_get_version_reply(bloodcast_x(), xcb_test_get_version(bloodcast_x(), 2, 2), NULL);
        can = is != NULL;
        free(is);
    }
    return can;
}

static void x_key(uint32_t code, bool down) { xcb_test_fake_input(bloodcast_x(), down ? XCB_KEY_PRESS : XCB_KEY_RELEASE, (uint8_t)(code + X_CODES), XCB_CURRENT_TIME, XCB_NONE, 0, 0, 0); }

// Whether the user holds down a key such as Shift, which would make another shortcut of this one.
static bool x_mods_held(void) {
    xcb_query_pointer_reply_t *now = xcb_query_pointer_reply(bloodcast_x(), xcb_query_pointer(bloodcast_x(), bloodcast_x_root()), NULL);
    bool held = now && now->mask & (XCB_MOD_MASK_SHIFT | XCB_MOD_MASK_CONTROL | XCB_MOD_MASK_1 | XCB_MOD_MASK_4);
    free(now);
    return held;
}

static void x_let_go(void) {
    xcb_get_modifier_mapping_reply_t *mods = xcb_get_modifier_mapping_reply(bloodcast_x(), xcb_get_modifier_mapping(bloodcast_x()), NULL);
    xcb_query_keymap_reply_t *held = xcb_query_keymap_reply(bloodcast_x(), xcb_query_keymap(bloodcast_x()), NULL);
    if (mods && held) {
        const xcb_keycode_t *all = xcb_get_modifier_mapping_keycodes(mods);
        for (int i = 0; i < 8 * mods->keycodes_per_modifier; i++) {
            if (i / mods->keycodes_per_modifier == XCB_MAP_INDEX_LOCK || !all[i] || !(held->keys[all[i] / 8] >> all[i] % 8 & 1)) continue;
            x_key(all[i] - X_CODES, false);
        }
    }
    free(mods);
    free(held);
}

static void x_press(Keys k, int64_t times) {
    if (x_mods_held()) x_let_go();
    for (int64_t i = 0; i < k.count * times; i++) x_key(k.codes[i % k.count], k.down[i % k.count]);
    xcb_flush(bloodcast_x());
}

// --- wlroots, and others that know its keyboard

static struct zwp_virtual_keyboard_manager_v1 *keyboards;
static struct org_kde_kwin_fake_input *kde;

static bool send_keymap(struct zwp_virtual_keyboard_v1 *to, struct xkb_keymap *map) {
    // The user's own, so that nothing changes for the app that gets the keys.
    char *text = xkb_keymap_get_as_string(map, XKB_KEYMAP_FORMAT_TEXT_V1);
    size_t len = text ? strlen(text) + 1 : 0;
    int fd = text ? memfd_create("keymap", MFD_CLOEXEC) : -1;
    bool ok = fd >= 0 && write(fd, text, len) == (ssize_t)len;
    if (ok) zwp_virtual_keyboard_v1_keymap(to, 1, fd, (uint32_t)len);
    if (fd >= 0) close(fd);
    free(text);
    return ok;
}

static void end_keyboard(void *board) {
    zwp_virtual_keyboard_v1_destroy(board);
    wl_display_flush(bloodcast_wl());
}

static void keyboard_press(Keys k, int64_t times) {
    const Keyboard *own = bloodcast_wl_keyboard();
    struct xkb_context *context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    // The keyboard used last may be another program's, with nothing on it but the keys that one needs.
    bool whole = key_for(own, XKB_KEY_v, 0) && key_for(own, XKB_KEY_Control_L, 0);
    struct xkb_keymap *map = whole ? xkb_keymap_ref(own->map) : xkb_keymap_new_from_names(context, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
    struct zwp_virtual_keyboard_v1 *board = zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(keyboards, bloodcast_wl_seat());
    if (map && send_keymap(board, map)) {
        uint32_t group = whole && own->state ? xkb_state_serialize_layout(own->state, XKB_STATE_LAYOUT_EFFECTIVE) : 0, held = 0;
        uint32_t ctrl = 1u << xkb_keymap_mod_get_index(map, XKB_MOD_NAME_CTRL), shift = 1u << xkb_keymap_mod_get_index(map, XKB_MOD_NAME_SHIFT);
        for (int64_t n = 0; n < k.count * times; n++) {
            int i = (int)(n % k.count);
            uint32_t is = k.codes[i] == CODE_CTRL ? ctrl : k.codes[i] == CODE_SHIFT ? shift : 0;
            zwp_virtual_keyboard_v1_key(board, (uint32_t)(bloodcast_now_ns() / 1000000), k.codes[i], k.down[i]);
            if (!is) continue;
            held = k.down[i] ? held | is : held & ~is;
            zwp_virtual_keyboard_v1_modifiers(board, held, 0, 0, group);
        }
    }
    wl_display_flush(bloodcast_wl());
    // Some compositors forget the keys of one that goes at once.
    bloodcast_after(300, end_keyboard, board);
    xkb_keymap_unref(map);
    xkb_context_unref(context);
}

// --- KDE. It gives this only to programs whose desktop file asks for it.

static void kde_press(Keys k, int64_t times) {
    for (int64_t i = 0; i < k.count * times; i++) org_kde_kwin_fake_input_keyboard_key(kde, k.codes[i % k.count], k.down[i % k.count]);
    wl_display_flush(bloodcast_wl());
}

// --- The portal, which asks the user once and then gives us a word that opens it again. It is the only way on GNOME.

#define DESKTOP_PORTAL "org.freedesktop.portal.Desktop"
#define DESKTOP_PATH "/org/freedesktop/portal/desktop"
#define REMOTE "org.freedesktop.portal.RemoteDesktop"

static enum { PORTAL_UNKNOWN, PORTAL_NONE, PORTAL_THERE } portal;
static char *session, *awaited;
static bool asking; // the user, not for a paste
static unsigned give_up;
static void (*next_step)(DBusMessageIter *results);

static DBusMessage *remote(const char *method) { return dbus_message_new_method_call(DESKTOP_PORTAL, DESKTOP_PATH, REMOTE, method); }

static void portal_done(void) {
    if (session) {
        DBusMessage *end = dbus_message_new_method_call(DESKTOP_PORTAL, session, "org.freedesktop.portal.Session", "Close");
        dbus_message_set_no_reply(end, TRUE);
        dbus_connection_send(bloodcast_bus(), end, NULL);
        dbus_message_unref(end);
    }
    bloodcast_cancel(give_up);
    free(session), free(awaited);
    session = awaited = NULL;
    next_step = NULL;
    give_up = 0;
    if (!asking && under_way) under_way--;
    asking = false;
    bloodcast_wake_loop();
}

static void portal_too_late(void *unused) {
    (void)unused;
    give_up = 0;
    portal_done();
}

static void open_options(DBusMessageIter *all, DBusMessageIter *list) { dbus_message_iter_open_container(all, DBUS_TYPE_ARRAY, "{sv}", list); }

static const char *word_in(DBusMessageIter *results, const char *wanted) {
    DBusMessageIter value;
    const char *word = NULL;
    if (bloodcast_option(results, wanted, DBUS_TYPE_STRING, &value)) dbus_message_iter_get_basic(&value, &word);
    return word;
}

static DBusHandlerResult portal_said(DBusConnection *bus, DBusMessage *m, void *unused) {
    (void)bus, (void)unused;
    DBusMessageIter results;
    uint32_t said;
    if (!bloodcast_portal_said(m, &awaited, &said, &results)) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    if (said == 0) next_step(&results);
    else {
        // The user said no, or took it back. Then the word is worth nothing any more.
        if (!asking || said == 1) bloodcast_keep("paste", NULL);
        portal_done();
    }
    return DBUS_HANDLER_RESULT_HANDLED;
}

// The portal answers with a signal, from a place known before.
static char *expect(void (*then)(DBusMessageIter *)) {
    static unsigned last;
    char *name = bloodcast_format("bloodcast%u", ++last);
    free(awaited);
    awaited = bloodcast_portal_request(name);
    next_step = then;
    return name;
}

static void portal_answered(DBusMessage *answer, void *unused) {
    (void)unused;
    if (!answer && awaited) portal_done();
}

static void portal_key(uint32_t code, uint32_t down) {
    DBusMessage *call = remote("NotifyKeyboardKeycode");
    DBusMessageIter all, list;
    int32_t key = (int32_t)code;
    const char *of = session;
    dbus_message_iter_init_append(call, &all);
    dbus_message_iter_append_basic(&all, DBUS_TYPE_OBJECT_PATH, &of);
    open_options(&all, &list);
    dbus_message_iter_close_container(&all, &list);
    dbus_message_iter_append_basic(&all, DBUS_TYPE_INT32, &key);
    dbus_message_iter_append_basic(&all, DBUS_TYPE_UINT32, &down);
    bloodcast_ask(bloodcast_bus(), call, 5000, NULL, NULL);
}

static void portal_arrows(void *unused) {
    (void)unused;
    Keys k = keys_for_arrow();
    if (session && bloodcast_target_in_front()) for (int64_t n = 0; n < k.count * llabs(back); n++) portal_key(k.codes[n % k.count], k.down[n % k.count]);
    portal_done();
}

static Keys to_press;
static int pressed;

// One key after the other. At once, GNOME now and then hands the app the V without the keys that are held with it.
static void portal_next_key(void *unused) {
    (void)unused;
    if (!session) return;
    portal_key(to_press.codes[pressed], to_press.down[pressed]);
    if (++pressed < to_press.count) bloodcast_after(10, portal_next_key, NULL);
    else if (back) bloodcast_after(120, portal_arrows, NULL);
    else portal_done();
}

static void portal_keys(DBusMessageIter *results) {
    const char *fresh = word_in(results, "restore_token");
    if (fresh) bloodcast_keep("paste", fresh);
    if (!asking) {
        bloodcast_cancel(give_up);
        give_up = 0;
        to_press = keys_for_paste(bloodcast_wl_places() || bloodcast_wl_keyboard()->map ? bloodcast_wl_keyboard() : bloodcast_x_keyboard());
        pressed = 0;
        portal_next_key(NULL);
        return;
    }
    portal_done();
}

static void portal_start(DBusMessageIter *results) {
    (void)results;
    char *name = expect(portal_keys);
    DBusMessage *call = remote("Start");
    DBusMessageIter all, list;
    const char *of = session, *parent = "";
    dbus_message_iter_init_append(call, &all);
    dbus_message_iter_append_basic(&all, DBUS_TYPE_OBJECT_PATH, &of);
    dbus_message_iter_append_basic(&all, DBUS_TYPE_STRING, &parent);
    open_options(&all, &list);
    bloodcast_add_option(&list, "handle_token", DBUS_TYPE_STRING, &name);
    dbus_message_iter_close_container(&all, &list);
    bloodcast_ask(bloodcast_bus(), call, 120000, portal_answered, NULL);
    free(name);
}

static void portal_choose(DBusMessageIter *results) {
    const char *made = word_in(results, "session_handle");
    if (!made) return portal_done();
    session = strdup(made);
    char *name = expect(portal_start), *known = bloodcast_kept("paste");
    DBusMessage *call = remote("SelectDevices");
    DBusMessageIter all, list;
    uint32_t keyboard = 1, until_revoked = 2;
    const char *of = session;
    dbus_message_iter_init_append(call, &all);
    dbus_message_iter_append_basic(&all, DBUS_TYPE_OBJECT_PATH, &of);
    open_options(&all, &list);
    bloodcast_add_option(&list, "handle_token", DBUS_TYPE_STRING, &name);
    bloodcast_add_option(&list, "types", DBUS_TYPE_UINT32, &keyboard);
    bloodcast_add_option(&list, "persist_mode", DBUS_TYPE_UINT32, &until_revoked);
    if (known) bloodcast_add_option(&list, "restore_token", DBUS_TYPE_STRING, &known);
    dbus_message_iter_close_container(&all, &list);
    bloodcast_ask(bloodcast_bus(), call, 10000, portal_answered, NULL);
    free(name);
    free(known);
}

static bool portal_open(bool ask) {
    if (awaited || session || !bloodcast_bus()) return false;
    static bool listens;
    bloodcast_portal_listen(&listens, portal_said);
    asking = ask;
    char *name = expect(portal_choose);
    DBusMessage *call = remote("CreateSession");
    DBusMessageIter all, list;
    dbus_message_iter_init_append(call, &all);
    open_options(&all, &list);
    bloodcast_add_option(&list, "handle_token", DBUS_TYPE_STRING, &name);
    bloodcast_add_option(&list, "session_handle_token", DBUS_TYPE_STRING, &name);
    dbus_message_iter_close_container(&all, &list);
    bloodcast_ask(bloodcast_bus(), call, 10000, portal_answered, NULL);
    free(name);
    // A question that comes up when nobody asked for one must not leave keys for later.
    if (!ask) give_up = bloodcast_after(4000, portal_too_late, NULL);
    return true;
}

static void portal_version(DBusMessage *answer, void *unused) {
    (void)unused;
    uint32_t version = 0;
    bloodcast_variant(answer, DBUS_TYPE_UINT32, &version);
    // Before the second it could not remember what the user said, and would ask at every paste.
    portal = version >= 2 ? PORTAL_THERE : PORTAL_NONE;
    bloodcast_wake_loop();
}

static void find_portal(void) {
    static bool asked;
    if (asked || !bloodcast_bus()) return;
    asked = true;
    bloodcast_ask_version(REMOTE, portal_version);
}

// --- Which way

static Way way(void) {
    if (!bloodcast_wl()) return bloodcast_x() && x_can() ? BY_X : NO_WAY;
    static bool looked;
    if (!looked) {
        looked = true;
        keyboards = bloodcast_wl_bind(&zwp_virtual_keyboard_manager_v1_interface, 1);
        if (!keyboards) kde = bloodcast_wl_bind(&org_kde_kwin_fake_input_interface, 4);
        if (kde && org_kde_kwin_fake_input_get_version(kde) < 4) kde = NULL;
        if (kde) org_kde_kwin_fake_input_authenticate(kde, "Bloodcast", "Paste what was chosen");
        if (!keyboards && !kde) find_portal();
    }
    return keyboards ? BY_KEYBOARD : kde ? BY_KDE : portal == PORTAL_THERE ? BY_PORTAL : NO_WAY;
}

// Before anybody can ask, as the portal takes its time to answer.
void bloodcast_paste_find(void) { way(); }

// Where the desktop lets Bloodcast press keys: 0 nowhere, 1 nowhere yet, 2 in all apps.
uint64_t bloodcast_paste_rights(void) {
    Way by = way();
    if (by != BY_PORTAL) return by == NO_WAY ? 0 : 2;
    char *known = bloodcast_kept("paste");
    uint64_t rights = known ? 2 : 0;
    free(known);
    return rights;
}

uint64_t bloodcast_can_paste(void) { return bloodcast_target() > 0 && bloodcast_paste_rights() == 2; }

// Has the desktop ask the user. Returns 1 when it does.
uint64_t bloodcast_ask_paste(void) { return way() == BY_PORTAL && portal_open(true); }

// --- Pasting

static void press_arrows(void *unused) {
    (void)unused;
    Keys k = keys_for_arrow();
    if (bloodcast_target_in_front()) switch (way()) {
        case BY_X: x_press(k, llabs(back)); break;
        case BY_KEYBOARD: keyboard_press(k, llabs(back)); break;
        case BY_KDE: kde_press(k, llabs(back)); break;
        default: break;
    }
    under_way--;
}

static void press_when_there(void *tries) {
    int64_t left = (int64_t)(intptr_t)tries;
    bool there = bloodcast_target_in_front();
    // The user may still hold the keys of a shortcut.
    if (there && (way() != BY_X || !x_mods_held() || left < 5)) {
        switch (way()) {
            case BY_X: x_press(keys_for_paste(bloodcast_x_keyboard()), 1); break;
            case BY_KEYBOARD: keyboard_press(keys_for_paste(bloodcast_wl_keyboard()), 1); break;
            case BY_KDE: kde_press(keys_for_paste(bloodcast_wl_keyboard()), 1); break;
            case BY_PORTAL:
                // It goes on by itself.
                if (!portal_open(false)) under_way--;
                return;
            default: break;
        }
        // Some apps paste a moment after the key.
        if (back) bloodcast_after(120, press_arrows, NULL);
        else under_way--;
        return;
    }
    // If another app comes forward instead, nothing is pressed, and what was chosen stays on the clipboard.
    if (left == 0) under_way--;
    else {
        if (!there && left == 26) bloodcast_to_target();
        bloodcast_after(20, press_when_there, (void *)(intptr_t)(left - 1));
    }
}

// Whether a terminal is open anywhere, in a window of its own or inside of another app.
static bool any_terminal(void) {
    DIR *all = opendir("/dev/pts");
    bool found = !all;
    for (struct dirent *e; !found && (e = readdir(all));) found = e->d_name[0] >= '0' && e->d_name[0] <= '9';
    if (all) closedir(all);
    return found;
}

// Pastes into the app remembered by `bloodcast_front_app`, once the palette has made way for it, and then moves the
// cursor `characters` back.
uint64_t bloodcast_paste(int64_t characters) {
    if (!bloodcast_can_paste()) return 0;
    back = llabs(characters) > MOST_BACK ? 0 : characters;
    under_way++;
    // Text that is selected in a GTK app is no longer so when we have the other clipboard, and then is not replaced. So we
    // only take that when it has to be.
    by_insert = ((bloodcast_target_unknown() && any_terminal()) || bloodcast_target_is_old_terminal()) && bloodcast_own_primary();
    bloodcast_after(40, press_when_there, (void *)(intptr_t)30);
    return 1;
}
