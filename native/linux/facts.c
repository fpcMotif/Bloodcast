// What a file is, which apps open it, when it was used, and putting it in the trash.
#include "files.h"
#include "desktop.h"
#include "window.h"
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>

char bloodcast_letter_of(const char *kind) {
    if (!strcmp(kind, "inode/directory")) return 'd';
    if (!strncmp(kind, "image/", 6)) return 'i';
    if (!strncmp(kind, "video/", 6)) return 'v';
    if (!strncmp(kind, "audio/", 6)) return 'a';
    static const char *const archives[] = { "zip", "tar", "compress", "7z", "rar", "gzip", "bzip", "xz", "zstd", "cd-image", "iso", "raw-disk", "debian", "rpm", "java-archive", "cab", "apple-diskimage", "lz", "cpio", "appimage" };
    static const char *const documents[] = { "pdf", "msword", "document", "spreadsheet", "presentation", "excel", "powerpoint", "opendocument", "officedocument", "rtf", "epub", "postscript", "tex", "json", "xml", "yaml", "javascript", "x-sh", "shellscript", "sql", "abiword", "djvu", "fictionbook", "mobipocket", "toml", "gnumeric", "x-kword" };
    if (!strncmp(kind, "text/", 5)) return 't';
    // "openxmlformats-officedocument" has none of the words for archives in it, so documents need not come first; but
    // "comicbook+zip" and "epub+zip" do.
    for (size_t i = 0; i < sizeof documents / sizeof *documents; i++) if (strstr(kind, documents[i])) return 't';
    for (size_t i = 0; i < sizeof archives / sizeof *archives; i++) if (strstr(kind, archives[i])) return 'z';
    return 'o';
}

// --- When files were opened, from the lists that GTK's and KDE's apps keep

typedef struct { char *path; time_t when; } Opened;
static Opened *opened;
static size_t opened_count, opened_cap;
static pthread_mutex_t opened_lock = PTHREAD_MUTEX_INITIALIZER;
static struct timespec opened_read;

static void add_opened(const char *uri, size_t len, time_t when) {
    if (len < 8 || strncmp(uri, "file:///", 8)) return;
    MAKE_ROOM(opened, opened_count, opened_cap, 256);
    char *path = malloc(len + 1);
    if (!path) abort();
    size_t n = 0;
    for (const char *c = uri + 7; c < uri + len; c++) {
        unsigned byte;
        if (*c == '%' && c + 2 < uri + len && sscanf(c + 1, "%2x", &byte) == 1) path[n++] = (char)byte, c += 2;
        else if (!strncmp(c, "&amp;", 5)) path[n++] = '&', c += 4;
        else if (!strncmp(c, "&apos;", 6)) path[n++] = '\'', c += 5;
        else path[n++] = *c;
    }
    path[n] = 0;
    opened[opened_count++] = (Opened){ path, when };
}

static int by_path(const void *a, const void *b) {
    const Opened *x = a, *y = b;
    int order = strcmp(x->path, y->path);
    return order ? order : x->when < y->when ? 1 : -1;
}

static time_t time_in(const char *text, const char *end, const char *key) {
    const char *at = memmem(text, (size_t)(end - text), key, strlen(key));
    struct tm then = {};
    if (!at || sscanf(at + strlen(key), "%d-%d-%dT%d:%d:%d", &then.tm_year, &then.tm_mon, &then.tm_mday, &then.tm_hour, &then.tm_min, &then.tm_sec) != 6) return 0;
    then.tm_year -= 1900, then.tm_mon--;
    return timegm(&then);
}

