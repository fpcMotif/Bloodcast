// Desktop files, what kinds of files there are, and which apps open them (desktop.c, mime.c, launch.c).
#pragma once
#include "host.h"

// The folders that may hold `applications`, `icons` and `mime`: the user's own, then the system's. NULL ends the list.
const char *const *bloodcast_data_dirs(void);
// Where the user keeps, say, "XDG_DOCUMENTS_DIR", or NULL when that is nowhere of its own. `key` must stay. From any
// thread.
const char *bloodcast_user_folder(const char *key);
// `$XDG_CURRENT_DESKTOP` has this name in it.
bool bloodcast_desktop_is(const char *name);

// The value of `key` in `[group]` of a file in the format of desktop files, unescaped and to free, or NULL. With
// `shown` it is the one in the user's language.
char *bloodcast_entry(const char *text, const char *group, const char *key, bool shown);
// The path of the desktop file called `id`, to free, or NULL.
char *bloodcast_desktop_file(const char *id);

// What kind of file it is, such as "image/png". Never freed.
const char *bloodcast_kind_of(const char *path);
// The same by its name alone, or NULL. From any thread.
const char *bloodcast_kind_by_name(const char *name);
// The icon's name for such a kind, and a plainer one for it.
void bloodcast_kind_icons(const char *kind, char *own, char *plain, size_t cap);
// The desktop files of the apps that open such files, or links of "x-scheme-handler/…", the usual one first. Returns
// how many there are, each to free.
size_t bloodcast_apps_for(const char *kind, char **out, size_t most);

// Starts the app of a desktop file, with a file or link to open or NULL, or one of its `[Desktop Action …]`s. Returns
// the number of the run, or 0 when it did not start.
uint64_t bloodcast_launch(const char *desktop_file, const char *what, const char *action);
// Whether there is a program of that name.
bool bloodcast_in_path(const char *name);
