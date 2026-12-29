// Looks for files. Linux has no Spotlight, so Bloodcast goes through the folders itself: the names of a hundred
// thousand files take a moment and a few megabytes, which it lets go of when it rests.
#include "files.h"
#include "desktop.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <unistd.h>

#define LISTED 90
#define SHOTS 300
// Names older than this are gone through again.
#define FRESH_NS 15000000000ull

// --- Every name there is

typedef struct { uint32_t name, folder; int32_t changed; } Entry;
typedef struct { uint32_t name, parent; } Folder;
typedef struct {
    char scope[16];
    Text names;
    Entry *files;
    uint32_t file_count, file_cap;
    Folder *folders;
    uint32_t folder_count, folder_cap;
    uint64_t made_at;
    bool whole, dated;
} Index;

#define NOT_KNOWN INT32_MIN
#define IS_FOLDER 0x80000000u

static uint32_t add_name(Index *x, const char *name) {
    uint32_t at = (uint32_t)x->names.len;
    bloodcast_add_bytes(&x->names, name, strlen(name) + 1);
    return at;
}

static uint32_t add_folder(Index *x, const char *name, uint32_t parent) {
    MAKE_ROOM(x->folders, x->folder_count, x->folder_cap, 1024);
    x->folders[x->folder_count] = (Folder){ add_name(x, name), parent };
    return x->folder_count++;
}

static void add_file(Index *x, uint32_t name, uint32_t folder) {
    MAKE_ROOM(x->files, x->file_count, x->file_cap, 4096);
    x->files[x->file_count++] = (Entry){ name, folder, NOT_KNOWN };
}

static void drop_index(Index *x) {
    free(x->names.data), free(x->files), free(x->folders);
    *x = (Index){};
}

// A folder's path, with a slash at the end. Returns its length, or 0 when it is too long.
static size_t folder_path(const Index *x, uint32_t folder, char *out, size_t cap) {
    uint32_t way[256];
    int depth = 0;
    for (uint32_t at = folder;; at = x->folders[at].parent) {
        if (depth == 256) return 0;
        way[depth++] = at;
        if (x->folders[at].parent == at) break;
    }
    size_t n = 0;
    while (depth) {
        const char *name = x->names.data + x->folders[way[--depth]].name;
        size_t len = strlen(name);
        if (n + len + 2 > cap) return 0;
        memcpy(out + n, name, len);
        n += len;
        if (!n || out[n - 1] != '/') out[n++] = '/';
    }
    out[n] = 0;
    return n;
}

static bool file_path(const Index *x, const Entry *e, char *out, size_t cap) {
    size_t n = folder_path(x, e->folder, out, cap);
    const char *name = x->names.data + (e->name & ~IS_FOLDER);
    return n && snprintf(out + n, cap - n, "%s", name) < (int)(cap - n);
}

// What programs keep for themselves is nobody's file.
static bool is_clutter(const char *name) {
    static const char *const names[] = { "node_modules", "__pycache__", "site-packages", "lost+found" };
    if (name[0] == '.') return true;
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) if (!strcmp(name, names[i])) return true;
    return false;
}

// Folders of the system that hold no files of anyone, and disks that are elsewhere, where every look takes long.
static bool is_apart(const char *path) {
    static const char *const paths[] = { "/proc/", "/sys/", "/dev/", "/run/", "/tmp/", "/var/lib/", "/var/cache/", "/var/tmp/", "/var/log/", "/snap/", "/boot/" };
    for (size_t i = 0; i < sizeof paths / sizeof *paths; i++) if (!strcmp(path, paths[i])) return true;
    return false;
}

static bool is_far(int fd) {
    struct statfs is;
    if (fstatfs(fd, &is)) return false;
    switch ((uint32_t)is.f_type) {
        case 0x6969: case 0xFF534D42: case 0xFE534D42: case 0x517B: case 0x01021997: case 0x00C36400: case 0x5346414F: return true; // nfs, cifs, smb2, smb, 9p, ceph, afs
        default: return false;
    }
}

// --- What was asked for

typedef struct {
    char what[16], place[16];
    char kind;
    bool read;
    char *all, *query;
} Ask;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t came = PTHREAD_COND_INITIALIZER;
static char *wanted; // the newest request, until the thread takes it
static bool searching;
static atomic_uint asked;
static char *found;

static bool is_newer(unsigned mine) { return atomic_load(&asked) != mine; }

