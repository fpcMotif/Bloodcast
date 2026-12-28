// What makes an app call its menu items enabled.
#import <AppKit/AppKit.h>
#import <ApplicationServices/ApplicationServices.h>
static pid_t T;
static id ax(id e, CFStringRef k) { CFTypeRef x = NULL; if (e) AXUIElementCopyAttributeValue((__bridge AXUIElementRef)e, k, &x); return CFBridgingRelease(x); }
static void spin(double s) { NSDate *e = [NSDate dateWithTimeIntervalSinceNow:s]; while (e.timeIntervalSinceNow > 0) { NSEvent *v = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate dateWithTimeIntervalSinceNow:0.005] inMode:NSDefaultRunLoopMode dequeue:YES]; if (v) [NSApp sendEvent:v]; } }
static id app(void) { return CFBridgingRelease(AXUIElementCreateApplication(T)); }
static int walk(id menu, int *all) { int n = 0; for (id c in ax(menu, kAXChildrenAttribute)) { NSString *t = ax(c, kAXTitleAttribute); if (!t.length) continue; NSArray *in = ax(c, kAXChildrenAttribute); if (in.count) { n += walk(in[0], all); continue; } (*all)++; if ([ax(c, kAXEnabledAttribute) boolValue]) n++; } return n; }
static void count(const char *w) { double t = CFAbsoluteTimeGetCurrent(); int n = 0, all = 0; NSArray *tops = ax(ax(app(), kAXMenuBarAttribute), kAXChildrenAttribute); for (NSUInteger i = 1; i < tops.count; i++) n += walk([ax(tops[i], kAXChildrenAttribute) firstObject], &all);
    id m = ax(app(), kAXMainWindowAttribute), f = ax(app(), kAXFocusedWindowAttribute); printf("%-46s %3d of %3d enabled, %4.0f ms, front %s, its main window %s, focused %s, we active %d key %d\n", w, n, all, (CFAbsoluteTimeGetCurrent() - t) * 1000, NSWorkspace.sharedWorkspace.frontmostApplication.localizedName.UTF8String, m ? "yes" : "no", f ? "yes" : "no", NSApp.active, NSApp.keyWindow != nil); }
static id item(NSArray<NSString *> *path) { NSArray *level = ax(ax(app(), kAXMenuBarAttribute), kAXChildrenAttribute); id at = nil; for (NSString *p in path) { at = nil; for (id c in level) if ([ax(c, kAXTitleAttribute) isEqual:p]) { at = c; break; } level = ax([ax(at, kAXChildrenAttribute) firstObject], kAXChildrenAttribute); } return at; }
@interface P : NSPanel @end
@implementation P - (BOOL)canBecomeKeyWindow { return YES; } @end
int main(int c, char **v) { @autoreleasepool { setvbuf(stdout, 0, _IONBF, 0); [NSApplication sharedApplication]; [NSApp setActivationPolicy:1]; [NSApp finishLaunching];
    NSRunningApplication *target = nil; for (NSRunningApplication *r in NSWorkspace.sharedWorkspace.runningApplications) if ([r.localizedName isEqual:@(v[1])] && r.activationPolicy == 0) target = r;
    T = target.processIdentifier; if (!T) { puts("no app"); return 1; } printf("######## %s\n", v[1]); [target activateWithOptions:0]; spin(1.5);
    count("in front, first time"); count("in front");
    NSPanel *w = [[P alloc] initWithContentRect:NSMakeRect(300, 300, 700, 400) styleMask:NSWindowStyleMaskBorderless backing:2 defer:NO]; w.level = NSFloatingWindowLevel; w.hidesOnDeactivate = NO; w.backgroundColor = NSColor.redColor;
    [NSApp activateIgnoringOtherApps:YES]; [w makeKeyAndOrderFront:nil]; spin(0.8); count("we are active");
    id win = [ax(app(), kAXWindowsAttribute) firstObject]; AXError e = AXUIElementSetAttributeValue((__bridge AXUIElementRef)win, kAXMainAttribute, kCFBooleanTrue); printf("set main: %d\n", e); spin(0.2); count("  its window made main"); spin(0.5); count("  and later");
    // 2: the same panel, made non-activating now
    [NSApp activateIgnoringOtherApps:YES]; [w makeKeyAndOrderFront:nil]; spin(0.5);
    double t0 = CFAbsoluteTimeGetCurrent(); w.styleMask |= NSWindowStyleMaskNonactivatingPanel; [NSApp yieldActivationToApplication:target]; [target activateWithOptions:0]; double lost = 0, front = 0, back = 0;
    for (int i = 0; i < 200; i++) { spin(0.004); double now = (CFAbsoluteTimeGetCurrent() - t0) * 1000; if (!lost && !w.keyWindow) lost = now; bool f = NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier == T; if (f && !front) { front = now; [w makeKeyAndOrderFront:nil]; } if (front && !back && w.keyWindow && now > front + 1) back = now; }
    printf("handing over: lost key at %.0f ms, app in front at %.0f, key again at %.0f\n", lost, front, back); count("app in front, our panel with the keyboard"); spin(0.6); count("  and later");
    // who gets a key press now?
    static int got = 0; [NSEvent addLocalMonitorForEventsMatchingMask:NSEventMaskKeyDown handler:^NSEvent *(NSEvent *x) { got++; return x; }];
    for (int i = 0; i < 3; i++) { for (int d = 1; d >= 0; d--) { CGEventRef k = CGEventCreateKeyboardEvent(NULL, 7, d); CGEventPost(kCGHIDEventTap, k); CFRelease(k); usleep(20000); } } spin(0.4); printf("of 3 keys we got %d\n", got);
    // 3: hide and watch one item
    if (c > 2) { NSArray *path = [@(v[2]) componentsSeparatedByString:@">"]; w.styleMask &= ~NSWindowStyleMaskNonactivatingPanel; [NSApp activateIgnoringOtherApps:YES]; [w makeKeyAndOrderFront:nil]; spin(1); count("we are active again"); id it = item(path); id menu = ax(it, kAXParentAttribute); t0 = CFAbsoluteTimeGetCurrent(); [NSApp hide:nil];
        NSString *was = @""; for (int i = 0; i < 90; i++) { spin(0.025); bool f = NSWorkspace.sharedWorkspace.frontmostApplication.processIdentifier == T; bool plain = [ax(it, kAXEnabledAttribute) boolValue]; int kids = 0; if (i % 2) kids = (int)[ax(menu, kAXChildrenAttribute) count]; bool after = [ax(it, kAXEnabledAttribute) boolValue]; bool fresh = i % 4 == 3 ? [ax(item(path), kAXEnabledAttribute) boolValue] : false; id fw = ax(app(), kAXFocusedWindowAttribute);
            NSString *s = [NSString stringWithFormat:@"front %d, enabled %d, after asking the menu (%d) %d, by path %d, focused window %d", f, plain, kids, after, fresh, fw != nil]; if (![s isEqual:was]) printf("   %4.0f ms %s\n", (CFAbsoluteTimeGetCurrent() - t0) * 1000, s.UTF8String); was = s; } }
} return 0; }
