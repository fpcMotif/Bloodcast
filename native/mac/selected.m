// The text that is selected in the app the palette was opened over: read through Accessibility, or copied there where the
// app doesn't tell.
#import "shared.h"
#import <ApplicationServices/ApplicationServices.h>
#import <Carbon/Carbon.h>
#include <stdatomic.h>
#include <unistd.h>

uint64_t bloodcast_can_paste(void);
uint64_t bloodcast_clipboard_denied(void);
uint64_t bloodcast_key_code(uint64_t ch, uint64_t cmd, uint64_t fallback);
bool bloodcast_make_way(pid_t pid);
void bloodcast_made_way(void);

// For how long an app may keep the palette waiting, in seconds. How long it may take to say where the cursor is, and then
// what is selected there, which some know only a little later. How long a copy may take, and for how long a later one is
// still taken off the clipboard.
static const CFTimeInterval kPatience = 0.8, kCursor = 0.3, kSettled = 0.15, kCopied = 0.4, kLate = 3;
// How long one question may take. That is longer than the palette waits, so that silence isn't taken for "nothing".
static const float kQuestion = 1;

// What one question found. Whoever is last to need it lets go of it, so that a late answer goes nowhere.
@interface BloodcastSelection : NSObject
@property NSString *text;
// The app says that nothing is selected, and may be wrong.
@property bool unsure;
@end
@implementation BloodcastSelection
@end

// Looks at what is selected where the cursor is. Returns false when the app doesn't say where that is.
static bool look(AXUIElementRef app, BloodcastSelection *found) {
    id focus = ax_value(app, kAXFocusedUIElementAttribute);
    found.unsure = true;
    if (!focus) return false;
    AXUIElementRef element = (__bridge AXUIElementRef)focus;
    AXUIElementSetMessagingTimeout(element, kQuestion);
    if ([ax_value(element, kAXSubroleAttribute) isEqual:(__bridge id)kAXSecureTextFieldSubrole]) {
        found.unsure = false;
        return true;
    }
    CFTypeRef value = NULL;
    AXError said = AXUIElementCopyAttributeValue(element, kAXSelectedTextAttribute, &value);
    id text = CFBridgingRelease(value);
    if (![text isKindOfClass:NSString.class] || ![text length]) {
        // Web pages know their selection as a range of marks.
        id range = ax_value(element, CFSTR("AXSelectedTextMarkerRange"));
        value = NULL;
        if (range && AXUIElementCopyParameterizedAttributeValue(element, CFSTR("AXStringForTextMarkerRange"), (__bridge CFTypeRef)range, &value) == kAXErrorSuccess) text = CFBridgingRelease(value);
    }
    if ([text isKindOfClass:NSString.class] && [text length]) found.text = text;
    // Editors in a page keep to themselves what is selected, and Firefox knows only what was selected since somebody asked
    // first. And what an app draws by itself may have a selection too.
    CFArrayRef names = NULL;
    AXUIElementCopyAttributeNames(element, &names);
    NSArray *drawn = @[(__bridge id)kAXGroupRole, (__bridge id)kAXScrollAreaRole, (__bridge id)kAXLayoutAreaRole, (__bridge id)kAXWindowRole, (__bridge id)kAXUnknownRole];
    found.unsure = [CFBridgingRelease(names) containsObject:@"AXDOMIdentifier"] || (said != kAXErrorSuccess && [drawn containsObject:ax_value(element, kAXRoleAttribute) ?: @""]);
    return true;
}

static void ask(pid_t pid, BloodcastSelection *found) {
    AXUIElementRef app = AXUIElementCreateApplication(pid);
    AXUIElementSetMessagingTimeout(app, kQuestion);
    // Browsers describe their pages only once somebody asks what kind of app they are, and need a moment then.
    ax_value(app, kAXRoleAttribute);
    CFAbsoluteTime until = CFAbsoluteTimeGetCurrent() + kCursor;
    for (bool known = false; CFAbsoluteTimeGetCurrent() < until; usleep(20000)) {
        bool now = look(app, found);
        if (found.text) break;
        if (now && !known) known = true, until = CFAbsoluteTimeGetCurrent() + kSettled;
    }
    CFRelease(app);
}

