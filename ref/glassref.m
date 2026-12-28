// Pictures of real Liquid Glass on macOS 26: how it bends, blurs and colours what lies behind it, and the
// controls of AppKit in every state. Only takes pictures of its own windows.
// glassref OUT takes them all into the folder OUT. glassref desk PICTURE covers the screen with PICTURE until it is stopped.
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>
#import <objc/message.h>
#include <dlfcn.h>
#include <mach/mach_time.h>

typedef CGImageRef (*Take)(CGRect, uint32_t, uint32_t, uint32_t);
typedef CGImageRef (*TakeMany)(CGRect, CFArrayRef, uint32_t);
static Take take;
static TakeMany take_many;
static NSString *out_dir;
static NSMutableString *notes;

static void note(NSString *f, ...) {
    va_list a;
    va_start(a, f);
    NSString *s = [[NSString alloc] initWithFormat:f arguments:a];
    va_end(a);
    printf("%s\n", s.UTF8String);
    fflush(stdout);
    [notes appendFormat:@"%@\n", s];
}

static double now(void) {
    static mach_timebase_info_data_t t;
    if (!t.denom) mach_timebase_info(&t);
    return (double)mach_absolute_time() * t.numer / t.denom / 1e9;
}

static void spin(double s) {
    NSDate *end = [NSDate dateWithTimeIntervalSinceNow:s];
    while (end.timeIntervalSinceNow > 0) {
        NSEvent *e = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:end inMode:NSDefaultRunLoopMode dequeue:YES];
        if (e) [NSApp sendEvent:e];
    }
}

// As 8-bit sRGB, so that every number means the same.
static BOOL write_png(CGImageRef image, NSString *name) {
    if (!image) { note(@"MISSING %@", name); return NO; }
    size_t w = CGImageGetWidth(image), h = CGImageGetHeight(image);
    CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef c = CGBitmapContextCreate(NULL, w, h, 8, w * 4, srgb, (uint32_t)kCGImageAlphaPremultipliedLast);
    CGContextDrawImage(c, CGRectMake(0, 0, w, h), image);
    CGImageRef flat = CGBitmapContextCreateImage(c);
    NSData *png = [[[NSBitmapImageRep alloc] initWithCGImage:flat] representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    CGImageRelease(flat);
    CGContextRelease(c);
    CGColorSpaceRelease(srgb);
    return [png writeToFile:[out_dir stringByAppendingPathComponent:[name stringByAppendingString:@".png"]] atomically:YES];
}

static void shoot(NSWindow *w, NSString *name) {
    [w displayIfNeeded];
    [CATransaction flush];
    spin(0.25);
    CGImageRef i = take(CGRectNull, 1 << 3, (uint32_t)w.windowNumber, 1 | 1 << 3);
    write_png(i, name);
    if (i) CGImageRelease(i);
}

// Pictures of `w` one after another for `seconds`, from another thread, while the main one acts.
static void film(NSWindow *w, NSString *name, NSRect crop, double seconds, void (^act)(double from)) {
    uint32_t number = (uint32_t)w.windowNumber;
    NSMutableArray *frames = [NSMutableArray array], *times = [NSMutableArray array];
    __block BOOL done = NO;
    double from = now();
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
        while (now() - from < seconds) {
            double at = now() - from;
            CGImageRef i = take(CGRectNull, 1 << 3, number, 1 | 1 << 3);
            if (i) { [frames addObject:(__bridge_transfer id)i]; [times addObject:@(at)]; }
            double left = at + 1.0 / 60.0 - (now() - from);
            if (left > 0) usleep((useconds_t)(left * 1e6));
        }
        dispatch_async(dispatch_get_main_queue(), ^{ done = YES; });
    });
    act(from);
    while (!done) spin(0.02);
    NSMutableString *all = [NSMutableString string];
    for (NSUInteger k = 0; k < frames.count; k++) {
        CGImageRef whole = (__bridge CGImageRef)frames[k];
        CGFloat by = CGImageGetWidth(whole) / w.frame.size.width;
        CGImageRef part = CGImageCreateWithImageInRect(whole, CGRectMake(crop.origin.x * by, crop.origin.y * by, crop.size.width * by, crop.size.height * by));
        write_png(part, [NSString stringWithFormat:@"film-%@-%03lu", name, (unsigned long)k]);
        if (part) CGImageRelease(part);
        [all appendFormat:@" %.3f", [times[k] doubleValue]];
    }
    note(@"film %@:%@", name, all);
}

static NSEvent *mouse(NSEventType type, NSWindow *w, NSPoint at) {
    return [NSEvent mouseEventWithType:type location:at modifierFlags:0 timestamp:NSProcessInfo.processInfo.systemUptime windowNumber:w.windowNumber context:nil eventNumber:0 clickCount:1 pressure:type == NSEventTypeLeftMouseUp ? 0 : 1];
}

