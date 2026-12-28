// Emoji for the palette's grid, drawn by the text engine: one in the middle of its tile, and which ones the fonts
// here have.
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "gpu.h"

// Whether `text` is one character that is ordinary text, and not a picture.
static bool is_symbol(const uint8_t *text, size_t len) {
    size_t letters = 0;
    for (size_t i = 0; i < len; i++) if ((text[i] & 0xC0) != 0x80) letters++;
    return letters == 1 && text[0] < 0xF0;
}

// `lines` is a text on each line, and `out` gets 1 for each that can be drawn here and 0 for the others. Returns how
// many there are.
uint64_t bloodcast_emoji_known(const uint8_t *lines, size_t len, uint8_t *out, size_t cap) {
    size_t n = 0;
    for (size_t at = 0; at < len && n < cap; n++) {
        const uint8_t *end = memchr(lines + at, '\n', len - at);
        size_t size = end ? (size_t)(end - lines) - at : len - at;
        out[n] = is_symbol(lines + at, size) ? bloodcast_text_has(lines + at, (uint32_t)size) : bloodcast_text_emoji(lines + at, (uint32_t)size, 32, NULL);
        at += size + 1;
    }
    return n;
}

// Draws the emoji `text`, `pt` points large, in the middle of a square of `box` points at `scale`, as RGBA with
// straight alpha. Returns the square's side in pixels, or 0 when there is no such emoji.
uint64_t bloodcast_emoji_draw(const uint8_t *text, size_t len, float box, float pt, float scale, uint8_t *out, size_t cap) {
    size_t side = (size_t)lroundf(box * scale), px = (size_t)lroundf(pt * scale);
    if (px == 0 || side < px || side * side * 4 > cap) return 0;
    uint8_t *drawn = malloc(px * px * 4);
    if (!drawn || !bloodcast_text_emoji(text, (uint32_t)len, (uint32_t)px, drawn)) {
        free(drawn);
        return 0;
    }
    memset(out, 0, side * side * 4);
    size_t edge = (side - px) / 2;
    for (size_t y = 0; y < px; y++) memcpy(out + ((y + edge) * side + edge) * 4, drawn + y * px * 4, px * 4);
    free(drawn);
    return side;
}