static void tell(unsigned mine, char *lines) {
    pthread_mutex_lock(&lock);
    if (is_newer(mine)) free(lines);
    else {
        free(found);
        found = lines;
        bloodcast_wake_loop();
    }
    pthread_mutex_unlock(&lock);
}

// --- Comparing names, whatever their case and accents

static size_t fold(const char *from, char *to, size_t cap) {
    // From À on. What has no letter of its own is a dot.
    static const char latin[] = "aaaaaaaceeeeiiiidnooooo.ouuuuytsaaaaaaaceeeeiiiidnooooo.ouuuuyty"
                                "aaaaaaccccccccddddeeeeeeeeeegggggggghhhhiiiiiiiiiiiijjkkklllllll"
                                "lllnnnnnnnnnoooooooorrrrrrssssssssttttttuuuuuuuuuuuuwwyyyzzzzzzs";
    size_t n = 0;
    for (const uint8_t *c = (const uint8_t *)from; *c && n + 4 < cap;) {
        if (*c < 0x80) {
            to[n++] = (char)tolower(*c++);
            continue;
        }
        int len = *c >= 0xF0 ? 4 : *c >= 0xE0 ? 3 : 2;
        uint32_t u = len == 2 ? (uint32_t)(*c & 31) << 6 | (c[1] & 63) : 0;
        if (len == 2 && u >= 0x300 && u < 0x370) { // an accent of its own
            c += 2;
            continue;
        }
        if (u >= 0xC0 && u < 0x180 && latin[u - 0xC0] != '.') {
            to[n++] = latin[u - 0xC0];
            c += 2;
            continue;
        }
        if ((u >= 0x391 && u <= 0x3A9) || (u >= 0x410 && u <= 0x42F)) u += 0x20;
        else if (u >= 0x400 && u < 0x410) u += 0x50;
        if (len == 2 && c[1]) to[n++] = (char)(0xC0 | u >> 6), to[n++] = (char)(0x80 | (u & 63)), c += 2;
        else for (; len-- && *c; c++) to[n++] = (char)*c;
    }
    to[n] = 0;
    return n;
}

typedef struct { char text[256]; char *words[16]; size_t lens[16]; int count; size_t len; } Words;

static void split_words(Words *w, const char *query) {
    *w = (Words){};
    fold(query, w->text, sizeof w->text);
    char *rest = w->text;
    for (char *one; w->count < 16 && (one = strsep(&rest, " \t"));) {
        if (!*one) continue;
        w->words[w->count] = one;
        w->lens[w->count++] = strlen(one);
        w->len += strlen(one) + (w->len > 0);
    }
}

static bool starts_word(const char *name, const char *at) { return at == name || !(isalnum((uint8_t)at[-1]) || (uint8_t)at[-1] >= 0x80); }

// How well a folded name fits: whole, from its start, from the start of a word, or anywhere. Below 0 it does not.
static double fit_of(const char *name, const Words *w) {
    double sum = 0;
    for (int i = 0; i < w->count; i++) {
        const char *at = strstr(name, w->words[i]);
        if (!at) return -1;
        // One further on may start a word.
        for (const char *next = at; next && !starts_word(name, at); next = strstr(next + 1, w->words[i])) if (starts_word(name, next)) at = next;
        bool start = starts_word(name, at);
        // A letter or two is in nearly every name.
        if (!start && w->lens[i] < 3) return -1;
        sum += at == name ? 3 : start ? 2 : 1;
    }
    const char *dot = strrchr(name, '.');
    size_t len = strlen(name), bare = dot && dot != name ? (size_t)(dot - name) : len;
    if (w->count == 1 && !strncmp(name, w->words[0], w->lens[0]) && (w->lens[0] == bare || w->lens[0] == len)) return 6;
    return sum / w->count + 0.5 * fmin(1, (double)w->len / (double)(bare ? bare : 1));
}

// --- Answers

typedef struct { uint32_t file; double rank; time_t when; char *path; } Hit;
typedef struct { Hit *all; size_t count, cap; } Hits;

static void add_hit(Hits *h, Hit hit) {
    MAKE_ROOM(h->all, h->count, h->cap, 512);
    h->all[h->count++] = hit;
}

static int best_first(const void *a, const void *b) {
    const Hit *x = a, *y = b;
    if (x->rank != y->rank) return x->rank < y->rank ? 1 : -1;
    return x->file < y->file ? -1 : x->file > y->file;
}

