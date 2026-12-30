// Bloodcast's own icons, drawn from the same few SVG shapes as on macOS, at their exact pixel size.
#include "icons.h"
#include <math.h>

static const struct { const char *name, *svg; } glyphs[] = {
#include "../own.inc"
#include "../drawn.inc"
#include "../icons.inc"
};

typedef struct { float x0, y0, x1, y1; } Line;
typedef struct { Line *lines; int count, cap; } Shape;

static void add_line(Shape *s, float x0, float y0, float x1, float y1) {
    MAKE_ROOM(s->lines, s->count, s->cap, 128);
    s->lines[s->count++] = (Line){ x0, y0, x1, y1 };
}

// --- Reading

static float number(const char **at) {
    while (**at == ' ' || **at == ',' || **at == '\n') (*at)++;
    // strtof would take the locale's comma for a point.
    float sign = 1, value = 0, unit = 1;
    if (**at == '-' || **at == '+') sign = *(*at)++ == '-' ? -1.0f : 1.0f;
    for (; **at >= '0' && **at <= '9'; (*at)++) value = value * 10 + (float)(**at - '0');
    if (**at == '.') for ((*at)++; **at >= '0' && **at <= '9'; (*at)++) value += (float)(**at - '0') * (unit *= 0.1f);
    return sign * value;
}

static bool more_numbers(const char *at) {
    while (*at == ' ' || *at == ',' || *at == '\n') at++;
    return *at == '-' || *at == '+' || *at == '.' || (*at >= '0' && *at <= '9');
}

static float value_of(const char *tag, const char *end, const char *name) {
    char key[24];
    snprintf(key, sizeof key, " %s=\"", name);
    const char *at = strstr(tag, key);
    if (!at || at > end) return 0;
    at += strlen(key);
    return number(&at);
}

static void curve(Shape *s, const float p[8]) {
    float x = p[0], y = p[1];
    for (int i = 1; i <= 12; i++) {
        float t = (float)i / 12, u = 1 - t, a = u * u * u, b = 3 * u * u * t, c = 3 * u * t * t, d = t * t * t;
        float nx = a * p[0] + b * p[2] + c * p[4] + d * p[6], ny = a * p[1] + b * p[3] + c * p[5] + d * p[7];
        add_line(s, x, y, nx, ny);
        x = nx, y = ny;
    }
}

static void arc(Shape *s, float cx, float cy, float rx, float ry, float from, float sweep) {
    int steps = (int)ceilf(fabsf(sweep) / 0.13f);
    float x = cx + rx * cosf(from), y = cy + ry * sinf(from);
    for (int i = 1; i <= steps; i++) {
        float a = from + sweep * (float)i / (float)steps, nx = cx + rx * cosf(a), ny = cy + ry * sinf(a);
        add_line(s, x, y, nx, ny);
        x = nx, y = ny;
    }
}

// The arc of a path, whose centre SVG leaves to us. All of ours are round and stand straight.
static void arc_to(Shape *s, float x0, float y0, float r, bool large, bool clockwise, float x1, float y1) {
    float dx = (x0 - x1) / 2, dy = (y0 - y1) / 2, half = dx * dx + dy * dy;
    if (half == 0) return;
    if (r * r < half) r = sqrtf(half);
    float k = sqrtf(fmaxf(0, r * r / half - 1)) * (large == clockwise ? -1.0f : 1.0f);
    float cx = (x0 + x1) / 2 + k * dy, cy = (y0 + y1) / 2 - k * dx;
    float from = atan2f(y0 - cy, x0 - cx), sweep = atan2f(y1 - cy, x1 - cx) - from;
    if (clockwise && sweep < 0) sweep += 2 * (float)M_PI;
    if (!clockwise && sweep > 0) sweep -= 2 * (float)M_PI;
    arc(s, cx, cy, r, r, from, sweep);
}

