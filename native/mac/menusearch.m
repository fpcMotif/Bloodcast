// The menus of the app the palette was opened over, read and used through Accessibility. Each answer of another app
// takes time, so everything is asked off the main thread, and `bloodcast_wake_loop` tells the loop to come for it.
//
// Most apps call nearly everything in their menus disabled while another app is in front, and that is Bloodcast by
// then. So while the menus are searched, their app is in front again, and the palette keeps only the keyboard, as a
// panel that does not activate its app can. If that fails, everything is listed, and an item is asked again when it
// is chosen.
#import "shared.h"
#import <ApplicationServices/ApplicationServices.h>
#include <stdatomic.h>

int64_t bloodcast_target(void);
uint64_t bloodcast_can_paste(void);
void bloodcast_tell(const uint8_t *text, size_t len);

// Far more than any app has, for one whose menus never end.
static const NSUInteger kMostItems = 6000;
static const NSUInteger kDeepest = 8;
// How long a reading may take, and how often it hands over what it has, in seconds.
static const CFTimeInterval kLongest = 8, kPortion = 0.12;
// After this long without an answer, in seconds, the palette says that it is reading.
static const double kSlow = 0.4;

// Every reading has a number. An older one stops as soon as it sees a newer number.
static _Atomic uint64_t g_reading;
// The items handed over and the titles that lead to them, for the main thread alone.
static NSMutableArray *g_items;
static NSMutableArray<NSArray<NSString *> *> *g_paths;
static NSMutableString *g_fresh;
static pid_t g_owner;

static dispatch_queue_t menu_queue(void) {
    static dispatch_queue_t q;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ q = dispatch_queue_create("bloodcast.menus", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0)); });
    return q;
}

// What one question about an item asks for, and the places of the answers.
enum { TITLE, ENABLED, CHILDREN, CHAR, GLYPH, KEY, MODS, MARK };

static NSArray *facts_of(AXUIElementRef item, AXError *error) {
    static NSArray *names;
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        names = @[(__bridge id)kAXTitleAttribute, (__bridge id)kAXEnabledAttribute, (__bridge id)kAXChildrenAttribute, (__bridge id)kAXMenuItemCmdCharAttribute,
                  (__bridge id)kAXMenuItemCmdGlyphAttribute, (__bridge id)kAXMenuItemCmdVirtualKeyAttribute, (__bridge id)kAXMenuItemCmdModifiersAttribute, (__bridge id)kAXMenuItemMarkCharAttribute];
    });
    CFArrayRef values = NULL;
    *error = AXUIElementCopyMultipleAttributeValues(item, (__bridge CFArrayRef)names, 0, &values);
    NSArray *facts = CFBridgingRelease(values);
    return *error == kAXErrorSuccess && facts.count == names.count ? facts : nil;
}

// What is missing comes as an error value, so every fact is checked for its kind.
static NSString *words_at(NSArray *facts, int at) {
    return [facts[at] isKindOfClass:NSString.class] ? facts[at] : @"";
}

static long number_at(NSArray *facts, int at) {
    return [facts[at] isKindOfClass:NSNumber.class] ? [facts[at] longValue] : 0;
}

static NSArray *children_of(AXUIElementRef element, AXError *error) {
    CFTypeRef found = NULL;
    *error = AXUIElementCopyAttributeValue(element, kAXChildrenAttribute, &found);
    id list = CFBridgingRelease(found);
    return [list isKindOfClass:NSArray.class] ? list : nil;
}

static NSString *title_of(NSArray *facts) {
    NSString *line = [[words_at(facts, TITLE) componentsSeparatedByCharactersInSet:NSCharacterSet.controlCharacterSet] componentsJoinedByString:@" "];
    return [line stringByTrimmingCharactersInSet:NSCharacterSet.whitespaceCharacterSet];
}

static bool in_front(pid_t pid) { return NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier == pid; }

#pragma mark Who is in front

static enum { OURS, LENDING, LENT, TAKING } g_front;

// Whether the app whose menus are searched is in front instead of Bloodcast: 0 no, 1 the two are changing places, so
// that the palette may be without the keyboard for a moment, 2 yes.
uint64_t bloodcast_menus_lent(void) { return g_front == OURS ? 0 : g_front == LENT ? 2 : 1; }