static void add_line(Text *out, const char *path, char kind, time_t when, int64_t size) {
    char *time, *day;
    bloodcast_time_words(when, &time, &day);
    char *line = bloodcast_format("\n%s\t%c\t%lld\t%lld\t%s\t%s", path, kind, (long long)when, (long long)size, time, day);
    bloodcast_add(out, line);
    free(line), free(time), free(day);
}

static char letter_by_name(const Index *x, const Entry *e) {
    if (e->name & IS_FOLDER) return 'd';
    const char *kind = bloodcast_kind_by_name(x->names.data + e->name);
    return kind ? bloodcast_letter_of(kind) : 'o';
}

static bool in_place(const char *path, const char *place) {
    if (strcmp(place, "documents")) return true;
    const char *home = bloodcast_home();
    size_t len = strlen(home);
    if (strncmp(path, home, len) || path[len] != '/') return false;
    static const char *const names[] = { "/Desktop/", "/Documents/", "/Downloads/" };
    for (int i = 0; i < 3; i++) if (!strncmp(path + len, names[i], strlen(names[i]))) return true;
    static const char *const keys[] = { "XDG_DESKTOP_DIR", "XDG_DOCUMENTS_DIR", "XDG_DOWNLOAD_DIR" };
    for (int i = 0; i < 3; i++) {
        const char *folder = bloodcast_user_folder(keys[i]);
        size_t n = folder ? strlen(folder) : 0;
        if (n && !strncmp(path, folder, n) && path[n] == '/') return true;
    }
    return false;
}

typedef struct { Hits *hits; const Ask *ask; } Recent;

static void take_recent(void *data, const char *path, time_t when) {
    Recent *r = data;
    // The folders that are gone through say the same, but later.
    if (strstr(path, "/.") || !in_place(path, r->ask->place) || strpbrk(path, "\t\n")) return;
    add_hit(r->hits, (Hit){ UINT32_MAX, (double)when, when, strdup(path) });
}

static char *find_files(const Index *x, const Ask *ask, unsigned mine) {
    Hits hits = {};
    Words words;
    split_words(&words, ask->query);
    size_t most = !strcmp(ask->what, "few") ? 5 : LISTED;
    time_t now = time(NULL);
    char name[600], path[4096];
    if (words.count) {
        for (uint32_t i = 0; i < x->file_count; i++) {
            const Entry *e = &x->files[i];
            if ((i & 4095) == 0 && is_newer(mine)) break;
            fold(x->names.data + (e->name & ~IS_FOLDER), name, sizeof name);
            double fit = fit_of(name, &words);
            if (fit < 0 || (ask->kind && letter_by_name(x, e) != ask->kind)) continue;
            add_hit(&hits, (Hit){ i, fit, 0, NULL });
        }
        // What was used lately is worth about as much as a better place in the name. To ask for the time of every file
        // would take too long when thousands fit.
        if (hits.count) qsort(hits.all, hits.count, sizeof *hits.all, best_first);
        if (hits.count > 4000) hits.count = 4000;
        for (size_t i = 0; i < hits.count && !is_newer(mine); i++) {
            Hit *h = &hits.all[i];
            struct stat st;
            if (!file_path(x, &x->files[h->file], path, sizeof path) || !in_place(path, ask->place) || lstat(path, &st)) {
                h->rank = -1;
                continue;
            }
            time_t opened = bloodcast_last_opened(path);
            h->when = opened > st.st_mtime ? opened : st.st_mtime;
            double days = fmax(0, (double)(now - h->when) / 86400);
            h->rank += 1.2 / (1 + days / 14);
            h->path = strdup(path);
        }
    } else {
        if (!ask->kind) bloodcast_each_recent(take_recent, &(Recent){ &hits, ask });
        for (uint32_t i = 0; i < x->file_count; i++) {
            const Entry *e = &x->files[i];
            if ((i & 4095) == 0 && is_newer(mine)) break;
            if (e->changed == NOT_KNOWN || now - e->changed > 60 * 86400 || (!ask->kind && e->name & IS_FOLDER)) continue;
            if (ask->kind && letter_by_name(x, e) != ask->kind) continue;
            add_hit(&hits, (Hit){ i, e->changed, e->changed, NULL });
        }
    }
    if (hits.count) qsort(hits.all, hits.count, sizeof *hits.all, best_first);
    Text out = {};
    bloodcast_add(&out, ask->all);
    size_t listed = 0;
    const char *shown[LISTED];
    for (size_t i = 0; i < hits.count && listed < most && !is_newer(mine); i++) {
        Hit *h = &hits.all[i];
        if (h->rank < 0) break;
        if (!h->path) {
            if (!file_path(x, &x->files[h->file], path, sizeof path) || !in_place(path, ask->place)) continue;
            h->path = strdup(path);
        }
        struct stat st;
        bool again = strpbrk(h->path, "\t\n") || stat(h->path, &st);
        for (size_t k = 0; k < listed && !again; k++) again = !strcmp(shown[k], h->path);
        if (again) continue;
        const char *kind = S_ISDIR(st.st_mode) ? "inode/directory" : bloodcast_kind_by_name(strrchr(h->path, '/') + 1);
        add_line(&out, h->path, kind ? bloodcast_letter_of(kind) : 'o', h->when, st.st_size);
        shown[listed++] = h->path;
    }
    for (size_t i = 0; i < hits.count; i++) free(hits.all[i].path);
    free(hits.all);
    return out.data;
}

