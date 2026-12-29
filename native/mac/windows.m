// Windows of other apps, through the accessibility interface: the one in front, moving it, and the list of all.
// macOS counts them in points from the top left corner of the main display, as windows.blood does.
#import "shared.h"
#import <ApplicationServices/ApplicationServices.h>
#include <dlfcn.h>
#include <math.h>
#include <stdatomic.h>

// How long an app that hangs may keep Bloodcast waiting, in seconds.
static const float kPatience = 0.4f;

static id ax_value(AXUIElementRef element, CFStringRef name) {
    CFTypeRef value = NULL;
    return element && AXUIElementCopyAttributeValue(element, name, &value) == kAXErrorSuccess ? CFBridgingRelease(value) : nil;
}

static bool ax_true(AXUIElementRef element, CFStringRef name) {
    id value = ax_value(element, name);
    return [value isKindOfClass:NSNumber.class] && [value boolValue];
}

static id ax_app(pid_t pid) {
    AXUIElementRef app = AXUIElementCreateApplication(pid);
    if (app) AXUIElementSetMessagingTimeout(app, kPatience);
    return CFBridgingRelease(app);
}

static bool is_element(id value) { return value && CFGetTypeID((__bridge CFTypeRef)value) == AXUIElementGetTypeID(); }

// The number that macOS gives a window, which outlives a restart of Bloodcast. The call is private, so it is looked up
// at run time. Without it the element's own hash will do.
static uint64_t number_of(AXUIElementRef window) {
    static AXError (*get)(AXUIElementRef, CGWindowID *);
    static dispatch_once_t once;
    dispatch_once(&once, ^{ get = (AXError (*)(AXUIElementRef, CGWindowID *))dlsym(RTLD_DEFAULT, "_AXUIElementGetWindow"); });
    CGWindowID number = 0;
    if (get && get(window, &number) == kAXErrorSuccess && number) return number;
    return (uint64_t)CFHash(window) | 1ull << 40;
}

static CGRect frame_of(AXUIElementRef window) {
    id at = ax_value(window, kAXPositionAttribute), size = ax_value(window, kAXSizeAttribute);
    CGRect r = CGRectNull;
    if (!at || !size || !AXValueGetValue((__bridge AXValueRef)at, kAXValueTypeCGPoint, &r.origin) || !AXValueGetValue((__bridge AXValueRef)size, kAXValueTypeCGSize, &r.size)) return CGRectNull;
    return r;
}

static NSString *text_of_frame(CGRect r) {
    return [NSString stringWithFormat:@"%lld\t%lld\t%lld\t%lld", llround(r.origin.x), llround(r.origin.y), llround(r.size.width), llround(r.size.height)];
}

// What macOS lets Bloodcast do with windows, see windows.blood. Everything, once the user has allowed it.
uint64_t bloodcast_window_powers(void) { return 1 | 2 | 8 | 16 | 64 | (AXIsProcessTrusted() ? 0 : 4); }

// The window that `bloodcast_window_front` told of last.
static id g_window;
static uint64_t g_window_number;

static id front_window(pid_t pid) {
    id app = pid > 0 ? ax_app(pid) : nil;
    for (NSString *name in @[(__bridge NSString *)kAXFocusedWindowAttribute, (__bridge NSString *)kAXMainWindowAttribute]) {
        id window = ax_value((__bridge AXUIElementRef)app, (__bridge CFStringRef)name);
        // A sheet has the keyboard, but its window is what moves.
        if (is_element(window) && [ax_value((__bridge AXUIElementRef)window, kAXRoleAttribute) isEqual:(__bridge NSString *)kAXSheetRole]) window = ax_value((__bridge AXUIElementRef)window, kAXParentAttribute);
        if (is_element(window)) return window;
    }
    id all = ax_value((__bridge AXUIElementRef)app, kAXWindowsAttribute);
    return [all isKindOfClass:NSArray.class] && is_element([all firstObject]) ? [all firstObject] : nil;
}

// Writes the front window of the app that the palette was opened over, then the usable part of each display. The first
// line is empty when there is no such window.
uint64_t bloodcast_window_front(uint8_t *out, size_t cap) {
    @autoreleasepool {
        g_window = front_window((pid_t)bloodcast_target());
        AXUIElementRef window = (__bridge AXUIElementRef)g_window;
        CGRect r = window ? frame_of(window) : CGRectNull;
        NSMutableString *all = [NSMutableString string];
        if (CGRectIsNull(r)) g_window = nil;
        else {
            Boolean sizes = false;
            AXUIElementSetMessagingTimeout(window, kPatience);
            AXUIElementIsAttributeSettable(window, kAXSizeAttribute, &sizes);
            g_window_number = number_of(window);
            [all appendFormat:@"%llu\t%@\t%d\t%d", g_window_number, text_of_frame(r), !sizes, ax_true(window, CFSTR("AXFullScreen"))];
        }
        CGFloat top = NSMaxY(NSScreen.screens.firstObject.frame);
        for (NSScreen *screen in NSScreen.screens) {
            NSRect room = screen.visibleFrame;
            room.origin.y = top - NSMaxY(room);
            [all appendFormat:@"\n%@", text_of_frame(NSRectToCGRect(room))];
        }
        return bloodcast_put_text(all, out, cap);
    }
}

