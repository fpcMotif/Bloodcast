// The parts of Bloodcast that need macOS directly: Liquid Glass controls, opening things, running
// commands, the clipboard and its privacy marks, pasting, shortcuts, the login item and the screen lock.
//
// Layers, bottom to top: Blood's panel glass, a dark scrim, Blood's Metal view (search field and
// rows), one NSGlassEffectView per control, then Blood's overlay Metal view (control labels). The
// glass therefore bends the rows that scroll beneath it. It never takes clicks.
#import "shared.h"
#import <Carbon/Carbon.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#import <ServiceManagement/ServiceManagement.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <crt_externs.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <malloc/malloc.h>
#include <os/lock.h>
#include <signal.h>
#include <spawn.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>

#define MAX_CONTROLS 4
// The place of the menu among them, as `sync_glass` in native.blood gives them.
#define MENU_CONTROL 3

#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
API_AVAILABLE(macos(26.0))
@interface BloodcastGlass : NSGlassEffectView
@end
@implementation BloodcastGlass
- (NSView *)hitTest:(NSPoint)point { (void)point; return nil; }
@end
#endif

static __weak NSView *g_root;
static NSView *g_scrim;
static CAGradientLayer *g_fade;
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
static BloodcastGlass *g_controls[MAX_CONTROLS] API_AVAILABLE(macos(26.0));
#endif

static NSView *metal_view_in(NSView *root) {
    for (NSView *v in root.subviews) {
        if ([v.className isEqualToString:@"UiMetalView"]) return v;
    }
    return nil;
}

// The palette is the app's one panel; the settings window is an ordinary titled one.
NSWindow *bloodcast_palette_window(void) {
    if (g_root.window) return g_root.window;
    for (NSWindow *w in NSApp.windows) {
        if ([w isKindOfClass:NSPanel.class] && metal_view_in(w.contentView)) return w;
    }
    return nil;
}

NSScreen *bloodcast_pointed_screen(void) {
    NSPoint at = NSEvent.mouseLocation;
    for (NSScreen *s in NSScreen.screens) if (NSMouseInRect(at, s.frame, NO)) return s;
    return NSScreen.mainScreen;
}

NSString *bloodcast_text_of(const uint8_t *bytes, size_t len) {
    return [[NSString alloc] initWithBytes:bytes length:len encoding:NSUTF8StringEncoding];
}

// Writes `text` as UTF-8. Returns the byte count, or 0 when there is none or it does not fit.
uint64_t bloodcast_put_text(NSString *text, uint8_t *out, size_t cap) {
    NSData *d = [text dataUsingEncoding:NSUTF8StringEncoding];
    if (!d || d.length > cap) return 0;
    memcpy(out, d.bytes, d.length);
    return d.length;
}

