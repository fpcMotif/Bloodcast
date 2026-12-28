// opening MODE ROUNDS LABEL: presses the shortcut and times how the palette comes up. Every line is LABEL MODE ROUND WHAT MS.
// warm: the palette was hidden a moment ago. rest: the process was replaced and has no window.
// Without -film it polls the window list, with it it compares small pictures of the screen, which it never saves.
// OWNER=raycast KEY=49 MODS=cmd times another app with the shortcut that it has. RESTS=90 is how long to wait for a rest.
#import <AppKit/AppKit.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>
#include <dlfcn.h>
#include <libproc.h>
#include <mach/mach_time.h>
#include <sys/resource.h>
#include <time.h>
static uint64_t now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }
static void key(int code, uint64_t flags, bool down) { CGEventRef e = CGEventCreateKeyboardEvent(NULL, code, down); CGEventSetFlags(e, flags); CGEventPost(kCGHIDEventTap, e); CFRelease(e); }
static pid_t find(void) { pid_t all[4096]; int n = proc_listallpids(all, sizeof all); pid_t best = 0; for (int i = 0; i < n; i++) { char name[64] = {0}; proc_name(all[i], name, sizeof name); if (!strcmp(name, "bloodcast") && all[i] > best) best = all[i]; } return best; }
// 0 when the palette is not on screen, else its alpha, at least 0.001.
static const char *env(const char *name, const char *usual) { const char *v = getenv(name); return v && *v ? v : usual; }
static double seen(void) {
    double alpha = 0;
    NSArray *l = CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly | kCGWindowListExcludeDesktopElements, 0));
    for (NSDictionary *w in l) {
        CGRect r; CGRectMakeWithDictionaryRepresentation((__bridge CFDictionaryRef)w[(id)kCGWindowBounds], &r);
        if ([[w[(id)kCGWindowOwnerName] lowercaseString] isEqual:@(env("OWNER", "bloodcast"))] && r.size.width > 300) alpha = MAX(0.001, [w[(id)kCGWindowAlpha] doubleValue]);
    }
    return alpha;
}
@interface Film : NSObject <SCStreamOutput> @end
static bool g_whole; static size_t g_w, g_h;
static NSMutableArray *g_frames; // time, and a thumbnail of the middle of the screen
@implementation Film
- (void)stream:(SCStream *)s didOutputSampleBuffer:(CMSampleBufferRef)b ofType:(SCStreamOutputType)t {
    CVPixelBufferRef p = CMSampleBufferGetImageBuffer(b);
    if (!p) return;
    NSArray *a = (__bridge NSArray *)CMSampleBufferGetSampleAttachmentsArray(b, NO);
    uint64_t at = [a.firstObject[SCStreamFrameInfoDisplayTime] unsignedLongLongValue];
    static mach_timebase_info_data_t tb; if (!tb.denom) mach_timebase_info(&tb);
    at = at * tb.numer / tb.denom;
    CVPixelBufferLockBaseAddress(p, 1);
    size_t w = CVPixelBufferGetWidth(p), h = CVPixelBufferGetHeight(p), row = CVPixelBufferGetBytesPerRow(p);
    const uint8_t *px = CVPixelBufferGetBaseAddress(p);
    NSMutableData *d = [NSMutableData data];
    if (g_whole) { g_w = w; g_h = h; for (size_t y = 0; y < h; y++) [d appendBytes:px + y * row length:w * 4]; }
    else for (size_t y = 0; y < h; y += 4) for (size_t x = 0; x < w; x += 4) [d appendBytes:px + y * row + x * 4 length:3];
    CVPixelBufferUnlockBaseAddress(p, 1);
    @synchronized (g_frames) { [g_frames addObject:@[@(at), d]]; }
}
@end
// STRIP=file.jpg: the first frames of round 1 beside each other, each with its time in ms. Bigger pictures, so not for timing.
static void strip(NSArray *frames, uint64_t t0, size_t w, size_t h, const char *to) {
    NSMutableArray *some = [NSMutableArray array];
    for (NSArray *x in frames) if ([x[0] unsignedLongLongValue] >= t0 && some.count < 12) [some addObject:x];
    if (!some.count) return;
    size_t cols = 3, rows = (some.count + cols - 1) / cols;
    CGColorSpaceRef rgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef c = CGBitmapContextCreate(NULL, w * cols, h * rows, 8, 0, rgb, (CGBitmapInfo)kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little);
    [NSGraphicsContext setCurrentContext:[NSGraphicsContext graphicsContextWithCGContext:c flipped:NO]];
    for (size_t i = 0; i < some.count; i++) {
        NSData *d = some[i][1];
        CGContextRef one = CGBitmapContextCreate((void *)d.bytes, w, h, 8, w * 4, rgb, (CGBitmapInfo)kCGImageAlphaNoneSkipFirst | kCGBitmapByteOrder32Little);
        CGImageRef image = CGBitmapContextCreateImage(one);
        CGRect at = CGRectMake(i % cols * w, (rows - 1 - i / cols) * h, w, h);
        CGContextDrawImage(c, at, image); CGImageRelease(image); CGContextRelease(one);
        [[NSString stringWithFormat:@"%.0f ms", ([some[i][0] unsignedLongLongValue] - (double)t0) / 1e6] drawAtPoint:NSMakePoint(at.origin.x + 8, at.origin.y + 8) withAttributes:@{NSFontAttributeName: [NSFont boldSystemFontOfSize:20], NSForegroundColorAttributeName: NSColor.yellowColor}];
    }
    CGImageRef all = CGBitmapContextCreateImage(c);
    [[[[NSBitmapImageRep alloc] initWithCGImage:all] representationUsingType:NSBitmapImageFileTypeJPEG properties:@{NSImageCompressionFactor: @0.6}] writeToFile:@(to) atomically:YES];
}
// Part of the palette's rows, taken from the display itself: a film may pause for reasons of its own.
static NSData *shot(void) {
    static CGImageRef (*take)(CGDirectDisplayID, CGRect); if (!take) take = (CGImageRef (*)(CGDirectDisplayID, CGRect))dlsym(RTLD_DEFAULT, "CGDisplayCreateImageForRect");
    CGRect d = CGDisplayBounds(CGMainDisplayID()); CGImageRef i = take ? take(CGMainDisplayID(), CGRectMake(round(d.size.width * 0.18), round(d.size.height * 0.24), 120, 160)) : NULL;
    if (!i) return nil;
    NSData *x = CFBridgingRelease(CGDataProviderCopyData(CGImageGetDataProvider(i))); CGImageRelease(i); return x;
}
static double apart(NSData *a, NSData *b) { const uint8_t *p = a.bytes, *q = b.bytes; double s = 0; for (NSUInteger i = 0; i < MIN(a.length, b.length); i++) s += abs(p[i] - q[i]); return s / MAX(1, a.length); }
int main(int c, char **v) { @autoreleasepool {
    [NSApplication sharedApplication];
    bool rest = !strncmp(v[1], "rest", 4), film = strstr(v[1], "film") != NULL, shots = strstr(v[1], "shots") != NULL;
    // calm asks where the window is every 4 ms only, because asking keeps macOS busy too. spy does not ask, and has macOS sampled.
    bool calm = strstr(v[1], "calm") != NULL, spy = strstr(v[1], "spy") != NULL, flurry = strstr(v[1], "flurry") != NULL;
    int rounds = atoi(v[2]), code = atoi(env("KEY", "49"));
    double rests = atof(env("RESTS", "25"));
    const char *mods = env("MODS", "alt");
    uint64_t flags = (strstr(mods, "alt") ? kCGEventFlagMaskAlternate : 0) | (strstr(mods, "cmd") ? kCGEventFlagMaskCommand : 0) | (strstr(mods, "ctrl") ? kCGEventFlagMaskControl : 0) | (strstr(mods, "shift") ? kCGEventFlagMaskShift : 0);
    if (!getenv("SURE") && !CGPreflightPostEventAccess()) { puts("may not press keys: allow this terminal under Accessibility"); return 1; }
    if (!getenv("SURE") && film && !CGPreflightScreenCaptureAccess()) { puts("may not see the screen: allow this terminal under Screen Recording"); return 1; }
    SCStream *stream = nil;
    static Film *f;
    g_whole = getenv("STRIP") != NULL;
    if (film) {
        g_frames = [NSMutableArray array]; f = [Film new];
        dispatch_semaphore_t ok = dispatch_semaphore_create(0); __block SCShareableContent *all = nil;
        [SCShareableContent getShareableContentWithCompletionHandler:^(SCShareableContent *x, NSError *e) { all = x; if (e) NSLog(@"%@", e); dispatch_semaphore_signal(ok); }];
        dispatch_semaphore_wait(ok, dispatch_time(0, 10 * NSEC_PER_SEC));
        if (!all.displays.count) { puts("no film"); return 0; }
        SCDisplay *d = all.displays[0];
        SCStreamConfiguration *how = [SCStreamConfiguration new];
        int part = g_whole ? 2 : 4; how.width = d.width / part; how.height = d.height / part; how.minimumFrameInterval = kCMTimeZero; how.pixelFormat = kCVPixelFormatType_32BGRA; how.showsCursor = NO; how.queueDepth = 6;
        stream = [[SCStream alloc] initWithFilter:[[SCContentFilter alloc] initWithDisplay:d excludingWindows:@[]] configuration:how delegate:nil];
        [stream addStreamOutput:f type:SCStreamOutputTypeScreen sampleHandlerQueue:dispatch_queue_create("film", 0) error:nil];
        [stream startCaptureWithCompletionHandler:^(NSError *e) { if (e) NSLog(@"%@", e); dispatch_semaphore_signal(ok); }];
        dispatch_semaphore_wait(ok, dispatch_time(0, 10 * NSEC_PER_SEC));
    }
    for (int i = 0; i < rounds; i++) @autoreleasepool {
        if (rest) { // Wait until a fresh process has taken over, and has settled.
            pid_t was = find(); uint64_t from = now();
            while (find() == was && now() - from < rests * 1e9) usleep(50000);
            if (find() == was) { printf("%s %s %d stuck 0\n", v[3], v[1], i); }
            usleep(1500000);
            struct rusage_info_v4 r; if (!proc_pid_rusage(find(), RUSAGE_INFO_V4, (rusage_info_t *)&r)) printf("%s %s %d rest-MB %.2f\n", v[3], v[1], i, r.ri_phys_footprint / 1048576.0);
        } else usleep(700000);
        @synchronized (g_frames) { while (g_frames.count > 1) [g_frames removeObjectAtIndex:0]; }
        FILE *m = fopen("/tmp/bloodcast-marks.txt", "a");
        uint64_t t0 = now(); if (m) { fprintf(m, "0 %llu POST %s %s %d\n", t0, v[3], v[1], i); fclose(m); }
        NSData *none = shots ? shot() : nil; // What is there before.
        if (spy) { char how[200]; snprintf(how, sizeof how, "sudo -n sample WindowServer 1 1 -mayDie -file /tmp/spy-%s-%s-%d.txt > /tmp/spy.log 2>&1 &", v[3], v[1], i); system(how); usleep(350000); }
        if (flurry) { // Many presses in a row, some before the palette is there. The marks say what they had to wait for.
            srand(i + 1);
            for (int n = 0; n < (rest ? 3 : 13); n++) { key(code, flags, true); usleep(8000); key(code, 0, false); usleep(10000 + rand() % (rest ? 60000 : 150000)); }
            usleep(2500000); printf("%s %s %d open-after %d\n", v[3], v[1], i, seen() > 0); fflush(stdout);
            if (seen() > 0) { key(53, 0, true); usleep(30000); key(53, 0, false); usleep(400000); }
            continue;
        }
        t0 = now(); key(code, flags, true);
        uint64_t on = 0, half = 0, full = 0; bool up = false; double asked = 0;
        if (shots) { // The time of a picture is that of its end, and how long it took is told as well.
            NSMutableArray<NSArray *> *all = [NSMutableArray array]; double longest = 0;
            while (now() - t0 < 600e6) @autoreleasepool {
                if (!up && now() - t0 > 40e6) { key(code, 0, false); up = true; }
                uint64_t from = now(); NSData *x = shot(); if (x) [all addObject:@[@((now() - t0) / 1e6), x]];
                longest = MAX(longest, (now() - from) / 1e6);
            }
            NSData *z = all.lastObject[1], *was = none; double whole = apart(none, z), a1 = -1, a2 = -1, least = 1, flash = 0;
            NSMutableString *how = [NSMutableString string];
            for (NSArray *x in all) {
                double part = apart(none, x[1]) / MAX(whole, 1e-9), left = apart(x[1], z) / MAX(whole, 1e-9), at = [x[0] doubleValue];
                if (part > 0.1 && a1 < 0) a1 = at;
                if (apart(x[1], z) < 0.1 * whole && a2 < 0) a2 = at;
                // How far it went away again from what it becomes. More than a little is a flash.
                least = MIN(least, left); flash = MAX(flash, left - least);
                if (apart(x[1], was) > 0.02 * whole) [how appendFormat:@" %.0f:%.0f", at, 100 * left];
                was = x[1];
            }
            printf("%s %s %d flash %.0f\n", v[3], v[1], i, 100 * flash);
            printf("%s %s %d first-light %.1f\n%s %s %d there %.1f\n%s %s %d slowest-shot %.1f\nshots %s %s, %lu:%s\n", v[3], v[1], i, a1, v[3], v[1], i, a2, v[3], v[1], i, longest, v[3], v[1], (unsigned long)all.count, how.UTF8String);
        }
        while (!shots && now() - t0 < (film ? 900e6 : 700e6)) {
            uint64_t t = now();
            if (!up && t - t0 > 40e6) { key(code, 0, false); up = true; }
            if (film || spy) { usleep(5000); continue; }
            double a = seen(); uint64_t from = t; t = now();
            if (a > 0 && !on) { on = t; asked = (t - from) / 1e6; } if (a >= 0.5 && !half) half = t; if (a >= 0.99 && !full) full = t;
            if (full && up) break;
            usleep(calm ? 4000 : 300);
        }
        if (shots || spy) ; else if (!film) printf("%s %s %d answer-took %.1f\n%s %s %d on-screen %.1f\n%s %s %d half %.1f\n%s %s %d solid %.1f\n", v[3], v[1], i, asked, v[3], v[1], i, on ? (on - t0) / 1e6 : -1, v[3], v[1], i, half ? (half - t0) / 1e6 : -1, v[3], v[1], i, full ? (full - t0) / 1e6 : -1);
        else @synchronized (g_frames) {
            if (g_whole) { if (i == 1) strip(g_frames, t0, g_w, g_h, getenv("STRIP")); [g_frames removeAllObjects]; }
            else {
            NSArray *first = g_frames.firstObject, *last = g_frames.lastObject; double whole = apart(first[1], last[1]); double a1 = -1, a2 = -1;
            for (NSArray *x in g_frames) { double at = ([x[0] unsignedLongLongValue] - (double)t0) / 1e6; if (at < 0) continue; double part = apart(first[1], x[1]) / MAX(whole, 1e-9); if (part > 0.1 && a1 < 0) a1 = at; if (apart(x[1], last[1]) < 0.1 * whole && a2 < 0) a2 = at; }
            double gap = 0, last_at = -1; // The longest time that the picture stood still between the two.
            for (NSArray *x in g_frames) { double at = ([x[0] unsignedLongLongValue] - (double)t0) / 1e6; if (at < a1 || at > a2) continue; if (last_at >= 0) gap = MAX(gap, at - last_at); last_at = at; }
            double least = 1, flash = 0; NSMutableString *how = [NSMutableString string];
            for (NSArray *x in g_frames) {
                double at = ([x[0] unsignedLongLongValue] - (double)t0) / 1e6, left = apart(x[1], last[1]) / MAX(whole, 1e-9); if (at < 0) continue;
                least = MIN(least, left); flash = MAX(flash, left - least); if (at < 250) [how appendFormat:@" %.0f:%.0f", at, 100 * left];
            }
            printf("%s %s %d gap %.1f\n%s %s %d flash %.0f\nshots %s %s,%s\n", v[3], v[1], i, gap, v[3], v[1], i, 100 * flash, v[3], v[1], how.UTF8String);
            printf("%s %s %d first-light %.1f\n%s %s %d there %.1f\n%s %s %d change %.2f\n", v[3], v[1], i, a1, v[3], v[1], i, a2, v[3], v[1], i, whole); }
        }
        fflush(stdout);
        usleep(spy ? 6000000 : 400000);
        key(53, 0, true); usleep(30000); key(53, 0, false);
        usleep(300000);
        if (seen() > 0) { printf("%s %s %d not-hidden 1\n", v[3], v[1], i); key(53, 0, true); usleep(30000); key(53, 0, false); usleep(300000); }
    }
    if (stream) { dispatch_semaphore_t ok = dispatch_semaphore_create(0); [stream stopCaptureWithCompletionHandler:^(NSError *e) { dispatch_semaphore_signal(ok); }]; dispatch_semaphore_wait(ok, dispatch_time(0, 3 * NSEC_PER_SEC)); }
} return 0; }