// Reads the lists again when they are new. The caller holds the lock.
static void read_opened(void) {
    char *path = bloodcast_format("%s/recently-used.xbel", bloodcast_data_home()), *folder = bloodcast_format("%s/RecentDocuments", bloodcast_data_home());
    struct stat st = {}, st2 = {};
    stat(path, &st);
    stat(folder, &st2);
    struct timespec now = st.st_mtim;
    now.tv_sec += st2.st_mtim.tv_sec + 1;
    if (now.tv_sec == opened_read.tv_sec && now.tv_nsec == opened_read.tv_nsec) {
        free(path), free(folder);
        return;
    }
    opened_read = now;
    for (size_t i = 0; i < opened_count; i++) free(opened[i].path);
    opened_count = 0;
    char *text = bloodcast_read_file(path, NULL);
    for (const char *at = text; at && (at = strstr(at, "<bookmark "));) {
        const char *end = strchr(at, '>'), *href = strstr(at, "href=\"");
        if (!end) break;
        if (href && href < end) {
            href += 6;
            time_t visited = time_in(at, end, "visited=\""), changed = time_in(at, end, "modified=\"");
            add_opened(href, strcspn(href, "\""), visited > changed ? visited : changed);
        }
        at = end;
    }
    free(text);
    DIR *all = opendir(folder);
    for (struct dirent *e; all && (e = readdir(all));) {
        if (!strstr(e->d_name, ".desktop")) continue;
        char *file = bloodcast_format("%s/%s", folder, e->d_name), *entry = bloodcast_read_file(file, NULL);
        char *url = entry ? bloodcast_entry(entry, "Desktop Entry", "URL[$e]", false) : NULL, *home = url ? strstr(url, "$HOME") : NULL;
        if (home) {
            char *whole = bloodcast_format("file://%s%s", bloodcast_home(), home + 5);
            free(url);
            url = whole;
        }
        if (url && stat(file, &st) == 0) add_opened(url, strlen(url), st.st_mtime);
        free(file), free(entry), free(url);
    }
    if (all) closedir(all);
    if (opened_count) qsort(opened, opened_count, sizeof *opened, by_path);
    free(path), free(folder);
}

time_t bloodcast_last_opened(const char *path) {
    pthread_mutex_lock(&opened_lock);
    if (!opened_read.tv_sec) read_opened();
    time_t when = 0;
    for (size_t from = 0, to = opened_count; from < to;) {
        size_t mid = (from + to) / 2;
        int order = strcmp(opened[mid].path, path);
        if (!order) when = opened[mid].when > when ? opened[mid].when : when;
        if (order < 0) from = mid + 1;
        else to = mid;
    }
    pthread_mutex_unlock(&opened_lock);
    return when;
}

void bloodcast_each_recent(void (*each)(void *, const char *, time_t), void *data) {
    pthread_mutex_lock(&opened_lock);
    read_opened();
    for (size_t i = 0; i < opened_count; i++) each(data, opened[i].path, opened[i].when);
    pthread_mutex_unlock(&opened_lock);
}

// --- Facts

static void add_fact(Text *all, const char *name, const char *value) {
    if (!value || !*value) return;
    if (all->len) bloodcast_add(all, "\n");
    bloodcast_add(all, name);
    bloodcast_add(all, "\t");
    size_t from = all->len;
    bloodcast_add(all, value);
    for (char *c = all->data + from; *c; c++) if (*c == '\n' || *c == '\t') *c = ' ';
}

// What people call such a file, in their language: "PNG image".
static char *kind_name(const char *kind) {
    char *text = NULL;
    for (const char *const *dir = bloodcast_data_dirs(); *dir && !text; dir++) {
        char *path = bloodcast_format("%s/mime/%s.xml", *dir, kind);
        text = bloodcast_read_file(path, NULL);
        free(path);
    }
    char *best = NULL;
    const char *said = setlocale(LC_MESSAGES, NULL);
    if (!said || !strcmp(said, "C") || !strcmp(said, "POSIX")) said = getenv("LC_ALL") ?: getenv("LC_MESSAGES") ?: getenv("LANG") ?: "";
    int fit = -1;
    for (const char *at = text; at && (at = strstr(at, "<comment"));) {
        const char *open = strchr(at, '>'), *end = open ? strstr(open, "</comment>") : NULL, *lang = strstr(at, "xml:lang=\"");
        if (!end) break;
        int now = 0;
        if (lang && lang < open) {
            lang += 10;
            size_t len = strcspn(lang, "\"");
            now = !strncmp(lang, said, len) ? (int)len : -1;
        }
        if (now > fit) {
            fit = now;
            free(best);
            best = strndup(open + 1, (size_t)(end - open - 1));
        }
        at = end;
    }
    free(text);
    // Its own names begin with a small letter in most languages.
    if (best && *best >= 'a' && *best <= 'z') *best -= 32;
    return best;
}

static uint32_t big(const uint8_t *b, int n) {
    uint32_t v = 0;
    for (int i = 0; i < n; i++) v = v << 8 | b[i];
    return v;
}
static uint32_t small(const uint8_t *b, int n) {
    uint32_t v = 0;
    for (int i = n; i-- > 0;) v = v << 8 | b[i];
    return v;
}

