// What the files of native/linux share.
#pragma once
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <dbus/dbus.h>
#include <xcb/xcb.h>

struct wl_display;
struct wl_interface;

// --- Text

// Bytes from Blood as a string to free, and a string as bytes for Blood: the byte count, or 0 when it does not fit.
char *bloodcast_text_of(const uint8_t *bytes, size_t len);
uint64_t bloodcast_put_text(const char *text, uint8_t *out, size_t cap);
void bloodcast_tell(const uint8_t *text, size_t len);
// Shows it ourselves for `ms`, where the desktop has no notifications (say.c). And whether this process was started to.
void bloodcast_say(const char *text, int32_t ms);
bool bloodcast_said(void);
uint64_t bloodcast_run(uint64_t own_rights, uint64_t keep, const uint8_t *command, size_t len);
// printf into a string to free.
char *bloodcast_format(const char *format, ...) __attribute__((format(printf, 1, 2)));

// Bytes that grow. All zeros is an empty one, `data` always ends with a zero that `len` does not count, and
// the owner frees `data`.
typedef struct {
    char *data;
    size_t len, cap;
} Text;
void bloodcast_add(Text *t, const char *more);
void bloodcast_add_bytes(Text *t, const void *more, size_t len);

#define MAKE_ROOM(all, count, cap, first) do { \
    if ((count) == (cap)) { \
        (cap) = (cap) ? (cap) * 2 : (first); \
        (all) = realloc((all), (size_t)(cap) * sizeof *(all)); \
        if (!(all)) abort(); \
    } \
} while (0)

// The whole of a small file, or NULL. To free.
char *bloodcast_read_file(const char *path, size_t *len);
// A line of our own that outlives the session, by its name: reads it, to free, or writes it, or with NULL drops it.
char *bloodcast_kept(const char *name);
void bloodcast_keep(const char *name, const char *text);
// Straight RGBA, not made smaller.
bool bloodcast_write_png(const char *path, const uint8_t *rgba, uint32_t w, uint32_t h);

// --- The loop. All but `bloodcast_on_main` and `bloodcast_wake_loop` belong to the main thread.

// Calls `ready` whenever `fd` has something to read, until it is forgotten.
void bloodcast_watch(int fd, void (*ready)(void *), void *data);
void bloodcast_unwatch(int fd);
// Calls `due` once, after `ms`. Zero names no timer.
unsigned bloodcast_after(uint32_t ms, void (*due)(void *), void *data);
void bloodcast_cancel(unsigned timer);
// Calls `run` on the main thread, soon.
void bloodcast_on_main(void (*run)(void *), void *data);
// Ends the loop's wait for something that reaches the app without an event Blood knows.
void bloodcast_wake_loop(void);
// Runs `work` on a thread of its own, one after another.
void bloodcast_in_background(void (*work)(void *), void *data);
// Calls `turn` before every wait, to send what is still held back. It returns whether something has come in
// already, which the wait would miss.
void bloodcast_each_turn(bool (*turn)(void));
// Takes what has come in, and waits for more for `ms` at most. Returns early once the loop is woken.
void bloodcast_pump(uint32_t ms);
// Whether `bloodcast_wake_loop` was called since the last time.
bool bloodcast_take_wake(void);
uint64_t bloodcast_now_ns(void);

// --- The desktop

