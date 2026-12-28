// Windows on Sway, i3 and Hyprland. All three take commands over a socket and answer in JSON. They arrange windows side
// by side themselves, so one has to float before it can be moved, and Restore gives it back to them.
#include "windows.h"
#include <errno.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#define WAIT_MS 500
#define MOST_BYTES (8u << 20)

// JSON is read in place. A value is a pointer to its first letter, and NULL stands for one that is not there.
static const char *space(const char *p) { while (*p && strchr(" \t\r\n,:", *p)) p++; return p; }

static const char *skip(const char *p) {
    int depth = 0;
    do {
        p = space(p);
        if (!*p) return p;
        if (*p == '"') {
            for (p++; *p && *p != '"'; p++) if (*p == '\\' && p[1]) p++;
            if (*p) p++;
        } else if (*p == '{' || *p == '[') { depth++; p++; }
        else if (*p == '}' || *p == ']') { depth--; p++; }
        else while (*p && !strchr(" \t\r\n,:{}[]", *p)) p++;
    } while (depth > 0);
    return p;
}

static const char *get(const char *p, const char *key) {
    if (!p || *p != '{') return NULL;
    size_t n = strlen(key);
    for (p = space(p + 1); *p == '"'; p = space(skip(p))) {
        const char *name = p + 1, *value = space(skip(p));
        if (!strncmp(name, key, n) && name[n] == '"') return *value && !!strncmp(value, "null", 4) ? value : NULL;
        p = value;
    }
    return NULL;
}

// The first value of a list, and the one after another.
static const char *first(const char *p) { return p && *p == '[' && *(p = space(p + 1)) != ']' && *p ? p : NULL; }
static const char *after(const char *p) { return *(p = space(skip(p))) != ']' && *p ? p : NULL; }

static int64_t number(const char *p) { return p ? (int64_t)strtod(p, NULL) : 0; }
static bool is_true(const char *p) { return p && (*p == 't' || (*p >= '1' && *p <= '9')); }

static void utf8(unsigned c, char **out, const char *end) {
    char b[4];
    size_t n = c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
    if (n == 1) b[0] = (char)c;
    else {
        for (size_t i = n; --i; c >>= 6) b[i] = (char)(0x80 | (c & 63));
        b[0] = (char)((0xF00 >> n & 0xFF) | c);
    }
    if ((size_t)(end - *out) > n) { memcpy(*out, b, n); *out += n; }
}

static void text(const char *p, char *out, size_t cap) {
    const char *end = out + cap;
    if (p && *p == '"') for (p++; *p && *p != '"'; p++) {
        if (*p != '\\' || !p[1]) { if (end - out > 1) *out++ = *p; continue; }
        unsigned c = 0, low = 0;
        if (*++p != 'u') { utf8(*p == 'n' || *p == 't' || *p == 'r' || *p == 'b' || *p == 'f' ? ' ' : (unsigned char)*p, &out, end); continue; }
        if (sscanf(p + 1, "%4x", &c) != 1) break;
        p += 4;
        if (c >= 0xD800 && c < 0xDC00 && p[1] == '\\' && p[2] == 'u' && sscanf(p + 3, "%4x", &low) == 1) { c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00); p += 6; }
        utf8(c, &out, end);
    }
    *out = 0;
}

static struct box box_of(const char *p) { return (struct box){number(get(p, "x")), number(get(p, "y")), number(get(p, "width")), number(get(p, "height"))}; }

static int call(const char *path) {
    struct sockaddr_un a = {.sun_family = AF_UNIX};
    int fd = strlen(path) < sizeof a.sun_path ? socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0) : -1;
    if (fd < 0) return -1;
    strcpy(a.sun_path, path);
    struct timeval most = {0, WAIT_MS * 1000};
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &most, sizeof most);
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &most, sizeof most);
    if (!connect(fd, (struct sockaddr *)&a, sizeof a)) return fd;
    close(fd);
    return -1;
}

static bool give(int fd, const void *what, size_t n) {
    for (const char *p = what; n;) {
        ssize_t did = send(fd, p, n, MSG_NOSIGNAL);
        if (did <= 0) { if (did < 0 && errno == EINTR) continue; return false; }
        p += did;
        n -= (size_t)did;
    }
    return true;
}