uint64_t bloodcast_hand_out(NSString *text, uint8_t *out, size_t cap) {
    size_t need = [text lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
    return need > cap ? need : bloodcast_put_text(text, out, cap);
}

// Writes what two file names have in common when the disk takes one for the other: "Straße" and "STRASSE", or
// letters with their marks apart. Returns its length.
uint64_t bloodcast_name_key(const uint8_t *name, size_t len, uint8_t *out, size_t cap) {
    @autoreleasepool {
        NSMutableString *m = [bloodcast_text_of(name, len).decomposedStringWithCanonicalMapping mutableCopy];
        if (!m) return 0;
        CFStringFold((__bridge CFMutableStringRef)m, kCFCompareCaseInsensitive, NULL);
        return bloodcast_put_text(m.precomposedStringWithCanonicalMapping, out, cap);
    }
}

// Fades the bottom `fade_h` points of the row layer, so rows dissolve beneath the footer.
static void sync_fade(NSView *metal, float fade_h) {
    CGFloat h = metal.bounds.size.height;
    if (!(h > 0.0)) return;
    if (!g_fade) {
        g_fade = [CAGradientLayer layer];
        g_fade.colors = @[(id)NSColor.blackColor.CGColor, (id)NSColor.blackColor.CGColor,
                          (id)[NSColor colorWithWhite:0.0 alpha:0.12].CGColor];
    }
    bool top_down = metal.layer.contentsAreFlipped || metal.isFlipped;
    g_fade.startPoint = CGPointMake(0.5, top_down ? 0.0 : 1.0);
    g_fade.endPoint = CGPointMake(0.5, top_down ? 1.0 : 0.0);
    g_fade.locations = @[@0.0, @(1.0 - fade_h / h), @1.0];
    if (!CGRectEqualToRect(g_fade.frame, metal.layer.bounds)) g_fade.frame = metal.layer.bounds;
    if (metal.layer.mask != g_fade) metal.layer.mask = g_fade;
}

// Has VoiceOver say `text`, once it is done with what the user typed.
void bloodcast_announce(const uint8_t *text, size_t len) {
    @autoreleasepool {
        NSWindow *w = bloodcast_palette_window();
        NSString *t = bloodcast_text_of(text, len);
        if (w && t) NSAccessibilityPostNotificationWithUserInfo(w, NSAccessibilityAnnouncementRequestedNotification, @{NSAccessibilityAnnouncementKey: t, NSAccessibilityPriorityKey: @(NSAccessibilityPriorityMedium)});
    }
}

uint64_t bloodcast_less_motion(void) { return NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion; }
uint64_t bloodcast_more_contrast(void) { return NSWorkspace.sharedWorkspace.accessibilityDisplayShouldIncreaseContrast; }

static NSColor *scrim_color(CGFloat alpha) { return [NSColor colorWithSRGBRed:0.055 green:0.043 blue:0.045 alpha:alpha]; }

#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
API_AVAILABLE(macos(26.0))
static void set_menu_glass(BloodcastGlass *g, CGFloat radius) {
    bool clear = !bloodcast_more_contrast();
    g.style = clear ? NSGlassEffectViewStyleClear : NSGlassEffectViewStyleRegular;
    g.wantsLayer = YES;
    g.layer.cornerRadius = radius;
    g.layer.cornerCurve = kCACornerCurveContinuous;
    g.layer.backgroundColor = clear ? scrim_color(0.65).CGColor : nil;
}
#endif

// Fades in the menu on a palette that was there already. Its words fade with it, in `draw`. The words of the
// other controls come at once, so their glass does too: without it they would stand bare on the rows.
static void appear(NSView *control) {
    if (!control.window.visible || bloodcast_less_motion()) return;
    control.wantsLayer = YES;
    CABasicAnimation *fade = [CABasicAnimation animationWithKeyPath:@"opacity"];
    fade.fromValue = @0.0;
    fade.toValue = @1.0;
    fade.duration = 0.12;
    fade.timingFunction = [CAMediaTimingFunction functionWithName:kCAMediaTimingFunctionEaseOut];
    [control.layer addAnimation:fade forKey:@"appear"];
}

// What `bloodcast_tell` shows.
static NSPanel *g_tell;

// Shows the palette, which has its first picture already. Its glass is there at once, and the words fade in while they
// rise the last few points. macOS moves them by itself, so nothing that keeps Bloodcast busy can hold them up. Keys
// reach it from the start, and hiding never waits for anything. What was still told near the bottom of the screen would
// lie over it.
void bloodcast_arrive(void) {
    static bool warm;
    bool moves = warm && !bloodcast_less_motion(), rises = true;
    [g_tell close];
    g_tell = nil;
    NSWindow *w = bloodcast_palette_window();
    if (!w || w.visible) return;
    // The first window of a program can keep macOS busy for a moment right after it came up. A fade would stand still
    // halfway then, so after a rest the palette is there at once.
    warm = true;
    if (moves) {
        for (NSView *v in w.contentView.subviews) {
            if (![v.layer isKindOfClass:CAMetalLayer.class]) continue;
            CABasicAnimation *fade = [CABasicAnimation animationWithKeyPath:@"opacity"], *rise = [CABasicAnimation animationWithKeyPath:@"transform.translation.y"];
            fade.fromValue = @0.4;
            rise.fromValue = @-5.0;
            CAAnimationGroup *both = [CAAnimationGroup animation];
            both.animations = rises ? @[fade, rise] : @[fade];
            both.duration = 0.1;
            // Its first moment is held until it starts, or the whole picture shows for an instant before it.
            both.fillMode = kCAFillModeBackwards;
            both.timingFunction = [CAMediaTimingFunction functionWithControlPoints:0.2 :0.9 :0.3 :1.0];
            [v.layer addAnimation:both forKey:@"arrive"];
            // The one above has the words on the glass, which stays where it is.
            rises = false;
        }
        // Before the window comes up, for the same reason.
        [CATransaction flush];
    }
    // On screen now, and not only after Bloodcast became the active app, which takes longer than all of this.
    [w orderFrontRegardless];
    [CATransaction flush];
}

// Lays the scrim (black at `scrim_alpha`), the bottom fade, and one glass control for each
// (x, y, w, h, corner radius) in `rects`, in points from the window's top left. A control with no
// size is hidden. Returns 1, or 0 when native glass is unavailable.
uint64_t bloodcast_glass_sync(float scrim_alpha, float fade_h, const float *rects, size_t count) {
    if (![NSThread isMainThread]) return 0;
#if __MAC_OS_X_VERSION_MAX_ALLOWED >= 260000
    if (@available(macOS 26.0, *)) {
        NSView *root = g_root;
        NSView *metal = root ? metal_view_in(root) : nil;
        if (!metal) {
            root = bloodcast_palette_window().contentView;
            metal = root ? metal_view_in(root) : nil;
            if (!metal) return 0;
            g_root = root;
            [g_scrim removeFromSuperview];
            g_scrim = nil;
            for (int i = 0; i < MAX_CONTROLS; i++) { [g_controls[i] removeFromSuperview]; g_controls[i] = nil; }
        }
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        if (!g_scrim) {
            g_scrim = [[NSView alloc] initWithFrame:root.bounds];
            g_scrim.wantsLayer = YES;
            g_scrim.autoresizingMask = NSViewWidthSizable | NSViewHeightSizable;
            [root addSubview:g_scrim positioned:NSWindowBelow relativeTo:metal];
        }
        g_scrim.layer.backgroundColor = scrim_color(scrim_alpha).CGColor;
        sync_fade(metal, fade_h);
        size_t n = count / 5;
        for (size_t i = 0; i < MAX_CONTROLS; i++) {
            const float *r = rects + i * 5;
            if (i >= n || !(r[2] > 0.0f) || !(r[3] > 0.0f)) { g_controls[i].hidden = YES; continue; }
            CGFloat y = root.isFlipped ? r[1] : root.bounds.size.height - r[1] - r[3];
            NSRect frame = NSMakeRect(r[0], y, r[2], r[3]);
            BloodcastGlass *g = g_controls[i];
            if (!g) {
                g = [[BloodcastGlass alloc] initWithFrame:frame];
                g.style = NSGlassEffectViewStyleRegular;
                g.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
                [root addSubview:g positioned:NSWindowAbove relativeTo:metal];
                g_controls[i] = g;
                g.hidden = YES;
            }
            if (g.hidden) {
                g.hidden = NO;
                if (i == MENU_CONTROL) { set_menu_glass(g, r[4]); appear(g); }
            }
            g.cornerRadius = r[4];
            if (!NSEqualRects(g.frame, frame)) g.frame = frame;
        }
        [CATransaction commit];
        return 1;
    }
#endif
    return 0;
}

// Blood's loop has no autorelease pool of its own, so what AppKit hands out would stay until Bloodcast quits.
// Called once at the start of every turn, this lets go of the turn before. These two calls are what
// @autoreleasepool compiles to.
extern void *objc_autoreleasePoolPush(void);
extern void objc_autoreleasePoolPop(void *pool);

// Without an AppKit window, thumbnail completions still need the main run loop.
void bloodcast_offscreen_turn(void) {
    CFRunLoopRunInMode(kCFRunLoopDefaultMode, 0.001, true);
}

void bloodcast_turn(void) {
    static void *pool;
    if (pool) objc_autoreleasePoolPop(pool);
    pool = objc_autoreleasePoolPush();
}

// Gives back the memory of the hidden palette's frames, up to five pictures of the whole window, or with
// `rest` 0 makes room for them again before the next one is drawn. A Metal layer lets go of its frames when
// its size changes, and ignores an empty size.
void bloodcast_rest(uint64_t rest) {
    @autoreleasepool {
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        for (NSView *v in bloodcast_palette_window().contentView.subviews) {
            if (![v.layer isKindOfClass:CAMetalLayer.class]) continue;
            CAMetalLayer *layer = (CAMetalLayer *)v.layer;
            CGFloat scale = layer.contentsScale;
            CGSize full = CGSizeMake(round(v.bounds.size.width * scale), round(v.bounds.size.height * scale));
            layer.drawableSize = rest || full.width < 1.0 || full.height < 1.0 ? CGSizeMake(1.0, 1.0) : full;
        }
        [CATransaction commit];
    }
    if (rest) malloc_zone_pressure_relief(NULL, 0);
}

// How far local time is ahead of UTC, in seconds.
int64_t bloodcast_utc_offset(void) { return (int64_t)NSTimeZone.localTimeZone.secondsFromGMT; }

// Writes how dates are written in `locale`, such as fr-FR, or by the user when it is empty: the lines that
// `date_words` reads. Returns their length, or 0 for a locale that macOS doesn't know.
uint64_t bloodcast_date_words(const uint8_t *locale, size_t len, uint8_t *out, size_t cap) {
    @autoreleasepool {
        NSDateFormatter *f = [NSDateFormatter new];
        if (len > 0) {
            NSString *name = [bloodcast_text_of(locale, len) stringByReplacingOccurrencesOfString:@"-" withString:@"_"];
            if (!name || ![NSLocale.availableLocaleIdentifiers containsObject:name]) return 0;
            f.locale = [NSLocale localeWithLocaleIdentifier:name];
        } else {
            f.locale = NSLocale.autoupdatingCurrentLocale;
        }
        NSMutableArray<NSString *> *lines = [NSMutableArray array];
        for (NSArray<NSString *> *words in @[f.monthSymbols, f.shortMonthSymbols, f.weekdaySymbols, f.shortWeekdaySymbols, @[f.AMSymbol ?: @"", f.PMSymbol ?: @""]]) [lines addObject:[words componentsJoinedByString:@"\t"]];
        f.dateStyle = NSDateFormatterMediumStyle;
        f.timeStyle = NSDateFormatterNoStyle;
        [lines addObject:f.dateFormat];
        f.dateStyle = NSDateFormatterNoStyle;
        f.timeStyle = NSDateFormatterShortStyle;
        [lines addObject:f.dateFormat];
        f.dateStyle = NSDateFormatterMediumStyle;
        [lines addObject:f.dateFormat];
        return bloodcast_put_text([lines componentsJoinedByString:@"\n"], out, cap);
    }
}

// Asks the running app at `path` to quit; it can still show its save sheet. macOS may report another
// path for an app than the one it was found under, so its identifier counts too, but never its name
// alone: another app can share that. Returns how many instances were asked.
uint64_t bloodcast_quit_app(const uint8_t *path, size_t len) {
    NSString *p = bloodcast_text_of(path, len).stringByResolvingSymlinksInPath;
    if (!p.length) return 0;
    NSString *identifier = [NSBundle bundleWithPath:p].bundleIdentifier;
    uint64_t n = 0;
    for (NSRunningApplication *app in NSWorkspace.sharedWorkspace.runningApplications) {
        if (app.activationPolicy != NSApplicationActivationPolicyRegular) continue;
        NSString *at = app.bundleURL.path.stringByResolvingSymlinksInPath;
        bool same = [at isEqualToString:p] || (identifier && [app.bundleIdentifier isEqualToString:identifier]
                                               && [at.lastPathComponent isEqualToString:p.lastPathComponent]);
        if (same && [app terminate]) n++;
    }
    return n;
}

// Selects a file in Finder. Returns 0 when it is gone.
uint64_t bloodcast_reveal(const uint8_t *path, size_t len) {
    NSString *s = bloodcast_text_of(path, len);
    if (!s.length || ![NSFileManager.defaultManager fileExistsAtPath:s]) return 0;
    [NSWorkspace.sharedWorkspace activateFileViewerSelectingURLs:@[[NSURL fileURLWithPath:s]]];
    return 1;
}

// Runs that went wrong and that nobody has asked about yet, as run number * 256 + exit code. Only the
// main thread touches them.
#define MAX_FAILURES 16
static uint64_t g_failures[MAX_FAILURES];
static size_t g_failure_count;
static uint64_t g_runs;
// What is still under way: commands, openings and pastes. Only the main thread counts.
static int g_under_way;

static void note_failure(uint64_t run, int code) {
    if (g_failure_count < MAX_FAILURES) g_failures[g_failure_count++] = run * 256 + (uint64_t)(code & 255);
}

// The next run that went wrong, or 0.
uint64_t bloodcast_run_failure(void) {
    if (g_failure_count == 0) return 0;
    uint64_t first = g_failures[0];
    memmove(g_failures, g_failures + 1, --g_failure_count * sizeof *g_failures);
    return first;
}

// Opens a file, folder or app when `what` is an absolute path, else a link, and `as_text` in the user's
// text editor. This goes on in the background: it returns a run number at once, or 0 when the file is
// gone or no app takes such links.
uint64_t bloodcast_open(uint64_t as_text, const uint8_t *what, size_t len) {
    NSString *s = bloodcast_text_of(what, len);
    if (!s.length) return 0;
    NSWorkspace *ws = NSWorkspace.sharedWorkspace;
    NSURL *url = [s hasPrefix:@"/"] ? [NSURL fileURLWithPath:s] : [NSURL URLWithString:s];
    if (!url) return 0;
    if (url.isFileURL ? ![NSFileManager.defaultManager fileExistsAtPath:url.path] : ![ws URLForApplicationToOpenURL:url]) return 0;
    uint64_t run = ++g_runs;
    void (^done)(NSRunningApplication *, NSError *) = ^(NSRunningApplication *app, NSError *error) {
        (void)app;
        dispatch_async(dispatch_get_main_queue(), ^{
            g_under_way--;
            if (error) note_failure(run, 1);
        });
    };
    g_under_way++;
    NSWorkspaceOpenConfiguration *how = [NSWorkspaceOpenConfiguration configuration];
    NSURL *editor = as_text ? [ws URLForApplicationToOpenContentType:UTTypePlainText] : nil;
    if (editor) [ws openURLs:@[url] withApplicationAtURL:editor configuration:how completionHandler:done];
    else if (url.isFileURL && [url.pathExtension isEqualToString:@"app"]) [ws openApplicationAtURL:url configuration:how completionHandler:done];
    else [ws openURL:url configuration:how completionHandler:done];
    return run;
}

// What runs printed that have ended, until Bloodcast takes it.
static NSMutableDictionary<NSNumber *, NSData *> *g_printed;
static NSMutableArray<NSNumber *> *g_over;
// The most bytes that are kept of one.
#define MOST_PRINTED 262144

// Keeps the start of what was written to the file `kept`, and closes it.
static void note_printed(uint64_t run, int code, int kept) {
    NSMutableData *text = [NSMutableData dataWithLength:MOST_PRINTED];
    ssize_t n = pread(kept, text.mutableBytes, MOST_PRINTED, 0);
    close(kept);
    text.length = n > 0 ? (NSUInteger)n : 0;
    if (!g_printed) { g_printed = [NSMutableDictionary dictionary]; g_over = [NSMutableArray array]; }
    g_printed[@(run)] = text;
    [g_over addObject:@(run * 256 + (uint64_t)(code & 255))];
}

// The next run that ended whose output was kept, with its exit code, or 0.
uint64_t bloodcast_run_over(void) {
    NSNumber *first = g_over.firstObject;
    if (!first) return 0;
    [g_over removeObjectAtIndex:0];
    return first.unsignedLongLongValue;
}

// Writes what `run` printed, once. Returns how many bytes that is.
uint64_t bloodcast_run_text(uint64_t run, uint8_t *out, size_t cap) {
    NSData *text = g_printed[@(run)];
    [g_printed removeObjectForKey:@(run)];
    size_t n = text.length < cap ? text.length : cap;
    if (n) memcpy(out, text.bytes, n);
    return n;
}

// A file without a name for what a command prints. Unlike a pipe it never fills up, and nobody waits for
// something that the command left running.
static int unnamed_file(void) {
    char path[PATH_MAX];
    snprintf(path, sizeof path, "%s/bloodcast.XXXXXX", NSTemporaryDirectory().fileSystemRepresentation);
    int fd = mkstemp(path);
    if (fd >= 0) unlink(path);
    return fd;
}

// Runs `command` through `zsh -lc`, in its own session and without input. What it prints goes nowhere, or is
// kept for `bloodcast_run_text`: with `keep` 1 its output, with 2 its error messages too. Returns its run number,
// or 0 when it did not start.
//
// macOS lets a child use its parent's permissions, such as Accessibility. With `own_rights` the child
// gives them up and has to ask for its own. The call for that is private, so it is looked up at run
// time, and without it such a command does not run at all.
uint64_t bloodcast_run(uint64_t own_rights, uint64_t keep, const uint8_t *command, size_t len) {
    NSString *text = bloodcast_text_of(command, len);
    if (!text.length || memchr(command, 0, len)) return 0;
    int (*disclaim)(posix_spawnattr_t *, int) = NULL;
    if (own_rights) {
        disclaim = (int (*)(posix_spawnattr_t *, int))dlsym(RTLD_DEFAULT, "responsibility_spawnattrs_setdisclaim");
        if (!disclaim) return 0;
    }
    posix_spawnattr_t attr;
    posix_spawn_file_actions_t files;
    if (posix_spawnattr_init(&attr) != 0) return 0;
    if (posix_spawn_file_actions_init(&files) != 0) { posix_spawnattr_destroy(&attr); return 0; }
    int kept = keep ? unnamed_file() : -1;
    sigset_t none, usual;
    sigemptyset(&none);
    sigfillset(&usual);
    sigdelset(&usual, SIGKILL);
    sigdelset(&usual, SIGSTOP);
    short flags = POSIX_SPAWN_SETSID | POSIX_SPAWN_CLOEXEC_DEFAULT | POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF;
    char *argv[] = {"zsh", "-lc", (char *)text.UTF8String, NULL};
    pid_t pid = 0;
    int bad = keep && kept < 0 ? EIO : posix_spawnattr_setflags(&attr, flags);
    if (!bad) bad = posix_spawnattr_setsigmask(&attr, &none);
    if (!bad) bad = posix_spawnattr_setsigdefault(&attr, &usual);
    if (!bad && disclaim) bad = disclaim(&attr, 1);
    if (!bad) bad = posix_spawn_file_actions_addopen(&files, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    if (!bad) bad = keep ? posix_spawn_file_actions_adddup2(&files, kept, STDOUT_FILENO)
                         : posix_spawn_file_actions_addopen(&files, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
    if (!bad) bad = keep == 2 ? posix_spawn_file_actions_adddup2(&files, kept, STDERR_FILENO)
                              : posix_spawn_file_actions_addopen(&files, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    // Start in the home folder, as a terminal does: the app itself runs in "/". The newer name of this
    // call needs macOS 26.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    if (!bad) bad = posix_spawn_file_actions_addchdir_np(&files, NSHomeDirectory().fileSystemRepresentation);
#pragma clang diagnostic pop
    if (!bad) bad = posix_spawn(&pid, "/bin/zsh", &files, &attr, argv, *_NSGetEnviron());
    posix_spawn_file_actions_destroy(&files);
    posix_spawnattr_destroy(&attr);
    if (bad) {
        if (kept >= 0) close(kept);
        return 0;
    }
    uint64_t run = ++g_runs;
    // Collect it when it ends: that prevents zombies and tells whether it worked.
    dispatch_source_t ended = dispatch_source_create(DISPATCH_SOURCE_TYPE_PROC, (uintptr_t)pid, DISPATCH_PROC_EXIT, dispatch_get_main_queue());
    dispatch_source_set_event_handler(ended, ^{
        int status = 0;
        waitpid(pid, &status, 0);
        dispatch_source_cancel(ended);
        g_under_way--;
        int code = WIFSIGNALED(status) ? 128 + WTERMSIG(status) : WEXITSTATUS(status);
        if (keep) note_printed(run, code, kept);
        else if (code != 0) note_failure(run, code);
    });
    dispatch_resume(ended);
    g_under_way++;
    return run;
}

// The clipboard's change count, negative while its owner marks the content as secret or temporary (the
// nspasteboard.org types password managers set, and the older ones that some apps still use). An app may add
// its mark a moment after the text, and the count stays the same then: only the sign flips.
int64_t bloodcast_clipboard_stamp(void) {
    int64_t lent = bloodcast_lent_stamp();
    if (lent) return lent;
    NSPasteboard *pb = NSPasteboard.generalPasteboard;
    int64_t count = (int64_t)pb.changeCount + 1;
    long long now, was;
    if (sscanf([pb stringForType:BloodcastPutBack].UTF8String ?: "", "%lld %lld", &now, &was) == 2 && now == count) count = llabs(was);
    NSArray *marks = @[@"org.nspasteboard.ConcealedType", @"org.nspasteboard.TransientType",
                       @"org.nspasteboard.AutoGeneratedType", @"com.agilebits.onepassword",
                       @"net.antelle.keeweb", @"de.petermaurer.TransientPasteboardType", @"com.typeit4me.clipping", @"Pasteboard generator type"];
    return [pb availableTypeFromArray:marks] ? -count : count;
}

// Marks what Bloodcast just copied as a secret, so that apps that keep copies leave it alone.
void bloodcast_mark_secret(void) {
    NSPasteboard *pb = NSPasteboard.generalPasteboard;
    [pb addTypes:@[@"org.nspasteboard.ConcealedType"] owner:nil];
    [pb setData:NSData.data forType:@"org.nspasteboard.ConcealedType"];
}

// Copies the clipboard's text, for a `stamp` just returned by `bloodcast_clipboard_stamp`. Returns its
// byte count, 0 when there is none or it does not fit, or -1 when the clipboard changed or was marked
// while being read, so that the text may not belong to `stamp`.
int64_t bloodcast_clipboard_text(int64_t stamp, uint8_t *out, size_t cap) {
    @autoreleasepool {
        NSPasteboard *pb = NSPasteboard.generalPasteboard;
        NSInteger count = pb.changeCount;
        NSString *text = [pb stringForType:NSPasteboardTypeString];
        if (bloodcast_clipboard_stamp() != stamp || bloodcast_lent_stamp() || pb.changeCount != count) return -1;
        return (int64_t)bloodcast_put_text(text, out, cap);
    }
}

// Whether macOS refuses to let this app read the clipboard.
uint64_t bloodcast_clipboard_denied(void) {
    if (@available(macOS 15.4, *)) return NSPasteboard.generalPasteboard.accessBehavior == NSPasteboardAccessBehaviorAlwaysDeny;
    return 0;
}

// Locks the screen at once. macOS has no public call for this, so it is looked up at run time. It
// answers 0 when it worked, and starts out from EINVAL. Returns 1 only then.
uint64_t bloodcast_lock_screen(void) {
    void *lib = dlopen("/System/Library/PrivateFrameworks/login.framework/Versions/Current/login", RTLD_LAZY);
    int (*lock)(void) = lib ? (int (*)(void))dlsym(lib, "SACLockScreenImmediate") : NULL;
    return lock && lock() == 0 ? 1 : 0;
}

// Whether Bloodcast opens at login: 0 no, 1 yes, 2 once allowed in System Settings, 3 not possible,
// because it does not run from an app bundle.
uint64_t bloodcast_login_item(void) {
    if (!NSBundle.mainBundle.bundleIdentifier) return 3;
    switch (SMAppService.mainAppService.status) {
        case SMAppServiceStatusEnabled: return 1;
        case SMAppServiceStatusRequiresApproval: return 2;
        default: return 0;
    }
}

// Turns opening at login on or off, and returns the state after it.
uint64_t bloodcast_set_login_item(uint64_t on) {
    uint64_t now = bloodcast_login_item();
    if (now == 3) return now;
    if (on) [SMAppService.mainAppService registerAndReturnError:nil];
    else [SMAppService.mainAppService unregisterAndReturnError:nil];
    now = bloodcast_login_item();
    if (now == 2) [SMAppService openSystemSettingsLoginItems];
    return now;
}

// Whether macOS opened the app at login, when nobody asked to see the palette.
static bool g_at_login;
static bool g_launched;

__attribute__((constructor)) static void watch_launch(void) {
    [NSNotificationCenter.defaultCenter addObserverForName:NSApplicationDidFinishLaunchingNotification object:nil queue:nil usingBlock:^(NSNotification *n) {
        (void)n;
        g_launched = true;
        NSAppleEventDescriptor *e = NSAppleEventManager.sharedAppleEventManager.currentAppleEvent;
        g_at_login = e.eventID == kAEOpenApplication && [e paramDescriptorForKeyword:keyAEPropData].enumCodeValue == keyAELaunchedAsLogInItem;
    }];
}

uint64_t bloodcast_opened_at_login(void) { return g_at_login; }

// When another copy of Bloodcast is running, has it show its palette and returns 1.
uint64_t bloodcast_hand_over(void) {
    NSString *identifier = NSBundle.mainBundle.bundleIdentifier;
    if (!identifier) return 0;
    for (NSRunningApplication *app in [NSRunningApplication runningApplicationsWithBundleIdentifier:identifier]) {
        if (app.processIdentifier == getpid() || app.terminated || !app.bundleURL) continue;
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        [NSWorkspace.sharedWorkspace openApplicationAtURL:app.bundleURL configuration:[NSWorkspaceOpenConfiguration configuration]
                                        completionHandler:^(NSRunningApplication *a, NSError *e) { (void)a; (void)e; dispatch_semaphore_signal(done); }];
        dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC));
        return 1;
    }
    return 0;
}

// Writes the app's version, or nothing outside an app bundle.
uint64_t bloodcast_app_names(const uint8_t *paths, size_t len, uint8_t *out, size_t cap) {
    @autoreleasepool {
        NSArray<NSString *> *all = [bloodcast_text_of(paths, len) componentsSeparatedByString:@"\0"];
        NSMutableArray<NSString *> *names = [all mutableCopy];
        dispatch_apply(all.count, DISPATCH_APPLY_AUTO, ^(size_t i) {
            NSString *name = [NSFileManager.defaultManager displayNameAtPath:all[i]];
            // Finder can be set to show the ending.
            if ([name.pathExtension isEqualToString:@"app"]) name = name.stringByDeletingPathExtension;
            @synchronized (names) { names[i] = name; }
        });
        return bloodcast_put_text([names componentsJoinedByString:@"\0"], out, cap);
    }
}

uint64_t bloodcast_version(uint8_t *out, size_t cap) {
    return bloodcast_put_text([NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleShortVersionString"], out, cap);
}

// The app that was in front when the palette opened; pasting goes there and nowhere else.
static pid_t g_target;

// Writes the frontmost app's name, or nothing when that is this app or none is. With `remember`, it becomes the
// paste target. Returns the byte count.
uint64_t bloodcast_front_app(uint64_t remember, uint8_t *out, size_t cap) {
    NSRunningApplication *app = NSWorkspace.sharedWorkspace.frontmostApplication;
    // The login window stands in when the app in front ended and no other came forward.
    if (app.processIdentifier == getpid() || [app.bundleIdentifier isEqualToString:@"com.apple.loginwindow"]) app = nil;
    if (remember) g_target = app ? app.processIdentifier : 0;
    return bloodcast_put_text(app.localizedName, out, cap);
}

// The process the palette was opened over, or 0.
int64_t bloodcast_target(void) { return g_target; }

// macOS 27.3 lets people allow an app to control only some others, and gave the question "which?" these
// names. They are looked up at run time, because releases may be built with an older SDK.
static NSString *ax_name(const char *name) {
    CFStringRef *at = (CFStringRef *)dlsym(RTLD_DEFAULT, name);
    return at ? (__bridge NSString *)*at : nil;
}

// Whether macOS lets Bloodcast control the app with this bundle identifier, or every app for nil.
static bool trusted(NSString *app, bool ask) {
    NSMutableDictionary *options = [@{(__bridge NSString *)kAXTrustedCheckOptionPrompt: @(ask)} mutableCopy];
    NSString *which = ax_name("kAXTrustedCheckOptionTargetBundleIdentifier"), *every = ax_name("kAXTrustedCheckTargetAllApplications");
    if (which && every) options[which] = app ?: every;
    return AXIsProcessTrustedWithOptions((__bridge CFDictionaryRef)options);
}

// Where macOS lets Bloodcast press keys: 0 nowhere, 1 in some apps, 2 in all.
uint64_t bloodcast_paste_rights(void) {
    return trusted(nil, false) ? 2 : AXIsProcessTrusted() ? 1 : 0;
}

static bool can_paste_into(pid_t target) {
    if (target <= 0) return false;
    if (trusted(nil, false)) return true;
    NSString *app = [NSRunningApplication runningApplicationWithProcessIdentifier:target].bundleIdentifier;
    return app && trusted(app, false);
}

// Whether macOS lets Bloodcast press keys in the app remembered by `bloodcast_front_app`. There is none
// when Bloodcast was opened from Applications.
uint64_t bloodcast_can_paste(void) { return can_paste_into(g_target); }

// The answer to `bloodcast_ask_around`, until it is taken, and the paste target it is about, 0 before the first.
static os_unfair_lock g_around_lock = OS_UNFAIR_LOCK_INIT;
static NSString *g_around;
static bool g_asking;
static pid_t g_asked_over;

// Finds out in the background whether Bloodcast may paste into the app remembered by `bloodcast_front_app`, what it
// may do with windows, and which apps run. macOS takes longer over that than over showing the palette. The answer
// comes through `bloodcast_around`.
void bloodcast_ask_around(void) {
    pid_t target = g_target;
    static uint64_t asked;
    os_unfair_lock_lock(&g_around_lock);
    bool known = g_asked_over == target && (g_asking || g_around);
    uint64_t mine = known ? 0 : ++asked;
    if (!known) { g_asked_over = target; g_asking = true; g_around = nil; }
    os_unfair_lock_unlock(&g_around_lock);
    if (known) return;
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
        @autoreleasepool {
            NSMutableString *all = [NSMutableString stringWithFormat:@"%d\t%llu\n", can_paste_into(target), bloodcast_window_powers()];
            for (NSRunningApplication *app in NSWorkspace.sharedWorkspace.runningApplications) {
                NSString *path = app.bundleURL.path;
                if (path && app.activationPolicy == NSApplicationActivationPolicyRegular) [all appendFormat:@"%@\n", path];
            }
            os_unfair_lock_lock(&g_around_lock);
            if (mine == asked) { g_around = all; g_asking = false; }
            os_unfair_lock_unlock(&g_around_lock);
            dispatch_async(dispatch_get_main_queue(), ^{ bloodcast_wake_loop(); });
        }
    });
}

// Writes that answer, once: a line with 1 when Bloodcast may paste, else 0, a tab and `bloodcast_window_powers`, then
// the bundle path of each running app. Returns the length, or 0 while there is nothing new. When `out` is too small it only returns the length.
uint64_t bloodcast_around(uint8_t *out, size_t cap) {
    os_unfair_lock_lock(&g_around_lock);
    NSString *all = g_around;
    size_t need = [all lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
    if (need <= cap) g_around = nil;
    os_unfair_lock_unlock(&g_around_lock);
    return need > cap ? need : bloodcast_put_text(all, out, cap);
}

// Loads in the background what the first picture needs, while the main thread makes the window: the graphics driver
// and the system font, in the sizes and weights of view.blood.
void bloodcast_hurry(void) {
    dispatch_queue_t q = dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0);
    dispatch_async(q, ^{ @autoreleasepool { (void)[MTLCreateSystemDefaultDevice() newCommandQueue]; } });
    dispatch_async(q, ^{
        @autoreleasepool {
            static const struct { CGFloat pt, weight; } kinds[] = {{20, 0}, {13, 0}, {13, 0.23}, {12, 0}, {12, 0.23}, {11, 0.23}, {11, 0.3}};
            uint8_t px[64 * 32];
            CGContextRef c = CGBitmapContextCreate(px, 64, 32, 8, 64, NULL, (CGBitmapInfo)kCGImageAlphaOnly);
            for (size_t i = 0; c && i < sizeof kinds / sizeof *kinds; i++) {
                NSDictionary *how = @{NSFontAttributeName: [NSFont systemFontOfSize:kinds[i].pt weight:kinds[i].weight]};
                CTLineRef line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)[[NSAttributedString alloc] initWithString:@"Bloodcast" attributes:how]);
                CGContextSetTextPosition(c, 2, 8);
                CTLineDraw(line, c);
                CFRelease(line);
            }
            CGContextRelease(c);
        }
    });
}