static void path(Shape *s, const char *d) {
    float x = 0, y = 0, sx = 0, sy = 0;
    char now = 0;
    for (;;) {
        while (*d == ' ' || *d == ',' || *d == '\n') d++;
        if (*d == '"' || !*d) return;
        if (!more_numbers(d)) now = *d++;
        bool from_here = now >= 'a';
        float ox = from_here ? x : 0, oy = from_here ? y : 0;
        switch (now | 32) {
            case 'm':
                sx = x = ox + number(&d), sy = y = oy + number(&d);
                now = from_here ? 'l' : 'L';
                break;
            case 'l': case 'h': case 'v': {
                float nx = (now | 32) == 'v' ? x : ox + number(&d), ny = (now | 32) == 'h' ? y : oy + number(&d);
                add_line(s, x, y, nx, ny);
                x = nx, y = ny;
                break;
            }
            case 'c': {
                float p[8] = { x, y };
                for (int i = 2; i < 8; i++) p[i] = (i & 1 ? oy : ox) + number(&d);
                curve(s, p);
                x = p[6], y = p[7];
                break;
            }
            case 'a': {
                float r = number(&d);
                number(&d), number(&d);
                bool large = number(&d) != 0, clockwise = number(&d) != 0;
                float nx = ox + number(&d), ny = oy + number(&d);
                arc_to(s, x, y, r, large, clockwise, nx, ny);
                x = nx, y = ny;
                break;
            }
            case 'z': add_line(s, x, y, sx, sy), x = sx, y = sy; break;
            default: return;
        }
    }
}

// What is drawn with a pen, or with `fill` as a whole, and the parts that are solid.
typedef struct { Shape shape, solid; float stroke; bool fill; } Glyph;

static bool read_glyph(const char *name, Glyph *g) {
    const char *svg = NULL;
    for (size_t i = 0; i < sizeof glyphs / sizeof *glyphs; i++) if (!strcmp(glyphs[i].name, name)) svg = glyphs[i].svg;
    if (!svg) return false;
    const char *head = strchr(svg, '>');
    g->stroke = value_of(svg, head, "stroke-width");
    const char *none = strstr(svg, "fill=\"none\"");
    g->fill = !none || none > head;
    const char *turned = strstr(svg, "rotate(");
    for (const char *tag = strchr(head, '<'); tag; tag = strchr(tag + 1, '<')) {
        const char *end = strchrnul(tag, '>'), *bare = strstr(tag, "stroke=\"none\"");
        Shape *s = bare && bare < end ? &g->solid : &g->shape;
        if (!strncmp(tag, "<path", 5)) {
            const char *d = strstr(tag, " d=\"");
            if (d) path(s, d + 4);
        } else if (!strncmp(tag, "<line", 5)) {
            add_line(s, value_of(tag, end, "x1"), value_of(tag, end, "y1"), value_of(tag, end, "x2"), value_of(tag, end, "y2"));
        } else if (!strncmp(tag, "<circle", 7) || !strncmp(tag, "<ellipse", 8)) {
            float r = value_of(tag, end, "r"), rx = r > 0 ? r : value_of(tag, end, "rx"), ry = r > 0 ? r : value_of(tag, end, "ry");
            arc(s, value_of(tag, end, "cx"), value_of(tag, end, "cy"), rx, ry, 0, 2 * (float)M_PI);
        } else if (!strncmp(tag, "<rect", 5)) {
            float x = value_of(tag, end, "x"), y = value_of(tag, end, "y"), w = value_of(tag, end, "width"), h = value_of(tag, end, "height"), r = value_of(tag, end, "rx");
            float corner[4][2] = { { x + w - r, y + h - r }, { x + r, y + h - r }, { x + r, y + r }, { x + w - r, y + r } };
            for (int i = 0; i < 4; i++) {
                if (r > 0) arc(s, corner[i][0], corner[i][1], r, r, (float)i * (float)M_PI_2, (float)M_PI_2);
                float a = (float)(i + 1) * (float)M_PI_2, *b = corner[(i + 1) % 4];
                add_line(s, corner[i][0] + r * cosf(a), corner[i][1] + r * sinf(a), b[0] + r * cosf(a), b[1] + r * sinf(a));
            }
        }
    }
    if (turned) {
        const char *at = turned + 7;
        Shape *s = &g->shape;
        float a = number(&at) * (float)M_PI / 180, cx = number(&at), cy = number(&at), c = cosf(a), n = sinf(a);
        for (int i = 0; i < s->count; i++) {
            Line l = s->lines[i];
            s->lines[i] = (Line){ cx + (l.x0 - cx) * c - (l.y0 - cy) * n, cy + (l.x0 - cx) * n + (l.y0 - cy) * c, cx + (l.x1 - cx) * c - (l.y1 - cy) * n, cy + (l.x1 - cx) * n + (l.y1 - cy) * c };
        }
    }
    return true;
}

// --- Drawing

static float distance2(Line l, float x, float y) {
    float dx = l.x1 - l.x0, dy = l.y1 - l.y0, len = dx * dx + dy * dy;
    float t = len > 0 ? fminf(1, fmaxf(0, ((x - l.x0) * dx + (y - l.y0) * dy) / len)) : 0;
    float ex = l.x0 + t * dx - x, ey = l.y0 + t * dy - y;
    return ex * ex + ey * ey;
}

