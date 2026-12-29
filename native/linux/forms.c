// What the settings window needs besides drawing, which `settings_view.blood` does: moving it, the desktop's colors,
// shortcuts typed into it, and choosing a file. What the user did there comes to Blood the way it does on a Mac.
#include "desktop.h"
#include "settings.h"
#include "window.h"
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

// --- What the user did, one line for each: a key and a tab before what belongs to it

static Text told;

static void tell(const char *key, const char *value) {
    bloodcast_add(&told, key);
    bloodcast_add(&told, "\t");
    bloodcast_add(&told, value);
    bloodcast_add(&told, "\n");
    bloodcast_wake_loop();
}

// The next thing, or 0 when there is none.
uint64_t bloodcast_form_event(uint8_t *out, size_t cap) {
    char *end = told.len ? memchr(told.data, '\n', told.len) : NULL;
    if (!end) return 0;
    size_t n = (size_t)(end - told.data);
    if (n > cap) return n;
    memcpy(out, told.data, n);
    memmove(told.data, end + 1, told.len -= n + 1);
    return n;
}

// --- Recording a shortcut

static bool recording;

// While a shortcut is recorded, keys are for that alone.
void bloodcast_form_record(uint64_t on) { recording = on; }

bool bloodcast_recorded(uint32_t mods, int32_t key) {
    if (!recording) return false;
    if (key == KEY_ESCAPE && !mods) tell("stop", "");
    else if (key) {
        // Super stands where the Mac has Cmd, and Ctrl is Ctrl.
        uint32_t as = (mods & MOD_SUPER ? 1 : 0) | (mods & MOD_SHIFT ? 2 : 0) | (mods & MOD_ALT ? 4 : 0) | (mods & MOD_CTRL ? 8 : 0);
        char *text = bloodcast_format("%u %d", as, key);
        tell("chord", text);
        free(text);
    }
    return true;
}

void bloodcast_record_ends(void) { if (recording) tell("lost", ""); }

// --- The desktop's colors

// Whether the desktop is light, as 1 << 24, and its accent color below that, or 0 for one it does not say.
uint64_t bloodcast_desktop_colors(void) {
    const char *scheme = bloodcast_setting("color-scheme"), *accent = bloodcast_setting("accent-color"), *theme = bloodcast_setting("gtk-theme");
    static char *x_theme;
    static bool asked;
    if (!theme && bloodcast_x()) {
        if (!asked) asked = true, x_theme = bloodcast_x_setting("Net/ThemeName");
        theme = x_theme;
    }
    // 1 is dark and 2 is light. Without a wish, the theme has it.
    bool dark = scheme && *scheme == '1' ? true : scheme && *scheme == '2' ? false : theme && (strcasestr(theme, "dark") || strcasestr(theme, "noir") || strcasestr(theme, "black"));
    return (dark ? 0 : 1u << 24) | (accent ? (uint32_t)strtoul(accent, NULL, 16) & 0xFFFFFF : 0);
}

// --- Moving the window

static uint64_t pressed;
void bloodcast_pressed_in(Window *w) { pressed = w->handle; }

// Moves the window that was just pressed along with the pointer, until it is let go.
void bloodcast_drag_window(void) {
    for (Window **w = bloodcast_windows(); *w; w++) if ((*w)->handle == pressed && (*w)->with) (*w)->with->drag(*w);
}

// --- Choosing a file. The desktop's own window for it comes from the portal, or else from a small program.

// The address that the portal answers from.
static char *awaited;
static pid_t chooser;
static int from_chooser = -1;
static Text chosen;

static void take_file(const char *uri_or_path) {
    if (!strncmp(uri_or_path, "file://", 7)) {
        char *path = strdup(uri_or_path + 7), *to = path;
        for (const char *c = path; *c; c++) {
            unsigned byte;
            if (*c == '%' && sscanf(c + 1, "%2x", &byte) == 1) *to++ = (char)byte, c += 2;
            else *to++ = *c;
        }
        *to = 0;
        tell("import_file", path);
        free(path);
    } else if (*uri_or_path == '/') tell("import_file", uri_or_path);
}

static void chooser_said(void *unused) {
    (void)unused;
    char some[4096];
    ssize_t n = read(from_chooser, some, sizeof some);
    if (n > 0) {
        bloodcast_add_bytes(&chosen, some, (size_t)n);
        return;
    }
    bloodcast_unwatch(from_chooser);
    close(from_chooser);
    from_chooser = -1;
    waitpid(chooser, NULL, 0);
    if (chosen.data) {
        chosen.data[strcspn(chosen.data, "\n")] = 0;
        take_file(chosen.data);
    }
    free(chosen.data);
    chosen = (Text){};
}