// Whether our settings window still has to make room for System Settings.
static bool g_step_aside;

// Once System Settings shows its window, moves ours beside it, on the side with more room, so that what
// to do there stays in sight. Leaves it alone when nothing is covered.
void bloodcast_step_aside(void) {
    if (!g_step_aside) return;
    NSWindow *ours = bloodcast_settings_window();
    NSRunningApplication *theirs = [NSRunningApplication runningApplicationsWithBundleIdentifier:@"com.apple.systempreferences"].firstObject;
    if (!ours || !theirs) return;
    NSArray *all = CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID));
    for (NSDictionary *w in all) {
        CGRect r;
        if ([w[(__bridge NSString *)kCGWindowOwnerPID] intValue] != theirs.processIdentifier || [w[(__bridge NSString *)kCGWindowLayer] intValue] != 0) continue;
        if (!CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)w[(__bridge NSString *)kCGWindowBounds], &r) || r.size.width < 300) continue;
        g_step_aside = false;
        r.origin.y = NSMaxY(NSScreen.screens.firstObject.frame) - CGRectGetMaxY(r);
        NSRect f = ours.frame, room = ours.screen.visibleFrame;
        if (!NSIntersectsRect(f, r) || !NSIntersectsRect(room, r)) return;
        bool left = NSMinX(r) - NSMinX(room) >= NSMaxX(room) - NSMaxX(r);
        f.origin.x = left ? MAX(NSMinX(room), NSMinX(r) - f.size.width - 12) : MIN(NSMaxX(room) - f.size.width, NSMaxX(r) + 12);
        [ours setFrameOrigin:f.origin];
        return;
    }
}

