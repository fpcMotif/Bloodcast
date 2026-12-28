#import "../native/shared.h"
#import <ApplicationServices/ApplicationServices.h>
uint64_t bloodcast_menus_read(void); uint64_t bloodcast_menus_found(uint8_t *, size_t); void bloodcast_menus_drop(void); uint64_t bloodcast_menus_choose(uint64_t, const uint8_t *, size_t);
static pid_t T; int64_t bloodcast_target(void) { return T; }
uint64_t bloodcast_can_paste(void) { return AXIsProcessTrusted(); }
void bloodcast_wake_loop(void) {}
void bloodcast_tell(const uint8_t *t, size_t n) { printf("   TELL %.*s\n", (int)n, t); }
uint64_t bloodcast_put_text(NSString *t, uint8_t *o, size_t cap) { NSData *d = [t dataUsingEncoding:4]; if (d.length > cap) return 0; memcpy(o, d.bytes, d.length); return d.length; }
static void spin(double s) { NSDate *e = [NSDate dateWithTimeIntervalSinceNow:s]; while (e.timeIntervalSinceNow > 0) { NSEvent *v = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:[NSDate dateWithTimeIntervalSinceNow:0.01] inMode:NSDefaultRunLoopMode dequeue:YES]; if (v) [NSApp sendEvent:v]; } }
static NSString *front(void) { return NSWorkspace.sharedWorkspace.frontmostApplication.localizedName; }
static NSMutableDictionary *ids;
static NSSet *readall(NSString *what) {
    CFAbsoluteTime t0 = CFAbsoluteTimeGetCurrent(); uint64_t r = bloodcast_menus_read(); NSMutableString *all = [NSMutableString new]; double first = 0; int portions = 0; bool done = r != 1;
    static uint8_t buf[4 << 20];
    while (!done && CFAbsoluteTimeGetCurrent() - t0 < 12) { spin(0.004); uint64_t n = bloodcast_menus_found(buf, sizeof buf); if (!n) continue; if (!first) first = CFAbsoluteTimeGetCurrent() - t0; portions++; NSString *s = [[NSString alloc] initWithBytes:buf length:n encoding:4]; [all appendString:s]; for (NSString *l in [s componentsSeparatedByString:@"\n"]) if ([l isEqual:@"done"] || [l isEqual:@"silent"]) { done = true; what = [what stringByAppendingFormat:@" (%@)", l]; } }
    NSMutableSet *out = [NSMutableSet new]; ids = [NSMutableDictionary new];
    for (NSString *l in [all componentsSeparatedByString:@"\n"]) { NSArray *p = [l componentsSeparatedByString:@"\t"]; if (p.count < 8) continue; NSString *k = [NSString stringWithFormat:@"%@ > %@", p[1], p[2]]; [out addObject:k]; ids[k] = p[0]; }
    printf("== %s: start %llu, %lu items, first %.0f ms, all %.0f ms, %d portions, in front %s\n", what.UTF8String, r, (unsigned long)out.count, first * 1000, (CFAbsoluteTimeGetCurrent() - t0) * 1000, portions, front().UTF8String);
    if (getenv("ALL")) printf("%s\n", all.UTF8String);
    return out;
}
static void minus(const char *w, NSSet *a, NSSet *b) { NSMutableSet *m = [a mutableCopy]; [m minusSet:b]; printf("   %s: %lu\n", w, (unsigned long)m.count); int n = 0; for (NSString *s in [m.allObjects sortedArrayUsingSelector:@selector(compare:)]) if (n++ < 40) printf("      %s\n", s.UTF8String); }
static id ax(id e, CFStringRef k) { CFTypeRef x = NULL; if (e) AXUIElementCopyAttributeValue((__bridge AXUIElementRef)e, k, &x); return CFBridgingRelease(x); }
static void state(NSString *when) { id app = CFBridgingRelease(AXUIElementCreateApplication(T)); id f = ax(app, kAXFocusedUIElementAttribute); NSMutableArray *names = [NSMutableArray new]; for (id x in ax(app, kAXWindowsAttribute)) [names addObject:ax(x, kAXTitleAttribute) ?: @"?"]; printf("   state after %s: selected '%s', windows %s\n", when.UTF8String, [[ax(f, kAXSelectedTextAttribute) description] UTF8String] ?: "-", [names componentsJoinedByString:@" | "].UTF8String); }
int main(int c, char **v) { @autoreleasepool { setvbuf(stdout, 0, _IONBF, 0);
    [NSApplication sharedApplication]; [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory]; [NSApp finishLaunching];
    printf("trusted %d\n", AXIsProcessTrusted());
    for (NSRunningApplication *r in NSWorkspace.sharedWorkspace.runningApplications) if ([r.localizedName isEqual:@(v[1])] && r.activationPolicy == 0) { T = r.processIdentifier; [r activateWithOptions:0]; }
    if (!T) { printf("no app %s\n", v[1]); return 1; }
    spin(1.5);
    NSSet *a = readall([@(v[1]) stringByAppendingString:@" in front"]);
    NSPanel *n = [[NSPanel alloc] initWithContentRect:NSMakeRect(300, 300, 700, 400) styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskNonactivatingPanel backing:2 defer:NO]; n.level = NSFloatingWindowLevel;
    [n makeKeyAndOrderFront:nil]; spin(0.5);
    NSSet *q = readall(@"behind a panel that does not activate"); printf("   our panel has the keyboard: %d, we are active: %d\n", n.keyWindow, NSApp.active);
    minus("only without the panel", a, q); minus("only with the panel", q, a); [n orderOut:nil];
    NSPanel *w = [[NSPanel alloc] initWithContentRect:NSMakeRect(300, 300, 700, 400) styleMask:NSWindowStyleMaskTitled backing:2 defer:NO]; w.level = NSFloatingWindowLevel;
    [NSApp activateIgnoringOtherApps:YES]; [w makeKeyAndOrderFront:nil]; spin(0.6);
    NSSet *b = readall(@"behind us, all items"); minus("in front only", a, b); minus("disabled in front", b, a);
    state(@"start");
    for (int i = 2; i < c; i++) { [NSApp activateIgnoringOtherApps:YES]; [w makeKeyAndOrderFront:nil]; spin(0.5); if (!getenv("QUIET")) readall(@"before choosing"); NSString *id_ = ids[@(v[i])]; if (!id_) { printf("   not there: %s\n", v[i]); continue; }
        NSData *d = [[@"sorry " stringByAppendingString:@(v[i])] dataUsingEncoding:4]; [NSApp hide:nil]; uint64_t ok = bloodcast_menus_choose(strtoull([id_ UTF8String], 0, 10), d.bytes, d.length); spin(1.3); printf("   chose %s: %llu, in front %s\n", v[i], ok, front().UTF8String); state(@(v[i])); }
    bloodcast_menus_drop();
} return 0; }
