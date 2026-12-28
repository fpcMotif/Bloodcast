#import "../native/mac/shared.h"
#include <mach/mach_time.h>
uint64_t bloodcast_emoji_known(const uint8_t *lines, size_t len, uint8_t *out, size_t cap);
NSString *bloodcast_text_of(const uint8_t *b, size_t n) { return [[NSString alloc] initWithBytes:b length:n encoding:4]; }
static double now(void) { return CACurrentMediaTime() * 1000; }
int main(void) { @autoreleasepool {
    NSString *raw = [NSString stringWithContentsOfFile:@"probe/list.txt" encoding:4 error:nil];
    raw = [raw stringByTrimmingCharactersInSet:NSCharacterSet.newlineCharacterSet];
    NSArray *all = [raw componentsSeparatedByString:@"\n"];
    NSData *d = [raw dataUsingEncoding:4];
    uint8_t *ok = calloc(1, all.count);
    double t = now();
    uint64_t n = bloodcast_emoji_known(d.bytes, d.length, ok, all.count);
    printf("known: %llu of %lu asked in %.1f ms\n", n, all.count, now() - t);
    NSMutableArray *no = [NSMutableArray array];
    for (NSUInteger i = 0; i < all.count; i++) if (!ok[i]) [no addObject:all[i]];
    printf("missing %lu: %s\n", no.count, [no componentsJoinedByString:@" "].UTF8String);
    const int side = 76, across = 48; int rows = (int)((all.count + across - 1) / across);
    uint8_t *one = malloc(side * side * 4);
    NSBitmapImageRep *rep = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:NULL pixelsWide:side * across pixelsHigh:side * rows bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bitmapFormat:NSBitmapFormatAlphaNonpremultiplied bytesPerRow:side * across * 4 bitsPerPixel:32];
    int undrawn = 0; double most = 0, sum = 0;
    for (NSUInteger i = 0; i < all.count; i++) {
        double a = now();
        uint64_t got = bloodcast_emoji_draw(all[i], 38, 32, 2, one, side * side * 4);
        double took = now() - a; most = MAX(most, took); sum += took;
        if (got != side) { undrawn++; if (ok[i]) printf("known but not drawn: %s\n", [all[i] UTF8String]); continue; }
        for (int y = 0; y < side; y++) memcpy(rep.bitmapData + ((i / across) * side + y) * side * across * 4 + (i % across) * side * 4, one + y * side * 4, side * 4);
    }
    printf("undrawn %d, %.2f ms each, most %.1f ms\n", undrawn, sum / all.count, most);
    [[rep representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:@"out/sheet.png" atomically:YES];

    // Which pictures reach beyond what CoreText says of them.
    for (int size = 32; size <= 64; size += 32) {
        int c = size * 3; uint8_t *px = calloc(1, c * c * 4);
        CGColorSpaceRef sp = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
        CGContextRef ctx = CGBitmapContextCreate(px, c, c, 8, c * 4, sp, kCGImageAlphaPremultipliedLast);
        CTFontRef f = CTFontCreateWithName(CFSTR("AppleColorEmoji"), size * 0.8, NULL);
        for (NSString *t in all) {
            memset(px, 0, c * c * 4);
            CTLineRef l = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)[[NSAttributedString alloc] initWithString:t attributes:@{(id)kCTFontAttributeName: (__bridge id)f}]);
            CGContextSetTextPosition(ctx, 0, 0);
            CGRect b = CTLineGetImageBounds(l, ctx);
            CGContextSetTextPosition(ctx, size, size); CTLineDraw(l, ctx);
            int x0 = c, x1 = -1, y0 = c, y1 = -1;
            for (int y = 0; y < c; y++) for (int x = 0; x < c; x++) if (px[(y * c + x) * 4 + 3] > 20) { x0 = MIN(x0, x); x1 = MAX(x1, x); y0 = MIN(y0, c - 1 - y); y1 = MAX(y1, c - 1 - y); }
            if (x1 >= 0 && (x0 - size < b.origin.x - 1.5 || x1 + 1 - size > CGRectGetMaxX(b) + 1.5 || y0 - size < b.origin.y - 1.5 || y1 + 1 - size > CGRectGetMaxY(b) + 1.5 || [t isEqual:@"🫡"] || [t isEqual:@"😀"]))
                printf("beyond %d %s says %.1f %.1f %.1f %.1f is %d %d %d %d wide %.1f\n", size, t.UTF8String, b.origin.x, b.origin.y, CGRectGetMaxX(b), CGRectGetMaxY(b), x0 - size, y0 - size, x1 + 1 - size, y1 + 1 - size, CTLineGetTypographicBounds(l, NULL, NULL, NULL));
            CFRelease(l);
        }
    }
    NSImage *strip = [[NSImage alloc] initWithSize:NSMakeSize(600, 200)];
    [strip lockFocus]; [NSColor.whiteColor set]; NSRectFill(NSMakeRect(0, 0, 600, 200));
    [@"🫡 🫡 😀 🤔" drawAtPoint:NSMakePoint(10, 80) withAttributes:@{NSFontAttributeName: [NSFont systemFontOfSize:80]}];
    [@"🫡🫡😀🤔" drawAtPoint:NSMakePoint(10, 10) withAttributes:@{NSFontAttributeName: [NSFont systemFontOfSize:32]}];
    [strip unlockFocus];
    [[NSBitmapImageRep imageRepWithData:strip.TIFFRepresentation] representationUsingType:NSBitmapImageFileTypePNG properties:@{}] ? [[[NSBitmapImageRep imageRepWithData:strip.TIFFRepresentation] representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:@"out/strip.png" atomically:YES] : 0;
} }
