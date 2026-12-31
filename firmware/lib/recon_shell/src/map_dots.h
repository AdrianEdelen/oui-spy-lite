#pragma once
/* map_dots.h - the MAP's wardriven devices as dots, a frame's worth (app_dash.cpp).
 *
 * Each device was a disc of r + 1 in black and then one of r in the title colour, oldest first,
 * 13 to 81 pixels each (app_dash's disc(): a row's half-width is sqrt(r^2 - j^2 + 1/2)). Zoomed out
 * over a session of 20,000 most of them sit on one another: 300 ms a frame. Every dot's title disc
 * lies inside its black one, so each pixel ends as the newest dot over it left it. Painted newest
 * first, a pixel only where no newer dot has been (a bit a pixel), it gets that same colour and is
 * written once. A dot whose middle a newer one has had as its own is under it, all of it: one bit
 * tells. One wholly over the window (nearly all) is two words a row against the mask, and only what
 * is left of it is written.
 *
 * Plain C++, nothing from Arduino: test/host/map_dots_test.cpp checks it against the discs. */
#include <math.h>
#include <stdint.h>
#include <string.h>

#define MAP_DOTS_RMAX 4

typedef struct {
    int r;                     /* the title disc's radius (the black one's is r + 1), at most MAP_DOTS_RMAX */
    int8_t hb[2 * MAP_DOTS_RMAX + 3], ht[2 * MAP_DOTS_RMAX + 3];
                               /* each row's half-width, black and title (-1: none), from -r-1 to r+1 */
    uint16_t bb[2 * MAP_DOTS_RMAX + 3], bt[2 * MAP_DOTS_RMAX + 3];
                               /* the same rows as bits, the disc's left edge bit 0 */
} map_dots_t;

/* The window the dots go in: ww x wh pixels at wx, wy of a canvas stride pixels wide, and its masks
 * (each wh rows of map_dots_words(ww) words, cleared each frame): the pixels painted, and the
 * middles of the dots painted. */
typedef struct {
    uint16_t *px;
    int stride, wx, wy, ww, wh;
    uint32_t *mask, *mids;
    uint16_t title, black;
} map_dots_win_t;

static inline void map_dots_setup(map_dots_t *d, int r)
{
    const int R = r + 1;
    d->r = r;
    for (int j = -R; j <= R; ++j) {
        const int hb = (int)sqrtf((float)(R * R - j * j) + 0.5f);
        const int ht = j < -r || j > r ? -1 : (int)sqrtf((float)(r * r - j * j) + 0.5f);
        d->hb[j + R] = (int8_t)hb;
        d->ht[j + R] = (int8_t)ht;
        d->bb[j + R] = (uint16_t)(((1u << (2 * hb + 1)) - 1) << (R - hb));
        d->bt[j + R] = ht < 0 ? 0 : (uint16_t)(((1u << (2 * ht + 1)) - 1) << (R - ht));
    }
}

static inline int map_dots_words(int ww) { return (ww + 31) / 32; }

/* One dot at x, y (canvas pixels), newest first. */
static inline void map_dots_paint(const map_dots_t *d, const map_dots_win_t *w, int x, int y)
{
    const int R = d->r + 1, nw = map_dots_words(w->ww);
    const int cx = x - w->wx, cy = y - w->wy;             /* its middle in the window */
    const bool mid = cx >= 0 && cx < w->ww && cy >= 0 && cy < w->wh;
    if (mid) {
        uint32_t *const m = w->mids + cy * nw + (cx >> 5);
        const uint32_t bit = 1u << (cx & 31);
        if (*m & bit) return;                             /* a newer one right on top of it */
        *m |= bit;
    }
    if (cx >= R && cx + R < w->ww && cy >= R && cy + R < w->wh) {   /* all of it in the window */
        const int x0 = cx - R, sh = x0 & 31;
        uint32_t *m = w->mask + (cy - R) * nw + (x0 >> 5);
        uint16_t *row = w->px + (y - R) * w->stride + (x - R);
        const bool two = sh + 2 * R + 1 > 32;             /* across two words of the mask */
        for (int j = 0; j <= 2 * R; ++j, m += nw, row += w->stride) {
            uint32_t had = m[0] >> sh;
            if (two) had |= m[1] << (32 - sh);
            uint32_t left = d->bb[j] & ~had;              /* what no newer dot has of this row */
            if (!left) continue;
            m[0] |= left << sh;
            if (two) m[1] |= left >> (32 - sh);
            const uint32_t t = d->bt[j];
            do {
                const int b = __builtin_ctz(left);
                row[b] = (t >> b) & 1 ? w->title : w->black;
                left &= left - 1;
            } while (left);
        }
        return;
    }
    for (int j = -R; j <= R; ++j) {                       /* over an edge: a pixel at a time, clipped */
        const int yy = y + j;
        if (yy < w->wy || yy >= w->wy + w->wh) continue;
        const int hb = d->hb[j + R], ht = d->ht[j + R];
        const int xa = x - hb > w->wx ? x - hb : w->wx, xb = x + hb < w->wx + w->ww - 1 ? x + hb : w->wx + w->ww - 1;
        uint32_t *m = w->mask + (yy - w->wy) * nw;
        uint16_t *row = w->px + yy * w->stride;
        for (int xx = xa; xx <= xb; ++xx) {
            const int b = xx - w->wx;
            const uint32_t bit = 1u << (b & 31);
            if (m[b >> 5] & bit) continue;
            m[b >> 5] |= bit;
            row[xx] = (xx - x <= ht && x - xx <= ht) ? w->title : w->black;
        }
    }
}