static bool put_size(AXUIElementRef window, CGSize size) {
    id value = CFBridgingRelease(AXValueCreate(kAXValueTypeCGSize, &size));
    return AXUIElementSetAttributeValue(window, kAXSizeAttribute, (__bridge CFTypeRef)value) == kAXErrorSuccess;
}

// Moves that window, and writes the frame it has then. Writes nothing when it is gone or can't be moved.
uint64_t bloodcast_window_move(uint64_t number, int64_t x, int64_t y, int64_t w, int64_t h, uint8_t *out, size_t cap) {
    @autoreleasepool {
        AXUIElementRef window = (__bridge AXUIElementRef)g_window;
        if (!window || number != g_window_number) return 0;
        pid_t pid = 0;
        AXUIElementGetPid(window, &pid);
        // Apps that an assistive app switched this on in let their windows glide, and stop them halfway.
        id app = ax_app(pid);
        CFStringRef glides = CFSTR("AXEnhancedUserInterface");
        bool glided = ax_true((__bridge AXUIElementRef)app, glides);
        if (glided) AXUIElementSetAttributeValue((__bridge AXUIElementRef)app, glides, kCFBooleanFalse);
        CGPoint at = CGPointMake(x, y);
        CGSize size = CGSizeMake(w, h);
        id value = CFBridgingRelease(AXValueCreate(kAXValueTypeCGPoint, &at));
        // macOS keeps a window as large as its display lets it be. So it is made small enough first, and has its size
        // set once more where it goes.
        put_size(window, size);
        bool moved = AXUIElementSetAttributeValue(window, kAXPositionAttribute, (__bridge CFTypeRef)value) == kAXErrorSuccess;
        put_size(window, size);
        if (glided) AXUIElementSetAttributeValue((__bridge AXUIElementRef)app, glides, kCFBooleanTrue);
        CGRect r = frame_of(window);
        return moved && !CGRectIsNull(r) ? bloodcast_put_text(text_of_frame(r), out, cap) : 0;
    }
}

// Minimizes that window, or with `what` 1 takes it into full screen or out of it. Returns 0 when it can't be done.
uint64_t bloodcast_window_state(uint64_t number, uint64_t what) {
    AXUIElementRef window = (__bridge AXUIElementRef)g_window;
    if (!window || number != g_window_number || what > 1) return 0;
    CFStringRef name = what == 1 ? CFSTR("AXFullScreen") : kAXMinimizedAttribute;
    bool on = what != 1 || !ax_true(window, name);
    return AXUIElementSetAttributeValue(window, name, on ? kCFBooleanTrue : kCFBooleanFalse) == kAXErrorSuccess;
}

// The open windows, by number, as the last list had them. Only the main thread touches these.
static NSDictionary<NSNumber *, id> *g_open;
static NSString *g_listed;
static uint64_t g_list_asked;

// Whether a window is one that people know as such, and not a palette or something an app keeps out of sight.
static bool is_window(AXUIElementRef window, NSString *title) {
    if (![ax_value(window, kAXRoleAttribute) isEqual:(__bridge NSString *)kAXWindowRole]) return false;
    NSString *kind = ax_value(window, kAXSubroleAttribute);
    if ([kind isEqual:(__bridge NSString *)kAXStandardWindowSubrole]) return true;
    return title.length && ![kind isEqual:(__bridge NSString *)kAXFloatingWindowSubrole] && ![kind isEqual:(__bridge NSString *)kAXSystemFloatingWindowSubrole];
}

// How many windows are in front of each one on screen, by its number. Only the main thread asks for that: while macOS
// answers another one, it can keep the palette from appearing for half a second.
static NSDictionary<NSNumber *, NSNumber *> *window_depths(void) {
    NSMutableDictionary<NSNumber *, NSNumber *> *depth = [NSMutableDictionary dictionary];
    for (NSDictionary *w in CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, kCGNullWindowID))) {
        depth[w[(__bridge NSString *)kCGWindowNumber]] = @(depth.count);
    }
    return depth;
}

