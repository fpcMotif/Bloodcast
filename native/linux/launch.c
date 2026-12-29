// Starting apps and commands, and telling of those that went wrong.
#include "desktop.h"
#include "window.h"
#include "wayland-protocols.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;

// --- Runs. A run is named by its number.

#define MAX_FAILURES 16
static uint64_t failures[MAX_FAILURES];
static size_t failure_count;
static uint64_t runs;
static int under_way;

typedef struct { uint64_t number, from; pid_t pid; int fd, kept; bool is_app; } Run;

bool bloodcast_runs_under_way(void) { return under_way > 0; }

static void note_failure(uint64_t run, int code) {
    if (failure_count < MAX_FAILURES) failures[failure_count++] = run * 256 + (uint64_t)(code & 255);
    bloodcast_wake_loop();
}

// The next run that went wrong, as its number * 256 + exit code, or 0.
uint64_t bloodcast_run_failure(void) {
    if (!failure_count) return 0;
    uint64_t first = failures[0];
    memmove(failures, failures + 1, --failure_count * sizeof *failures);
    return first;
}

// What runs printed that have ended, until Bloodcast takes it.
typedef struct Printed { struct Printed *next; uint64_t run; int code; bool told; size_t len; char *text; } Printed;
static Printed *printed;
// The most bytes that are kept of one.
#define MOST_PRINTED 262144

// Keeps the start of what was written to the file `kept`, and closes it.
static void note_printed(uint64_t run, int code, int kept) {
    Printed *p = calloc(1, sizeof *p), **last = &printed;
    char *text = p ? malloc(MOST_PRINTED) : NULL;
    ssize_t n = text ? pread(kept, text, MOST_PRINTED, 0) : 0;
    close(kept);
    if (!text) return free(p);
    *p = (Printed){ .run = run, .code = code, .len = n > 0 ? (size_t)n : 0 };
    p->text = realloc(text, p->len + 1) ?: text;
    while (*last) last = &(*last)->next;
    *last = p;
    bloodcast_wake_loop();
}

// The next run that ended whose output was kept, with its exit code, or 0.
uint64_t bloodcast_run_over(void) {
    Printed *p = printed;
    while (p && p->told) p = p->next;
    if (!p) return 0;
    p->told = true;
    return p->run * 256 + (uint64_t)(p->code & 255);
}

// Writes what `run` printed, once. Returns how many bytes that is.
uint64_t bloodcast_run_text(uint64_t run, uint8_t *out, size_t cap) {
    for (Printed **at = &printed, *p; (p = *at); at = &p->next) {
        if (p->run != run) continue;
        size_t n = p->len < cap ? p->len : cap;
        memcpy(out, p->text, n);
        *at = p->next;
        free(p->text), free(p);
        return n;
    }
    return 0;
}

static void ended(void *data) {
    Run *run = data;
    int status = 0;
    bloodcast_unwatch(run->fd);
    close(run->fd);
    if (waitpid(run->pid, &status, WNOHANG) == run->pid) {
        int code = WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status);
        // How an app fares later on is its own affair. One that gives up at once did not start.
        if (run->kept >= 0) note_printed(run->number, code, run->kept);
        else if (code && (!run->is_app || bloodcast_now_ns() - run->from < 3000000000ull)) note_failure(run->number, code);
    }
    if (!run->is_app) under_way--;
    free(run);
}

