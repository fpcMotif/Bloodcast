// What lies behind the window, as far as Linux lets an app see it: the screen itself on X11 and on compositors
// that hand out pictures of it, else the wallpaper on desktops that tell which one it is.
#pragma once
#include "gpu.h"

typedef struct Behind Behind;

typedef struct {
    const uint8_t *pixels; // NULL once they were taken
    int   w, h;
    bool  bgr;   // blue comes first
    float x, y;  // where the frame begins in it
    float scale; // its pixels per point of the frame
    float left, top; // where on the screen it begins, in its own pixels
} BehindPicture;

// Where the window is: on X11 in pixels of the whole screen, else in points of `output`.
typedef struct {
    char  output[64];
    float x, y, w, h, scale, margin;
    bool  roams; // the user can move it, and will want glass wherever it goes
} BehindPlace;

Behind *bloodcast_behind_open(BloodcastGpuKind kind, void *wayland);
void    bloodcast_behind_close(Behind *b);
void    bloodcast_behind_place(Behind *b, const BehindPlace *at);
void    bloodcast_behind_expect(Behind *b);
// Looks at the screen. The window must not be on it yet.
bool    bloodcast_behind_look(Behind *b);
void    bloodcast_behind_forget(Behind *b);
// The window is going, but the screen may show it for a moment yet. `own` is the picture's pixels, which this frees.
void    bloodcast_behind_leave(Behind *b, uint8_t *own);
bool    bloodcast_behind_changed(Behind *b);
int     bloodcast_behind_fd(Behind *b);
const BehindPicture *bloodcast_behind_picture(Behind *b);
// The pixels are on the graphics card now. Where they lie is still known.
void    bloodcast_behind_taken(Behind *b);

// --- The two ways to see the screen. Both give the memory to free in `own`.

// The one Xlib connection of the app, which the renderer draws through as well. NULL without a display.
void *bloodcast_x11_display(void);
int   bloodcast_x11_depth(void *display, unsigned visual);
void  bloodcast_x11_size(int *w, int *h);
bool  bloodcast_x11_sees(void);
bool  bloodcast_x11_take(const BehindPlace *at, BehindPicture *out, uint8_t **own);

typedef struct Seer Seer;
Seer *bloodcast_wayland_open(void *display);
void  bloodcast_wayland_close(Seer *s);
bool  bloodcast_wayland_size(Seer *s, const char *output, int *w, int *h); // in pixels
bool  bloodcast_wayland_sees(const Seer *s);
bool  bloodcast_wayland_take(Seer *s, const BehindPlace *at, BehindPicture *out, uint8_t **own);