static void later(double s, void (^what)(void)) { dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)(s * 1e9)), dispatch_get_main_queue(), what); }

@interface Win : NSWindow
@end
@implementation Win
- (BOOL)canBecomeKeyWindow { return YES; }
- (BOOL)canBecomeMainWindow { return YES; }
@end

@interface Flipped : NSView
@end
@implementation Flipped
- (BOOL)isFlipped { return YES; }
@end

static NSScreen *g_screen;

static Win *window(CGFloat w, CGFloat h) {
    NSRect v = g_screen.visibleFrame;
    Win *win = [[Win alloc] initWithContentRect:NSMakeRect(round(v.origin.x + 20), round(v.origin.y + 20), w, h) styleMask:NSWindowStyleMaskBorderless backing:NSBackingStoreBuffered defer:NO screen:nil];
    [win setFrameOrigin:NSMakePoint(round(v.origin.x + 20), round(v.origin.y + 20))];
    win.releasedWhenClosed = NO;
    win.colorSpace = NSColorSpace.sRGBColorSpace;
    Flipped *root = [[Flipped alloc] initWithFrame:NSMakeRect(0, 0, w, h)];
    root.wantsLayer = YES;
    win.contentView = root;
    return win;
}

// --- What lies behind the glass

typedef void (^Paint)(uint8_t *px, double x, double y);

static NSImage *painted(CGFloat w, CGFloat h, CGFloat scale, Paint paint) {
    NSInteger pw = (NSInteger)(w * scale), ph = (NSInteger)(h * scale);
    uint8_t *data = calloc((size_t)(pw * ph), 4);
    for (NSInteger y = 0; y < ph; y++) for (NSInteger x = 0; x < pw; x++) {
        uint8_t *p = data + (y * pw + x) * 4;
        p[3] = 255;
        paint(p, (x + 0.5) / scale, (y + 0.5) / scale);
    }
    CGColorSpaceRef srgb = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef c = CGBitmapContextCreate(data, (size_t)pw, (size_t)ph, 8, (size_t)pw * 4, srgb, (uint32_t)kCGImageAlphaPremultipliedLast);
    CGImageRef i = CGBitmapContextCreateImage(c);
    NSImage *n = [[NSImage alloc] initWithCGImage:i size:NSMakeSize(w, h)];
    CGImageRelease(i);
    CGContextRelease(c);
    CGColorSpaceRelease(srgb);
    free(data);
    return n;
}

static void grey(uint8_t *p, double v) { p[0] = p[1] = p[2] = (uint8_t)lround(fmin(fmax(v, 0), 255)); }

static NSImage *words(CGFloat w, CGFloat h, BOOL dark) {
    NSImage *n = [[NSImage alloc] initWithSize:NSMakeSize(w, h)];
    [n lockFocus];
    [(dark ? [NSColor colorWithSRGBRed:0.07 green:0.07 blue:0.08 alpha:1] : NSColor.whiteColor) set];
    NSRectFill(NSMakeRect(0, 0, w, h));
    NSColor *ink = dark ? [NSColor colorWithWhite:0.92 alpha:1] : [NSColor colorWithWhite:0.1 alpha:1];
    NSArray *some = @[@"Calendar", @"Notes", @"Clipboard History", @"Screenshots", @"Activity Monitor", @"App Store", @"Audio MIDI Setup"];
    NSArray *inks = @[NSColor.systemRedColor, NSColor.systemOrangeColor, NSColor.systemYellowColor, NSColor.systemGreenColor, NSColor.systemBlueColor, NSColor.systemPurpleColor, NSColor.systemPinkColor];
    int k = 0;
    for (CGFloat y = 4; y < h; y += 22) for (CGFloat x = 6; x < w; x += 170, k++) {
        [(NSColor *)inks[(NSUInteger)k % inks.count] set];
        [[NSBezierPath bezierPathWithRoundedRect:NSMakeRect(x, y, 16, 16) xRadius:4 yRadius:4] fill];
        [some[(NSUInteger)k % some.count] drawAtPoint:NSMakePoint(x + 24, y) withAttributes:@{NSFontAttributeName: [NSFont systemFontOfSize:13 weight:NSFontWeightMedium], NSForegroundColorAttributeName: ink}];
    }
    [n unlockFocus];
    return n;
}