// --- Screenshots. Nothing marks them on Linux but their names and where they are.

static bool is_shot(const char *folder, const char *name) {
    // As GNOME, KDE and others call them in the languages most people use them in.
    static const char *const names[] = {
        "screenshot", "screen shot", "screencast", "screen recording", "bildschirmfoto", "bildschirmaufnahme", "bildschirmaufzeichnung", "capture d'ecran", "capture d’ecran", "capture du", "captura de", "captura desde", "schermata", "schermafdruk", "schermafbeelding",
        "skarmbild", "skarmbillede", "skjermbilde", "naytokuva", "kuvakaappaus", "zrzut ekranu", "zrzut z ekranu", "snimek obrazovky", "snimok obrazovky", "ekran goruntusu", "снимок экрана", "знімок екрана", "スクリーンショット", "截图", "屏幕截图", "截圖", "스크린샷",
        "flameshot", "grim", "swappy", "scrot", "satty",
    };
    char plain[600];
    fold(name, plain, sizeof plain);
    for (size_t i = 0; i < sizeof names / sizeof *names; i++) if (!strncmp(plain, names[i], strlen(names[i]))) return true;
    static const char *const folders[] = { "screenshots", "screencasts", "bildschirmfotos", "captures d’ecran", "capturas de pantalla", "schermate", "schermafbeeldingen", "снимки экрана", "スクリーンショット", "截图", "屏幕截图" };
    fold(folder, plain, sizeof plain);
    for (size_t i = 0; i < sizeof folders / sizeof *folders; i++) if (!strcmp(plain, folders[i])) return true;
    return false;
}

static char *find_shots(Index *x, const Ask *ask, unsigned mine) {
    Hits hits = {};
    Words words;
    split_words(&words, ask->query);
    char path[4096];
    for (uint32_t i = 0; i < x->file_count; i++) {
        const Entry *e = &x->files[i];
        if ((i & 4095) == 0 && is_newer(mine)) break;
        if (e->name & IS_FOLDER || !is_shot(x->names.data + x->folders[e->folder].name, x->names.data + e->name)) continue;
        char kind = letter_by_name(x, e);
        struct stat st;
        if ((kind != 'i' && kind != 'v') || !file_path(x, e, path, sizeof path) || strpbrk(path, "\t\n") || stat(path, &st)) continue;
        add_hit(&hits, (Hit){ i, (double)st.st_mtime, st.st_mtime, strdup(path) });
    }
    if (hits.count) qsort(hits.all, hits.count, sizeof *hits.all, best_first);
    Text out = {};
    bloodcast_add(&out, ask->all);
    char **unread = calloc(401, sizeof *unread);
    size_t to_read = 0, listed = 0;
    for (size_t i = 0; i < hits.count && !is_newer(mine); i++) {
        Hit *h = &hits.all[i];
        char kind = letter_by_name(x, &x->files[h->file]), *text = kind == 'i' ? bloodcast_text_in(h->path, h->when) : NULL;
        if (!text && kind == 'i' && unread && to_read < 400) unread[to_read++] = strdup(h->path);
        bool fits = true;
        if (words.count) {
            // A word fits its name, the text in it, or the day it was taken, as "friday", "yesterday" or "december".
            char *time, *day, *all, spelled[80];
            struct tm then;
            localtime_r(&h->when, &then);
            strftime(spelled, sizeof spelled, "%A %e %B %Y", &then);
            bloodcast_time_words(h->when, &time, &day);
            all = bloodcast_format("%s %s %s %s", strrchr(h->path, '/') + 1, text ?: "", spelled, day);
            char *plain = malloc(strlen(all) + 8);
            if (!plain) abort();
            fold(all, plain, strlen(all) + 8);
            for (int k = 0; k < words.count; k++) fits &= strstr(plain, words.words[k]) != NULL;
            free(time), free(day), free(all), free(plain);
        }
        free(text);
        struct stat st;
        if (fits && listed < SHOTS && stat(h->path, &st) == 0) add_line(&out, h->path, kind, h->when, st.st_size), listed++;
    }
    for (size_t i = 0; i < hits.count; i++) free(hits.all[i].path);
    free(hits.all);
    if (ask->read && to_read && unread && !is_newer(mine)) bloodcast_read_texts(unread);
    else {
        for (size_t i = 0; i < to_read; i++) free(unread[i]);
        free(unread);
    }
    return out.data;
}