// Asks macOS for that permission and opens its page in System Settings. Since 27.3 macOS shows no
// question of its own: it only offers the app behind the page's + button. Returns 1 then.
uint64_t bloodcast_ask_paste(void) {
    void (^ask)(void) = ^{
        g_step_aside = true;
        trusted(nil, true);
        CGRequestPostEventAccess();
        [NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:@"x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility"]];
    };
    // A permission given to an older build stays listed but no longer counts, so take it off the list.
    NSString *me = NSBundle.mainBundle.bundleIdentifier;
    NSTask *reset = [NSTask new];
    reset.executableURL = [NSURL fileURLWithPath:@"/usr/bin/tccutil"];
    reset.arguments = @[@"reset", @"Accessibility", me ?: @""];
    reset.standardOutput = reset.standardError = NSFileHandle.fileHandleWithNullDevice;
    reset.terminationHandler = ^(NSTask *t) { (void)t; dispatch_async(dispatch_get_main_queue(), ask); };
    if (!me || bloodcast_paste_rights() || ![reset launchAndReturnError:nil]) ask();
    return ax_name("kAXTrustedCheckTargetAllApplications") ? 1 : 0;
}

// The key that types `ch` in the current keyboard layout, or `fallback` when no key does. Layouts such
// as "Dvorak - QWERTY Command" move their keys while Cmd is held.
static CGKeyCode key_for(UniChar ch, bool cmd, CGKeyCode fallback) {
    TISInputSourceRef source = TISCopyCurrentASCIICapableKeyboardLayoutInputSource();
    CFDataRef data = source ? TISGetInputSourceProperty(source, kTISPropertyUnicodeKeyLayoutData) : NULL;
    CGKeyCode found = fallback;
    if (data) {
        const UCKeyboardLayout *layout = (const UCKeyboardLayout *)CFDataGetBytePtr(data);
        for (CGKeyCode k = 0; k < 50; k++) {
            UInt32 dead = 0;
            UniChar typed[4];
            UniCharCount n = 0;
            OSStatus ok = UCKeyTranslate(layout, k, kUCKeyActionDown, cmd ? (cmdKey >> 8) & 0xFF : 0, LMGetKbdType(),
                                         kUCKeyTranslateNoDeadKeysMask, &dead, 4, &n, typed);
            if (ok == noErr && n == 1 && typed[0] == ch) { found = k; break; }
        }
    }
    if (source) CFRelease(source);
    return found;
}

uint64_t bloodcast_key_code(uint64_t ch, uint64_t cmd, uint64_t fallback) {
    return key_for((UniChar)ch, cmd != 0, (CGKeyCode)fallback);
}

// Whether macOS itself uses a shortcut, such as Cmd+Space for Spotlight. `mods` has Blood's bits: Cmd 1,
// Shift 2, Option 4, Control 8.
uint64_t bloodcast_shortcut_taken(uint64_t code, uint64_t mods) {
    UInt32 want = (mods & 1 ? cmdKey : 0) | (mods & 2 ? shiftKey : 0) | (mods & 4 ? optionKey : 0) | (mods & 8 ? controlKey : 0);
    CFArrayRef list = NULL;
    if (CopySymbolicHotKeys(&list) != noErr || !list) return 0;
    for (NSDictionary *k in (__bridge_transfer NSArray *)list) {
        if (![k[(__bridge NSString *)kHISymbolicHotKeyEnabled] boolValue]) continue;
        UInt32 m = [k[(__bridge NSString *)kHISymbolicHotKeyModifiers] unsignedIntValue] & (cmdKey | shiftKey | optionKey | controlKey);
        if ([k[(__bridge NSString *)kHISymbolicHotKeyCode] unsignedLongLongValue] == code && m == want) return 1;
    }
    return 0;
}

uint64_t bloodcast_shortcut_by_hand(void) { return 0; }

// Whether another app keeps a shortcut for itself, so that macOS would accept it here and never deliver it. An
// app that merely has the same one can't be noticed: then both answer.
uint64_t bloodcast_shortcut_kept(uint64_t code, uint64_t mods) {
    UInt32 with = (mods & 1 ? cmdKey : 0) | (mods & 2 ? shiftKey : 0) | (mods & 4 ? optionKey : 0) | (mods & 8 ? controlKey : 0);
    EventHotKeyRef ref = NULL;
    OSStatus said = RegisterEventHotKey((UInt32)code, with, (EventHotKeyID){'BLtr', 1}, GetApplicationEventTarget(), kEventHotKeyExclusive, &ref);
    if (ref) UnregisterEventHotKey(ref);
    return said == eventHotKeyExistsErr;
}

void bloodcast_press_command(CGKeyCode key, pid_t pid) {
    CGEventSourceRef source = CGEventSourceCreate(kCGEventSourceStateCombinedSessionState);
    for (int down = 1; down >= 0; down--) {
        CGEventRef e = CGEventCreateKeyboardEvent(source, key, down == 1);
        if (!e) continue;
        CGEventSetFlags(e, kCGEventFlagMaskCommand);
        // Straight to the app: the palette has the keyboard.
        if (pid) CGEventPostToPid(pid, e);
        // Keys posted lower down do not arrive when only some apps are allowed.
        else CGEventPost(kCGSessionEventTap, e);
        CFRelease(e);
    }
    if (source) CFRelease(source);
}

// Presses an arrow key `count` times, for a cursor that goes back into what was pasted: left, or right in text
// that runs from right to left.
static void press_arrow(int64_t count) {
    CGKeyCode key = count < 0 ? kVK_RightArrow : kVK_LeftArrow;
    CGEventSourceRef source = CGEventSourceCreate(kCGEventSourceStateCombinedSessionState);
    for (int64_t i = 0; i < 2 * llabs(count); i++) {
        CGEventRef e = CGEventCreateKeyboardEvent(source, key, i % 2 == 0);
        if (!e) continue;
        // Without the modifiers that are still held from a shortcut.
        CGEventSetFlags(e, kCGEventFlagMaskNumericPad | kCGEventFlagMaskSecondaryFn);
        CGEventPost(kCGSessionEventTap, e);
        CFRelease(e);
    }
    if (source) CFRelease(source);
}