bool bloodcast_picture_size(const char *path, uint32_t *w, uint32_t *h) {
    FILE *f = fopen(path, "rbe");
    uint8_t b[32] = {};
    size_t n = f ? fread(b, 1, sizeof b, f) : 0;
    *w = *h = 0;
    if (n > 24 && !memcmp(b, "\x89PNG", 4)) *w = big(b + 16, 4), *h = big(b + 20, 4);
    else if (n > 10 && !memcmp(b, "GIF8", 4)) *w = small(b + 6, 2), *h = small(b + 8, 2);
    else if (n > 26 && !memcmp(b, "BM", 2)) *w = small(b + 18, 4), *h = small(b + 22, 4), *h = (int32_t)*h < 0 ? (uint32_t)-(int32_t)*h : *h;
    else if (n > 30 && !memcmp(b, "RIFF", 4) && !memcmp(b + 8, "WEBP", 4)) {
        if (!memcmp(b + 12, "VP8X", 4)) *w = small(b + 24, 3) + 1, *h = small(b + 27, 3) + 1;
        else if (!memcmp(b + 12, "VP8L", 4)) *w = (small(b + 21, 4) & 0x3FFF) + 1, *h = (small(b + 21, 4) >> 14 & 0x3FFF) + 1;
        else *w = small(b + 26, 2) & 0x3FFF, *h = small(b + 28, 2) & 0x3FFF;
    } else if (n > 4 && b[0] == 0xFF && b[1] == 0xD8) {
        // The size comes after whatever else the camera wrote.
        for (long at = 2; fseek(f, at, SEEK_SET) == 0 && fread(b, 1, 9, f) == 9 && b[0] == 0xFF;) {
            if (b[1] >= 0xC0 && b[1] <= 0xCF && b[1] != 0xC4 && b[1] != 0xC8 && b[1] != 0xCC) {
                *h = big(b + 5, 2), *w = big(b + 7, 2);
                break;
            }
            at += b[1] == 0xFF ? 1 : 2 + (long)big(b + 2, 2);
        }
    }
    if (f) fclose(f);
    return *w && *h;
}

static char *size_words(int64_t bytes) {
    static const char *const units[] = { "KB", "MB", "GB", "TB" };
    if (bytes < 1000) return bloodcast_format("%lld %s", (long long)bytes, bytes == 1 ? "byte" : "bytes");
    double n = (double)bytes / 1000;
    int unit = 0;
    while (n >= 999.5 && unit < 3) n /= 1000, unit++;
    return bloodcast_format(unit && n < 99.95 ? "%.1f %s" : "%.0f %s", n, units[unit]);
}

// Lines of a name, a tab and a value about the file at `path`.
uint64_t bloodcast_file_facts(const uint8_t *bytes, size_t len, uint8_t *out, size_t cap) {
    char *path = bloodcast_text_of(bytes, len);
    struct stat st;
    if (stat(path, &st)) {
        free(path);
        return bloodcast_put_text("gone\t1", out, cap);
    }
    Text all = {};
    char *slash = strrchr(path, '/');
    const char *home = bloodcast_home();
    size_t n = strlen(home), folder = slash > path ? (size_t)(slash - path) : 1;
    bool own = n && folder >= n && !strncmp(path, home, n) && (path[n] == '/' || !path[n]);
    char *where = own ? bloodcast_format("~%.*s", (int)(folder - n), path + n) : bloodcast_format("%.*s", (int)folder, path);
    const char *kind = bloodcast_kind_of(path);
    char *name = kind_name(kind), *size = S_ISDIR(st.st_mode) ? NULL : size_words(st.st_size), *dimensions = NULL;
    uint32_t w, h;
    if (!strncmp(kind, "image/", 6) && bloodcast_picture_size(path, &w, &h)) dimensions = bloodcast_format("%u × %u", w, h);
    pthread_mutex_lock(&opened_lock);
    read_opened();
    pthread_mutex_unlock(&opened_lock);
    time_t last = bloodcast_last_opened(path);
    char *when = last ? bloodcast_time_and_day(last) : NULL, *changed = bloodcast_time_and_day(st.st_mtime);
    add_fact(&all, "Where", where);
    add_fact(&all, "Kind", name ? name : kind);
    add_fact(&all, "Size", size);
    add_fact(&all, "Dimensions", dimensions);
    add_fact(&all, "Last opened", when);
    add_fact(&all, "Changed", changed);
    uint64_t wrote = bloodcast_put_text(all.data, out, cap);
    free(path), free(where), free(name), free(size), free(dimensions), free(when), free(changed), free(all.data);
    return wrote;
}