static NSArray *backdrops(CGFloat w, CGFloat h, CGFloat scale) {
    NSMutableArray *all = [NSMutableArray array];
    void (^add)(NSString *, Paint) = ^(NSString *name, Paint p) { [all addObject:@[name, painted(w, h, scale, p)]]; };
    // Where each point of the glass looks: red tells x, green tells y, and the second one is the first upside down.
    add(@"ramp", ^(uint8_t *p, double x, double y) { p[0] = (uint8_t)lround(x / w * 255); p[1] = (uint8_t)lround(y / h * 255); p[2] = 128; });
    add(@"pmar", ^(uint8_t *p, double x, double y) { p[0] = 255 - (uint8_t)lround(x / w * 255); p[1] = 255 - (uint8_t)lround(y / h * 255); p[2] = 128; });
    // Finer: a triangle wave of 32 points.
    add(@"wavex", ^(uint8_t *p, double x, double y) { double t = fmod(x, 32) / 16; grey(p, (t < 1 ? t : 2 - t) * 255); });
    add(@"wavey", ^(uint8_t *p, double x, double y) { double t = fmod(y, 32) / 16; grey(p, (t < 1 ? t : 2 - t) * 255); });
    add(@"grid", ^(uint8_t *p, double x, double y) { BOOL on = fmod(x, 16) < 1 || fmod(y, 16) < 1; grey(p, on ? 255 : 24); });
    add(@"checks", ^(uint8_t *p, double x, double y) { grey(p, ((int)(x / 8) + (int)(y / 8)) % 2 ? 230 : 25); });
    add(@"edge", ^(uint8_t *p, double x, double y) { grey(p, x < w / 4 || (x > w / 2 && x < w * 0.79) ? 0 : 255); });
    int greys[] = {0, 32, 64, 96, 128, 160, 192, 224, 255};
    for (int i = 0; i < 9; i++) { int g = greys[i]; add([NSString stringWithFormat:@"grey%03d", g], ^(uint8_t *p, double x, double y) { grey(p, g); }); }
    uint32_t inks[] = {0xFF0000, 0x00FF00, 0x0000FF, 0xFFFF00, 0x00FFFF, 0xFF00FF, 0x804020, 0x204080};
    for (int i = 0; i < 8; i++) { uint32_t k = inks[i]; add([NSString stringWithFormat:@"ink%06x", k], ^(uint8_t *p, double x, double y) { p[0] = k >> 16; p[1] = k >> 8 & 255; p[2] = k & 255; }); }
    [all addObject:@[@"words-dark", words(w, h, YES)]];
    [all addObject:@[@"words-light", words(w, h, NO)]];
    return all;
}

static NSView *glass(NSRect r, CGFloat radius, NSInteger style, NSColor *tint) {
    NSView *g = [[NSClassFromString(@"NSGlassEffectView") alloc] initWithFrame:r];
    [g setValue:@(radius) forKey:@"cornerRadius"];
    [g setValue:@(style) forKey:@"style"];
    if (tint) [g setValue:tint forKey:@"tintColor"];
    return g;
}