static void may_activate(NSWindow *w, bool may) {
    NSResponder *typing = w.firstResponder;
    w.styleMask = may ? w.styleMask & ~NSWindowStyleMaskNonactivatingPanel : w.styleMask | NSWindowStyleMaskNonactivatingPanel;
    if (w.firstResponder != typing) [w makeFirstResponder:typing];
}

// Makes Bloodcast the app in front again, or only forgets that it was not when the palette is gone.
static void take_front(void) {
    if (g_front == OURS) return;
    NSWindow *w = bloodcast_palette_window();
    may_activate(w, true);
    if (!w.visible) { g_front = OURS; return; }
    g_front = TAKING;
    [NSApp activateIgnoringOtherApps:YES];
    [w makeKeyAndOrderFront:nil];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 150 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{ if (g_front == TAKING) g_front = OURS; });
}

// Waits until the app is in front and the palette has the keyboard, for a few looks in a row: when the palette has just
// opened, Bloodcast may still be on its way to the front.
static void settle(pid_t pid, uint64_t number, int calm, int tries, void (^then)(bool)) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 6 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        // The view was closed meanwhile.
        if (atomic_load(&g_reading) != number || g_front != LENDING) return;
        NSWindow *w = bloodcast_palette_window();
        bool there = in_front(pid);
        if (there && !w.keyWindow) [w makeKeyAndOrderFront:nil];
        int now = there && w.keyWindow ? calm + 1 : 0;
        if (now < 4 && tries > 0) { settle(pid, number, now, tries - 1, then); return; }
        if (now >= 4) g_front = LENT; else take_front();
        then(now >= 4);
    });
}

// Puts the app in front, but leaves the palette on screen and the keyboard with it. Says how that went.
static void lend_front(pid_t pid, uint64_t number, void (^then)(bool)) {
    NSWindow *w = bloodcast_palette_window();
    NSRunningApplication *app = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
    if (!w.visible || !app) { then(false); return; }
    g_front = LENDING;
    may_activate(w, false);
    [NSApp yieldActivationToApplication:app];
    [app activateWithOptions:0];
    settle(pid, number, 0, 70, then);
}

// The same for the moment in which its selected text is read: then the keyboard is with the app too. Returns whether
// Bloodcast was in front.
bool bloodcast_make_way(pid_t pid) {
    NSRunningApplication *app = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
    if (!bloodcast_palette_window().visible || !app || g_front != OURS) return false;
    g_front = LENDING;
    [NSApp yieldActivationToApplication:app];
    [app activateWithOptions:0];
    return true;
}

// Ends that. Bloodcast is in front again, unless the palette closes with what was read.
void bloodcast_made_way(void) {
    dispatch_async(dispatch_get_main_queue(), ^{ if (NSApp.hidden) g_front = OURS; else take_front(); });
}

#pragma mark Reading

typedef struct {
    uint64_t number;
    CFAbsoluteTime until, handed;
    // The app is in front, so that only what is disabled is called so.
    bool sure;
} Reading;

// Collects what one reading finds until it is handed over.
@interface BloodcastMenuReading : NSObject
@property(nonatomic) NSMutableArray *items;
@property(nonatomic) NSMutableArray<NSArray<NSString *> *> *paths;
@property(nonatomic) NSMutableString *lines;
@property(nonatomic) NSUInteger count;
@end
@implementation BloodcastMenuReading
@end

static bool over(Reading *r) { return atomic_load(&g_reading) != r->number || CFAbsoluteTimeGetCurrent() > r->until; }

// Hands what was found to the main thread. `state` is `more` or how the reading ended.
static void hand_over(BloodcastMenuReading *found, Reading *r, NSString *state) {
    NSArray *items = found.items, *paths = found.paths;
    NSString *lines = found.lines;
    uint64_t number = r->number;
    found.items = [NSMutableArray new];
    found.paths = [NSMutableArray new];
    found.lines = [NSMutableString new];
    r->handed = CFAbsoluteTimeGetCurrent();
    dispatch_async(dispatch_get_main_queue(), ^{
        if (atomic_load(&g_reading) != number) return;
        [g_items addObjectsFromArray:items];
        [g_paths addObjectsFromArray:paths];
        if (!g_fresh) g_fresh = [NSMutableString new];
        // One state for each portion, before its rows.
        [g_fresh appendFormat:@"%@\n%@", state, lines];
        bloodcast_wake_loop();
    });
}