static bool target_in_front(void) {
    return g_target > 0 && NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier == g_target;
}

// Waits up to half a second for the target to come forward. If another app does instead, nothing is
// pressed, and the text stays on the clipboard.
static void paste_when_ready(int tries, int64_t back) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        if (!target_in_front()) {
            if (tries > 0) paste_when_ready(tries - 1, back);
            else g_under_way--;
            return;
        }
        // Its window needs a moment more to take the keyboard.
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 40 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
            if (target_in_front()) bloodcast_press_command(key_for('v', true, kVK_ANSI_V), 0);
            if (back == 0) {
                g_under_way--;
                return;
            }
            // Some apps paste a moment after the key.
            dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 120 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
                if (target_in_front()) press_arrow(back);
                g_under_way--;
            });
        });
    });
}

// The most characters that the cursor goes back. Farther away, it stays at the end.
#define MOST_BACK 2000

// Presses Cmd+V in the app remembered by `bloodcast_front_app`, once the palette has made way for it, and then
// moves the cursor `back` characters.
uint64_t bloodcast_paste(int64_t back) {
    if (g_target <= 0 || !bloodcast_can_paste()) return 0;
    g_under_way++;
    paste_when_ready(25, llabs(back) > MOST_BACK ? 0 : back);
    return 1;
}

// Says `text` near the bottom of the screen for some seconds. It takes neither clicks nor the keyboard, and
// shows while the app is hidden.
static void tell_for(const uint8_t *text, size_t len, int64_t seconds) {
    @autoreleasepool {
        NSTextField *words = [NSTextField labelWithString:bloodcast_text_of(text, len) ?: @""];
        words.font = [NSFont systemFontOfSize:13 weight:NSFontWeightMedium];
        words.lineBreakMode = NSLineBreakByTruncatingMiddle;
        NSSize fit = words.fittingSize;
        NSRect room = bloodcast_pointed_screen().visibleFrame;
        CGFloat w = MIN(ceil(fit.width), 480), h = ceil(fit.height);
        NSRect f = NSMakeRect(round(NSMidX(room) - w / 2 - 16), NSMinY(room) + 80, w + 32, h + 20);
        NSPanel *panel = [[NSPanel alloc] initWithContentRect:f styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel backing:NSBackingStoreBuffered defer:NO];
        panel.releasedWhenClosed = NO;
        panel.canHide = NO;
        panel.hidesOnDeactivate = NO;
        panel.ignoresMouseEvents = YES;
        panel.opaque = NO;
        panel.backgroundColor = NSColor.clearColor;
        panel.level = NSStatusWindowLevel;
        panel.collectionBehavior = NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary | NSWindowCollectionBehaviorIgnoresCycle;
        panel.appearance = [NSAppearance appearanceNamed:NSAppearanceNameDarkAqua];
        NSView *back = [[NSView alloc] initWithFrame:NSMakeRect(0, 0, f.size.width, f.size.height)];
        back.wantsLayer = YES;
        back.layer.backgroundColor = [NSColor colorWithWhite:0.11 alpha:0.94].CGColor;
        back.layer.cornerRadius = f.size.height / 2;
        words.frame = NSMakeRect(16, 10, w, h);
        [back addSubview:words];
        panel.contentView = back;
        [g_tell close];
        g_tell = panel;
        [panel orderFrontRegardless];
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, seconds * (int64_t)NSEC_PER_SEC), dispatch_get_main_queue(), ^{
            if (g_tell != panel) return;
            [panel close];
            g_tell = nil;
        });
    }
}

void bloodcast_tell(const uint8_t *text, size_t len) { tell_for(text, len, 2); }

// A timer is up: the same for longer, with a sound, and said aloud by VoiceOver.
void bloodcast_ring(const uint8_t *text, size_t len) {
    @autoreleasepool {
        NSSound *sound = [NSSound soundNamed:@"Glass"];
        if (![sound play]) NSBeep();
        tell_for(text, len, 8);
        NSAccessibilityPostNotificationWithUserInfo(NSApp, NSAccessibilityAnnouncementRequestedNotification, @{NSAccessibilityAnnouncementKey: bloodcast_text_of(text, len) ?: @"", NSAccessibilityPriorityKey: @(NSAccessibilityPriorityHigh)});
    }
}

// Icons are drawn here at their exact pixel size, because Blood's own icon path scales app icons from
// 64 pixels in one step and blends edges in linear light, which looks blotchy at 1x.

static double to_linear(double c) { return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); }

CGContextRef bloodcast_bitmap(uint8_t *px, size_t w, size_t h) {
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef c = CGBitmapContextCreate(px, w, h, 8, w * 4, cs, (CGBitmapInfo)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(cs);
    return c;
}

static void draw_image(CGContextRef c, NSImage *image, NSRect at) {
    NSGraphicsContext *before = NSGraphicsContext.currentContext;
    NSGraphicsContext.currentContext = [NSGraphicsContext graphicsContextWithCGContext:c flipped:NO];
    NSGraphicsContext.currentContext.imageInterpolation = NSImageInterpolationHigh;
    [image drawInRect:at fromRect:NSZeroRect operation:NSCompositingOperationSourceOver fraction:1.0];
    NSGraphicsContext.currentContext = before;
}

// The interface icons, as SVG by name.
static const struct { const char *name, *svg; } k_icons[] = {
#include "../own.inc"
#include "../drawn.inc"
#include "../icons.inc"
};

NSImage *bloodcast_icon_named(NSString *name) {
    for (size_t i = 0; i < sizeof k_icons / sizeof *k_icons; i++) {
        if (![name isEqualToString:@(k_icons[i].name)]) continue;
        return [[NSImage alloc] initWithData:[NSData dataWithBytes:k_icons[i].svg length:strlen(k_icons[i].svg)]];
    }
    return nil;
}

// The coverage of icon `name` at `pt` points in a side x side box, one byte per pixel. Of sixteen
// sub-pixel positions around the centre it keeps the one with the crispest edges.
static NSData *icon_coverage(NSString *name, double pt, double scale, size_t side) {
    NSImage *image = bloodcast_icon_named(name);
    if (!image) return nil;
    NSSize size = NSMakeSize(round(pt * scale), round(pt * scale));
    image.size = size;
    NSMutableData *best = nil;
    double best_score = -1.0;
    for (int step = 0; step < 16; step++) {
        NSMutableData *px = [NSMutableData dataWithLength:side * side * 4];
        CGContextRef c = bloodcast_bitmap(px.mutableBytes, side, side);
        if (!c) return nil;
        double x = floor((side - size.width) / 2.0) + (step % 4) * 0.25, y = floor((side - size.height) / 2.0) + (step / 4) * 0.25;
        draw_image(c, image, NSMakeRect(x, y, size.width, size.height));
        CGContextRelease(c);
        const uint8_t *p = px.bytes;
        double score = 0.0;
        for (size_t i = 0; i < side * side; i++) score += (double)p[i * 4 + 3] * p[i * 4 + 3];
        if (score > best_score) { best_score = score; best = px; }
    }
    NSMutableData *out = [NSMutableData dataWithLength:side * side];
    const uint8_t *p = best.bytes;
    uint8_t *q = out.mutableBytes;
    for (size_t i = 0; i < side * side; i++) q[i] = p[i * 4 + 3];
    return out;
}

// Menus. Blood builds a menu bar (app, Edit, View, Window) with its first window and keeps pointers into the
// Edit and Window menus, so rows are added to that bar and it is never replaced.
#define ROW_REMOVED 8

@interface BloodcastMenus : NSObject
@end

static BloodcastMenus *g_menus;
static NSMenu *g_icon_menu;
static NSStatusItem *g_icon;
static NSString *g_icon_rows;
static uint64_t g_choice;

// Ends the loop's wait for something that reaches the app without an event Blood knows.
void bloodcast_wake_loop(void) {
    NSEvent *wake = [NSEvent otherEventWithType:NSEventTypeApplicationDefined location:NSZeroPoint modifierFlags:0 timestamp:0
                                   windowNumber:0 context:nil subtype:0 data1:0 data2:0];
    [NSApp postEvent:wake atStart:NO];
}

// Keeps the choice for the loop: a row pressed by VoiceOver, or the icon dragged away.
static void choose(uint64_t row) {
    g_choice = row;
    bloodcast_wake_loop();
}

// Gets `url` and gives its body to `done` on the main thread, or nil when that failed or it was longer than
// `most`. Nothing is kept: no cookies, no cache, no login.
static void fetch(const uint8_t *url, size_t len, NSString *accept, NSUInteger most, void (^done)(NSData *)) {
    static NSURLSession *session;
    if (!session) {
        NSURLSessionConfiguration *how = NSURLSessionConfiguration.ephemeralSessionConfiguration;
        how.timeoutIntervalForRequest = 15;
        how.timeoutIntervalForResource = 30;
        how.HTTPShouldSetCookies = NO;
        how.URLCache = nil;
        how.HTTPAdditionalHeaders = @{@"User-Agent": @"Bloodcast"};
        session = [NSURLSession sessionWithConfiguration:how];
    }
    NSMutableURLRequest *ask = [NSMutableURLRequest requestWithURL:[NSURL URLWithString:bloodcast_text_of(url, len)]];
    [ask setValue:accept forHTTPHeaderField:@"Accept"];
    [[session dataTaskWithRequest:ask completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
        BOOL ok = !error && [response isKindOfClass:NSHTTPURLResponse.class] && ((NSHTTPURLResponse *)response).statusCode == 200
                  && [response.URL.scheme isEqualToString:@"https"] && data.length <= most;
        dispatch_async(dispatch_get_main_queue(), ^{
            done(ok ? data : nil);
            bloodcast_wake_loop();
        });
    }] resume];
}

static NSString *g_latest;

// Asks `url`, GitHub's record of the latest release, for its version number. The answer comes through
// `bloodcast_latest`.
void bloodcast_ask_latest(const uint8_t *url, size_t len) {
    g_latest = nil;
    fetch(url, len, @"application/vnd.github+json", 4 << 20, ^(NSData *data) {
        id told = data ? [NSJSONSerialization JSONObjectWithData:data options:0 error:nil] : nil;
        id name = [told isKindOfClass:NSDictionary.class] ? told[@"tag_name"] : nil;
        g_latest = [name isKindOfClass:NSString.class] && [name length] <= 24 ? name : @"";
    });
}

// Writes the version GitHub told, once. Returns its length, 0 when there was no usable answer, or -1 while
// there is none yet.
int64_t bloodcast_latest(uint8_t *out, size_t cap) {
    NSString *tag = g_latest;
    if (!tag) return -1;
    g_latest = nil;
    return (int64_t)bloodcast_put_text(tag, out, cap);
}

static NSData *g_rates;

// Asks `url` for the exchange rates. The answer comes through `bloodcast_rates`.
void bloodcast_ask_rates(const uint8_t *url, size_t len) {
    g_rates = nil;
    fetch(url, len, @"application/json", 65536, ^(NSData *data) { g_rates = data ?: NSData.data; });
}