static void optics(CGFloat scale) {
    CGFloat w = 640, h = 440;
    Win *win = window(w, h);
    NSImageView *back = [[NSImageView alloc] initWithFrame:NSMakeRect(0, 0, w, h)];
    back.imageScaling = NSImageScaleAxesIndependently;
    [win.contentView addSubview:back];
    // A panel, a menu, a footer pill, a round button, a small button.
    NSRect at[] = {NSMakeRect(24, 24, 280, 200), NSMakeRect(336, 24, 248, 198), NSMakeRect(24, 256, 240, 32), NSMakeRect(296, 256, 56, 56), NSMakeRect(384, 256, 96, 32), NSMakeRect(24, 320, 320, 96), NSMakeRect(512, 256, 100, 160)};
    CGFloat round_by[] = {26, 16, 16, 28, 16, 48, 12};
    for (int i = 0; i < 7; i++) note(@"glass %d at %@ radius %.0f", i, NSStringFromRect(at[i]), round_by[i]);
    [win makeKeyAndOrderFront:nil];
    NSArray *all = backdrops(w, h, scale);
    for (NSArray *b in all) {
        back.image = b[1];
        shoot(win, [NSString stringWithFormat:@"back-%@", b[0]]);
    }
    for (int dark = 1; dark >= 0; dark--) for (NSInteger style = 0; style < 2; style++) {
        win.appearance = [NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
        NSMutableArray *views = [NSMutableArray array];
        for (int i = 0; i < 7; i++) {
            NSView *g = glass(at[i], round_by[i], style, nil);
            [win.contentView addSubview:g];
            [views addObject:g];
        }
        for (NSArray *b in all) {
            back.image = b[1];
            shoot(win, [NSString stringWithFormat:@"glass-%@-%@-%@", dark ? @"dark" : @"light", style ? @"clear" : @"regular", b[0]]);
        }
        for (NSView *g in views) [g removeFromSuperview];
    }
    // Coloured glass.
    NSArray *tints = @[@[@"blue", NSColor.systemBlueColor], @[@"crimson", [NSColor colorWithSRGBRed:0.78 green:0.03 blue:0.18 alpha:1]], @[@"half", [NSColor.systemBlueColor colorWithAlphaComponent:0.4]]];
    for (int dark = 1; dark >= 0; dark--) for (NSArray *t in tints) {
        win.appearance = [NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
        NSMutableArray *views = [NSMutableArray array];
        for (int i = 0; i < 7; i++) {
            NSView *g = glass(at[i], round_by[i], 0, t[1]);
            [win.contentView addSubview:g];
            [views addObject:g];
        }
        for (NSArray *b in all) {
            if (![@[@"grey000", @"grey128", @"grey255", @"words-dark", @"words-light"] containsObject:b[0]]) continue;
            back.image = b[1];
            shoot(win, [NSString stringWithFormat:@"glass-%@-%@-%@", dark ? @"dark" : @"light", t[0], b[0]]);
        }
        for (NSView *g in views) [g removeFromSuperview];
    }
    [win orderOut:nil];
}

// --- A panel over another window, as the palette is over the desktop

static void panel_over_window(void) {
    Win *under = window(900, 640);
    NSImageView *back = [[NSImageView alloc] initWithFrame:NSMakeRect(0, 0, 900, 640)];
    back.imageScaling = NSImageScaleAxesIndependently;
    [under.contentView addSubview:back];
    [under orderFront:nil];
    Win *win = window(750, 474);
    win.opaque = NO;
    win.backgroundColor = NSColor.clearColor;
    win.hasShadow = YES;
    [win setFrameOrigin:NSMakePoint(under.frame.origin.x + 75, under.frame.origin.y + 83)];
    NSView *g = glass(NSMakeRect(0, 0, 750, 474), 26, 0, nil);
    [win.contentView addSubview:g];
    win.level = NSFloatingWindowLevel;
    [win makeKeyAndOrderFront:nil];
    for (NSArray *b in backdrops(900, 640, g_screen.backingScaleFactor)) {
        if (![@[@"ramp", @"pmar", @"grid", @"grey000", @"grey128", @"grey255", @"words-dark", @"words-light", @"wavex", @"wavey"] containsObject:b[0]]) continue;
        back.image = b[1];
        for (int dark = 1; dark >= 0; dark--) {
            win.appearance = [NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
            spin(0.35);
            const void *ids[] = {(void *)(uintptr_t)win.windowNumber, (void *)(uintptr_t)under.windowNumber};
            CFArrayRef list = CFArrayCreate(NULL, ids, 2, NULL);
            CGImageRef i = take_many ? take_many(CGRectNull, list, 1 | 1 << 3) : NULL;
            write_png(i, [NSString stringWithFormat:@"panel-%@-%@", dark ? @"dark" : @"light", b[0]]);
            if (i) CGImageRelease(i);
            CFRelease(list);
        }
    }
    [win orderOut:nil];
    [under orderOut:nil];
}

// --- Controls

static NSMutableArray<NSArray *> *placed;

static void put(NSView *root, NSString *name, NSControl *c, CGFloat x, CGFloat y, CGFloat w) {
    [c sizeToFit];
    NSRect f = c.frame;
    if (w > 0) f.size.width = w;
    f.origin = NSMakePoint(x, y);
    c.frame = f;
    [root addSubview:c];
    [placed addObject:@[name, c]];
}

static void board(NSView *root) {
    placed = [NSMutableArray array];
    CGFloat y = 16;
    NSControlSize sizes[] = {NSControlSizeMini, NSControlSizeSmall, NSControlSizeRegular, NSControlSizeLarge, (NSControlSize)4};
    NSString *names[] = {@"mini", @"small", @"regular", @"large", @"xlarge"};
    CGFloat x = 16;
    for (int i = 0; i < 5; i++) {
        NSButton *b = [NSButton buttonWithTitle:@"Record" target:nil action:nil];
        b.bezelStyle = NSBezelStylePush;
        b.controlSize = sizes[i];
        put(root, [@"push-" stringByAppendingString:names[i]], b, x, y, 0);
        x += 112;
    }
    y += 48; x = 16;
    for (int i = 0; i < 5; i++) {
        NSButton *b = [NSButton buttonWithTitle:@"Record" target:nil action:nil];
        b.bezelStyle = (NSBezelStyle)16; // Glass
        b.controlSize = sizes[i];
        put(root, [@"glass-" stringByAppendingString:names[i]], b, x, y, 0);
        x += 112;
    }
    y += 48; x = 16;
    NSButton *def = [NSButton buttonWithTitle:@"Import" target:nil action:nil];
    def.keyEquivalent = @"\r";
    put(root, @"default", def, x, y, 0);
    NSButton *tinted = [NSButton buttonWithTitle:@"Import" target:nil action:nil];
    tinted.bezelStyle = (NSBezelStyle)16;
    tinted.bezelColor = NSColor.systemBlueColor;
    put(root, @"glass-tinted", tinted, x + 112, y, 0);
    NSButton *icon = [NSButton buttonWithImage:[NSImage imageWithSystemSymbolName:@"gearshape" accessibilityDescription:nil] target:nil action:nil];
    icon.bezelStyle = (NSBezelStyle)16;
    icon.borderShape = (NSControlBorderShape)3; // Circle
    icon.controlSize = NSControlSizeLarge;
    put(root, @"glass-round", icon, x + 224, y, 0);
    NSButton *danger = [NSButton buttonWithTitle:@"Undo Import" target:nil action:nil];
    danger.hasDestructiveAction = YES;
    put(root, @"destructive", danger, x + 336, y, 0);
    y += 48; x = 16;
    for (int i = 0; i < 4; i++) for (int on = 0; on < 2; on++) {
        NSSwitch *s = [NSSwitch new];
        s.controlSize = sizes[i];
        s.state = on;
        put(root, [NSString stringWithFormat:@"switch-%@-%@", names[i], on ? @"on" : @"off"], s, x, y, 0);
        x += 70;
    }
    y += 48; x = 16;
    for (int i = 0; i < 3; i++) {
        NSSlider *s = [NSSlider sliderWithValue:0.2 + 0.3 * i minValue:0 maxValue:1 target:nil action:nil];
        if (i == 2) s.numberOfTickMarks = 6;
        put(root, [NSString stringWithFormat:@"slider-%d", i], s, x, y, 170);
        x += 190;
    }
    y += 48; x = 16;
    NSSegmentedControl *seg = [NSSegmentedControl segmentedControlWithLabels:@[@"Day", @"Week", @"Month"] trackingMode:NSSegmentSwitchTrackingSelectOne target:nil action:nil];
    seg.selectedSegment = 1;
    put(root, @"segmented", seg, x, y, 0);
    NSSegmentedControl *big = [NSSegmentedControl segmentedControlWithLabels:@[@"Day", @"Week", @"Month"] trackingMode:NSSegmentSwitchTrackingSelectOne target:nil action:nil];
    big.selectedSegment = 0;
    big.controlSize = NSControlSizeLarge;
    put(root, @"segmented-large", big, x + 200, y, 0);
    NSSegmentedControl *acts = [NSSegmentedControl segmentedControlWithImages:@[[NSImage imageWithSystemSymbolName:@"chevron.left" accessibilityDescription:nil], [NSImage imageWithSystemSymbolName:@"chevron.right" accessibilityDescription:nil]] trackingMode:NSSegmentSwitchTrackingMomentary target:nil action:nil];
    put(root, @"segmented-ways", acts, x + 430, y, 0);
    y += 48; x = 16;
    NSPopUpButton *pop = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:NO];
    [pop addItemsWithTitles:@[@"Everything", @"Apps", @"Commands", @"Actions"]];
    put(root, @"popup", pop, x, y, 150);
    NSComboBox *combo = [NSComboBox new];
    [combo addItemsWithObjectValues:@[@"One", @"Two"]];
    combo.stringValue = @"One";
    put(root, @"combo", combo, x + 180, y, 130);
    NSStepper *step = [NSStepper new];
    put(root, @"stepper", step, x + 340, y, 0);
    NSButton *check = [NSButton checkboxWithTitle:@"Check" target:nil action:nil];
    check.state = NSControlStateValueOn;
    put(root, @"checkbox-on", check, x + 380, y, 0);
    NSButton *off = [NSButton checkboxWithTitle:@"Check" target:nil action:nil];
    put(root, @"checkbox-off", off, x + 460, y, 0);
    y += 48; x = 16;
    NSTextField *f = [NSTextField textFieldWithString:@"cb"];
    f.bezelStyle = NSTextFieldRoundedBezel;
    put(root, @"field", f, x, y, 150);
    NSTextField *e = [NSTextField textFieldWithString:@""];
    e.placeholderString = @"Add";
    e.bezelStyle = NSTextFieldRoundedBezel;
    put(root, @"field-empty", e, x + 180, y, 150);
    NSSearchField *q = [NSSearchField new];
    q.placeholderString = @"Search";
    put(root, @"search", q, x + 360, y, 190);
    y += 48; x = 16;
    NSButton *radio = [NSButton radioButtonWithTitle:@"One" target:nil action:nil];
    radio.state = NSControlStateValueOn;
    put(root, @"radio-on", radio, x, y, 0);
    NSButton *radio2 = [NSButton radioButtonWithTitle:@"Two" target:nil action:nil];
    put(root, @"radio-off", radio2, x + 90, y, 0);
    NSProgressIndicator *bar = [[NSProgressIndicator alloc] initWithFrame:NSMakeRect(x + 180, y, 200, 16)];
    bar.indeterminate = NO;
    bar.doubleValue = 40;
    [root addSubview:bar];
    y += 40;
    // What a list of settings looks like: a box with rows.
    NSBox *box = [[NSBox alloc] initWithFrame:NSMakeRect(16, y, 560, 76)];
    box.title = @"";
    box.titlePosition = NSNoTitle;
    [root addSubview:box];
}

static void controls(void) {
    CGFloat w = 600, h = 520;
    for (int dark = 1; dark >= 0; dark--) {
        NSString *how = dark ? @"dark" : @"light";
        Win *win = window(w, h);
        win.appearance = [NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
        win.backgroundColor = NSColor.windowBackgroundColor;
        board(win.contentView);
        [win makeKeyAndOrderFront:nil];
        [win makeFirstResponder:nil];
        spin(0.4);
        if (dark) for (NSArray *p in placed) { NSView *v = p[1]; note(@"control %@ at %@", p[0], NSStringFromRect([v alignmentRectForFrame:v.frame])); }
        shoot(win, [NSString stringWithFormat:@"controls-%@-rest", how]);
        for (NSArray *p in placed) if ([p[1] isKindOfClass:NSButton.class]) [(NSButton *)p[1] highlight:YES];
        shoot(win, [NSString stringWithFormat:@"controls-%@-pressed", how]);
        for (NSArray *p in placed) if ([p[1] isKindOfClass:NSButton.class]) [(NSButton *)p[1] highlight:NO];
        for (NSArray *p in placed) ((NSControl *)p[1]).enabled = NO;
        shoot(win, [NSString stringWithFormat:@"controls-%@-disabled", how]);
        for (NSArray *p in placed) ((NSControl *)p[1]).enabled = YES;
        for (NSArray *p in placed) {
            if (![@[@"field", @"search", @"push-regular", @"glass-large", @"switch-regular-on", @"slider-1", @"segmented", @"popup", @"checkbox-on"] containsObject:p[0]]) continue;
            NSView *v = p[1];
            BOOL took = [win makeFirstResponder:v];
            if (!took) note(@"no focus for %@", p[0]);
            spin(0.35);
            shoot(win, [NSString stringWithFormat:@"controls-%@-focus-%@", how, p[0]]);
        }
        [win makeFirstResponder:nil];
        [win resignKeyWindow];
        [win orderOut:nil];

        // Controls on glass over something busy.
        Win *busy = window(w, h);
        busy.appearance = win.appearance;
        NSImageView *back = [[NSImageView alloc] initWithFrame:NSMakeRect(0, 0, w, h)];
        back.imageScaling = NSImageScaleAxesIndependently;
        back.image = words(w, h, dark);
        [busy.contentView addSubview:back];
        board(busy.contentView);
        [busy makeKeyAndOrderFront:nil];
        [busy makeFirstResponder:nil];
        spin(0.4);
        shoot(busy, [NSString stringWithFormat:@"controls-%@-busy", how]);
        [busy orderOut:nil];
    }
}

static NSView *named(NSString *name) {
    for (NSArray *p in placed) if ([p[0] isEqualToString:name]) return p[1];
    return nil;
}

// The menu opens and closes again, seen with the window below it.
static void film_menu(NSWindow *win, NSPopUpButton *pop, NSString *how) {
    NSMutableArray *frames = [NSMutableArray array];
    NSMutableString *all = [NSMutableString string];
    __block BOOL done = NO;
    NSRect f = win.frame;
    CGRect seen = CGRectInset(CGRectMake(f.origin.x, NSScreen.screens[0].frame.size.height - NSMaxY(f), f.size.width, f.size.height), 0, -60);
    spin(0.5);
    double from = now();
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
        BOOL told = NO;
        while (now() - from < 1.6) {
            double at = now() - from;
            NSArray *list = CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID));
            const void *ids[16];
            CFIndex n = 0;
            for (NSDictionary *d in list) if ([d[(__bridge NSString *)kCGWindowOwnerPID] intValue] == getpid() && n < 16) ids[n++] = (void *)(uintptr_t)[d[(__bridge NSString *)kCGWindowNumber] unsignedIntValue];
            CFArrayRef own = CFArrayCreate(NULL, ids, n, NULL);
            CGImageRef i = take_many(seen, own, 1 << 3);
            CFRelease(own);
            if (i) { [frames addObject:(__bridge_transfer id)i]; [all appendFormat:@" %.3f", at]; }
            if (at > 0.8 && !told) { told = YES; dispatch_async(dispatch_get_main_queue(), ^{ [pop.menu cancelTracking]; }); }
            double left = at + 1.0 / 60.0 - (now() - from);
            if (left > 0) usleep((useconds_t)(left * 1e6));
        }
        dispatch_async(dispatch_get_main_queue(), ^{ done = YES; });
    });
    [pop performClick:nil];
    while (!done) spin(0.02);
    for (NSUInteger k = 0; k < frames.count; k++) write_png((__bridge CGImageRef)frames[k], [NSString stringWithFormat:@"film-%@-menu-%03lu", how, (unsigned long)k]);
    note(@"film %@-menu:%@", how, all);
}