// --- The thread that does it

typedef struct { Ask ask; char *text; unsigned mine; } Job;

static void take(Job *j, char *text, unsigned mine) {
    free(j->text), free(j->ask.all);
    *j = (Job){ { .all = strdup(text) }, text, mine };
    char *rest = text, *part[5] = {};
    for (int i = 0; i < 5; i++) part[i] = i < 4 ? strsep(&rest, "\n") : rest;
    for (char *c = j->ask.all; *c; c++) if (*c == '\n') *c = '\t';
    snprintf(j->ask.what, sizeof j->ask.what, "%s", part[0] ?: "");
    j->ask.kind = part[1] && *part[1] != '-' ? *part[1] : 0;
    snprintf(j->ask.place, sizeof j->ask.place, "%s", part[2] ?: "");
    j->ask.read = part[3] && *part[3] == '1';
    j->ask.query = part[4] ?: "";
}

// The user's documents are in the home folder too.
static const char *scope_of(const Ask *ask) { return !strcmp(ask->place, "mac") ? "mac" : "home"; }

// Goes on with what the user has typed since. Returns whether it did.
static bool catch_up(Job *j) {
    if (!is_newer(j->mine)) return false;
    pthread_mutex_lock(&lock);
    char *text = wanted;
    unsigned mine = atomic_load(&asked);
    wanted = NULL;
    pthread_mutex_unlock(&lock);
    if (!text) return false;
    take(j, text, mine);
    return true;
}

static bool wants_dates(const Ask *ask) { return !strcmp(ask->what, "files") && !*ask->query; }

static void answer(Index *x, const Job *j) {
    if (is_newer(j->mine)) return;
    tell(j->mine, !strcmp(j->ask.what, "screenshots") ? find_shots(x, &j->ask, j->mine) : find_files(x, &j->ask, j->mine));
}

// Goes through the folders. Answers with what there is so far after a moment, and then less and less often.
static void go_through(Index *x, Job *j, bool quiet) {
    char path[4096], scope[16];
    snprintf(scope, sizeof scope, "%s", scope_of(&j->ask));
    drop_index(x);
    memcpy(x->scope, scope, sizeof scope);
    bool all = !strcmp(scope, "mac");
    add_folder(x, all ? "/" : bloodcast_home(), 0);
    uint64_t next = bloodcast_now_ns() + 120000000ull, step = 250000000ull;
    for (uint32_t at = 0; at < x->folder_count; at++) {
        if (catch_up(j)) {
            if (strcmp(scope_of(&j->ask), scope)) return;
            next = 0;
            quiet = false;
        }
        size_t len = folder_path(x, at, path, sizeof path);
        if (!len || (all && is_apart(path))) continue;
        int fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOATIME);
        if (fd < 0) fd = open(path, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
        DIR *dir = fd >= 0 && !(at && is_far(fd)) ? fdopendir(fd) : NULL;
        if (!dir) {
            if (fd >= 0) close(fd);
            continue;
        }
        for (struct dirent *e; (e = readdir(dir));) {
            if (is_clutter(e->d_name) || x->names.len > 1u << 30) continue;
            uint8_t type = e->d_type;
            struct stat st;
            if (type == DT_UNKNOWN && fstatat(fd, e->d_name, &st, AT_SYMLINK_NOFOLLOW) == 0) type = S_ISDIR(st.st_mode) ? DT_DIR : S_ISREG(st.st_mode) ? DT_REG : S_ISLNK(st.st_mode) ? DT_LNK : DT_UNKNOWN;
            if (type == DT_DIR) {
                uint32_t folder = add_folder(x, e->d_name, at);
                add_file(x, x->folders[folder].name | IS_FOLDER, at);
            } else if (type == DT_REG || type == DT_LNK) add_file(x, add_name(x, e->d_name), at);
        }
        closedir(dir);
        if (!quiet && bloodcast_now_ns() > next) {
            answer(x, j);
            next = bloodcast_now_ns() + step;
            step *= 2;
        }
    }
    x->whole = true;
    x->made_at = bloodcast_now_ns();
}