// The apps that open the file at `path`, the usual one first: lines of a path, a tab and a name.
uint64_t bloodcast_openers(const uint8_t *bytes, size_t len, uint8_t *out, size_t cap) {
    char *path = bloodcast_text_of(bytes, len), *apps[24], *names[24];
    size_t n = bloodcast_apps_for(bloodcast_kind_of(path), apps, 24), listed = 0;
    Text all = {};
    for (size_t i = 0; i < n; i++) {
        char *text = listed < 9 ? bloodcast_read_file(apps[i], NULL) : NULL, *name = text ? bloodcast_entry(text, "Desktop Entry", "Name", true) : NULL;
        bool again = !name || !*name;
        for (size_t k = 0; k < listed && !again; k++) again = !strcmp(names[k], name);
        if (!again) {
            char *line = bloodcast_format("%s%s\t%s", listed ? "\n" : "", apps[i], name);
            bloodcast_add(&all, line);
            free(line);
            names[listed++] = name;
        } else free(name);
        free(text), free(apps[i]);
    }
    for (size_t i = 0; i < listed; i++) free(names[i]);
    uint64_t wrote = bloodcast_put_text(all.data, out, cap);
    free(all.data), free(path);
    return wrote;
}

// --- The trash, where every file manager looks for it

// Puts `path` into the trash at `trash`. `below` is the folder its place is told from, or NULL for the user's own trash.
static bool put_in(const char *trash, const char *path, const char *below) {
    char *files = bloodcast_format("%s/files", trash), *info = bloodcast_format("%s/info", trash);
    mkdir(trash, 0700), mkdir(files, 0700), mkdir(info, 0700);
    const char *name = strrchr(path, '/') + 1, *dot = strrchr(name, '.');
    int stem = dot && dot != name ? (int)(dot - name) : (int)strlen(name);
    bool done = false;
    for (int i = 1; i < 10000 && !done; i++) {
        // A second one of the same name gets a number.
        char *as = i == 1 ? strdup(name) : bloodcast_format("%.*s.%d%s", stem, name, i, name + stem);
        char *note = bloodcast_format("%s/%s.trashinfo", info, as), *to = bloodcast_format("%s/%s", files, as);
        struct stat st;
        int fd = lstat(to, &st) == 0 ? -1 : open(note, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        bool taken = fd < 0 && (errno == EEXIST || lstat(to, &st) == 0);
        if (fd >= 0) {
            char *uri = bloodcast_uri_of(path), day[32];
            struct tm now;
            localtime_r(&(time_t){ time(NULL) }, &now);
            strftime(day, sizeof day, "%Y-%m-%dT%H:%M:%S", &now);
            // The address without "file://", and where the trash is on that disk, without the way there.
            char *base = below ? bloodcast_uri_of(below) : NULL;
            char *text = bloodcast_format("[Trash Info]\nPath=%s\nDeletionDate=%s\n", uri + 7 + (base ? strlen(base) - 7 + (strcmp(below, "/") != 0) : 0), day);
            done = write(fd, text, strlen(text)) == (ssize_t)strlen(text) && close(fd) == 0 && rename(path, to) == 0;
            if (!done) unlink(note);
            free(uri), free(base), free(text);
        }
        free(as), free(note), free(to);
        if (!taken && !done) break;
    }
    free(files), free(info);
    return done;
}

// Moves the file at `path` to the trash, from where it can be put back. Returns 0 when that did not work.
uint64_t bloodcast_trash(const uint8_t *bytes, size_t len) {
    char *path = bloodcast_text_of(bytes, len), *trash = bloodcast_format("%s/Trash", bloodcast_data_home());
    size_t n = strlen(path);
    while (n > 1 && path[n - 1] == '/') path[--n] = 0;
    struct stat file, home, up;
    bool done = false;
    mkdir(bloodcast_data_home(), 0700);
    if (*path == '/' && lstat(path, &file) == 0 && stat(bloodcast_data_home(), &home) == 0) {
        if (file.st_dev == home.st_dev) done = put_in(trash, path, NULL);
        if (!done) {
            // Another disk has a trash of its own, where it begins.
            char *top = strdup(path);
            for (char *slash; (slash = strrchr(top, '/')) && top[1];) {
                char was = slash == top ? slash[1] : *slash;
                if (slash == top) slash[1] = 0;
                else *slash = 0;
                if (stat(top, &up) || up.st_dev != file.st_dev) {
                    if (slash == top) slash[1] = was;
                    else *slash = was;
                    break;
                }
                if (slash == top) break;
            }
            char *shared = bloodcast_format("%s/.Trash", strcmp(top, "/") ? top : ""), *own = bloodcast_format("%s/%d", shared, (int)getuid()), *single = bloodcast_format("%s-%d", shared, (int)getuid());
            if (lstat(shared, &up) == 0 && S_ISDIR(up.st_mode) && up.st_mode & S_ISVTX) done = put_in(own, path, top);
            if (!done) done = put_in(single, path, top);
            free(top), free(shared), free(own), free(single);
        }
    }
    free(path), free(trash);
    return done;
}