static void motion(void) {
    for (int dark = 1; dark >= 0; dark--) {
        NSString *how = dark ? @"dark" : @"light";
        Win *win = window(600, 520);
        win.appearance = [NSAppearance appearanceNamed:dark ? NSAppearanceNameDarkAqua : NSAppearanceNameAqua];
        win.backgroundColor = NSColor.windowBackgroundColor;
        board(win.contentView);
        [win makeKeyAndOrderFront:nil];
        [win makeFirstResponder:nil];
        spin(0.5);
        void (^press)(NSString *, NSString *, double, double, double) = ^(NSString *what, NSString *label, double fx, double hold, double drag) {
            NSView *v = named(what);
            NSRect r = [v convertRect:v.bounds toView:nil];
            NSPoint a = NSMakePoint(r.origin.x + r.size.width * fx, NSMidY(r));
            film(win, [NSString stringWithFormat:@"%@-%@", how, label], NSInsetRect(v.frame, -20, -12), hold + 0.9, ^(double from) {
                (void)from;
                later(0.1, ^{ [NSApp postEvent:mouse(NSEventTypeLeftMouseDown, win, a) atStart:NO]; });
                if (drag != 0) for (int k = 1; k <= 12; k++) later(0.1 + hold * 0.4 + k * 0.016, ^{ [NSApp postEvent:mouse(NSEventTypeLeftMouseDragged, win, NSMakePoint(a.x + drag * k / 12, a.y)) atStart:NO]; });
                later(0.1 + hold, ^{ [NSApp postEvent:mouse(NSEventTypeLeftMouseUp, win, NSMakePoint(a.x + drag, a.y)) atStart:NO]; });
            });
        };
        press(@"switch-regular-off", @"switch-click", 0.5, 0.06, 0);
        press(@"switch-large-off", @"switch-hold", 0.3, 0.6, 0);
        press(@"slider-1", @"slider-drag", 0.5, 0.7, 50);
        press(@"glass-large", @"glass-press", 0.5, 0.4, 0);
        press(@"push-regular", @"push-press", 0.5, 0.3, 0);
        press(@"segmented", @"segment-click", 0.85, 0.06, 0);
        press(@"segmented-large", @"segment-drag", 0.15, 0.6, 90);
        // An open menu, which has a window of its own.
        NSPopUpButton *pop = (NSPopUpButton *)named(@"popup");
        __block BOOL taken = NO;
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
            usleep(900000);
            NSArray *list = CFBridgingRelease(CGWindowListCopyWindowInfo(kCGWindowListOptionOnScreenOnly, kCGNullWindowID));
            for (NSDictionary *d in list) {
                if ([d[(__bridge NSString *)kCGWindowOwnerPID] intValue] != getpid()) continue;
                CGImageRef one = take(CGRectNull, 1 << 3, [d[(__bridge NSString *)kCGWindowNumber] unsignedIntValue], 1 << 3);
                write_png(one, [NSString stringWithFormat:@"menu-%@-%@", how, d[(__bridge NSString *)kCGWindowNumber]]);
                if (one) CGImageRelease(one);
            }
            dispatch_async(dispatch_get_main_queue(), ^{ [pop.menu cancelTracking]; taken = YES; });
        });
        [pop performClick:nil];
        double give_up = now() + 5;
        while (!taken && now() < give_up) spin(0.05);
        film_menu(win, pop, how);
        [win orderOut:nil];
    }
}

