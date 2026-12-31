#pragma once
/**
 * mono_core.h - text for the small screens on the Recon's Grove port (M5Stack's Unit OLED, Mini OLED,
 * LCD): a few lines, each as large as fits, drawn in the 3x5 font (font3x5.h) as blocks, nothing
 * cut. The C5 (sky-spy-c5/src/grove.cpp) draws what the Recon gives it ("CO2|612 PPM": lines split at
 * '|') into a one-bit picture in the controllers' own layout (mono_t: pages of 8 rows, a byte a column,
 * bit 0 the top row), or hands each block to a colour screen as a filled rectangle. In plain C so the
 * host tests read the pictures back (test/host/grove_bus_test.cpp).
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "font3x5.h"

#define MONO_LINES   3       /* lines at most */
#define MONO_LINE    40      /* characters in a line at most */
#define MONO_SCALE   8       /* a glyph's pixel as at most 8 x 8 */

/* A block of the text: x, y, w, h in the screen's pixels. */
typedef void (*mono_rect_fn)(void *ctx, int x, int y, int w, int h);

/* The text in lines (split at '|', at most MONO_LINES, each at most MONO_LINE characters: the rest of a
 * longer one goes on to the next line, never dropped while lines are left). Returns how many. */
static inline int mono_split(const char *t, char out[MONO_LINES][MONO_LINE + 1])
{
    int n = 0, k = 0;
    memset(out, 0, MONO_LINES * (MONO_LINE + 1));
    for (const char *p = t; *p && n < MONO_LINES; p++) {
        if (*p == '|') {
            n++;
            k = 0;
            continue;
        }
        if (k == MONO_LINE) {
            if (++n == MONO_LINES) break;
            k = 0;
        }
        out[n][k++] = *p;
    }
    if (n < MONO_LINES && (k || n)) n++;
    while (n > 0 && !out[n - 1][0]) n--;      /* no empty lines at the end */
    return n;
}

/* A line of c characters at scale s: 4 s a character, the last one's gap left off. */
static inline int mono_width(int c, int s) { return c ? c * 4 * s - s : 0; }

/* Each line's scale: as large as its width allows (MONO_SCALE at most, 1 at least), then the largest made
 * smaller until every line fits the height, with a gap under each line but the last of twice the larger
 * scale of the two it parts. The total height. */
static inline int mono_scales(char l[MONO_LINES][MONO_LINE + 1], int n, int w, int h, int s[MONO_LINES])
{
    for (int i = 0; i < n; i++) {
        int c = (int)strlen(l[i]), k = MONO_SCALE;
        while (k > 1 && mono_width(c, k) > w) k--;
        s[i] = k;
    }
    for (;;) {
        int tot = 0, big = 0;
        for (int i = 0; i < n; i++) {
            tot += 5 * s[i] + (i + 1 < n ? 2 * (s[i] > s[i + 1] ? s[i] : s[i + 1]) : 0);
            if (s[i] > s[big]) big = i;
        }
        if (tot <= h || s[big] == 1) return tot;
        s[big]--;
    }
}

/* The text, each line centred across, the lines together centred up and down: every lit pixel of the font
 * a block at its scale, a row's lit pixels side by side one block. */
static inline void mono_draw(const char *text, int w, int h, mono_rect_fn rect, void *ctx)
{
    char l[MONO_LINES][MONO_LINE + 1];
    int s[MONO_LINES];
    int n = mono_split(text, l);
    if (!n) return;
    int tot = mono_scales(l, n, w, h, s);
    int y = tot < h ? (h - tot) / 2 : 0;
    for (int i = 0; i < n; i++) {
        int c = (int)strlen(l[i]), k = s[i];
        int x = (w - mono_width(c, k)) / 2;
        if (x < 0) x = 0;
        for (int j = 0; j < c; j++, x += 4 * k) {
            uint16_t g = font3x5_glyph(l[i][j]);
            for (int r = 0; r < 5; r++) {
                int bits = (g >> (12 - 3 * r)) & 7;
                for (int col = 0; col < 3;) {
                    if (!(bits & (4 >> col))) {
                        col++;
                        continue;
                    }
                    int run = 1;
                    while (col + run < 3 && (bits & (4 >> (col + run)))) run++;
                    int bx = x + col * k, by = y + r * k;
                    if (bx < w && by < h) rect(ctx, bx, by, run * k, k);
                    col += run;
                }
            }
        }
        y += 5 * k + (i + 1 < n ? 2 * (k > s[i + 1] ? k : s[i + 1]) : 0);
    }
}

/* A one-bit picture in the OLED controllers' layout: w x h, pages of 8 rows, a byte a column. */
typedef struct {
    uint8_t *fb;        /* w * ((h + 7) / 8) bytes */
    int w, h;
} mono_t;

static inline void mono_fill(void *ctx, int x, int y, int w, int h)
{
    mono_t *m = (mono_t *)ctx;
    for (int yy = y; yy < y + h && yy < m->h; yy++)
        for (int xx = x; xx < x + w && xx < m->w; xx++) m->fb[(yy >> 3) * m->w + xx] |= (uint8_t)(1u << (yy & 7));
}

static inline void mono_render(mono_t *m, const char *text)
{
    memset(m->fb, 0, (size_t)(m->w * ((m->h + 7) / 8)));
    mono_draw(text, m->w, m->h, mono_fill, m);
}

static inline bool mono_px(const mono_t *m, int x, int y) { return (m->fb[(y >> 3) * m->w + x] >> (y & 7)) & 1; }