// Moves the child into a scope of its own, as the desktops do with what they start. It then outlives us even where
// we were started as a service, and does not count as our memory.
static void own_scope(pid_t pid, const char *unit) {
    DBusConnection *bus = bloodcast_bus();
    DBusMessage *call = bus ? dbus_message_new_method_call("org.freedesktop.systemd1", "/org/freedesktop/systemd1", "org.freedesktop.systemd1.Manager", "StartTransientUnit") : NULL;
    if (!call) return;
    Text name = {};
    bloodcast_add(&name, "app-bloodcast-");
    for (const char *c = unit && *unit ? unit : "command"; *c; c++) {
        if (isalnum((unsigned char)*c) || strchr("._:", *c)) bloodcast_add_bytes(&name, c, 1);
        else {
            char hex[8];
            snprintf(hex, sizeof hex, "\\x%02x", (unsigned char)*c);
            bloodcast_add(&name, hex);
        }
    }
    char tail[40];
    snprintf(tail, sizeof tail, "-%d.scope", (int)pid);
    bloodcast_add(&name, tail);
    const char *mode = "fail", *key = "PIDs", *collect = "CollectMode", *how = "inactive-or-failed";
    uint32_t id = (uint32_t)pid;
    DBusMessageIter all, props, prop, value, pids;
    dbus_message_iter_init_append(call, &all);
    dbus_message_iter_append_basic(&all, DBUS_TYPE_STRING, &name.data);
    dbus_message_iter_append_basic(&all, DBUS_TYPE_STRING, &mode);
    dbus_message_iter_open_container(&all, DBUS_TYPE_ARRAY, "(sv)", &props);
    dbus_message_iter_open_container(&props, DBUS_TYPE_STRUCT, NULL, &prop);
    dbus_message_iter_append_basic(&prop, DBUS_TYPE_STRING, &key);
    dbus_message_iter_open_container(&prop, DBUS_TYPE_VARIANT, "au", &value);
    dbus_message_iter_open_container(&value, DBUS_TYPE_ARRAY, "u", &pids);
    dbus_message_iter_append_basic(&pids, DBUS_TYPE_UINT32, &id);
    dbus_message_iter_close_container(&value, &pids);
    dbus_message_iter_close_container(&prop, &value);
    dbus_message_iter_close_container(&props, &prop);
    dbus_message_iter_open_container(&props, DBUS_TYPE_STRUCT, NULL, &prop);
    dbus_message_iter_append_basic(&prop, DBUS_TYPE_STRING, &collect);
    dbus_message_iter_open_container(&prop, DBUS_TYPE_VARIANT, "s", &value);
    dbus_message_iter_append_basic(&value, DBUS_TYPE_STRING, &how);
    dbus_message_iter_close_container(&prop, &value);
    dbus_message_iter_close_container(&props, &prop);
    dbus_message_iter_close_container(&all, &props);
    dbus_message_iter_open_container(&all, DBUS_TYPE_ARRAY, "(sa(sv))", &props);
    dbus_message_iter_close_container(&all, &props);
    bloodcast_ask(bus, call, 5000, NULL, NULL);
    free(name.data);
}

// --- Leave to come to the front

static void token_came(void *out, struct xdg_activation_token_v1 *token, const char *text) {
    (void)token;
    *(char **)out = strdup(text);
}
static const struct xdg_activation_token_v1_listener token_events = { token_came };

// A word that lets the app we start take the keyboard, to free, or NULL. The desktop gives it only to who has it.
char *bloodcast_front_token(const char *app) {
    if (bloodcast_wl_places()) {
        static struct xdg_activation_v1 *activation;
        if (!activation) activation = bloodcast_wl_bind(&xdg_activation_v1_interface, 1);
        if (!activation) return NULL;
        char *out = NULL;
        struct xdg_activation_token_v1 *token = xdg_activation_v1_get_activation_token(activation);
        xdg_activation_token_v1_add_listener(token, &token_events, &out);
        if (bloodcast_wl_seat()) xdg_activation_token_v1_set_serial(token, bloodcast_wl_serial(), bloodcast_wl_seat());
        struct wl_surface *surface = bloodcast_wl_surface();
        if (surface) xdg_activation_token_v1_set_surface(token, surface);
        if (app) xdg_activation_token_v1_set_app_id(token, app);
        xdg_activation_token_v1_commit(token);
        wl_display_roundtrip(bloodcast_wl());
        xdg_activation_token_v1_destroy(token);
        return out;
    }
    if (!bloodcast_x()) return NULL;
    static unsigned count;
    return bloodcast_format("bloodcast-%d-%u-%s_TIME%u", (int)getpid(), ++count, app ? app : "app", bloodcast_x_time());
}

// --- Processes

static bool ours(const char *entry) {
    static const char *const names[] = { "BLOODCAST_", "XDG_ACTIVATION_TOKEN=", "DESKTOP_STARTUP_ID=", "GIO_LAUNCHED_", "INVOCATION_ID=", "JOURNAL_STREAM=", "SYSTEMD_EXEC_PID=", "MANAGERPID=", "NOTIFY_SOCKET=" };
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) if (!strncmp(entry, names[i], strlen(names[i]))) return true;
    return false;
}