// Writes the file with the rates, once. Returns its length, 0 when none came, or -1 while there is none yet.
int64_t bloodcast_rates(uint8_t *out, size_t cap) {
    NSData *data = g_rates;
    if (!data) return -1;
    g_rates = nil;
    if (data.length > cap) return 0;
    [data getBytes:out length:data.length];
    return (int64_t)data.length;
}

static int64_t g_right = -1;

// Where the palette was right-clicked since the last call, as x * 65536 + y in whole points from its top left,
// or -1. Blood has no message for the right button, so the first call begins to listen for it.
int64_t bloodcast_right_click(void) {
    static id monitor;
    if (!monitor) {
        monitor = [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskRightMouseDown | NSEventMaskLeftMouseDown handler:^NSEvent *(NSEvent *e) {
            BOOL right = e.type == NSEventTypeRightMouseDown || (e.modifierFlags & NSEventModifierFlagControl);
            NSView *metal = right && e.window && e.window == bloodcast_palette_window() ? metal_view_in(e.window.contentView) : nil;
            if (!metal) return e;
            NSPoint p = [metal convertPoint:e.locationInWindow fromView:nil];
            if (!NSPointInRect(p, metal.bounds)) return e;
            g_right = (int64_t)p.x * 65536 + (int64_t)p.y;
            bloodcast_wake_loop();
            return e;
        }];
    }
    int64_t at = g_right;
    g_right = -1;
    return at;
}

// Presses and releases the right button, or the left one with Control, at a point of the palette, for the
// self-check.
void bloodcast_right_press(float x, float y, uint64_t control) {
    NSWindow *w = bloodcast_palette_window();
    NSView *metal = metal_view_in(w.contentView);
    if (!metal) return;
    NSPoint at = [metal convertPoint:NSMakePoint(x, y) toView:nil];
    NSEventType types[] = { control ? NSEventTypeLeftMouseDown : NSEventTypeRightMouseDown, control ? NSEventTypeLeftMouseUp : NSEventTypeRightMouseUp };
    NSEvent *down = [NSEvent mouseEventWithType:types[0] location:at modifierFlags:control ? NSEventModifierFlagControl : 0 timestamp:NSProcessInfo.processInfo.systemUptime
                                   windowNumber:w.windowNumber context:nil eventNumber:0 clickCount:1 pressure:1];
    NSEvent *up = [NSEvent mouseEventWithType:types[1] location:at modifierFlags:down.modifierFlags timestamp:down.timestamp + 0.08
                                 windowNumber:w.windowNumber context:nil eventNumber:0 clickCount:1 pressure:0];
    [NSApp postEvent:down atStart:NO];
    // A finger takes about this long.
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 80 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{ [NSApp postEvent:up atStart:NO]; });
}

@implementation BloodcastMenus
- (void)choose:(NSMenuItem *)row { choose((uint64_t)row.tag); }
- (void)observeValueForKeyPath:(NSString *)path ofObject:(id)object change:(NSDictionary *)change context:(void *)context {
    (void)path; (void)change; (void)context;
    // Our own switch changes it too, but then the setting is off already.
    if (object == g_icon && !g_icon.visible) choose(ROW_REMOVED);
}
@end

// Adds rows to `menu`, from `at` on: lines of number, key, modifiers and words, or empty for a separator.
static void add_rows(NSMenu *menu, NSInteger at, NSString *rows) {
    NSArray<NSString *> *lines = [rows componentsSeparatedByString:@"\n"];
    for (NSUInteger i = 0; i + 1 < lines.count; i++) {
        NSArray<NSString *> *p = [lines[i] componentsSeparatedByString:@"\t"];
        NSMenuItem *row = NSMenuItem.separatorItem;
        if (p.count == 4) {
            unichar key = (unichar)p[1].integerValue;
            NSInteger mods = p[2].integerValue;
            row = [[NSMenuItem alloc] initWithTitle:p[3] action:@selector(choose:) keyEquivalent:key ? [NSString stringWithCharacters:&key length:1] : @""];
            row.keyEquivalentModifierMask = (mods & 1 ? NSEventModifierFlagCommand : 0) | (mods & 2 ? NSEventModifierFlagShift : 0)
                                          | (mods & 4 ? NSEventModifierFlagOption : 0) | (mods & 8 ? NSEventModifierFlagControl : 0);
            row.target = g_menus;
            row.tag = p[0].integerValue;
        }
        [menu insertItem:row atIndex:at++];
    }
}

// Puts Bloodcast's rows into the app menu, a Help menu and the menu behind the icon. The first two are made
// once, and not before there is a menu bar. Returns whether they are there.
uint64_t bloodcast_set_menus(const uint8_t *app, size_t app_len, const uint8_t *help, size_t help_len, const uint8_t *icon, size_t icon_len) {
    static bool in_bar;
    NSMenu *bar = NSApp.mainMenu;
    if (!g_menus) {
        g_menus = [BloodcastMenus new];
        g_icon_menu = [[NSMenu alloc] initWithTitle:@"Bloodcast"];
    }
    if (!in_bar && bar.numberOfItems) {
        in_bar = true;
        add_rows(bar.itemArray[0].submenu, 0, bloodcast_text_of(app, app_len));
        // The View menu holds only Enter Full Screen, which no window here can do.
        for (NSMenuItem *top in bar.itemArray) {
            if ([top.submenu indexOfItemWithTarget:nil andAction:@selector(toggleFullScreen:)] >= 0) { [bar removeItem:top]; break; }
        }
        NSMenuItem *top = [bar addItemWithTitle:@"Help" action:nil keyEquivalent:@""];
        top.submenu = [[NSMenu alloc] initWithTitle:@"Help"];
        add_rows(top.submenu, 0, bloodcast_text_of(help, help_len));
        NSApp.helpMenu = top.submenu;
    }
    NSString *rows = bloodcast_text_of(icon, icon_len);
    if (![rows isEqualToString:g_icon_rows]) {
        g_icon_rows = rows;
        [g_icon_menu removeAllItems];
        add_rows(g_icon_menu, 0, rows);
    }
    return in_bar;
}

// Shows (1) or hides (0) the icon in the menu bar, or dims it (2). Returns whether it is there, as far as macOS tells: it says
// nothing when the user has not allowed it in System Settings, Menu Bar.
uint64_t bloodcast_menu_icon(uint64_t show) {
    if (show && !g_icon && g_menus) {
        g_icon = [NSStatusBar.systemStatusBar statusItemWithLength:NSSquareStatusItemLength];
        g_icon.autosaveName = @"Bloodcast";
        // Bloodcast works without it, so Cmd-dragging it away is fine.
        g_icon.behavior = NSStatusItemBehaviorRemovalAllowed;
        NSImage *mark = bloodcast_icon_named(@"bloodcast");
        mark.template = YES;
        mark.accessibilityDescription = @"Bloodcast";
        g_icon.button.image = mark;
        g_icon.menu = g_icon_menu;
        g_icon.visible = YES;
        [g_icon addObserver:g_menus forKeyPath:@"visible" options:0 context:NULL];
    }
    if (g_icon && g_icon.visible != (show != 0)) g_icon.visible = show != 0;
    g_icon.button.appearsDisabled = show == 2;
    return g_icon.visible;
}

// Resting: Bloodcast without any window. See rest.blood.

// Blood sets the app up with its first window, and takes it for one with a Dock icon until it is told
// otherwise. Bloodcast is running by then, so neither happens again, or the icon would flash in the Dock.
@interface BloodcastApp : NSApplication
@end
@implementation BloodcastApp {
    BOOL _launched, _settled;
}
- (void)finishLaunching {
    if (_launched) return;
    _launched = YES;
    [super finishLaunching];
}
- (BOOL)setActivationPolicy:(NSApplicationActivationPolicy)policy {
    if (_launched && !_settled) {
        // The first request for no Dock icon says that the window is there.
        _settled = policy == NSApplicationActivationPolicyAccessory;
        return YES;
    }
    return [super setActivationPolicy:policy];
}
@end

static bool g_reopened;

@interface BloodcastRest : NSObject <NSApplicationDelegate>
@end
@implementation BloodcastRest
- (BOOL)applicationShouldHandleReopen:(NSApplication *)app hasVisibleWindows:(BOOL)any {
    (void)app; (void)any;
    g_reopened = true;
    bloodcast_wake_loop();
    return NO;
}
@end

// Which file this process was started from, to notice when an update took its place.
static struct stat g_self;

const char *bloodcast_self_path(void) {
    static char path[4096];
    uint32_t cap = sizeof path;
    return _NSGetExecutablePath(path, &cap) == 0 ? path : NULL;
}

// Starts the app without a window. Blood's first window replaces the delegate.
void bloodcast_start(void) {
    static BloodcastRest *delegate;
    @autoreleasepool {
        if (bloodcast_self_path()) stat(bloodcast_self_path(), &g_self);
        bloodcast_whole_letters();
        [BloodcastApp sharedApplication];
        delegate = [BloodcastRest new];
        NSApp.delegate = delegate;
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory];
        [NSApp finishLaunching];
        // How it was opened comes with the first events.
        for (int i = 0; i < 20 && !g_launched; i++) {
            NSEvent *e = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate dateWithTimeIntervalSinceNow:0.01] inMode:NSDefaultRunLoopMode dequeue:YES];
            if (e) [NSApp sendEvent:e];
        }
    }
}

// Whether the user opened the app again, once.
uint64_t bloodcast_reopened(void) {
    bool was = g_reopened;
    g_reopened = false;
    return was;
}

// A new start was tried, and did not work.
static bool g_gave_up;

// Whether a new start would lose something under way, or a shortcut pressed just then: it waits until the
// user pauses.
uint64_t bloodcast_busy(void) {
    return g_gave_up || bloodcast_texts_unread() > 0 || g_under_way > 0 || bloodcast_clipboard_lent() || g_failure_count > 0 || g_over.count > 0 || g_tell.visible || bloodcast_picks_color()
        || CGEventSourceSecondsSinceLastEventType(kCGEventSourceStateCombinedSessionState, kCGAnyInputEventType) < 5.0;
}

// Icons that were drawn before anybody asked, one after another: two numbers with the lengths of what follows, what
// the icon is of, and its pixels. A fresh Bloodcast gets those of the first view from the one it replaces, because
// drawing them is slow in a new process.
static NSData *g_ready;
// Those for the next one.
static NSMutableData *g_kept;
// One of them does not look like that any more.
static bool g_outdated;

// Calls `each` with every one of `icons`, until it returns false.
static void ready_icons(NSData *icons, bool (^each)(NSData *of, NSData *px)) {
    uint8_t *at = (uint8_t *)icons.bytes;
    size_t left = icons.length;
    uint32_t n[2];
    while (left > sizeof n) {
        memcpy(n, at, sizeof n);
        at += sizeof n;
        left -= sizeof n;
        if (n[0] > left || n[1] > left - n[0]) return;
        if (!each([NSData dataWithBytesNoCopy:at length:n[0] freeWhenDone:NO], [NSData dataWithBytesNoCopy:at + n[0] length:n[1] freeWhenDone:NO])) return;
        at += (size_t)n[0] + n[1];
        left -= (size_t)n[0] + n[1];
    }
}