// Takes `n` bytes, or with 0 all until the other side is done. To be freed.
static char *take(int fd, size_t n) {
    size_t cap = n ? n : 65536, len = 0;
    char *out = cap <= MOST_BYTES ? malloc(cap + 1) : NULL;
    while (out && (!n || len < n)) {
        if (len == cap) {
            char *more = cap * 2 <= MOST_BYTES ? realloc(out, cap * 2 + 1) : NULL;
            if (!more) { free(out); return NULL; }
            out = more;
            cap *= 2;
        }
        ssize_t got = recv(fd, out + len, cap - len, 0);
        if (got < 0 && errno == EINTR) continue;
        if (got < 0 || (!got && n)) { free(out); return NULL; }
        if (!got) break;
        len += (size_t)got;
    }
    if (out) out[len] = 0;
    return out;
}

// Sway and i3.

static const char *sway_path(void) {
    static char path[200];
    const char *given = getenv("SWAYSOCK");
    if (given && *given) return given;
    if (getenv("WAYLAND_DISPLAY") || !bloodcast_x()) return NULL;
    if ((given = getenv("I3SOCK")) && *given) return given;
    char *told = bloodcast_x_property(bloodcast_x_root(), bloodcast_x_atom("I3_SOCKET_PATH"), XCB_GET_PROPERTY_TYPE_ANY, NULL);
    if (told) snprintf(path, sizeof path, "%s", told);
    free(told);
    return *path ? path : NULL;
}

enum { SWAY_COMMAND = 0, SWAY_WORKSPACES = 1, SWAY_TREE = 4 };

static char *sway(uint32_t type, const char *what) {
    const char *path = sway_path();
    int fd = path ? call(path) : -1;
    if (fd < 0) return NULL;
    struct { char magic[6]; uint32_t len, type; } __attribute__((packed)) head = {"i3-ipc", (uint32_t)strlen(what), type}, *got = NULL;
    memcpy(head.magic, "i3-ipc", 6);
    char *out = NULL;
    if (give(fd, &head, sizeof head) && give(fd, what, head.len) && (got = (void *)take(fd, sizeof head)) && got->len) out = take(fd, got->len);
    free(got);
    close(fd);
    return out;
}

bool bloodcast_is_sway(void) {
    const char *path = sway_path();
    int fd = path ? call(path) : -1;
    if (fd >= 0) close(fd);
    return fd >= 0;
}

struct walk { struct window *out; size_t count, most; const char *shown; uint64_t want; bool away, small, full, found, ours; };

static bool is_shown(const char *workspaces, const char *name) {
    char want[200], have[200];
    text(name, want, sizeof want);
    for (const char *w = first(workspaces); w; w = after(w)) {
        if (!is_true(get(w, "visible"))) continue;
        text(get(w, "name"), have, sizeof have);
        if (!strcmp(want, have)) return true;
    }
    return false;
}

static struct box sway_box(const char *node) {
    struct box b = box_of(get(node, "rect"));
    // Sway counts the title bar by itself. In i3 it is a part of the window.
    int64_t bar = box_of(get(node, "deco_rect")).h;
    if (box_of(get(node, "window_rect")).y >= bar) bar = 0;
    return (struct box){b.x, b.y - bar, b.w, b.h + bar};
}