// A file without a name for what a command prints. Unlike a pipe it never fills up, and nobody waits for something that
// the command left running.
static int unnamed_file(void) {
    int fd = open(bloodcast_cache_home(), O_TMPFILE | O_RDWR | O_CLOEXEC, 0600);
    return fd < 0 ? memfd_create("printed", MFD_CLOEXEC) : fd;
}

// With `keep` 1 its output is kept for `bloodcast_run_text`, with 2 its error messages too.
static uint64_t spawn(char *const *argv, const char *folder, const char *unit, bool is_app, uint64_t keep) {
    int kept = keep ? unnamed_file() : -1;
    if (keep && kept < 0) return 0;
    char *token = is_app ? bloodcast_front_token(unit) : NULL;
    size_t n = 0;
    while (environ[n]) n++;
    char **env = calloc(n + 3, sizeof *env);
    char *words[2] = {};
    if (!env) abort();
    size_t k = 0;
    for (size_t i = 0; i < n; i++) if (!ours(environ[i])) env[k++] = environ[i];
    if (token) {
        env[k++] = words[0] = bloodcast_format("DESKTOP_STARTUP_ID=%s", token);
        if (bloodcast_wl_places()) env[k++] = words[1] = bloodcast_format("XDG_ACTIVATION_TOKEN=%s", token);
    }

    posix_spawnattr_t how;
    posix_spawn_file_actions_t files;
    sigset_t none, usual;
    sigemptyset(&none);
    sigfillset(&usual);
    posix_spawnattr_init(&how);
    posix_spawnattr_setflags(&how, POSIX_SPAWN_SETSID | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
    posix_spawnattr_setsigmask(&how, &none);
    posix_spawnattr_setsigdefault(&how, &usual);
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_addopen(&files, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    if (keep) posix_spawn_file_actions_adddup2(&files, kept, STDOUT_FILENO);
    else posix_spawn_file_actions_addopen(&files, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    if (keep == 2) posix_spawn_file_actions_adddup2(&files, kept, STDERR_FILENO);
    else posix_spawn_file_actions_addopen(&files, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addchdir_np(&files, folder && access(folder, X_OK) == 0 ? folder : bloodcast_home());
    pid_t pid = 0;
    int bad = posix_spawnp(&pid, argv[0], &files, &how, argv, env);
    posix_spawn_file_actions_destroy(&files);
    posix_spawnattr_destroy(&how);
    free(env);
    free(words[0]);
    free(words[1]);
    free(token);
    if (bad) {
        if (kept >= 0) close(kept);
        return 0;
    }
    own_scope(pid, unit);

    Run *run = malloc(sizeof *run);
    int fd = (int)syscall(SYS_pidfd_open, pid, 0);
    uint64_t number = ++runs;
    if (run && fd >= 0) {
        *run = (Run){ number, bloodcast_now_ns(), pid, fd, kept, is_app };
        if (!is_app) under_way++;
        fcntl(fd, F_SETFD, FD_CLOEXEC);
        bloodcast_watch(fd, ended, run);
    } else {
        free(run);
        if (fd >= 0) close(fd);
        if (kept >= 0) close(kept);
    }
    return number;
}

// After Bloodcast has begun anew in its own place, what the one before it started is still its child, and would stay
// around as a dead one.
void bloodcast_adopt(void) {
    char *list = bloodcast_read_file("/proc/thread-self/children", NULL), *rest = list;
    for (char *one; list && (one = strsep(&rest, " "));) {
        pid_t pid = (pid_t)atoi(one);
        int fd = pid > 0 ? (int)syscall(SYS_pidfd_open, pid, 0) : -1;
        Run *run = fd >= 0 ? malloc(sizeof *run) : NULL;
        if (!run) continue;
        *run = (Run){ 0, 0, pid, fd, -1, true };
        fcntl(fd, F_SETFD, FD_CLOEXEC);
        bloodcast_watch(fd, ended, run);
    }
    free(list);
}

// --- Exec lines

typedef struct { char *words[128]; size_t n; } Words;

static void add_word(Words *w, char *word) {
    if (word && w->n < 127) w->words[w->n++] = word;
    else free(word);
}

static void free_words(Words *w) {
    for (size_t i = 0; i < w->n; i++) free(w->words[i]);
}

bool bloodcast_in_path(const char *name) {
    const char *path = getenv("PATH");
    if (strchr(name, '/')) return access(name, X_OK) == 0;
    char *copy = strdup(path ? path : "/usr/local/bin:/usr/bin:/bin"), *rest = copy;
    bool found = false;
    for (char *dir; !found && (dir = strsep(&rest, ":"));) {
        char *full = bloodcast_format("%s/%s", *dir ? dir : ".", name);
        found = access(full, X_OK) == 0;
        free(full);
    }
    free(copy);
    return found;
}

char *bloodcast_uri_of(const char *path) {
    Text t = {};
    bloodcast_add(&t, "file://");
    for (const unsigned char *c = (const unsigned char *)path; *c; c++) {
        char hex[4];
        if (isalnum(*c) || strchr("/-_.~!$&'()*+,;=:@", *c)) bloodcast_add_bytes(&t, c, 1);
        else {
            snprintf(hex, sizeof hex, "%%%02X", *c);
            bloodcast_add(&t, hex);
        }
    }
    return t.data;
}

// Takes an Exec line apart and puts what is to be opened in its place.
static void take_apart(Words *out, const char *line, const char *what, const char *text, const char *file) {
    bool link = what && what[0] != '/', put = false;
    for (const char *at = line; *at;) {
        while (*at == ' ' || *at == '\t') at++;
        if (!*at) break;
        Text word = {};
        bloodcast_add(&word, "");
        bool quoted = false, only_field = false, drop = false;
        for (; *at && (quoted || (*at != ' ' && *at != '\t')); at++) {
            if (*at == '"') quoted = !quoted;
            else if (*at == '\\' && quoted && at[1]) bloodcast_add_bytes(&word, ++at, 1);
            else if (*at == '%' && at[1]) {
                char code = *++at;
                char *value = NULL;
                switch (code) {
                    case '%': bloodcast_add(&word, "%"); break;
                    case 'u': case 'U':
                        value = !what ? NULL : link ? strdup(what) : bloodcast_uri_of(what);
                        only_field = true;
                        put = true;
                        break;
                    case 'f': case 'F':
                        value = what ? strdup(what) : NULL;
                        only_field = true;
                        put = true;
                        break;
                    case 'c': value = bloodcast_entry(text, "Desktop Entry", "Name", true); break;
                    case 'k': value = strdup(file); break;
                    case 'i': {
                        char *icon = bloodcast_entry(text, "Desktop Entry", "Icon", false);
                        if (icon && *icon) {
                            add_word(out, strdup("--icon"));
                            value = icon;
                        } else free(icon);
                        only_field = true;
                        break;
                    }
                    default: drop = true;
                }
                if (value) bloodcast_add(&word, value);
                free(value);
            } else bloodcast_add_bytes(&word, at, 1);
        }
        // A field with nothing to fill it leaves no empty word behind.
        if (word.len || !(only_field || drop)) add_word(out, word.data);
        else free(word.data);
    }
    if (what && !put) add_word(out, strdup(what));
}

// A program for the terminal, with a terminal around it.
static void add_terminal(Words *out) {
    static const struct { const char *name, *flag; } known[] = {
        { "xdg-terminal-exec", NULL }, { "ptyxis", "--" }, { "kgx", "--" }, { "gnome-terminal", "--" }, { "konsole", "-e" }, { "cosmic-term", "--" }, { "ghostty", "-e" }, { "kitty", NULL },
        { "foot", NULL }, { "alacritty", "-e" }, { "wezterm", "start" }, { "xfce4-terminal", "-x" }, { "mate-terminal", "-x" }, { "tilix", "-e" }, { "xterm", "-e" },
    };
    const char *own = getenv("TERMINAL");
    if (own && *own && bloodcast_in_path(own)) {
        add_word(out, strdup(own));
        for (size_t i = 0; i < sizeof known / sizeof *known; i++) if (!strcmp(own, known[i].name) && known[i].flag) add_word(out, strdup(known[i].flag));
        return;
    }
    for (size_t i = 0; i < sizeof known / sizeof *known; i++) {
        if (!bloodcast_in_path(known[i].name)) continue;
        add_word(out, strdup(known[i].name));
        if (known[i].flag) add_word(out, strdup(known[i].flag));
        return;
    }
}

// Has an app that only lives on the bus open itself.
static uint64_t launch_on_bus(const char *id, const char *what) {
    DBusConnection *bus = bloodcast_bus();
    char *path = bloodcast_format("/%s", id);
    for (char *c = path; *c; c++) *c = *c == '.' ? '/' : *c == '-' ? '_' : *c;
    DBusMessage *call = bus ? dbus_message_new_method_call(id, path, "org.freedesktop.Application", what ? "Open" : "Activate") : NULL;
    free(path);
    if (!call) return 0;
    DBusMessageIter all, list, data;
    dbus_message_iter_init_append(call, &all);
    if (what) {
        char *uri = what[0] == '/' ? bloodcast_uri_of(what) : strdup(what);
        dbus_message_iter_open_container(&all, DBUS_TYPE_ARRAY, "s", &list);
        dbus_message_iter_append_basic(&list, DBUS_TYPE_STRING, &uri);
        dbus_message_iter_close_container(&all, &list);
        free(uri);
    }
    char *token = bloodcast_front_token(id);
    dbus_message_iter_open_container(&all, DBUS_TYPE_ARRAY, "{sv}", &data);
    static const char *const keys[] = { "desktop-startup-id", "activation-token" };
    for (int i = 0; token && i < 2; i++) {
        DBusMessageIter pair, value;
        dbus_message_iter_open_container(&data, DBUS_TYPE_DICT_ENTRY, NULL, &pair);
        dbus_message_iter_append_basic(&pair, DBUS_TYPE_STRING, &keys[i]);
        dbus_message_iter_open_container(&pair, DBUS_TYPE_VARIANT, "s", &value);
        dbus_message_iter_append_basic(&value, DBUS_TYPE_STRING, &token);
        dbus_message_iter_close_container(&pair, &value);
        dbus_message_iter_close_container(&data, &pair);
    }
    dbus_message_iter_close_container(&all, &data);
    free(token);
    bloodcast_ask(bus, call, 25000, NULL, NULL);
    return ++runs;
}

uint64_t bloodcast_launch(const char *desktop_file, const char *what, const char *action) {
    char *text = bloodcast_read_file(desktop_file, NULL);
    if (!text) return 0;
    char *group = action ? bloodcast_format("Desktop Action %s", action) : strdup("Desktop Entry");
    char *line = bloodcast_entry(text, group, "Exec", false), *folder = bloodcast_entry(text, "Desktop Entry", "Path", false);
    char *terminal = bloodcast_entry(text, "Desktop Entry", "Terminal", false), *on_bus = bloodcast_entry(text, "Desktop Entry", "DBusActivatable", false);
    const char *name = strrchr(desktop_file, '/');
    char *id = strdup(name ? name + 1 : desktop_file);
    char *ending = strstr(id, ".desktop");
    if (ending) *ending = 0;
    uint64_t run = 0;
    if (line && *line) {
        Words words = {};
        if (terminal && !strcmp(terminal, "true")) add_terminal(&words);
        take_apart(&words, line, what, text, desktop_file);
        if (words.n) run = spawn(words.words, folder, id, true, 0);
        free_words(&words);
    } else if (on_bus && !strcmp(on_bus, "true")) run = launch_on_bus(id, what);
    free(text);
    free(group);
    free(line);
    free(folder);
    free(terminal);
    free(on_bus);
    free(id);
    return run;
}

// --- What Blood asks for

static bool is_desktop_file(const char *path) {
    size_t len = strlen(path);
    return path[0] == '/' && len > 8 && !strcmp(path + len - 8, ".desktop");
}

static uint64_t open_with_usual(const char *kind, const char *what) {
    char *apps[1];
    uint64_t run = 0;
    if (bloodcast_apps_for(kind, apps, 1)) {
        run = bloodcast_launch(apps[0], what, NULL);
        free(apps[0]);
    }
    if (!run && bloodcast_in_path("xdg-open")) run = spawn((char *[]){ "xdg-open", (char *)what, NULL }, NULL, "xdg-open", true, 0);
    return run;
}

// Opens a file, folder or app when `what` is an absolute path, else a link, and `as_text` in the user's text editor.
// Returns a run number at once, or 0 when the file is gone or no app takes such links. An app's path may go on with
// "#" and the name of one of its actions.
uint64_t bloodcast_open(uint64_t as_text, const uint8_t *bytes, size_t len) {
    char *what = bloodcast_text_of(bytes, len);
    uint64_t run = 0;
    if (what && what[0] == '/') {
        char *action = access(what, F_OK) ? strrchr(what, '#') : NULL;
        if (action) *action++ = 0;
        if (access(what, F_OK) == 0) {
            if (as_text) run = open_with_usual("text/plain", what);
            else if (is_desktop_file(what)) run = bloodcast_launch(what, NULL, action);
            else run = open_with_usual(bloodcast_kind_of(what), what);
        }
    } else if (what && *what) {
        size_t scheme = strcspn(what, ":");
        if (what[scheme] && scheme < 60) {
            char *kind = bloodcast_format("x-scheme-handler/%.*s", (int)scheme, what);
            for (char *c = kind; *c; c++) *c = (char)tolower(*c);
            char *apps[1];
            if (bloodcast_apps_for(kind, apps, 1)) {
                run = bloodcast_launch(apps[0], what, NULL);
                free(apps[0]);
            }
            free(kind);
        }
    }
    free(what);
    return run;
}

uint64_t bloodcast_open_with(const uint8_t *path, size_t len, const uint8_t *app, size_t app_len) {
    char *file = bloodcast_text_of(path, len), *with = bloodcast_text_of(app, app_len);
    uint64_t ok = file && with && access(file, F_OK) == 0 && bloodcast_launch(with, file, NULL) ? 1 : 0;
    free(file);
    free(with);
    return ok;
}

static void not_revealed(DBusMessage *answer, void *data) {
    char *path = data;
    if (!answer) {
        // No file manager listens there, so at least the folder opens.
        char *slash = strrchr(path, '/');
        if (slash && slash != path) *slash = 0;
        open_with_usual("inode/directory", path);
    }
    free(path);
}

// Shows a file in the file manager. Returns 0 when it is gone.
uint64_t bloodcast_reveal(const uint8_t *bytes, size_t len) {
    char *path = bloodcast_text_of(bytes, len);
    if (!path || access(path, F_OK)) {
        free(path);
        return 0;
    }
    DBusMessage *call = dbus_message_new_method_call("org.freedesktop.FileManager1", "/org/freedesktop/FileManager1", "org.freedesktop.FileManager1", "ShowItems");
    char *uri = bloodcast_uri_of(path), *token = bloodcast_front_token("files");
    const char *mark = token ? token : "", **list = (const char **)&uri;
    dbus_message_append_args(call, DBUS_TYPE_ARRAY, DBUS_TYPE_STRING, &list, 1, DBUS_TYPE_STRING, &mark, DBUS_TYPE_INVALID);
    bloodcast_ask(bloodcast_bus(), call, 10000, not_revealed, path);
    free(uri);
    free(token);
    return 1;
}

// Runs `command` in the user's shell as if they had logged in, so that it finds their programs. What it prints
// goes nowhere, or is kept for `bloodcast_run_text`: with `keep` 1 its output, with 2 its error messages too. Returns its
// run number, or 0 when it did not start. Linux has no rights of our own a command could use, so `own_rights` changes
// nothing.
uint64_t bloodcast_run(uint64_t own_rights, uint64_t keep, const uint8_t *command, size_t len) {
    (void)own_rights;
    if (!len || memchr(command, 0, len)) return 0;
    char *text = bloodcast_text_of(command, len);
    const char *shell = getenv("SHELL"), *name = shell ? strrchr(shell, '/') : NULL;
    // Others don't take these flags, or have a language of their own.
    if (!name || access(shell, X_OK) || (strcmp(name, "/bash") && strcmp(name, "/zsh") && strcmp(name, "/dash") && strcmp(name, "/ksh"))) shell = access("/bin/bash", X_OK) == 0 ? "/bin/bash" : "/bin/sh";
    uint64_t run = spawn((char *[]){ (char *)shell, "-lc", text, NULL }, NULL, "command", false, keep);
    free(text);
    return run;
}
