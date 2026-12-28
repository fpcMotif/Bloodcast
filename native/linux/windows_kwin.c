// Windows on KDE with Wayland. Only its window manager can move them, but it runs small scripts that others give it over
// D-Bus. Each one here does its work and sends one line of text back.
#include "windows.h"
#include <time.h>
#include <unistd.h>

#define WAIT_MS 1000
#define KWIN "org.kde.KWin"

// Its own connection, because the answer has to be waited for.
static DBusConnection *bus(void) {
    static DBusConnection *c;
    static bool tried;
    if (!tried) {
        tried = true;
        c = dbus_bus_get_private(DBUS_BUS_SESSION, NULL);
        if (c) dbus_connection_set_exit_on_disconnect(c, FALSE);
    }
    return c && dbus_connection_get_is_connected(c) ? c : NULL;
}

bool bloodcast_is_kwin(void) { return getenv("WAYLAND_DISPLAY") && bus() && dbus_bus_name_has_owner(bus(), KWIN, NULL); }

static DBusMessage *ask(const char *path, const char *interface, const char *method, int first, ...) {
    DBusMessage *m = dbus_message_new_method_call(KWIN, path, interface, method);
    if (!m) return NULL;
    va_list more;
    va_start(more, first);
    dbus_message_append_args_valist(m, first, more);
    va_end(more);
    DBusMessage *r = dbus_connection_send_with_reply_and_block(bus(), m, WAIT_MS, NULL);
    dbus_message_unref(m);
    return r;
}

static int64_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (int64_t)t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

// What every script starts with. The names changed with version 6. A window's number is made from its own long one.
static const char *const k_shared =
    "const six = typeof workspace.windowList === 'function';\n"
    "const all = six ? workspace.windowList() : workspace.clientList();\n"
    "const number = w => parseInt(String(w.internalId).replace(/[^0-9a-f]/gi, '').slice(0, 12), 16);\n"
    "const find = id => all.find(w => number(w) === id);\n"
    "const frame = w => { const g = w.frameGeometry; return [g.x, g.y, g.width, g.height].map(Math.round).join('\\t'); };\n"
    "const say = text => callDBus(ME, '/bloodcast', 'bloodcast.Answer', 'say', String(text));\n"
    "const line = text => String(text || '').replace(/[\\x00-\\x1f]/g, ' ');\n";

// Runs a script and returns what it said, to be freed, or NULL.
static char *run(const char *script) {
    static unsigned count;
    if (!bus()) return NULL;
    char path[300], name[60];
    const char *dir = getenv("XDG_RUNTIME_DIR"), *p = path, *n = name, *me = dbus_bus_get_unique_name(bus());
    snprintf(path, sizeof path, "%s/bloodcast-XXXXXX", dir && *dir ? dir : "/tmp");
    snprintf(name, sizeof name, "bloodcast-%d-%u", (int)getpid(), ++count);
    int fd = mkstemp(path);
    FILE *f = fd >= 0 ? fdopen(fd, "w") : NULL;
    if (!f) return NULL;
    fprintf(f, "const ME = '%s';\n%s%s", me, k_shared, script);
    char *out = NULL;
    dbus_int32_t id = -1;
    DBusMessage *r = !fclose(f) ? ask("/Scripting", "org.kde.kwin.Scripting", "loadScript", DBUS_TYPE_STRING, &p, DBUS_TYPE_STRING, &n, DBUS_TYPE_INVALID) : NULL;
    if (r) dbus_message_get_args(r, NULL, DBUS_TYPE_INT32, &id, DBUS_TYPE_INVALID);
    if (r) dbus_message_unref(r);
    if (id >= 0) {
        // It is started without waiting, since its text can come before the answer to this.
        static const char *const places[] = {"/Scripting/Script%d", "/%d"};
        for (int i = 0; i < 2; i++) {
            char at[40];
            snprintf(at, sizeof at, places[i], id);
            DBusMessage *m = dbus_message_new_method_call(KWIN, at, "org.kde.kwin.Script", "run");
            if (!m) continue;
            dbus_message_set_no_reply(m, TRUE);
            dbus_connection_send(bus(), m, NULL);
            dbus_message_unref(m);
        }
        for (int64_t end = now_ms() + WAIT_MS; !out && now_ms() < end;) {
            DBusMessage *m = dbus_connection_pop_message(bus());
            if (!m) { if (!dbus_connection_read_write(bus(), 50)) break; continue; }
            const char *said = NULL;
            if (dbus_message_is_method_call(m, "bloodcast.Answer", "say") && dbus_message_get_args(m, NULL, DBUS_TYPE_STRING, &said, DBUS_TYPE_INVALID)) {
                out = strdup(said);
                DBusMessage *thanks = dbus_message_new_method_return(m);
                if (thanks) { dbus_connection_send(bus(), thanks, NULL); dbus_message_unref(thanks); }
            }
            dbus_message_unref(m);
        }
    }
    if ((r = ask("/Scripting", "org.kde.kwin.Scripting", "unloadScript", DBUS_TYPE_STRING, &n, DBUS_TYPE_INVALID))) dbus_message_unref(r);
    unlink(path);
    return out;
}