// Waits until the app is the one in front, by its own account.
static void await_front(pid_t pid) {
    AXUIElementRef app = AXUIElementCreateApplication(pid);
    AXUIElementSetMessagingTimeout(app, kQuestion);
    CFAbsoluteTime until = CFAbsoluteTimeGetCurrent() + kCursor;
    while (![ax_value(app, kAXFrontmostAttribute) boolValue] && CFAbsoluteTimeGetCurrent() < until) usleep(5000);
    CFRelease(app);
}

static void press_copy(pid_t pid, CGKeyCode key) {
    CGEventSourceRef source = CGEventSourceCreate(kCGEventSourceStateCombinedSessionState);
    for (int down = 1; down >= 0; down--) {
        CGEventRef e = CGEventCreateKeyboardEvent(source, key, down == 1);
        if (!e) continue;
        CGEventSetFlags(e, kCGEventFlagMaskCommand);
        // Straight to the app: the palette has the keyboard.
        CGEventPostToPid(pid, e);
        CFRelease(e);
    }
    if (source) CFRelease(source);
}

#pragma mark The clipboard, lent to an app

NSPasteboardType const BloodcastPutBack = @"io.github.chloevpin.bloodcast.put-back";

// The stamp of what is on the clipboard while it is lent, or 0, and the change count that it has until the app copies.
static _Atomic int64_t g_lent;
static _Atomic NSInteger g_lent_at;

bool bloodcast_clipboard_lent(void) { return g_lent != 0; }

int64_t bloodcast_lent_stamp(void) {
    int64_t was = g_lent;
    return was && NSPasteboard.generalPasteboard.changeCount != g_lent_at ? was : 0;
}

static dispatch_queue_t queue(void) {
    static dispatch_queue_t q;
    static dispatch_once_t once;
    dispatch_once(&once, ^{ q = dispatch_queue_create("bloodcast.selected", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INTERACTIVE, 0)); });
    return q;
}

static NSArray<NSPasteboardItem *> *clipboard_items(void) {
    NSMutableArray *out = [NSMutableArray array];
    for (NSPasteboardItem *item in NSPasteboard.generalPasteboard.pasteboardItems) {
        NSPasteboardItem *kept = [NSPasteboardItem new];
        // The mark of a secret has no data.
        for (NSPasteboardType type in item.types) [kept setData:[item dataForType:type] ?: NSData.data forType:type];
        [out addObject:kept];
    }
    return out;
}

static void put_back(NSArray<NSPasteboardItem *> *items) {
    NSPasteboard *pb = NSPasteboard.generalPasteboard;
    NSInteger count = [pb clearContents];
    [items.firstObject setString:[NSString stringWithFormat:@"%ld %lld", (long)count + 1, g_lent] forType:BloodcastPutBack];
    if (items.count) [pb writeObjects:items];
    g_lent = 0;
}

// Whether the user pressed a key or a button in the last `since` seconds.
static bool user_acted(CFTimeInterval since) {
    for (NSNumber *kind in @[@(kCGEventKeyDown), @(kCGEventLeftMouseDown), @(kCGEventRightMouseDown), @(kCGEventOtherMouseDown)])
        if (CGEventSourceSecondsSinceLastEventType(kCGEventSourceStateCombinedSessionState, (CGEventType)kind.unsignedIntValue) < since) return true;
    return false;
}

// The app did not copy in time. When it does so later, that goes too, unless it may be the user's own copy by then.
static void await_late(NSArray<NSPasteboardItem *> *items, NSInteger count, CFAbsoluteTime pressed) {
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 50 * NSEC_PER_MSEC), queue(), ^{
        // It was lent again meanwhile.
        if (!g_lent || g_lent_at != count) return;
        CFTimeInterval since = CFAbsoluteTimeGetCurrent() - pressed;
        bool copied = NSPasteboard.generalPasteboard.changeCount != count;
        if (!copied && since < kLate) await_late(items, count, pressed);
        else if (copied && !user_acted(since - 0.05)) put_back(items);
        else g_lent = 0;
    });
}