#define FRESH @"--fresh"

// What a new Bloodcast gets from the one it replaces: memory that both have, with the copies after this.
struct handover {
    _Atomic uint32_t state; // 0 offered, 1 taken by the new one, 2 taken back by the old one
    pid_t old;
    uint64_t length;
    uint64_t pictures; // How many bytes of copied pictures follow the text.
    uint64_t icons; // And how many of drawn icons after those.
    uint32_t reopened; // The user opened the app while the old one was already leaving.
};

// Takes the place of the app's delegate while a process is on its way out. When the user opens the app then,
// macOS first makes this process the active one, and tells it why a little later.
@interface BloodcastLeaving : NSObject <NSApplicationDelegate>
@property(nonatomic) BOOL active, opened;
@end
@implementation BloodcastLeaving
- (void)applicationDidBecomeActive:(NSNotification *)note { (void)note; self.active = YES; }
- (BOOL)applicationShouldHandleReopen:(NSApplication *)app hasVisibleWindows:(BOOL)any {
    (void)app; (void)any;
    self.opened = YES;
    return NO;
}
@end

// Bloodcast's own shortcut opens it too. It has the number 1, HOTKEY_ID in palette.blood.
static OSStatus key_while_leaving(EventHandlerCallRef next, EventRef event, void *context) {
    (void)next;
    EventHotKeyID which;
    if (GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID, NULL, sizeof which, NULL, &which) != noErr) return eventNotHandledErr;
    if (which.id == 1) ((__bridge BloodcastLeaving *)context).opened = YES;
    return noErr;
}

// Whether the user opened the app again while this process handed over to the new one. It still gets what was
// meant for the app until it is gone, and would take that along, so it listens for a moment.
static bool opened_meanwhile(void) {
    static BloodcastLeaving *leaving;
    @autoreleasepool {
        leaving = [BloodcastLeaving new];
        NSApp.delegate = leaving;
        EventTypeSpec kind = {kEventClassKeyboard, kEventHotKeyPressed};
        InstallApplicationEventHandler(key_while_leaving, 1, &kind, (__bridge void *)leaving, NULL);
        // An open menu would keep this process here, and what is chosen in it would be lost.
        g_icon.menu = nil;
        CFAbsoluteTime until = CFAbsoluteTimeGetCurrent() + 0.1;
        while (!leaving.opened && CFAbsoluteTimeGetCurrent() < until) {
            BOOL before = leaving.active;
            NSEvent *e = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate dateWithTimeIntervalSinceNow:0.01] inMode:NSDefaultRunLoopMode dequeue:YES];
            if (e) [NSApp sendEvent:e];
            // Let macOS say the rest, or it would take the app for one that hangs.
            if (leaving.active && !before) until = CFAbsoluteTimeGetCurrent() + 0.3;
        }
    }
    return leaving.active || leaving.opened;
}

// Starts a new Bloodcast that rests, hands it `keep` and ends this one. It has to be a process of its own,
// or macOS refuses it a menu bar icon. `keep` travels in memory, never in a file. Returns 0, with nothing
// changed, when that did not work, and does not try again then.
uint64_t bloodcast_renew(const uint8_t *keep, size_t len) {
    static _Atomic bool refused;
    const char *path = bloodcast_self_path();
    struct stat now;
    g_gave_up = true;
    // After an update this would start half a new version, or none.
    if (!NSBundle.mainBundle.bundleIdentifier || !path || stat(path, &now) != 0 || now.st_ino != g_self.st_ino
        || now.st_dev != g_self.st_dev || now.st_mtimespec.tv_sec != g_self.st_mtimespec.tv_sec) return 0;
    char name[32];
    snprintf(name, sizeof name, "/bloodcast.%08x%08x", arc4random(), arc4random());
    int fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
    if (fd < 0) return 0;
    NSData *pictures = bloodcast_pictures_packed();
    size_t size = sizeof(struct handover) + len + pictures.length + g_kept.length;
    struct handover *h = ftruncate(fd, (off_t)size) == 0 ? mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
    close(fd);
    if (h == MAP_FAILED) { shm_unlink(name); return 0; }
    h->old = getpid();
    h->length = len;
    h->pictures = pictures.length;
    h->icons = g_kept.length;
    h->reopened = false;
    memcpy(h + 1, keep, len);
    memcpy((uint8_t *)(h + 1) + len, pictures.bytes, pictures.length);
    memcpy((uint8_t *)(h + 1) + len + pictures.length, g_kept.bytes, g_kept.length);
    @autoreleasepool {
        NSWorkspaceOpenConfiguration *how = [NSWorkspaceOpenConfiguration configuration];
        how.createsNewApplicationInstance = YES;
        how.activates = NO;
        how.addsToRecentItems = NO;
        how.arguments = @[FRESH, @(name)];
        how.environment = NSProcessInfo.processInfo.environment;
        [NSWorkspace.sharedWorkspace openApplicationAtURL:NSBundle.mainBundle.bundleURL configuration:how
                                        completionHandler:^(NSRunningApplication *app, NSError *error) { (void)app; if (error) refused = true; }];
    }
    for (int i = 0; i < 600 && h->state == 0 && !refused; i++) usleep(5000);
    uint32_t offered = 0;
    // Too late to take it back: the new one is waiting for this one to go.
    if (!atomic_compare_exchange_strong(&h->state, &offered, 2)) {
        h->reopened = opened_meanwhile();
        _exit(0);
    }
    shm_unlink(name);
    munmap(h, size);
    return 0;
}

static struct handover *g_handover;
static size_t g_handover_size;

// Whether this process came from `bloodcast_renew`: 0 no, 1 yes, and the one before it is gone, or 2 yes, but
// that one stays, so this one has to go.
uint64_t bloodcast_renewed(void) {
    NSArray<NSString *> *arguments = NSProcessInfo.processInfo.arguments;
    if (arguments.count < 3 || ![arguments[1] isEqualToString:FRESH]) return 0;
    const char *name = arguments[2].UTF8String;
    int fd = shm_open(name, O_RDWR);
    if (fd < 0) return 2;
    shm_unlink(name);
    struct stat about;
    size_t size = fstat(fd, &about) == 0 ? (size_t)about.st_size : 0;
    struct handover *h = size >= sizeof *h ? mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) : MAP_FAILED;
    close(fd);
    uint32_t offered = 0;
    if (h == MAP_FAILED || !atomic_compare_exchange_strong(&h->state, &offered, 1)) return 2;
    // Until it is gone, its shortcuts and its icon are in the way.
    for (int i = 0; i < 1000 && kill(h->old, 0) == 0; i++) usleep(2000);
    if (h->reopened) g_reopened = true;
    g_handover = h;
    g_handover_size = size;
    return 1;
}

// Writes what `bloodcast_renew` was given and lets go of it. When `out` is too small it only returns the
// length.
uint64_t bloodcast_carried(uint8_t *out, size_t cap) {
    if (!g_handover) return 0;
    uint64_t len = g_handover->length;
    if (len > g_handover_size - sizeof *g_handover) return 0;
    if (len > cap) return len;
    memcpy(out, g_handover + 1, len);
    const uint8_t *rest = (const uint8_t *)(g_handover + 1) + len;
    uint64_t left = g_handover_size - sizeof *g_handover - len, pictures = g_handover->pictures;
    if (pictures <= left) {
        bloodcast_pictures_unpack(rest, pictures);
        if (g_handover->icons <= left - pictures) g_ready = [NSData dataWithBytes:rest + pictures length:g_handover->icons];
    }
    munmap(g_handover, g_handover_size);
    g_handover = NULL;
    return len;
}

// The shortcuts while resting. Blood's belong to a window.
#define MAX_KEYS 32
static EventHotKeyRef g_keys[MAX_KEYS];
static size_t g_key_count;
static EventHandlerRef g_key_handler;
static uint64_t g_pressed;

static OSStatus key_pressed(EventHandlerCallRef next, EventRef event, void *context) {
    (void)next; (void)context;
    EventHotKeyID which;
    if (GetEventParameter(event, kEventParamDirectObject, typeEventHotKeyID, NULL, sizeof which, NULL, &which) != noErr
        || which.signature != 'BLcr') return eventNotHandledErr;
    if (!g_pressed) g_pressed = which.id;
    bloodcast_wake_loop();
    return noErr;
}

// Has macOS tell of a shortcut under the number `which`. `mods` as in bloodcast_shortcut_taken.
uint64_t bloodcast_watch_key(uint64_t which, uint64_t code, uint64_t mods) {
    EventTypeSpec kind = {kEventClassKeyboard, kEventHotKeyPressed};
    if (g_key_count == MAX_KEYS) return 0;
    if (!g_key_handler && InstallApplicationEventHandler(key_pressed, 1, &kind, NULL, &g_key_handler) != noErr) return 0;
    UInt32 with = (mods & 1 ? cmdKey : 0) | (mods & 2 ? shiftKey : 0) | (mods & 4 ? optionKey : 0) | (mods & 8 ? controlKey : 0);
    EventHotKeyID number = {'BLcr', (UInt32)which};
    if (RegisterEventHotKey((UInt32)code, with, number, GetApplicationEventTarget(), 0, &g_keys[g_key_count]) != noErr) return 0;
    g_key_count++;
    return 1;
}

// The number of the shortcut pressed first, once, or 0.
uint64_t bloodcast_pressed_key(void) {
    uint64_t which = g_pressed;
    g_pressed = 0;
    return which;
}

// Gives the shortcuts back.
void bloodcast_drop_keys(void) {
    while (g_key_count > 0) UnregisterEventHotKey(g_keys[--g_key_count]);
    if (g_key_handler) RemoveEventHandler(g_key_handler);
    g_key_handler = NULL;
}

// The number of the row chosen last, once, or 0.
uint64_t bloodcast_menu_choice(void) {
    uint64_t row = g_choice;
    g_choice = 0;
    return row;
}

static NSInteger row_in(NSMenu *menu, uint64_t row) { return menu ? [menu indexOfItemWithTag:(NSInteger)row] : -1; }

// Chooses a row as a click would, for the self-check.
uint64_t bloodcast_menu_press(uint64_t row) {
    NSMenu *menu = row_in(g_icon_menu, row) >= 0 ? g_icon_menu : NSApp.mainMenu.itemArray.firstObject.submenu;
    NSInteger at = row_in(menu, row);
    if (at < 0) return 0;
    [menu performActionForItemAtIndex:at];
    return 1;
}

// For the self-check: 1 the icon is on, 2 the app menu has its rows, 4 Bloodcast has a Dock icon, 8 the
// menu bar on screen is Bloodcast's.
uint64_t bloodcast_menu_state(void) {
    return (g_icon.visible ? 1 : 0) | (row_in(NSApp.mainMenu.itemArray.firstObject.submenu, 4) >= 0 ? 2 : 0)
         | (NSApp.activationPolicy == NSApplicationActivationPolicyRegular ? 4 : 0)
         | (NSWorkspace.sharedWorkspace.menuBarOwningApplication.processIdentifier == getpid() ? 8 : 0);
}