static void read_menu(AXUIElementRef menu, NSArray<NSString *> *path, BloodcastMenuReading *found, Reading *r) {
    AXError error;
    for (id child in children_of(menu, &error)) {
        if (found.count >= kMostItems || over(r)) return;
        NSArray *facts = facts_of((__bridge AXUIElementRef)child, &error);
        NSString *title = title_of(facts);
        // Lines between items have no title.
        if (!title.length || (r->sure && !number_at(facts, ENABLED))) continue;
        NSArray *inner = [facts[CHILDREN] isKindOfClass:NSArray.class] ? facts[CHILDREN] : nil;
        NSArray<NSString *> *here = [path arrayByAddingObject:title];
        if (inner.count) {
            if (path.count < kDeepest) for (id m in inner) read_menu((__bridge AXUIElementRef)m, here, found, r);
            continue;
        }
        NSString *letter = words_at(facts, CHAR);
        [found.items addObject:child];
        [found.paths addObject:here];
        [found.lines appendFormat:@"%llu\t%@\t%@\t%d\t%ld\t%ld\t%ld\t%d\n", r->number * kMostItems + found.count, [path componentsJoinedByString:@" › "], title,
            letter.length ? [letter characterAtIndex:0] : 0, number_at(facts, GLYPH), number_at(facts, KEY), number_at(facts, MODS), words_at(facts, MARK).length > 0];
        found.count++;
        if (CFAbsoluteTimeGetCurrent() - r->handed > kPortion) hand_over(found, r, @"more");
    }
}

// The top menus of an app, without the Apple menu, which is the same everywhere and belongs to macOS. The menu with
// the name of the app comes last: it holds the services, which are long, slow to read and alike in every app.
static NSArray *top_menus(pid_t pid, AXError *error) {
    AXUIElementRef app = AXUIElementCreateApplication(pid);
    CFTypeRef bar = NULL;
    *error = AXUIElementCopyAttributeValue(app, kAXMenuBarAttribute, &bar);
    CFRelease(app);
    if (!bar) return nil;
    NSArray *tops = children_of((AXUIElementRef)bar, error);
    CFRelease(bar);
    if (tops.count < 2) return nil;
    return [[tops subarrayWithRange:NSMakeRange(2, tops.count - 2)] arrayByAddingObject:tops[1]];
}

static void read_menus(pid_t pid, uint64_t number, bool sure) {
    // An app that hangs must not hold this up for the usual six seconds each time.
    static dispatch_once_t once;
    dispatch_once(&once, ^{
        AXUIElementRef all = AXUIElementCreateSystemWide();
        AXUIElementSetMessagingTimeout(all, 1);
        CFRelease(all);
    });
    @autoreleasepool {
        CFAbsoluteTime now = CFAbsoluteTimeGetCurrent();
        Reading r = {number, now + kLongest, now, sure};
        BloodcastMenuReading *found = [BloodcastMenuReading new];
        found.items = [NSMutableArray new];
        found.paths = [NSMutableArray new];
        found.lines = [NSMutableString new];
        AXError error;
        for (id top in top_menus(pid, &error)) {
            AXError one;
            NSArray *facts = facts_of((__bridge AXUIElementRef)top, &one);
            NSString *title = title_of(facts);
            if (!title.length || ![facts[CHILDREN] isKindOfClass:NSArray.class]) continue;
            for (id menu in facts[CHILDREN]) read_menu((__bridge AXUIElementRef)menu, @[title], found, &r);
        }
        hand_over(found, &r, error == kAXErrorCannotComplete ? @"silent" : @"done");
    }
}

// Starts reading the menus of the app that `bloodcast_front_app` remembered. Returns 0 when there is none, 1 when it
// started, and 2 when macOS does not allow it.
uint64_t bloodcast_menus_read(void) {
    uint64_t number = atomic_fetch_add(&g_reading, 1) + 1;
    pid_t pid = (pid_t)bloodcast_target();
    g_items = [NSMutableArray new];
    g_paths = [NSMutableArray new];
    g_fresh = nil;
    g_owner = pid;
    if (pid <= 0) return 0;
    if (!bloodcast_can_paste()) return 2;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(kSlow * NSEC_PER_SEC)), dispatch_get_main_queue(), ^{
        if (atomic_load(&g_reading) != number || g_fresh || g_items.count) return;
        g_fresh = [@"slow\n" mutableCopy];
        bloodcast_wake_loop();
    });
    lend_front(pid, number, ^(bool sure) { dispatch_async(menu_queue(), ^{ read_menus(pid, number, sure); }); });
    return 1;
}