// Has the app copy what is selected, reads that, and puts back what was on the clipboard before. Does nothing when it
// can't start by `latest`.
static NSString *copy_there(pid_t pid, CGKeyCode key, CFAbsoluteTime latest) {
    NSPasteboard *pb = NSPasteboard.generalPasteboard;
    int64_t stamp = bloodcast_clipboard_stamp();
    NSInteger count = pb.changeCount;
    NSArray *items = clipboard_items();
    if (CFAbsoluteTimeGetCurrent() > latest || pb.changeCount != count) return nil;
    g_lent_at = count;
    g_lent = stamp;
    press_copy(pid, key);
    CFAbsoluteTime start = CFAbsoluteTimeGetCurrent();
    for (; pb.changeCount == count && CFAbsoluteTimeGetCurrent() - start < kCopied; usleep(5000));
    if (pb.changeCount == count) {
        await_late(items, count, start);
        return nil;
    }
    // An app empties the clipboard first, and then fills it.
    NSString *text = nil;
    for (start = CFAbsoluteTimeGetCurrent(); !(text = [pb stringForType:NSPasteboardTypeString]) && CFAbsoluteTimeGetCurrent() - start < kSettled; usleep(5000));
    // Files have a text too, their names. And with nothing selected, VS Code and its kin copy the whole line, and say so.
    NSData *about = [pb dataForType:@"org.chromium.web-custom-data"], *line = [@"\"isFromEmptySelection\":true" dataUsingEncoding:NSUTF16LittleEndianStringEncoding];
    if ([pb availableTypeFromArray:@[NSPasteboardTypeFileURL]] || (about && [about rangeOfData:line options:0 range:NSMakeRange(0, about.length)].location != NSNotFound)) text = nil;
    put_back(items);
    return text;
}

#pragma mark Asking

// Runs `find` beside the main thread, and gives up on it after `most` seconds. Returns the byte count of the text it found,
// 0 when there is none, -2 when it is longer than `cap`, -3 when the app does not answer, or -4 when it may be wrong.
static int64_t found_by(void (^find)(BloodcastSelection *), CFTimeInterval most, uint8_t *out, size_t cap) {
    @autoreleasepool {
        BloodcastSelection *found = [BloodcastSelection new];
        dispatch_semaphore_t done = dispatch_semaphore_create(0);
        CFAbsoluteTime end = CFAbsoluteTimeGetCurrent() + most;
        dispatch_async(queue(), ^{
            @autoreleasepool {
                if (CFAbsoluteTimeGetCurrent() < end) find(found);
                dispatch_semaphore_signal(done);
            }
        });
        if (dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, (int64_t)(most * NSEC_PER_SEC)))) return -3;
        NSString *text = found.text;
        NSUInteger len = [text lengthOfBytesUsingEncoding:NSUTF8StringEncoding];
        if (len > cap) return -2;
        if (len) memcpy(out, text.UTF8String, len);
        return len || !found.unsure ? (int64_t)len : -4;
    }
}

// Copies the selected text. Returns its byte count, 0 when there is none, -1 when macOS wants the user's permission first,
// -2 when it is longer than `cap`, or -3 when the app does not answer.
int64_t bloodcast_selected_text(uint8_t *out, size_t cap) {
    pid_t pid = (pid_t)bloodcast_target();
    if (pid <= 0) return 0;
    if (!bloodcast_can_paste()) return -1;
    int64_t n = found_by(^(BloodcastSelection *found) { ask(pid, found); }, kPatience, out, cap);
    if (n != -4) return n;
    // Safari says nothing while the palette is in front. And what others keep to themselves even then, they can copy.
    CGKeyCode key = (CGKeyCode)bloodcast_key_code('c', 1, kVK_ANSI_C);
    bool way = bloodcast_make_way(pid), may = !bloodcast_clipboard_denied();
    CFAbsoluteTime latest = CFAbsoluteTimeGetCurrent() + 1.5 * kPatience;
    n = found_by(^(BloodcastSelection *found) {
        found.unsure = true;
        if (way) await_front(pid), ask(pid, found);
        if (!found.text && found.unsure && may) found.text = copy_there(pid, key, latest);
        found.unsure = false;
    }, 2.5 * kPatience, out, cap);
    if (way) bloodcast_made_way();
    return n;
}