// The scale of the display the palette, or the settings window, is on.
float bloodcast_scale(uint64_t settings) {
    CGFloat s = (settings ? bloodcast_settings_window() : bloodcast_palette_window()).backingScaleFactor;
    if (s <= 0.0) s = NSScreen.mainScreen.backingScaleFactor;
    return s > 0.0 ? (float)s : 1.0f;
}

// The icon of the app or file at `path` as premultiplied sRGB RGBA, `side` pixels wide, made on a thread of
// its own and handed to `done` on the main one. macOS can take a minute over an icon when its icon service
// does not answer, and the palette must open all the same.
static void make_file_icon(NSString *path, size_t side, void (^done)(NSData *)) {
    static dispatch_queue_t q;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ q = dispatch_queue_create("bloodcast.icons", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0)); });
    dispatch_async(q, ^{
        @autoreleasepool {
            NSMutableData *px = [NSMutableData dataWithLength:side * side * 4];
            CGContextRef c = bloodcast_bitmap(px.mutableBytes, side, side);
            if (c) draw_image(c, [NSWorkspace.sharedWorkspace iconForFile:path], NSMakeRect(0, 0, side, side));
            CGContextRelease(c);
            done(px);
        }
    });
}

// The same as an image for the settings window, once it is there.
void bloodcast_file_icon(NSString *path, CGFloat pt, CGFloat scale, void (^done)(NSImage *)) {
    static NSCache *made;
    if (!made) made = [NSCache new];
    NSString *key = [NSString stringWithFormat:@"%.0f %.1f %@", pt, scale, path];
    NSImage *kept = [made objectForKey:key];
    if (kept) { done(kept); return; }
    size_t side = (size_t)lround(pt * scale);
    make_file_icon(path, side, ^(NSData *px) {
        CGContextRef c = bloodcast_bitmap((uint8_t *)px.bytes, side, side);
        CGImageRef i = c ? CGBitmapContextCreateImage(c) : NULL;
        CGContextRelease(c);
        if (!i) return;
        NSImage *image = [[NSImage alloc] initWithCGImage:i size:NSMakeSize(pt, pt)];
        CGImageRelease(i);
        dispatch_async(dispatch_get_main_queue(), ^{ [made setObject:image forKey:key]; done(image); });
    });
}

// The pixels of a file's icon for the palette, or nil while they are being made: the loop is woken when they
// are there. They nearly always are within a few milliseconds, so with `wait` it waits for them, but not for long,
// and not again while macOS is being slow.
static NSData *file_icon(NSString *path, size_t side, bool wait) {
    static NSMutableDictionary *made;
    static NSMutableSet *making;
    static bool slow;
    if (!made) { made = [NSMutableDictionary dictionary]; making = [NSMutableSet set]; }
    NSString *key = [NSString stringWithFormat:@"%zu %@", side, path];
    NSData *px = made[key];
    if (px) { [made removeObjectForKey:key]; return px; }
    if ([making containsObject:key]) return nil;
    [making addObject:key];
    dispatch_semaphore_t ready = dispatch_semaphore_create(0);
    __block NSData *now = nil;
    make_file_icon(path, side, ^(NSData *d) {
        now = d;
        dispatch_semaphore_signal(ready);
        dispatch_async(dispatch_get_main_queue(), ^{
            if (![making containsObject:key]) return;
            [making removeObject:key];
            if (!making.count) slow = false;
            // Those that scrolled away before they were done are nobody's any more.
            if (made.count > 100) [made removeAllObjects];
            made[key] = d;
            bloodcast_wake_loop();
        });
    });
    if (!wait || slow) return nil;
    if (dispatch_semaphore_wait(ready, dispatch_time(DISPATCH_TIME_NOW, 300 * NSEC_PER_MSEC)) != 0) { slow = true; return nil; }
    [making removeObject:key];
    return now;
}

// Where the icon of the app or file `name` is taken from. An empty name stands for Bloodcast itself.
static NSString *icon_path(NSString *name) {
    NSString *path = name.length ? name.stringByResolvingSymlinksInPath : NSBundle.mainBundle.bundlePath;
    // Another macOS can keep a pane's icon elsewhere. The app it opens in will do.
    bool gone = [path.pathExtension isEqualToString:@"appex"] && ![NSFileManager.defaultManager fileExistsAtPath:path];
    return gone ? @"/System/Applications/System Settings.app" : path;
}

// Premultiplied pixels as straight ones.
void bloodcast_straighten(uint8_t *px, size_t count) {
    for (size_t i = 0; i < count; i++) {
        uint8_t *p = px + i * 4;
        if (p[3] > 0 && p[3] < 255) for (int k = 0; k < 3; k++) p[k] = (uint8_t)MIN(255, (p[k] * 255 + p[3] / 2) / p[3]);
    }
}

// What an icon is of, for `g_ready`: its kind, how it is drawn and, after the last space of those, its name.
static NSData *icon_key(uint64_t kind, float box, float pt, float scale, uint32_t ink, const uint8_t *name, size_t len) {
    NSMutableData *key = [[[NSString stringWithFormat:@"%llu %.1f/%.1f/%.2f/%06x ", kind, box, pt, scale, ink] dataUsingEncoding:NSUTF8StringEncoding] mutableCopy];
    [key appendBytes:name length:len];
    return key;
}

// Draws one icon as straight-alpha sRGB RGBA in a square of `box` points at `scale`, and returns its
// side in pixels, 0 when `name` has no icon, or all ones while it is being made: `wait` 1 waits for that a little.
//   kind 0: the icon of the app or file at path `name`, or of Bloodcast itself when `name` is empty
//   kind 1: icon `name` in colour `ink`
//   kind 2: the emoji `name`
uint64_t bloodcast_draw_icon(uint64_t kind, uint64_t wait, float box, float pt, float scale, uint32_t ink,
                             const uint8_t *name, size_t name_len, uint8_t *out, size_t cap) {
    @autoreleasepool {
        size_t side = (size_t)lroundf(box * scale);
        if (side == 0 || side * side * 4 > cap) return 0;
        if (g_ready) {
            NSData *key = icon_key(kind, box, pt, scale, ink, name, name_len);
            __block bool there = false;
            ready_icons(g_ready, ^bool(NSData *of, NSData *px) {
                there = [of isEqualToData:key] && px.length == side * side * 4;
                if (there) memcpy(out, px.bytes, px.length);
                return !there;
            });
            if (there) return side;
        }
        memset(out, 0, side * side * 4);
        NSString *n = [[NSString alloc] initWithBytes:name length:name_len encoding:NSUTF8StringEncoding];
        if (!n) return 0;
        if (kind == 2) return bloodcast_emoji_draw(n, box, pt, scale, out, cap);
        if (kind == 1) {
            NSData *mask = icon_coverage(n, pt, scale, side);
            if (!mask) return 0;
            const uint8_t *m = mask.bytes;
            // Blood blends in linear light, where a half-covered pixel comes out too bright on a dark
            // panel. Bend the coverage so it lands where ordinary blending would put it.
            double light = (0.2126 * ((ink >> 16) & 255) + 0.7152 * ((ink >> 8) & 255) + 0.0722 * (ink & 255)) / 255.0;
            double back = 0.2, lb = to_linear(back), span = to_linear(light) - lb;
            for (size_t i = 0; i < side * side; i++) {
                double a = m[i] / 255.0;
                if (span > 0.02) a = (to_linear(back + a * (light - back)) - lb) / span;
                out[i * 4] = (ink >> 16) & 255; out[i * 4 + 1] = (ink >> 8) & 255; out[i * 4 + 2] = ink & 255;
                out[i * 4 + 3] = (uint8_t)lround(a * 255.0);
            }
            return side;
        }
        NSData *px = file_icon(icon_path(n), side, wait);
        if (!px) return UINT64_MAX;
        memcpy(out, px.bytes, px.length);
        bloodcast_straighten(out, side * side);
        return side;
    }
}

// Draws one icon for the Bloodcast that replaces this one. The arguments are those of `bloodcast_draw_icon`.
void bloodcast_keep_icon(uint64_t kind, float box, float pt, float scale, uint32_t ink, const uint8_t *name, size_t name_len) {
    @autoreleasepool {
        size_t side = (size_t)lroundf(box * scale);
        NSMutableData *px = [NSMutableData dataWithLength:side * side * 4];
        if (bloodcast_draw_icon(kind, 1, box, pt, scale, ink, name, name_len, px.mutableBytes, px.length) != side) return;
        NSData *key = icon_key(kind, box, pt, scale, ink, name, name_len);
        uint32_t n[2] = {(uint32_t)key.length, (uint32_t)px.length};
        if (!g_kept) g_kept = [NSMutableData data];
        [g_kept appendBytes:n length:sizeof n];
        [g_kept appendData:key];
        [g_kept appendData:px];
    }
}

// To be called once the palette is open. Lets go of the icons from the Bloodcast before this one, and looks a
// little later whether macOS still draws them like that.
void bloodcast_check_icons(void) {
    NSData *were = g_ready;
    g_ready = nil;
    if (!were.length) return;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 600 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        ready_icons(were, ^bool(NSData *of, NSData *px) {
            NSString *key = bloodcast_text_of(of.bytes, of.length);
            if (![key hasPrefix:@"0 "]) return true;
            NSString *name = [key substringFromIndex:[key rangeOfString:@" " options:0 range:NSMakeRange(2, key.length - 2)].location + 1];
            size_t side = (size_t)lround(sqrt(px.length / 4.0));
            NSData *was = [NSData dataWithBytes:px.bytes length:px.length];
            make_file_icon(icon_path(name), side, ^(NSData *is) {
                NSMutableData *now = [is mutableCopy];
                bloodcast_straighten(now.mutableBytes, side * side);
                if ([now isEqualToData:was]) return;
                dispatch_async(dispatch_get_main_queue(), ^{ g_outdated = true; bloodcast_wake_loop(); });
            });
            return true;
        });
    });
}

// Whether the icons of files have to be drawn anew, once.
uint64_t bloodcast_icons_outdated(void) {
    bool was = g_outdated;
    g_outdated = false;
    return was;
}

// Saves the palette or the settings window as macOS shows it, glass included, for the self-check. An app
// may always look at its own windows. Returns 0 when that is not possible.
uint64_t bloodcast_photograph(uint64_t settings, const uint8_t *path, size_t len) {
    @autoreleasepool {
        NSWindow *w = settings ? bloodcast_settings_window() : bloodcast_palette_window();
        CGImageRef (*take)(CGRect, uint32_t, uint32_t, uint32_t) =
            (CGImageRef (*)(CGRect, uint32_t, uint32_t, uint32_t))dlsym(RTLD_DEFAULT, "CGWindowListCreateImage");
        if (!w.visible || !take) return 0;
        CGImageRef image = take(CGRectNull, 1 << 3, (uint32_t)w.windowNumber, 1);
        if (!image) return 0;
        NSData *png = [[[NSBitmapImageRep alloc] initWithCGImage:image] representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
        CGImageRelease(image);
        return [png writeToFile:bloodcast_text_of(path, len) atomically:YES] ? 1 : 0;
    }
}