// Goes through the tree, the part used last first. Stops at the window it looks for, if any.
static void walk(const char *node, struct walk *k) {
    char type[20], app[200];
    text(get(node, "type"), type, sizeof type);
    if (!strcmp(type, "dockarea")) return;
    struct walk before = *k;
    if (!strcmp(type, "workspace")) {
        text(get(node, "name"), app, sizeof app);
        k->small = !strcmp(app, "__i3_scratch");
        k->away = !k->small && !is_shown(k->shown, get(node, "name"));
    }
    k->full |= number(get(node, "fullscreen_mode")) != 0 && strcmp(type, "workspace") && strcmp(type, "output");
    const char *about = get(node, "window_properties"), *wayland = get(node, "app_id");
    if ((wayland || get(node, "window")) && !first(get(node, "nodes"))) {
        struct window w = {.id = (uint64_t)number(get(node, "id")), .at = sway_box(node), .full = k->full, .small = k->small, .away = k->away};
        text(wayland ? wayland : get(about, "class"), w.app, sizeof w.app);
        text(get(node, "name"), w.title, sizeof w.title);
        if (w.id == k->want) {
            k->found = true;
            k->out[0] = w;
            for (const char *m = first(get(node, "marks")); m; m = after(m)) k->ours |= !strncmp(m, "\"_bloodcast", 11);
        } else if (!k->want && k->count < k->most && number(get(node, "pid")) != getpid()) k->out[k->count++] = w;
    }
    const char *parts[] = {get(node, "floating_nodes"), get(node, "nodes")};
    for (const char *f = first(get(node, "focus")); f && !k->found; f = after(f)) {
        for (int i = 0; i < 2; i++) for (const char *c = first(parts[i]); c; c = after(c)) if (number(get(c, "id")) == number(f)) walk(c, k);
    }
    k->small = before.small;
    k->away = before.away;
    k->full = before.full;
}

static size_t sway_look(struct window *windows, size_t most, struct box *rooms, size_t *room_count) {
    char *tree = sway(SWAY_TREE, ""), *spaces = sway(SWAY_WORKSPACES, "");
    struct walk k = {.out = windows, .most = most, .shown = spaces};
    size_t n = 0;
    for (const char *w = spaces ? first(spaces) : NULL; w && n < *room_count; w = after(w)) if (is_true(get(w, "visible"))) rooms[n++] = box_of(get(w, "rect"));
    *room_count = n;
    if (tree && spaces) walk(tree, &k);
    free(tree);
    free(spaces);
    return k.count;
}

static bool sway_find(uint64_t id, struct window *out, bool *ours) {
    char *tree = sway(SWAY_TREE, "");
    struct walk k = {.out = out, .want = id};
    if (tree) walk(tree, &k);
    free(tree);
    if (ours) *ours = k.ours;
    return k.found;
}

// Several commands go with commas. Says whether the last one worked.
static bool sway_do(uint64_t id, const char *what) {
    char line[300];
    snprintf(line, sizeof line, "[con_id=%llu] %s", (unsigned long long)id, what);
    char *told = sway(SWAY_COMMAND, line);
    bool ok = false;
    for (const char *c = told ? first(told) : NULL; c; c = after(c)) ok = is_true(get(c, "success"));
    free(told);
    return ok;
}

static bool sway_floats(uint64_t id) {
    char *tree = sway(SWAY_TREE, "");
    // In i3 the window is inside of a floating frame, in Sway it is one of the floating nodes itself.
    bool found = false;
    for (const char *p = tree; p && (p = strstr(p, "\"floating_nodes\"")) && !found; p++) {
        for (const char *c = first(space(skip(p))); c && !found; c = after(c)) {
            const char *in = first(get(c, "nodes"));
            found = (uint64_t)number(get(c, "id")) == id || (in && (uint64_t)number(get(in, "id")) == id);
        }
    }
    free(tree);
    return found;
}

static bool sway_move(uint64_t id, struct box *to) {
    struct box ask = *to;
    struct window now;
    bool floats = sway_floats(id);
    for (int again = 0; again < 2; again++) {
        char line[240];
        // All in one go. Otherwise the window hears of a size in between, and its late answer to that would win.
        snprintf(line, sizeof line, "%sresize set width %lld px height %lld px, move absolute position %lld px %lld px", floats || again ? "" : "mark --add _bloodcast, floating enable, ", (long long)ask.w, (long long)ask.h, (long long)ask.x, (long long)ask.y);
        if (!sway_do(id, line)) return false;
        for (int i = 0; i < 20; i++) {
            if (!sway_find(id, &now, NULL)) return false;
            if (now.at.w == to->w && now.at.h == to->h) break;
            nanosleep(&(struct timespec){0, 5000000}, NULL);
        }
        if (now.at.x == to->x && now.at.y == to->y && now.at.w == to->w && now.at.h == to->h) break;
        // i3 leaves the title bar out in some versions, and counts it in others.
        ask = (struct box){ask.x + to->x - now.at.x, ask.y + to->y - now.at.y, ask.w + to->w - now.at.w, ask.h + to->h - now.at.h};
        if (ask.w < 1 || ask.h < 1) break;
    }
    *to = now.at;
    return true;
}