// Adds how much of each pixel a shape covers, drawn with a pen of radius `r`. `near` has room for side * side.
static void cover_with(const Shape *s, float r, bool fill, float by, float ox, float oy, size_t side, float *near, uint8_t *out) {
    float reach = r + 1.5f;
    for (size_t i = 0; i < side * side; i++) near[i] = 1e6f;
    for (int i = 0; i < s->count; i++) {
        Line l = s->lines[i];
        l = (Line){ l.x0 * by + ox, l.y0 * by + oy, l.x1 * by + ox, l.y1 * by + oy };
        int left = (int)floorf(fminf(l.x0, l.x1) - reach), right = (int)ceilf(fmaxf(l.x0, l.x1) + reach);
        int top = (int)floorf(fminf(l.y0, l.y1) - reach), bottom = (int)ceilf(fmaxf(l.y0, l.y1) + reach);
        for (int y = top < 0 ? 0 : top; y < bottom && y < (int)side; y++) {
            for (int x = left < 0 ? 0 : left; x < right && x < (int)side; x++) {
                float *d = &near[(size_t)y * side + (size_t)x];
                *d = fminf(*d, distance2(l, (float)x + 0.5f, (float)y + 0.5f));
            }
        }
    }
    for (size_t y = 0; y < side; y++) {
        for (size_t x = 0; x < side; x++) {
            size_t i = y * side + x;
            float d = sqrtf(near[i]);
            if (fill) {
                int turns = 0;
                float px = (float)x + 0.5f, py = (float)y + 0.5f;
                for (int k = 0; k < s->count; k++) {
                    Line l = s->lines[k];
                    float y0 = l.y0 * by + oy, y1 = l.y1 * by + oy;
                    if ((y0 <= py) == (y1 <= py)) continue;
                    float at = l.x0 * by + ox + (py - y0) / (y1 - y0) * (l.x1 - l.x0) * by;
                    if (at > px) turns += y1 > y0 ? 1 : -1;
                }
                if (turns) d = -d;
            }
            uint8_t much = (uint8_t)lroundf(255 * fminf(1, fmaxf(0, r + 0.5f - d)));
            if (much > out[i]) out[i] = much;
        }
    }
}

static void cover(const Glyph *g, float by, float ox, float oy, size_t side, float *near, uint8_t *out) {
    memset(out, 0, side * side);
    cover_with(&g->shape, g->stroke * by / 2, g->fill, by, ox, oy, side, near, out);
    if (g->solid.count) cover_with(&g->solid, 0, true, by, ox, oy, side, near, out);
}

static float linear(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }

bool bloodcast_glyph(const char *name, float pt, float scale, uint32_t ink, size_t side, uint8_t *out) {
    Glyph g = {};
    if (!read_glyph(name, &g)) return false;
    float size = roundf(pt * scale), by = size / 16, room = floorf(((float)side - size) / 2);
    float *near = malloc(side * side * sizeof *near);
    uint8_t *mask = malloc(side * side), *best = malloc(side * side);
    if (!near || !mask || !best) abort();
    // Of sixteen places around the centre, the one with the crispest edges.
    uint64_t best_score = 0;
    for (int step = 0; step < 16; step++) {
        cover(&g, by, room + (float)(step % 4) * 0.25f, room + (float)(step / 4) * 0.25f, side, near, mask);
        uint64_t score = 1;
        for (size_t i = 0; i < side * side; i++) score += (uint64_t)mask[i] * mask[i];
        if (score <= best_score) continue;
        best_score = score;
        uint8_t *was = best;
        best = mask;
        mask = was;
    }
    // Blood blends in linear light, where a half-covered pixel comes out too bright on a dark panel. Bend the
    // coverage so that it lands where ordinary blending would put it.
    float light = (0.2126f * (float)(ink >> 16 & 255) + 0.7152f * (float)(ink >> 8 & 255) + 0.0722f * (float)(ink & 255)) / 255;
    float back = 0.2f, dark = linear(back), span = linear(light) - dark;
    for (size_t i = 0; i < side * side; i++) {
        float a = (float)best[i] / 255;
        if (span > 0.02f) a = (linear(back + a * (light - back)) - dark) / span;
        out[i * 4] = (uint8_t)(ink >> 16), out[i * 4 + 1] = (uint8_t)(ink >> 8), out[i * 4 + 2] = (uint8_t)ink, out[i * 4 + 3] = (uint8_t)lroundf(a * 255);
    }
    free(near), free(mask), free(best), free(g.shape.lines), free(g.solid.lines);
    return true;
}
