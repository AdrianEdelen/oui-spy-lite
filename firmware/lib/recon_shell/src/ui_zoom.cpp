/**
 * ui_zoom.cpp - zoom a list with the buttons (ui_zoom.h).
 */
#include "ui_zoom.h"

#include <math.h>

/* The pinch going on: one at a time, whichever list it is on. */
static struct {
    bool on;                          /* two fingers seen, a mark taken */
    uint32_t gen;                     /* the fingers the mark was taken with (shell_fingers) */
    const ui_zoom_t *z;               /* the list it was taken on */
    int d0;                           /* the fingers' distance at the mark (the last step, or the start) */
} s_g;

static int s_req;                     /* a held button's step, for this tick */

void ui_zoom_request(int dir) { s_req = dir > 0 ? 1 : dir < 0 ? -1 : 0; }
void ui_zoom_clear(void) { s_req = 0; }

int ui_zoom_take(void)
{
    int d = s_req;
    s_req = 0;
    return d;
}

int ui_zoom_poll(ui_zoom_t *z, int *ay)
{
    if (s_req && z) {                                /* a held button: one step, the first row stays first */
        int lv = z->level + s_req;
        s_req = 0;
        if (lv < 0) lv = UZ_LEVELS - 1; // USR2 cycles back to the largest size
        if (lv >= UZ_LEVELS) return UZ_NONE;
        z->level = (int8_t)lv;
        if (ay) *ay = 0;
        shell_beep(lv > 0 ? 1500 + 300 * lv : 1200, 12);
        return UZ_STEP;
    }
    int x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    uint32_t gen = 0;
    bool multi = false;
    int f = shell_fingers(&x1, &y1, &x2, &y2, &gen, &multi);
    if (!f) {                                       /* nothing on the glass */
        s_g.on = false;
        return UZ_NONE;
    }
    if (!multi) return UZ_NONE;                     /* one finger all along: the list's own */
    if (ay) *ay = f == 2 ? (y1 + y2) / 2 : y1;
    if (f != 2 || !z) {                             /* one of the two lifted, or nothing to zoom */
        s_g.on = false;
        return UZ_PINCH;
    }
    float fx = (float)(x2 - x1), fy = (float)(y2 - y1);
    int d = (int)lroundf(sqrtf(fx * fx + fy * fy));
    /* a finger landed or lifted (the controller's first point can be the
     * other finger then), or another list: the mark is taken again here */
    if (!s_g.on || gen != s_g.gen || z != s_g.z) {
        s_g.on = true;
        s_g.gen = gen;
        s_g.z = z;
        s_g.d0 = d;
        return UZ_PINCH;
    }
    if (!UZ_PINCH_STEPS) return UZ_PINCH;           /* two fingers: no scroll, no swipe, no step */
    int lv = z->level;
    if (d - s_g.d0 >= UZ_STEP_PX && lv < UZ_LEVELS - 1) {
        lv++;
    } else if (s_g.d0 - d >= UZ_STEP_PX && lv > 0) {
        lv--;
    } else {
        /* at an end, fingers going further: the mark goes with them */
        if ((lv == UZ_LEVELS - 1 && d > s_g.d0) || (lv == 0 && d < s_g.d0)) s_g.d0 = d;
        return UZ_PINCH;
    }
    s_g.d0 = d;
    z->level = (int8_t)lv;
    shell_beep(lv > 0 ? 1500 + 300 * lv : 1200, 12);
    return UZ_STEP;
}

uz_rows_t uz_rows(const ui_zoom_t *z, int s0, int row_h0, int lines, int list_h, bool fill)
{
    int lv = z ? z->level : 0;
    if (lv < 0) lv = 0;
    if (lv > UZ_LEVELS - 1) lv = UZ_LEVELS - 1;
    uz_rows_t m;
    m.level = lv;
    m.s = s0 + lv;
    m.pitch = 5 * lv + 2 * lv;                      /* a size step: 5 px more of each line, 2 more between lines */
    m.row_h = row_h0 + lines * 5 * lv + (lines - 1) * 2 * lv;
    m.rows = list_h / m.row_h;
    if (m.rows < 1) m.rows = 1;
    m.pad = 0;
    if (fill) {
        int h = list_h / m.rows;
        if (h > m.row_h) {
            m.pad = (h - m.row_h) / 2;
            m.row_h = h;
        }
    }
    return m;
}

int uz_top(int top, int ay, int list_y, int h0, int h1, int rows1, int n)
{
    if (top <= 0 || n <= 0) return 0;               /* at the top it streams: it stays there */
    int off = ay - list_y;
    if (off < 0) off = 0;
    int anchor = top + off / h0;                    /* the row under the fingers */
    if (anchor > n - 1) anchor = n - 1;
    int k = off / h1;                               /* where it goes: under them again ... */
    if (k > rows1 - 1) k = rows1 - 1;               /* ... or the last whole row */
    int t = anchor - k;
    int maxTop = n - rows1 > 0 ? n - rows1 : 0;
    if (t > maxTop) t = maxTop;
    if (t < 0) t = 0;
    return t;
}

int uz_page_top(int top, int ay, int list_y, int h0, int rows0, int rows1, int n)
{
    if (n <= 0) return 0;
    int k = (ay - list_y) / h0;
    if (k < 0) k = 0;
    if (k > rows0 - 1) k = rows0 - 1;
    int anchor = top + k;
    if (anchor > n - 1) anchor = n - 1;
    return anchor / rows1 * rows1;
}
