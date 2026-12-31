/* map_text_core.c - outlined text on the map, each pixel once (map_text_core.h). */
#include "map_text_core.h"

#include <stdbool.h>

#define S_MAX 16                         /* the largest size: 32 bytes a row */

static inline unsigned swapped(unsigned v) { return (v >> 8 | v << 8) & 0xFFFF; }

typedef struct { unsigned r, g, b; } px_t;
static inline px_t split(uint16_t c)
{
    const unsigned v = swapped(c);
    return (px_t){ v >> 11, v >> 5 & 63, v & 31 };
}
static inline uint16_t joined(px_t c) { return (uint16_t)swapped(c.r << 11 | c.g << 5 | c.b); }

/* c laid over v, a of 15: shell_text_to's own sum, rounding down. */
static inline px_t laid(px_t v, px_t c, unsigned a)
{
    const unsigned k = 15 - a;
    return (px_t){ (v.r * k + c.r * a) / 15, (v.g * k + c.g * a) / 15, (v.b * k + c.b * a) / 15 };
}

/* A pixel of the outlined text. p, q, r: the text's alphas (0 to 15) in the columns left of it, at it and
 * right of it, each the row above << 8, its own << 4, the row below. The eight round it lay the outline over
 * what is there one after another, in the order the eight draws came (each rounds down, so the order
 * shows), then its own the text's colour: ink[its alpha] where one of them has covered it whole. */
static inline uint16_t over(uint16_t was, unsigned p, unsigned q, unsigned r, const uint16_t *ink, px_t edge, px_t fg)
{
    const unsigned own = q >> 4 & 15;
    if (own == 15) return ink[15];
    uint32_t n = (r & 15) | (q & 15) << 4 | (p & 15) << 8 | (r & 0xF0) << 8 | (p & 0xF0) << 12 | (r & 0xF00) << 12 |
                 (uint32_t)(q & 0xF00) << 16 | (uint32_t)(p & 0xF00) << 20;
    if (n & n >> 1 & n >> 2 & n >> 3 & 0x11111111u) return ink[own];   /* one of them 15: the outline's, whatever the rest */
    px_t v = split(was);
    for (; n; n >>= 4) {
        n >>= __builtin_ctz(n) & 28;              /* the next that is any */
        v = laid(v, edge, n & 15);
    }
    if (own) v = laid(v, fg, own);
    return joined(v);
}

void map_text(uint16_t *buf, int stride, int w, int h, int x0, int y0, const char *t, const uint8_t *glyphs, int s,
              uint16_t fg, uint16_t edge)
{
    static const uint8_t none[2 * S_MAX];
    if (s < 1 || s > S_MAX) return;
    const int rows = 5 * s + 1, rb = 2 * s;       /* a cell: 4s x rows, two pixels a byte */
    const px_t f = split(fg), e = split(edge);
    uint16_t ink[16];                             /* the text's colour over the outline's, at each alpha */
    for (unsigned a = 0; a < 16; ++a) ink[a] = joined(laid(e, f, a));
    for (int y = -1; y <= rows; ++y) {
        if (y0 + y < 0 || y0 + y >= h) continue;
        uint16_t *line = buf + (y0 + y) * stride;
        unsigned p = 0, q = 0;                    /* the columns left of x and at it */
        int x = x0 - 1;
        for (const char *c = t;; ++c) {
            const bool end = !*c;
            const uint8_t *a = none, *b = none, *d = none;   /* this cell's rows: above, its own, below */
            if (!end && *c != ' ') {
                const unsigned char u = (unsigned char)*c;
                const uint8_t *g = glyphs + (u >= 32 && u <= 126 ? u - 32 : '?' - 32) * (rb * rows);
                if (y >= 1) a = g + (y - 1) * rb;
                if (y >= 0 && y < rows) b = g + y * rb;
                if (y + 1 < rows) d = g + (y + 1) * rb;
            }
            unsigned any = p | q;
            for (int i = 0; i < rb; ++i) any |= a[i] | b[i] | d[i];
            if (!any) {                           /* nothing in this cell's three rows, nor just left of it */
                if (end) break;
                x += 2 * rb;
                continue;
            }
            for (int i = 0; i < (end ? 1 : rb); ++i)   /* past the last cell: its right edge and the outline's */
                for (int k = 0; k < 2; ++k) {
                    const int sh = k ? 0 : 4;
                    const unsigned r = (a[i] >> sh & 15u) << 8 | (b[i] >> sh & 15u) << 4 | (d[i] >> sh & 15u);
                    if ((p | q | r) && x >= 0 && x < w) line[x] = over(line[x], p, q, r, ink, e, f);
                    p = q;
                    q = r;
                    ++x;
                }
            if (end) break;
        }
    }
}