int bloodcast_spawn_read(pid_t *pid, char *const *argv);
// The session's bus, or NULL. Only for the main thread. Answers to calls are taken by the loop.
DBusConnection *bloodcast_bus(void);
// Bloodcast's own socket to it, or -1. A new Bloodcast that takes our place keeps it for a moment, so that the icon in
// the bar is never gone, and leaves it once there is a new one.
int bloodcast_bus_fd(void);
void bloodcast_keep_old_bus(int fd);
void bloodcast_leave_old_bus(void);
// Has the loop listen to one more, which is ours alone, and ends it.
void bloodcast_join_bus(DBusConnection *with);
void bloodcast_part_bus(DBusConnection *with);
// Sends `call` and hands the answer to `done`, or NULL when none came. Takes over `call`.
void bloodcast_ask(DBusConnection *bus, DBusMessage *call, int timeout_ms, void (*done)(DBusMessage *, void *), void *data);
bool bloodcast_portal_listen(bool *listens, DBusHandleMessageFunction heard);
char *bloodcast_portal_request(const char *name);
bool bloodcast_portal_said(DBusMessage *m, char **awaited, uint32_t *said, DBusMessageIter *rest);
void bloodcast_add_option(DBusMessageIter *list, const char *key, int type, const void *value);
bool bloodcast_option(DBusMessageIter *dict, const char *key, int type, DBusMessageIter *value);
bool bloodcast_variant(DBusMessage *answer, int type, void *out);
void bloodcast_ask_version(const char *of, void (*done)(DBusMessage *, void *));

// The X server and its root window, or NULL and 0. On Wayland that is Xwayland's, if the desktop needs it.
xcb_connection_t *bloodcast_x(void);
xcb_window_t bloodcast_x_root(void);
xcb_atom_t bloodcast_x_atom(const char *name);
// A property's bytes and a zero after them, to free, or NULL.
void *bloodcast_x_property(xcb_window_t window, xcb_atom_t property, xcb_atom_t type, size_t *len);

// The Wayland display, or NULL on X11, and one of its globals, or NULL when the compositor lacks it.
struct wl_display *bloodcast_wl(void);
void *bloodcast_wl_bind(const struct wl_interface *interface, uint32_t version);
// The same for one called `name`, whose messages are those of `interface`.
void *bloodcast_wl_bind_as(const char *name, const struct wl_interface *interface, uint32_t version);

// The window the user came from, or 0 and NULL when it is not known.
struct zwlr_foreign_toplevel_handle_v1;
xcb_window_t bloodcast_target_window(void);
struct zwlr_foreign_toplevel_handle_v1 *bloodcast_target_toplevel(void);
// The windows of other apps on Wayland, the one in use first. 0 where the compositor does not tell. The words are
// good until the loop turns.
struct toplevel {
    struct zwlr_foreign_toplevel_handle_v1 *handle;
    uint64_t id;
    const char *title, *app;
    bool minimized, full_screen;
};
size_t bloodcast_toplevels(struct toplevel *out, size_t most);

// What a row of the menus does, as `menu_choice_at` in menus.blood has it.
enum { MENU_OPEN = 1, MENU_SETTINGS = 4, MENU_QUIT = 6 };
void bloodcast_choose(uint64_t row);
// For the icon in the bar: the desktop's colors are known now, or changed.
void bloodcast_tray_colors(void);
// The accent color in the low 24 bits, or 0, and the bit above them when the desktop is light.
uint64_t bloodcast_desktop_colors(void);

typedef enum { DESKTOP_OTHER, DESKTOP_GNOME, DESKTOP_KDE, DESKTOP_SWAY, DESKTOP_HYPRLAND, DESKTOP_COSMIC, DESKTOP_NIRI } Desktop;
Desktop bloodcast_desktop(void);

// Whether the user can choose a color from the screen, and is doing so now.
bool bloodcast_can_pick(void);
bool bloodcast_picks_color(void);

// How many files are still to be read or had a picture made of them.
uint64_t bloodcast_texts_unread(void);

// The path of the running program.
const char *bloodcast_self_path(void);
// The nth word this process was started with, or NULL, and whether the first after the program's name is `word`.
char *bloodcast_word(size_t n);
bool bloodcast_started_as(const char *word);
// Whether this process was started to fetch something. If so, it has done so when this returns.
bool bloodcast_fetched(void);
// A folder of the user's: `$XDG_…_HOME`, or `fallback` in the home folder. Never freed.
const char *bloodcast_config_home(void);
const char *bloodcast_cache_home(void);
const char *bloodcast_data_home(void);
const char *bloodcast_home(void);