// --- A display with two pixels to the point

static id g_virtual;

// So that nothing of the user's is behind the glass, and it is the same picture that the Linux version was drawn over.
static Win *cover(NSString *picture) {
    NSImage *image = [[NSImage alloc] initWithContentsOfFile:picture];
    if (!image) { printf("no picture at %s\n", picture.UTF8String); exit(1); }
    NSRect all = NSScreen.mainScreen.frame;
    Win *w = window(all.size.width, all.size.height);
    [w setFrame:all display:NO];
    w.contentView.layer.contents = image;
    w.contentView.layer.contentsGravity = kCAGravityResizeAspectFill;
    w.contentView.layer.geometryFlipped = NO;
    w.ignoresMouseEvents = YES;
    [w orderFrontRegardless];
    return w;
}

static void find_screen(void) {
    // A display that is sharp already stays as it is.
    if (NSScreen.mainScreen.backingScaleFactor == 2) { g_screen = NSScreen.mainScreen; return; }
    CGDirectDisplayID main_id = CGMainDisplayID();
    NSArray *modes = CFBridgingRelease(CGDisplayCopyAllDisplayModes(main_id, (__bridge CFDictionaryRef)@{(__bridge NSString *)kCGDisplayShowDuplicateLowResolutionModes: @YES}));
    CGDisplayModeRef best = NULL;
    for (id m in modes) {
        CGDisplayModeRef d = (__bridge CGDisplayModeRef)m;
        size_t w = CGDisplayModeGetWidth(d), pw = CGDisplayModeGetPixelWidth(d);
        if (pw == 2 * w && w >= 940 && CGDisplayModeGetHeight(d) >= 700 && (!best || w < CGDisplayModeGetWidth(best))) best = d;
    }
    if (best) note(@"mode %zux%zu: %d", CGDisplayModeGetWidth(best), CGDisplayModeGetHeight(best), CGDisplaySetDisplayMode(main_id, best, NULL));
    spin(1);
    for (NSScreen *s in NSScreen.screens) { note(@"screen %@ scale %.0f %@", NSStringFromRect(s.frame), s.backingScaleFactor, s.colorSpace); if (s.backingScaleFactor == 2) g_screen = s; }
    Class dc = NSClassFromString(@"CGVirtualDisplayDescriptor"), vc = NSClassFromString(@"CGVirtualDisplay"), sc = NSClassFromString(@"CGVirtualDisplaySettings"), mc = NSClassFromString(@"CGVirtualDisplayMode");
    if (!g_screen && dc && vc && sc && mc) @try {
        id d = [dc new];
        [d setValue:dispatch_get_main_queue() forKey:@"queue"];
        [d setValue:@"Reference" forKey:@"name"];
        [d setValue:@2560 forKey:@"maxPixelsWide"];
        [d setValue:@1600 forKey:@"maxPixelsHigh"];
        [d setValue:[NSValue valueWithSize:NSMakeSize(345, 215)] forKey:@"sizeInMillimeters"];
        [d setValue:@0x1234 forKey:@"productID"];
        [d setValue:@0x3456 forKey:@"vendorID"];
        [d setValue:@1 forKey:@"serialNum"];
        g_virtual = ((id (*)(id, SEL, id))objc_msgSend)([vc alloc], NSSelectorFromString(@"initWithDescriptor:"), d);
        id m = ((id (*)(id, SEL, NSUInteger, NSUInteger, CGFloat))objc_msgSend)([mc alloc], NSSelectorFromString(@"initWithWidth:height:refreshRate:"), 1280, 800, 60);
        id s = [sc new];
        [s setValue:@1 forKey:@"hiDPI"];
        [s setValue:@[m] forKey:@"modes"];
        BOOL ok = g_virtual && ((BOOL (*)(id, SEL, id))objc_msgSend)(g_virtual, NSSelectorFromString(@"applySettings:"), s);
        note(@"virtual display %@ %d", g_virtual, ok);
        for (int i = 0; i < 20 && !g_screen; i++) {
            spin(0.25);
            for (NSScreen *n in NSScreen.screens) if (n.backingScaleFactor == 2) g_screen = n;
        }
    } @catch (NSException *e) { note(@"virtual display: %@", e); }
    for (NSScreen *s in NSScreen.screens) note(@"screen %@ scale %.0f", NSStringFromRect(s.frame), s.backingScaleFactor);
    if (!g_screen) g_screen = NSScreen.mainScreen;
    note(@"using %@ scale %.0f", NSStringFromRect(g_screen.frame), g_screen.backingScaleFactor);
}