// Asks every file when it was changed, which takes a few times as long as the names did.
static void date_files(Index *x, Job *j) {
    char path[4096];
    uint32_t folder = UINT32_MAX;
    int dir = -1;
    uint64_t next = bloodcast_now_ns() + 200000000ull, step = 400000000ull;
    // It goes on from here when the user types something meanwhile.
    for (uint32_t i = 0; i < x->file_count && !is_newer(j->mine); i++) {
        Entry *e = &x->files[i];
        if (e->changed != NOT_KNOWN) continue;
        if (e->folder != folder) {
            folder = e->folder;
            if (dir >= 0) close(dir);
            dir = folder_path(x, folder, path, sizeof path) ? open(path, O_PATH | O_DIRECTORY | O_CLOEXEC) : -1;
        }
        struct stat st;
        bool there = dir >= 0 && fstatat(dir, x->names.data + (e->name & ~IS_FOLDER), &st, AT_SYMLINK_NOFOLLOW) == 0;
        e->changed = !there || st.st_mtime <= NOT_KNOWN ? NOT_KNOWN + 1 : (int32_t)(st.st_mtime > INT32_MAX ? INT32_MAX : st.st_mtime);
        if ((i & 1023) == 0 && bloodcast_now_ns() > next) {
            answer(x, j);
            next = bloodcast_now_ns() + step;
            step *= 2;
        }
    }
    if (dir >= 0) close(dir);
    if (!is_newer(j->mine)) x->dated = true;
}

static void *search(void *unused) {
    (void)unused;
    Index x = {};
    Job j = {};
    pthread_mutex_lock(&lock);
    for (;;) {
        struct timespec until;
        clock_gettime(CLOCK_REALTIME, &until);
        until.tv_sec += 40;
        while (!wanted) if (pthread_cond_timedwait(&came, &lock, &until) == ETIMEDOUT) break;
        if (!wanted) break;
        char *text = wanted;
        unsigned mine = atomic_load(&asked);
        wanted = NULL;
        pthread_mutex_unlock(&lock);
        take(&j, text, mine);
        bool known = x.whole && !strcmp(x.scope, scope_of(&j.ask));
        if (known) answer(&x, &j);
        if (!known || bloodcast_now_ns() - x.made_at > FRESH_NS) {
            do go_through(&x, &j, known || wants_dates(&j.ask));
            while (!x.whole);
            answer(&x, &j);
        }
        if (wants_dates(&j.ask) && !x.dated) {
            date_files(&x, &j);
            answer(&x, &j);
        }
        pthread_mutex_lock(&lock);
    }
    searching = false;
    pthread_mutex_unlock(&lock);
    drop_index(&x);
    free(j.text), free(j.ask.all);
    return NULL;
}

// Looks for files, in the background. `what` is, line by line: "files", "few" or "screenshots", what kind of file as a
// letter or "-", the place, whether to read the text in screenshots, and the query. A newer request takes the place of
// an older one. The outcome comes through `bloodcast_found`, more than once while the folders are gone through.
void bloodcast_look_for(const uint8_t *what, size_t len) {
    pthread_mutex_lock(&lock);
    atomic_fetch_add(&asked, 1);
    free(wanted), free(found);
    found = NULL;
    wanted = bloodcast_text_of(what, len);
    pthread_t thread;
    if (!searching && pthread_create(&thread, NULL, search, NULL) == 0) {
        pthread_detach(thread);
        searching = true;
    }
    pthread_cond_signal(&came);
    pthread_mutex_unlock(&lock);
}

// Writes what was found, once: a line with the request, its parts separated by tabs, then for each file its path, kind,
// time and size. Returns the length, or 0 while there is nothing new. When `out` is too small it only returns the length.
uint64_t bloodcast_found(uint8_t *out, size_t cap) {
    pthread_mutex_lock(&lock);
    size_t need = found ? strlen(found) : 0;
    if (need && need <= cap) {
        memcpy(out, found, need);
        free(found);
        found = NULL;
    }
    pthread_mutex_unlock(&lock);
    return need;
}