static bool ask_program(char *const *argv) {
    int ends[2];
    if (pipe2(ends, O_CLOEXEC)) return false;
    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_adddup2(&files, ends[1], STDOUT_FILENO);
    posix_spawn_file_actions_addopen(&files, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    bool ok = posix_spawnp(&chooser, argv[0], &files, NULL, argv, environ) == 0;
    posix_spawn_file_actions_destroy(&files);
    close(ends[1]);
    if (!ok) return close(ends[0]), false;
    from_chooser = ends[0];
    bloodcast_watch(from_chooser, chooser_said, NULL);
    return true;
}

static void without_portal(void) {
    char *const zenity[] = { "zenity", "--file-selection", "--title=Choose a file from Raycast", "--file-filter=*.json", NULL };
    char *const kdialog[] = { "kdialog", "--title", "Choose a file from Raycast", "--getopenfilename", (char *)bloodcast_home(), "*.json", NULL };
    bool kde = bloodcast_desktop() == DESKTOP_KDE;
    if (from_chooser < 0 && !ask_program(kde ? kdialog : zenity) && !ask_program(kde ? zenity : kdialog)) tell("no_chooser", "");
}

static DBusHandlerResult portal_said(DBusConnection *bus, DBusMessage *m, void *unused) {
    (void)bus, (void)unused;
    const char *uri = NULL;
    DBusMessageIter rest, value, list;
    uint32_t said;
    if (!bloodcast_portal_said(m, &awaited, &said, &rest)) return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
    if (said == 0 && bloodcast_option(&rest, "uris", DBUS_TYPE_ARRAY, &value)) {
        dbus_message_iter_recurse(&value, &list);
        if (dbus_message_iter_get_arg_type(&list) == DBUS_TYPE_STRING) dbus_message_iter_get_basic(&list, &uri);
    }
    if (uri) take_file(uri);
    return DBUS_HANDLER_RESULT_HANDLED;
}

static void portal_answered(DBusMessage *answer, void *unused) {
    (void)unused;
    if (answer || !awaited) return;
    free(awaited);
    awaited = NULL;
    without_portal();
}

// One filter: its name, and the patterns that belong to it.
static void add_filters(DBusMessageIter *list, const char *pattern) {
    DBusMessageIter pair, value, filters, filter, patterns, one;
    const char *key = "filters";
    uint32_t glob = 0;
    dbus_message_iter_open_container(list, DBUS_TYPE_DICT_ENTRY, NULL, &pair);
    dbus_message_iter_append_basic(&pair, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&pair, DBUS_TYPE_VARIANT, "a(sa(us))", &value);
    dbus_message_iter_open_container(&value, DBUS_TYPE_ARRAY, "(sa(us))", &filters);
    dbus_message_iter_open_container(&filters, DBUS_TYPE_STRUCT, NULL, &filter);
    dbus_message_iter_append_basic(&filter, DBUS_TYPE_STRING, &pattern);
    dbus_message_iter_open_container(&filter, DBUS_TYPE_ARRAY, "(us)", &patterns);
    dbus_message_iter_open_container(&patterns, DBUS_TYPE_STRUCT, NULL, &one);
    dbus_message_iter_append_basic(&one, DBUS_TYPE_UINT32, &glob);
    dbus_message_iter_append_basic(&one, DBUS_TYPE_STRING, &pattern);
    dbus_message_iter_close_container(&patterns, &one);
    dbus_message_iter_close_container(&filter, &patterns);
    dbus_message_iter_close_container(&filters, &filter);
    dbus_message_iter_close_container(&value, &filters);
    dbus_message_iter_close_container(&pair, &value);
    dbus_message_iter_close_container(list, &pair);
}

// Has the user choose the file that Raycast exported. It comes as "import_file".
void bloodcast_form_choose_export(void) {
    DBusConnection *bus = bloodcast_bus();
    if (awaited || from_chooser >= 0) return;
    if (!bus) return without_portal();
    static bool listens;
    bloodcast_portal_listen(&listens, portal_said);
    static unsigned last;
    char *name = bloodcast_format("bloodcast_file%u", ++last);
    awaited = bloodcast_portal_request(name);
    // On X11 the portal puts its window over ours.
    char *parent = NULL;
    for (Window **w = bloodcast_windows(); *w; w++) if ((*w)->focused && (*w)->on.window) parent = bloodcast_format("x11:%x", (unsigned)(*w)->on.window);
    const char *title = "Choose a File from Raycast", *over = parent ?: "";
    DBusMessage *call = dbus_message_new_method_call("org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop", "org.freedesktop.portal.FileChooser", "OpenFile");
    DBusMessageIter all, list;
    dbus_message_iter_init_append(call, &all);
    dbus_message_iter_append_basic(&all, DBUS_TYPE_STRING, &over);
    dbus_message_iter_append_basic(&all, DBUS_TYPE_STRING, &title);
    dbus_message_iter_open_container(&all, DBUS_TYPE_ARRAY, "{sv}", &list);
    bloodcast_add_option(&list, "handle_token", DBUS_TYPE_STRING, &name);
    add_filters(&list, "*.json");
    dbus_message_iter_close_container(&all, &list);
    bloodcast_ask(bus, call, 10000, portal_answered, NULL);
    free(name), free(parent);
}