// Goes through the windows of `apps`, in the background. Those on screen come first, the last used one at the top, but
// the one the user came from after them. Then those that are hidden, and the minimized ones.
static NSArray *list_windows(NSArray<NSRunningApplication *> *apps, NSDictionary<NSNumber *, NSNumber *> *depth, uint64_t from) {
    NSMutableArray *found = [NSMutableArray array];
    // One app that hangs does not hold up the others.
    dispatch_apply(apps.count, DISPATCH_APPLY_AUTO, ^(size_t i) {
        @autoreleasepool {
            NSRunningApplication *app = apps[i];
            id all = ax_value((__bridge AXUIElementRef)ax_app(app.processIdentifier), kAXWindowsAttribute);
            if (![all isKindOfClass:NSArray.class]) return;
            NSUInteger n = 0;
            for (id element in all) {
                AXUIElementRef window = (__bridge AXUIElementRef)element;
                AXUIElementSetMessagingTimeout(window, kPatience);
                id title = ax_value(window, kAXTitleAttribute);
                if (![title isKindOfClass:NSString.class]) title = @"";
                if (!is_window(window, title)) continue;
                uint64_t number = number_of(window);
                bool small = ax_true(window, kAXMinimizedAttribute);
                NSNumber *deep = depth[@(number)];
                double place = small ? 3e6 : !deep ? 2e6 : number == from ? 1e6 : deep.doubleValue;
                title = [[title componentsSeparatedByCharactersInSet:NSCharacterSet.newlineCharacterSet] componentsJoinedByString:@" "];
                NSString *line = [NSString stringWithFormat:@"%llu\t%d\t%@\t%@\t%@\n", number, small, app.bundleURL.path ?: @"", app.localizedName ?: @"", [title stringByReplacingOccurrencesOfString:@"\t" withString:@" "]];
                // Windows without a place of their own keep the order of their app.
                @synchronized (found) { [found addObject:@[@(place + (place < 1e6 ? 0 : i * 1e3 + n++)), @(number), element, line]]; }
            }
        }
    });
    [found sortUsingComparator:^(NSArray *a, NSArray *b) { return [a[0] compare:b[0]]; }];
    return found;
}

// Starts making the list. `bloodcast_windows_found` has it when it is there.
void bloodcast_windows_ask(void) {
    uint64_t asked = ++g_list_asked;
    g_listed = nil;
    NSMutableArray<NSRunningApplication *> *apps = [NSMutableArray array];
    for (NSRunningApplication *app in NSWorkspace.sharedWorkspace.runningApplications) {
        if (app.activationPolicy == NSApplicationActivationPolicyRegular && app.processIdentifier != getpid()) [apps addObject:app];
    }
    pid_t target = (pid_t)bloodcast_target();
    NSDictionary *depth = window_depths();
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        @autoreleasepool {
            id front = front_window(target);
            NSArray *found = list_windows(apps, depth, front ? number_of((__bridge AXUIElementRef)front) : 0);
            NSMutableDictionary *open = [NSMutableDictionary dictionary];
            NSMutableString *all = [NSMutableString stringWithString:@"\n"];
            for (NSArray *f in found) {
                open[f[1]] = f[2];
                [all appendString:f[3]];
            }
            dispatch_async(dispatch_get_main_queue(), ^{
                if (asked != g_list_asked) return;
                g_open = open;
                g_listed = all;
                bloodcast_wake_loop();
            });
        }
    });
}

// Writes the list, once. Without room it only returns how much it needs; 0 means that there is nothing new.
uint64_t bloodcast_windows_found(uint8_t *out, size_t cap) {
    uint64_t n = bloodcast_hand_out(g_listed, out, cap);
    if (n <= cap) g_listed = nil;
    return n;
}

// Lets go of the list, when its view is closed.
void bloodcast_windows_forget(void) {
    g_list_asked++;
    g_listed = nil;
    g_open = nil;
}

// Waits up to half a second for the palette to go, because macOS brings the app from before to the front then.
static void raise_when_ready(id element, int tries) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        if (bloodcast_palette_window().visible && tries > 0) { raise_when_ready(element, tries - 1); return; }
        AXUIElementRef window = (__bridge AXUIElementRef)element;
        pid_t pid = 0;
        AXUIElementGetPid(window, &pid);
        NSRunningApplication *app = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
        if (app.hidden) [app unhide];
        if (ax_true(window, kAXMinimizedAttribute)) AXUIElementSetAttributeValue(window, kAXMinimizedAttribute, kCFBooleanFalse);
        AXUIElementSetAttributeValue(window, kAXMainAttribute, kCFBooleanTrue);
        AXUIElementPerformAction(window, kAXRaiseAction);
        AXUIElementSetAttributeValue((__bridge AXUIElementRef)ax_app(pid), kAXFrontmostAttribute, kCFBooleanTrue);
    });
}

// Brings a window of the list to the front. Returns 0 when it is gone.
uint64_t bloodcast_window_raise(uint64_t number) {
    id element = g_open[@(number)];
    if (!element || !ax_value((__bridge AXUIElementRef)element, kAXRoleAttribute)) return 0;
    raise_when_ready(element, 25);
    return 1;
}