// One line for each display and each window, from the top one down. The first letter says which.
static const char *const k_look =
    "let out = '';\n"
    "const area = KWin.MaximizeArea;\n"
    "if (six) for (const s of workspace.screens) { const g = workspace.clientArea(area, s, workspace.currentDesktop); out += ['r', g.x, g.y, g.width, g.height].join('\\t') + '\\n'; }\n"
    "else for (let i = 0; i < workspace.numScreens; i++) { const g = workspace.clientArea(area, i, workspace.currentDesktop); out += ['r', g.x, g.y, g.width, g.height].join('\\t') + '\\n'; }\n"
    "const active = six ? workspace.activeWindow : workspace.activeClient;\n"
    "const here = w => six ? w.onAllDesktops || w.desktops.includes(workspace.currentDesktop) : w.desktop === -1 || w.desktop === workspace.currentDesktop;\n"
    "const list = all.filter(w => (w.normalWindow || w.dialog) && !w.skipTaskbar && w.pid !== PID);\n"
    "list.sort((a, b) => (b === active) - (a === active) || b.stackingOrder - a.stackingOrder);\n"
    "for (const w of list) out += ['w', number(w), frame(w), w.resizeable ? 0 : 1, w.fullScreen ? 1 : 0, w.minimized ? 1 : 0, here(w) ? 0 : 1, line(w.desktopFileName || w.resourceClass), line(w.caption)].join('\\t') + '\\n';\n"
    "say(out);\n";

static size_t look(struct window *windows, size_t most, struct box *rooms, size_t *room_count) {
    char script[3000];
    snprintf(script, sizeof script, "const PID = %d;\n%s", (int)getpid(), k_look);
    char *told = run(script), *rest = told;
    size_t count = 0, n = 0;
    for (char *l; (l = strsep(&rest, "\n"));) {
        long long v[9];
        int at = 0;
        if (*l == 'r' && n < *room_count) {
            double r[4];
            if (sscanf(l + 1, "%lf %lf %lf %lf", &r[0], &r[1], &r[2], &r[3]) == 4) rooms[n++] = (struct box){(int64_t)r[0], (int64_t)r[1], (int64_t)r[2], (int64_t)r[3]};
        } else if (*l == 'w' && count < most && sscanf(l + 1, "%lld %lld %lld %lld %lld %lld %lld %lld %lld%n", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7], &v[8], &at) == 9 && l[1 + at] == '\t') {
            struct window *w = &windows[count++];
            *w = (struct window){.id = (uint64_t)v[0], .at = {v[1], v[2], v[3], v[4]}, .fixed = v[5], .full = v[6], .small = v[7], .away = v[8]};
            char *more = l + 2 + at, *app = strsep(&more, "\t");
            snprintf(w->app, sizeof w->app, "%s", app);
            snprintf(w->title, sizeof w->title, "%s", more ? more : "");
        }
    }
    *room_count = n;
    free(told);
    return count;
}

static bool read_box(char *told, struct box *out) {
    long long v[4];
    bool ok = told && sscanf(told, "%lld %lld %lld %lld", &v[0], &v[1], &v[2], &v[3]) == 4;
    free(told);
    if (ok) *out = (struct box){v[0], v[1], v[2], v[3]};
    return ok;
}

static bool same(struct box a, struct box b) { return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; }

// A program draws itself in the new size first, and only then does its frame change. Waits for that, and puts it into `now`.
static bool settle(uint64_t id, struct box start, struct box goal, struct box *now) {
    char script[100];
    snprintf(script, sizeof script, "const w = find(%llu);\nsay(w ? frame(w) : '');\n", (unsigned long long)id);
    struct box last = start, next = start;
    for (int i = 0, still = 0; i < 12 && !same(next, goal) && still < (same(next, start) ? 8 : 2); i++) {
        nanosleep(&(struct timespec){0, 12000000}, NULL);
        if (!read_box(run(script), &next)) return false;
        still = same(next, last) ? still + 1 : 0;
        last = next;
    }
    *now = next;
    return true;
}

static bool move(uint64_t id, struct box *to) {
    char script[700];
    snprintf(script, sizeof script,
             "const w = find(%llu);\n"
             "if (!w || !w.moveable) say('');\n"
             "else {\n"
             "  w.setMaximize(false, false);\n"
             "  const g = w.frameGeometry, size = w.resizeable;\n"
             "  w.frameGeometry = {x: %lld, y: %lld, width: size ? %lld : g.width, height: size ? %lld : g.height};\n"
             "  say(frame(w));\n"
             "}\n", (unsigned long long)id, (long long)to->x, (long long)to->y, (long long)to->w, (long long)to->h);
    struct box now;
    return read_box(run(script), &now) && settle(id, now, *to, to);
}

static bool act(uint64_t id, enum act what) {
    static const char *const does[] = {
        [ACT_RAISE] = "w.minimized = false; if (six) workspace.activeWindow = w; else workspace.activeClient = w;",
        [ACT_CLOSE] = "w.closeWindow();",
        [ACT_MINIMIZE] = "w.minimized = true;",
        [ACT_SHOW] = "w.minimized = false;",
        [ACT_FULL] = "w.fullScreen = !w.fullScreen;",
    };
    if (what == ACT_BACK) return false;
    char script[400];
    if (what == ACT_MAXIMIZE) {
        struct box now;
        snprintf(script, sizeof script, "const w = find(%llu);\nif (w && w.maximizable) { say(frame(w)); w.setMaximize(true, true); } else say('');\n", (unsigned long long)id);
        return read_box(run(script), &now) && settle(id, now, (struct box){0}, &now);
    }
    if (what == ACT_DESKTOP) strcpy(script, "workspace.slotToggleShowDesktop();\nsay(1);\n");
    else snprintf(script, sizeof script, "const w = find(%llu);\nif (w) { %s }\nsay(w ? 1 : 0);\n", (unsigned long long)id, does[what]);
    char *told = run(script);
    bool ok = told && *told == '1';
    free(told);
    return ok;
}

const struct desktop bloodcast_on_kwin = {1 | 2 | 8 | 16 | 32, look, move, act};