static bool sway_act(uint64_t id, enum act what) {
    struct window w;
    bool ours = false;
    switch (what) {
    case ACT_RAISE: return sway_do(id, "focus");
    case ACT_CLOSE: return sway_do(id, "kill");
    case ACT_FULL: return sway_do(id, "fullscreen toggle");
    case ACT_BACK: return sway_find(id, &w, &ours) && ours && sway_do(id, "unmark _bloodcast") && sway_do(id, "floating disable");
    default: return false;
    }
}

const struct desktop bloodcast_on_sway = {1 | 2 | 16, sway_look, sway_move, sway_act};

// Hyprland.

static char *hyprland(const char *what) {
    char path[200];
    const char *run = getenv("XDG_RUNTIME_DIR"), *which = getenv("HYPRLAND_INSTANCE_SIGNATURE");
    if (!which || !*which) return NULL;
    snprintf(path, sizeof path, "%s/hypr/%s/.socket.sock", run ? run : "", which);
    int fd = call(path);
    if (fd < 0) return NULL;
    char *out = give(fd, what, strlen(what)) ? take(fd, 0) : NULL;
    close(fd);
    return out;
}

bool bloodcast_is_hyprland(void) {
    char *told = hyprland("j/monitors");
    bool ok = told && *told == '[';
    free(told);
    return ok;
}

// How far the border reaches out of a window.
static int64_t hypr_border(void) {
    char *told = hyprland("j/getoption general:border_size");
    int64_t n = told ? number(get(told, "int")) : 0;
    free(told);
    return n > 0 && n < 100 ? n : 0;
}

static bool hypr_ok(const char *line) {
    char *told = hyprland(line);
    bool ok = told && !strncmp(told, "ok", 2);
    free(told);
    return ok;
}

// Runs `old`, or `lua`, which is what the same command is called where the settings are written in Lua. Both have a place
// for the address of the window at the end.
static bool hypr_do(const char *old, const char *lua, uint64_t id) {
    char line[300];
    snprintf(line, sizeof line, "dispatch %saddress:0x%llx", old, (unsigned long long)id);
    if (hypr_ok(line)) return true;
    snprintf(line, sizeof line, "dispatch hl.dsp.%s = \"address:0x%llx\" })", lua, (unsigned long long)id);
    return hypr_ok(line);
}

static bool hypr_window(const char *c, int64_t border, struct window *w) {
    const char *at = first(get(c, "at")), *size = first(get(c, "size"));
    if (!at || !size || !is_true(get(c, "mapped"))) return false;
    *w = (struct window){.at = {number(at) - border, number(after(at)) - border, number(size) + border * 2, number(after(size)) + border * 2}};
    char address[30];
    text(get(c, "address"), address, sizeof address);
    w->id = strtoull(address, NULL, 16);
    // One is maximized with the gaps left. Older versions say true for both.
    const char *full = get(c, "fullscreen");
    w->full = full && (*full == 't' || number(full) > 1);
    text(get(c, "class"), w->app, sizeof w->app);
    text(get(c, "title"), w->title, sizeof w->title);
    return w->id != 0;
}

