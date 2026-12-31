#pragma once
/* lcd_rows.h - what of a canvas has to go to the panel: the rows that differ from what it shows,
 * gathered into bands, each as wide as what changed in it (shell.cpp's shell_lcd_blit_changed: the
 * MAP while it moves, where the header, the strip and the bar stay as they are).
 *
 * Plain C++, nothing from Arduino: test/host/lcd_rows_test.cpp sends the bands onto a copy and checks
 * it is the canvas, and that nothing else went. */
#include <stddef.h>
#include <stdint.h>

/* Rows that did not change, at most, between two that did, sent along in one band: a write's
 * commands (0.14 ms) cost more than those rows' pixels. */
#define LCD_ROWS_GAP 4

/* px, stride: the canvas, w x h pixels; was, was_stride: what the panel shows. send(x, y, w, h) for
 * each band, in the rectangle's own coordinates. A row is compared a word at a time from each end:
 * the first and the last pixel that differ bound what goes out of it. */
template <class Send>
static inline void lcd_rows_changed(const uint16_t *px, int stride, const uint16_t *was, int was_stride, int w, int h,
                                    Send send)
{
    int band = -1, last = -1, lo = w, hi = -1;
    auto out = [&]() {
        send(lo, band, hi - lo + 1, last - band + 1);
        band = -1;
        lo = w;
        hi = -1;
    };
    for (int r = 0; r < h; ++r) {
        const uint16_t *a = px + (ptrdiff_t)r * stride, *b = was + (ptrdiff_t)r * was_stride;
        int l = 0, e = w - 1;
        if (!(((uintptr_t)a | (uintptr_t)b) & 3)) {       /* both on a word: two pixels a compare */
            const uint32_t *a4 = (const uint32_t *)a, *b4 = (const uint32_t *)b;
            const int n4 = w / 2;
            while (l < n4 && a4[l] == b4[l]) ++l;
            l *= 2;
        }
        while (l < w && a[l] == b[l]) ++l;
        if (l == w) {                                     /* as the panel has it */
            if (band >= 0 && r - last > LCD_ROWS_GAP) out();
            continue;
        }
        while (e > l && a[e] == b[e]) --e;
        if (band < 0) band = r;
        last = r;
        if (l < lo) lo = l;
        if (e > hi) hi = e;
    }
    if (band >= 0) out();
}
