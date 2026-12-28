// What the native files share.
#import <AppKit/AppKit.h>
#include <stddef.h>
#include <stdint.h>

// Bytes from Blood as text, and text as bytes for Blood: the byte count, or 0 when it does not fit.
NSString *bloodcast_text_of(const uint8_t *bytes, size_t len);
uint64_t bloodcast_put_text(NSString *text, uint8_t *out, size_t cap);
// Ends the loop's wait for something that reaches the app without an event Blood knows.
void bloodcast_wake_loop(void);
// One of the interface icons, or nil.
NSImage *bloodcast_icon_named(NSString *name);
// The icon of the app or file at `path`, `pt` points wide, made in the background and handed over on the main thread.
void bloodcast_file_icon(NSString *path, CGFloat pt, CGFloat scale, void (^done)(NSImage *));
NSWindow *bloodcast_palette_window(void);
NSWindow *bloodcast_settings_window(void);
NSScreen *bloodcast_pointed_screen(void);
// The process the palette was opened over, or 0.
int64_t bloodcast_target(void);
// Copied pictures, for the hand-over to a fresh Bloodcast.
NSData *bloodcast_pictures_packed(void);
void bloodcast_pictures_unpack(const uint8_t *bytes, size_t len);
// How many screenshots are still to be read.
uint64_t bloodcast_texts_unread(void);
// Works around a fault of Metal on Intel Macs. To be called before the first window.
void bloodcast_whole_letters(void);
// The emoji `text` in the middle of a square, see native/mac/emoji.m.
uint64_t bloodcast_emoji_draw(NSString *text, float box, float pt, float scale, uint8_t *out, size_t cap);
// The path of the running program.
const char *bloodcast_self_path(void);
// Whether the user is choosing a colour from the screen, see system.m.
bool bloodcast_picks_color(void);
// Whether another app is in front while the palette has the keyboard, see menusearch.m.
uint64_t bloodcast_menus_lent(void);