static size_t hypr_look(struct window *windows, size_t most, struct box *rooms, size_t *room_count) {
    char *all = hyprland("j/clients"), *screens = hyprland("j/monitors");
    int64_t shown[MAX_ROOMS * 2], used[MAX_WINDOWS];
    size_t n = 0, count = 0;
    for (const char *m = screens ? first(screens) : NULL; m && n < *room_count; m = after(m)) {
        double scale = get(m, "scale") ? strtod(get(m, "scale"), NULL) : 1;
        struct box b = box_of(m);
        if (scale <= 0) scale = 1;
        // The size is that of the display's own picture, before it is turned and scaled.
        if (number(get(m, "transform")) % 2) { int64_t w = b.w; b.w = b.h; b.h = w; }
        b.w = (int64_t)((double)b.w / scale + 0.5);
        b.h = (int64_t)((double)b.h / scale + 0.5);
        int64_t bar[4] = {0};
        const char *r = first(get(m, "reserved"));
        for (int i = 0; r && i < 4; i++, r = after(r)) bar[i] = number(r);
        shown[n * 2] = number(get(get(m, "activeWorkspace"), "id"));
        shown[n * 2 + 1] = number(get(get(m, "specialWorkspace"), "id"));
        rooms[n++] = (struct box){b.x + bar[0], b.y + bar[1], b.w - bar[0] - bar[2], b.h - bar[1] - bar[3]};
    }
    *room_count = n;
    int64_t border = hypr_border();
    for (const char *c = all ? first(all) : NULL; c && count < most; c = after(c)) {
        struct window w;
        if (!hypr_window(c, border, &w) || number(get(c, "pid")) == getpid()) continue;
        int64_t space = number(get(get(c, "workspace"), "id")), since = number(get(c, "focusHistoryID"));
        w.away = true;
        for (size_t i = 0; i < n * 2; i++) w.away &= !space || shown[i] != space;
        // The one used last has the lowest number.
        size_t i = count++;
        for (; i > 0 && used[i - 1] > since; i--) { windows[i] = windows[i - 1]; used[i] = used[i - 1]; }
        windows[i] = w;
        used[i] = since;
    }
    free(all);
    free(screens);
    return count;
}

// Its frame, whether it floats, and whether Bloodcast made it do so.
static bool hypr_find(uint64_t id, int64_t border, struct window *out, bool *floats, bool *ours) {
    char *all = hyprland("j/clients");
    bool found = false;
    for (const char *c = all ? first(all) : NULL; c && !found; c = after(c)) {
        if (!(found = hypr_window(c, border, out) && out->id == id)) continue;
        *floats = is_true(get(c, "floating"));
        *ours = false;
        // A star after the name says that the tag came from a rule.
        for (const char *t = first(get(c, "tags")); t; t = after(t)) *ours |= !strncmp(t, "\"bloodcast", 10);
    }
    free(all);
    return found;
}

static bool hypr_tag(uint64_t id, bool on) {
    return on ? hypr_do("tagwindow +bloodcast ", "window.tag({ tag = \"+bloodcast\", window", id) : hypr_do("tagwindow -bloodcast ", "window.tag({ tag = \"-bloodcast\", window", id);
}

static bool hypr_move(uint64_t id, struct box *to) {
    struct window now;
    bool floats = false, ours = false;
    int64_t border = hypr_border();
    if (!hypr_find(id, border, &now, &floats, &ours)) return false;
    if (!floats) {
        hypr_tag(id, true);
        if (!hypr_do("setfloating ", "window.float({ action = \"enable\", window", id)) return false;
    }
    char old[100], lua[100];
    long long w = to->w - border * 2, h = to->h - border * 2, x = to->x + border, y = to->y + border;
    snprintf(old, sizeof old, "resizewindowpixel exact %lld %lld,", w, h);
    snprintf(lua, sizeof lua, "window.resize({ x = %lld, y = %lld, window", w, h);
    if (!hypr_do(old, lua, id)) return false;
    snprintf(old, sizeof old, "movewindowpixel exact %lld %lld,", x, y);
    snprintf(lua, sizeof lua, "window.move({ x = %lld, y = %lld, window", x, y);
    if (!hypr_do(old, lua, id) || !hypr_find(id, border, &now, &floats, &ours)) return false;
    *to = now.at;
    return true;
}

static bool hypr_act(uint64_t id, enum act what) {
    struct window w;
    bool floats = false, ours = false;
    switch (what) {
    case ACT_RAISE: return hypr_do("focuswindow ", "focus({ window", id);
    case ACT_CLOSE: return hypr_do("closewindow ", "window.close({ window", id);
    // This one is for the window in use only, in the old way.
    case ACT_FULL: return hypr_do("focuswindow ", "focus({ window", id) && (hypr_ok("dispatch fullscreen 0") || hypr_do("fullscreen 0", "window.fullscreen({ mode = \"fullscreen\", window", id));
    case ACT_BACK: return hypr_find(id, 0, &w, &floats, &ours) && ours && hypr_tag(id, false) && hypr_do("settiled ", "window.float({ action = \"disable\", window", id);
    default: return false;
    }
}

const struct desktop bloodcast_on_hyprland = {1 | 2 | 16, hypr_look, hypr_move, hypr_act};