int main(int argc, char **argv) {
    @autoreleasepool {
        out_dir = argc > 1 ? @(argv[1]) : @"out";
        notes = [NSMutableString string];
        [NSFileManager.defaultManager createDirectoryAtPath:out_dir withIntermediateDirectories:YES attributes:nil error:nil];
        take = (Take)dlsym(RTLD_DEFAULT, "CGWindowListCreateImage");
        take_many = (TakeMany)dlsym(RTLD_DEFAULT, "CGWindowListCreateImageFromArray");
        [NSApplication sharedApplication];
        NSApp.activationPolicy = NSApplicationActivationPolicyRegular;
        [NSApp finishLaunching];
        if (argc > 2 && strcmp(argv[1], "desk") == 0) {
            g_screen = NSScreen.mainScreen;
            cover(@(argv[2]));
            printf("showing it, stop with Control+C\n");
            [NSApp run];
        }
        [NSApp activateIgnoringOtherApps:YES];
        spin(1);
        note(@"%@ glass %d take %d many %d", NSProcessInfo.processInfo.operatingSystemVersionString, NSClassFromString(@"NSGlassEffectView") != nil, take != NULL, take_many != NULL);
        find_screen();
        struct { const char *name; void (^run)(void); } parts[] = {
            {"controls", ^{ controls(); }}, {"motion", ^{ motion(); }}, {"optics", ^{ optics(g_screen.backingScaleFactor); }}, {"panel", ^{ panel_over_window(); }},
        };
        for (int i = 0; i < 4; i++) @try {
            double t = now();
            parts[i].run();
            note(@"part %s took %.1f s", parts[i].name, now() - t);
        } @catch (NSException *e) { note(@"part %s FAILED: %@", parts[i].name, e); }
        [notes writeToFile:[out_dir stringByAppendingPathComponent:@"notes.txt"] atomically:YES encoding:NSUTF8StringEncoding error:nil];
    }
    return 0;
}
