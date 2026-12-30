// What the files about other programs' windows share. Each kind of desktop fills in one `struct desktop`.
#pragma once
#include "host.h"

struct box { int64_t x, y, w, h; };

struct window {
    uint64_t id;
    struct box at;
    // It has a fixed size, is in full screen, is minimized, or is on another desktop.
    bool fixed, full, small, away;
    char title[400], app[200];
};

enum act { ACT_RAISE, ACT_CLOSE, ACT_MINIMIZE, ACT_SHOW, ACT_FULL, ACT_MAXIMIZE, ACT_BACK, ACT_DESKTOP };

struct desktop {
    // See `Windows.powers` in windows.blood.
    uint64_t powers;
    // Lists the windows of other programs, the one used last first, and the usable part of each display. Returns how many
    // windows there are.
    size_t (*look)(struct window *windows, size_t most, struct box *rooms, size_t *room_count);
    // Moves a window and puts the frame it has then into `to`.
    bool (*move)(uint64_t id, struct box *to);
    bool (*act)(uint64_t id, enum act what);
};

uint64_t bloodcast_window_powers(void);
uint64_t bloodcast_take_listed(char **text, uint8_t *out, size_t cap);

#define MAX_WINDOWS 400
#define MAX_ROOMS 16

extern const struct desktop bloodcast_on_x11, bloodcast_on_sway, bloodcast_on_hyprland, bloodcast_on_kwin, bloodcast_on_wlr, bloodcast_on_wlr_tiled;
bool bloodcast_is_sway(void);
bool bloodcast_is_hyprland(void);
bool bloodcast_is_kwin(void);
bool bloodcast_has_buttons(void);
bool bloodcast_kwin_front(char **app, char **title);
void bloodcast_kwin_raise_own(void);
