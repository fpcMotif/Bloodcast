// Windows of other programs on Linux. What can be done with them is up to the desktop: this file finds out which one
// runs, and does what is the same on all.
#include "windows.h"
#include "window.h"

static size_t look_at_none(struct window *w, size_t most, struct box *rooms, size_t *n) { (void)w; (void)most; (void)rooms; *n = 0; return 0; }
static bool move_none(uint64_t id, struct box *to) { (void)id; (void)to; return false; }
static bool act_on_none(uint64_t id, enum act what) { (void)id; (void)what; return false; }
static const struct desktop k_none = {0, look_at_none, move_none, act_on_none};

static const struct desktop *desktop(void) {
    static const struct desktop *found;
    if (found) return found;
    if (bloodcast_is_hyprland()) found = &bloodcast_on_hyprland;
    else if (bloodcast_is_sway()) found = &bloodcast_on_sway;
    else if (bloodcast_is_kwin()) found = &bloodcast_on_kwin;
    else if (bloodcast_tops_told()) found = bloodcast_has_buttons() ? &bloodcast_on_wlr : &bloodcast_on_wlr_tiled;
    // GNOME on Wayland lets nobody else touch its windows. XWayland would only show some of them.
    else found = getenv("WAYLAND_DISPLAY") || !bloodcast_x() ? &k_none : &bloodcast_on_x11;
    return found;
}

// Nothing listens to other windows while none of ours is open.
static uint64_t done(uint64_t result) {
    if (!bloodcast_windows()[0]) bloodcast_tops_close();
    return result;
}

uint64_t bloodcast_window_powers(void) { return done(desktop()->powers) | (bloodcast_can_pick() ? 64 : 0); }

// The last look at the windows, the one to act on, and the list for the view.
static struct window *g_seen;
static size_t g_count;
static uint64_t g_front;
static char *g_listed;

static size_t look(struct box *rooms, size_t *room_count) {
    if (!g_seen) g_seen = calloc(MAX_WINDOWS, sizeof *g_seen);
    *room_count = MAX_ROOMS;
    g_count = g_seen ? desktop()->look(g_seen, MAX_WINDOWS, rooms, room_count) : 0;
    const struct window *front = NULL;
    for (size_t i = 0; i < g_count && !front; i++) if (!g_seen[i].small && !g_seen[i].away) front = &g_seen[i];
    g_front = front ? front->id : 0;
    return front ? (size_t)(front - g_seen) : g_count;
}

static void forget(void) {
    free(g_seen);
    g_seen = NULL;
    g_count = 0;
}

// Writes the window in front, then the usable part of each display. The first line is empty when there is no window.
uint64_t bloodcast_window_front(uint8_t *out, size_t cap) {
    struct box rooms[MAX_ROOMS];
    size_t n = 0, at = look(rooms, &n);
    char text[2048] = "";
    int len = 0;
    if (at < g_count) {
        const struct window *w = &g_seen[at];
        len = snprintf(text, sizeof text, "%llu\t%lld\t%lld\t%lld\t%lld\t%d\t%d", (unsigned long long)w->id, (long long)w->at.x, (long long)w->at.y, (long long)w->at.w, (long long)w->at.h, w->fixed, w->full);
    }
    for (size_t i = 0; i < n && len < (int)sizeof text - 100; i++) {
        len += snprintf(text + len, sizeof text - (size_t)len, "\n%lld\t%lld\t%lld\t%lld", (long long)rooms[i].x, (long long)rooms[i].y, (long long)rooms[i].w, (long long)rooms[i].h);
    }
    forget();
    return bloodcast_put_text(text, out, cap);
}

uint64_t bloodcast_window_move(uint64_t id, int64_t x, int64_t y, int64_t w, int64_t h, uint8_t *out, size_t cap) {
    struct box to = {x, y, w, h};
    if (!id || id != g_front || !desktop()->move(id, &to)) return 0;
    char text[100];
    snprintf(text, sizeof text, "%lld\t%lld\t%lld\t%lld", (long long)to.x, (long long)to.y, (long long)to.w, (long long)to.h);
    return bloodcast_put_text(text, out, cap);
}

