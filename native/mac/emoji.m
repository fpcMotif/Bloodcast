// Emoji for the palette's grid: drawing one, and telling which ones this macOS has.
#import <AppKit/AppKit.h>
#import <CoreText/CoreText.h>
#include "shared.h"

static CTFontRef emoji_font(CGFloat pt) CF_RETURNS_RETAINED {
    return CTFontCreateWithName(CFSTR("AppleColorEmoji"), pt, NULL);
}

// `text` in `font`, or NULL when macOS would take another font for some of it.
static CTLineRef emoji_line(NSString *text, CTFontRef font) CF_RETURNS_RETAINED {
    NSAttributedString *styled = [[NSAttributedString alloc] initWithString:text attributes:@{(id)kCTFontAttributeName: (__bridge id)font}];
    CTLineRef line = CTLineCreateWithAttributedString((__bridge CFAttributedStringRef)styled);
    if (!line) return NULL;
    NSArray *runs = (__bridge NSArray *)CTLineGetGlyphRuns(line);
    BOOL own = runs.count > 0;
    for (id run in runs) {
        CTFontRef used = (__bridge CTFontRef)((__bridge NSDictionary *)CTRunGetAttributes((__bridge CTRunRef)run))[(id)kCTFontAttributeName];
        if (!used || !(CTFontGetSymbolicTraits(used) & kCTFontTraitColorGlyphs)) own = NO;
    }
    if (own) return line;
    CFRelease(line);
    return NULL;
}

// How wide one emoji is. One that macOS doesn't have as a whole comes out as its parts, side by side.
static double emoji_width(CTFontRef font) {
    CTLineRef line = emoji_line(@"😀", font);
    if (!line) return 0;
    double width = CTLineGetTypographicBounds(line, NULL, NULL, NULL);
    CFRelease(line);
    return width;
}

// `lines` is a text on each line, and `out` gets 1 for each that is one picture here and 0 for the others. Returns
// how many there are.
uint64_t bloodcast_emoji_known(const uint8_t *lines, size_t len, uint8_t *out, size_t cap) {
    @autoreleasepool {
        CTFontRef font = emoji_font(32);
        double most = emoji_width(font) * 1.3;
        size_t at = 0;
        for (NSString *text in [bloodcast_text_of(lines, len) componentsSeparatedByString:@"\n"]) {
            if (at == cap) break;
            CTLineRef line = emoji_line(text, font);
            out[at++] = line && CTLineGetTypographicBounds(line, NULL, NULL, NULL) <= most;
            if (line) CFRelease(line);
        }
        CFRelease(font);
        return at;
    }
}

// Draws the emoji `text`, `pt` points large, in the middle of a square of `box` points at `scale`, as RGBA with
// straight alpha. Returns the square's side in pixels, or 0 when there is no such emoji.
uint64_t bloodcast_emoji_draw(NSString *text, float box, float pt, float scale, uint8_t *out, size_t cap) {
    size_t side = (size_t)lroundf(box * scale);
    if (side == 0 || side * side * 4 > cap) return 0;
    memset(out, 0, side * side * 4);
    CGColorSpaceRef space = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(out, side, side, 8, side * 4, space, (uint32_t)kCGImageAlphaPremultipliedLast);
    CGColorSpaceRelease(space);
    if (!ctx) return 0;
    CGContextSetInterpolationQuality(ctx, kCGInterpolationHigh);
    double large = pt * scale;
    BOOL drawn = NO;
    // The font's own size is not that of its pictures, so the first round only measures.
    CTFontRef font = emoji_font(large);
    CTLineRef line = emoji_line(text, font);
    CGRect seen = line ? CTLineGetImageBounds(line, ctx) : CGRectNull;
    if (line && !CGRectIsEmpty(seen)) {
        CTFontRef fitted = emoji_font(large * large / MAX(seen.size.width, seen.size.height));
        CTLineRef other = emoji_line(text, fitted);
        CGContextSetTextPosition(ctx, 0, 0);
        seen = other ? CTLineGetImageBounds(other, ctx) : CGRectNull;
        if (other && !CGRectIsEmpty(seen)) {
            CGContextSetTextPosition(ctx, round((side - seen.size.width) / 2 - seen.origin.x), round((side - seen.size.height) / 2 - seen.origin.y));
            CTLineDraw(other, ctx);
            drawn = YES;
        }
        if (other) CFRelease(other);
        CFRelease(fitted);
    }
    if (line) CFRelease(line);
    CFRelease(font);
    CGContextRelease(ctx);
    if (!drawn) return 0;
    for (size_t i = 0; i < side * side; i++) {
        uint8_t *p = out + i * 4;
        if (p[3] > 0 && p[3] < 255) for (int k = 0; k < 3; k++) p[k] = (uint8_t)MIN(255, (p[k] * 255 + p[3] / 2) / p[3]);
    }
    return side;
}