// Writes what was read since the last call: portions of a line with `slow`, `more`, `done` or `silent` and then a line for
// each item, with its number, the menus it is in, its title, the key of its shortcut as a letter, a glyph and a
// key code, the modifiers, and whether it is ticked. Returns the length, or 0 while there is nothing new. When `out`
// is too small it only returns the length.
uint64_t bloodcast_menus_found(uint8_t *out, size_t cap) {
    uint64_t n = bloodcast_hand_out(g_fresh, out, cap);
    if (n <= cap) g_fresh = nil;
    return n;
}

// Stops reading and lets go of every item, and of the app in front.
void bloodcast_menus_drop(void) {
    atomic_fetch_add(&g_reading, 1);
    take_front();
    g_items = nil;
    g_paths = nil;
    g_fresh = nil;
}

#pragma mark Choosing

// The item that `path` leads to now, for menus that were built anew.
static id follow_path(pid_t pid, NSArray<NSString *> *path) {
    AXError error;
    NSArray *level = top_menus(pid, &error);
    for (NSUInteger i = 0; i < path.count; i++) {
        id next = nil;
        for (id item in level) {
            NSArray *facts = facts_of((__bridge AXUIElementRef)item, &error);
            if (![title_of(facts) isEqualToString:path[i]]) continue;
            next = item;
            NSArray *menus = [facts[CHILDREN] isKindOfClass:NSArray.class] ? facts[CHILDREN] : nil;
            level = menus.count ? children_of((__bridge AXUIElementRef)menus[0], &error) : nil;
            break;
        }
        if (!next) return nil;
        if (i + 1 == path.count) return next;
    }
    return nil;
}

// Whether an item can be chosen now. Apps look at the items of a menu anew when they are asked for all of them, but not
// more than once a second.
static bool is_enabled(id item, AXError *error) {
    CFTypeRef menu = NULL, on = NULL;
    AXUIElementCopyAttributeValue((__bridge AXUIElementRef)item, kAXParentAttribute, &menu);
    if (menu) {
        children_of((AXUIElementRef)menu, error);
        CFRelease(menu);
    }
    *error = AXUIElementCopyAttributeValue((__bridge AXUIElementRef)item, kAXEnabledAttribute, &on);
    id said = CFBridgingRelease(on);
    return [said isKindOfClass:NSNumber.class] && [said boolValue];
}

static void press(id item, NSArray<NSString *> *path, pid_t pid, NSData *sorry, int tries) {
    dispatch_async(menu_queue(), ^{
        AXError error;
        id at = item;
        bool on = is_enabled(at, &error);
        if (error == kAXErrorInvalidUIElement && (at = follow_path(pid, path))) on = is_enabled(at, &error);
        if (on) error = AXUIElementPerformAction((__bridge AXUIElementRef)at, kAXPressAction);
        // An item that opens a question answers only when the question is answered, and that is no failure.
        if (on && (error == kAXErrorSuccess || error == kAXErrorCannotComplete)) return;
        // The app may still be getting ready.
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 80 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
            if (tries > 0 && in_front(pid)) press(item, path, pid, sorry, tries - 1);
            else bloodcast_tell(sorry.bytes, sorry.length);
        });
    });
}

// Waits up to half a second for the app to come forward. If another one does instead, nothing is chosen.
static void press_when_ready(id item, NSArray<NSString *> *path, pid_t pid, NSData *sorry, int tries) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{
        if (!in_front(pid)) {
            if (tries > 0) press_when_ready(item, path, pid, sorry, tries - 1);
            else bloodcast_tell(sorry.bytes, sorry.length);
            return;
        }
        // Its window needs a moment more to take the keyboard, and many items act on that window.
        dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 60 * NSEC_PER_MSEC), dispatch_get_main_queue(), ^{ press(item, path, pid, sorry, 14); });
    });
}

// Chooses an item by its number once the palette has made way for its app, and says `sorry` when that did not work.
// Returns 0 when the item is not known any more.
uint64_t bloodcast_menus_choose(uint64_t number, const uint8_t *sorry, size_t len) {
    uint64_t at = number % kMostItems;
    if (number / kMostItems != atomic_load(&g_reading) || at >= g_items.count) return 0;
    press_when_ready(g_items[at], g_paths[at], g_owner, [NSData dataWithBytes:sorry length:len], 25);
    return 1;
}