// Minimizes the window in front (0), takes it into or out of full screen (1), gives it back to a desktop that arranges
// windows itself (2), or maximizes it the desktop's own way (3). Returns 0 when that can't be done.
uint64_t bloodcast_window_state(uint64_t id, uint64_t what) {
    static const enum act acts[] = {ACT_MINIMIZE, ACT_FULL, ACT_BACK, ACT_MAXIMIZE};
    return done(id && id == g_front && what < 4 && desktop()->act(id, acts[what]));
}

static int place_of(const struct window *w) { return w->small ? 3 : w->away ? 2 : w->id == g_front ? 1 : 0; }

// Lists the windows. Desktops answer within milliseconds, so this is done at once.
void bloodcast_windows_ask(void) {
    struct box rooms[MAX_ROOMS];
    size_t n = 0;
    look(rooms, &n);
    size_t cap = g_count * (sizeof(struct window) + 32 + 4096) + 2, len = 0;
    free(g_listed);
    g_listed = malloc(cap);
    if (!g_listed) return;
    g_listed[len++] = '\n';
    // The one the user came from goes after the others on screen, then those elsewhere, then the minimized ones.
    for (int place = 0; place < 4; place++) for (size_t i = 0; i < g_count; i++) {
        struct window *w = &g_seen[i];
        if (place_of(w) != place) continue;
        for (char *c = w->title; *c; c++) if ((unsigned char)*c < 32) *c = ' ';
        for (char *c = w->app; *c; c++) if ((unsigned char)*c < 32) *c = ' ';
        // Without a desktop file, the shared code looks for the app by what the window calls itself.
        len += (size_t)snprintf(g_listed + len, cap - len, "%llu\t%d\t%s\t%s\t%s\n", (unsigned long long)w->id, w->small, bloodcast_app_of(w->app) ?: w->app, w->app, w->title);
    }
    g_listed[len] = 0;
    forget();
    bloodcast_wake_loop();
}

uint64_t bloodcast_take_listed(char **text, uint8_t *out, size_t cap) {
    if (!*text) return 0;
    size_t need = strlen(*text);
    if (cap < need) return need;
    memcpy(out, *text, need);
    free(*text);
    *text = NULL;
    return need;
}

uint64_t bloodcast_windows_found(uint8_t *out, size_t cap) { return bloodcast_take_listed(&g_listed, out, cap); }

void bloodcast_windows_forget(void) {
    free(g_listed);
    g_listed = NULL;
}

uint64_t bloodcast_window_raise(uint64_t id) { return done(desktop()->act(id, ACT_RAISE)); }

// Hides the other windows (0), shows the hidden ones (1), or closes those of the other apps (2) or of all (3), which can
// still ask what to do with unsaved work. "Other" leaves out the app in front. Returns how many there were. Shows the
// desktop, or the windows again, with 4.
uint64_t bloodcast_all_apps(uint64_t what) {
    if (what == 4) return done(desktop()->act(0, ACT_DESKTOP));
    struct box rooms[MAX_ROOMS];
    size_t n = 0, front = look(rooms, &n);
    uint64_t count = 0;
    const char *app = front < g_count && what != 3 ? g_seen[front].app : NULL;
    for (size_t i = 0; i < g_count; i++) {
        const struct window *w = &g_seen[i];
        if (what != 1 && (i == front ? what != 3 : app && *app && !strcmp(app, w->app))) continue;
        if (what < 2 && w->small != (what == 1)) continue;
        count += desktop()->act(w->id, what == 0 ? ACT_MINIMIZE : what == 1 ? ACT_SHOW : ACT_CLOSE);
    }
    // The one in front stays there.
    if (what == 1 && count && g_front) desktop()->act(g_front, ACT_RAISE);
    forget();
    return done(count);
}
