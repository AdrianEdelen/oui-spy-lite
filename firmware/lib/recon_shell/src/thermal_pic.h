#pragma once
/* A thermal camera's frame (a byte a pixel, coldest 0 .. hottest 255) onto the screen's canvas, larger,
 * smoothed (bilinear, as M5Stack's SmoothDraw) or blocky, each byte's colour from a table: the SENSORS
 * screen's picture (app_sensors.cpp), here on its own so the host tests can hold it to its result and
 * its speed (test/host/thermal_pic_test.cpp).
 *
 * Its speed is the screen's: every frame of a 32-a-second camera is drawn with it. Where each screen pixel
 * falls among the camera's is worked out only when the sizes change; each camera row is mixed across
 * once, into one of two rows kept; the screen rows between two camera rows only mix those two. Two
 * multiplies a pixel, the camera's bytes read once a row: about half the time of mixing all four of a
 * pixel's neighbours for each (part 1's), for the same pixels. */
#include <stdbool.h>
#include <stdint.h>

#define THERMAL_PIC_MAXW 196   /* the largest picture: maximized, the panel's height above the bar at 4:3 */
#define THERMAL_PIC_MAXH 147

/* Output pixel o of dn across n source pixels: the source pixel left of its centre and how far past it
 * (0-256), the source's pixel centres on whole numbers. Blocky: the source pixel it falls in, as it is. */
static inline void thermal_pic_axis(int o, int dn, int n, bool blocky, int16_t *i, uint16_t *f)
{
    if (blocky) {
        int k = o * n / dn;
        *i = (int16_t)(k < n ? k : n - 1);
        *f = 0;
        return;
    }
    int q = (2 * o + 1) * 128 * n / dn - 128;
    int hi = (n - 1) * 256;
    if (q < 0) q = 0;
    if (q > hi) q = hi;
    int k = q >> 8;
    if (n > 1 && k > n - 2) k = n - 2;
    if (n <= 1) k = 0;
    *i = (int16_t)k;
    *f = (uint16_t)(q - k * 256);
}

/* The w x h frame px to dw x dh at x0, y0 of the canvas out (rows `stride` pixels apart, `rows` of them:
 * rows outside are left out), each byte's colour from lut. Nothing when a size is out of range. */
static inline void thermal_pic_draw(uint16_t *out, int stride, int rows, const uint8_t *px, int w, int h, int dw,
                                    int dh, int x0, int y0, const uint16_t *lut, bool blocky)
{
    static int16_t xi[THERMAL_PIC_MAXW], xj[THERMAL_PIC_MAXW], yi[THERMAL_PIC_MAXH];
    static uint16_t xf[THERMAL_PIC_MAXW], yf[THERMAL_PIC_MAXH];
    static int kw, kh, kdw, kdh, kb = -1;      /* the sizes the tables are for */
    static uint16_t hr[2][THERMAL_PIC_MAXW];   /* two camera rows, mixed across */
    if (!out || !px || !lut || w < 1 || h < 1 || dw < 1 || dh < 1 || dw > THERMAL_PIC_MAXW || dh > THERMAL_PIC_MAXH)
        return;
    if (w != kw || h != kh || dw != kdw || dh != kdh || (int)blocky != kb) {
        for (int o = 0; o < dw; o++) {
            thermal_pic_axis(o, dw, w, blocky, &xi[o], &xf[o]);
            xj[o] = (int16_t)(w > 1 && xi[o] < w - 1 ? xi[o] + 1 : xi[o]);
        }
        for (int o = 0; o < dh; o++) thermal_pic_axis(o, dh, h, blocky, &yi[o], &yf[o]);
        kw = w;
        kh = h;
        kdw = dw;
        kdh = dh;
        kb = blocky;
    }
    int have[2] = { -1, -1 };                  /* the camera rows in hr[0], hr[1] */
    for (int oy = 0; oy < dh; oy++) {
        const int yy = y0 + oy;
        if (yy < 0 || yy >= rows) continue;
        const int s0 = yi[oy], s1 = h > 1 && s0 < h - 1 ? s0 + 1 : s0;
        int k[2];
        for (int q = 0; q < 2; q++) {
            const int sr = q ? s1 : s0;
            k[q] = have[0] == sr ? 0 : have[1] == sr ? 1 : -1;
            if (k[q] >= 0) continue;
            k[q] = q ? 1 - k[0] : have[0] == s1 ? 1 : 0;   /* the slot the other row needed is not in */
            const uint8_t *r = px + sr * w;
            uint16_t *d = hr[k[q]];
            for (int ox = 0; ox < dw; ox++) d[ox] = (uint16_t)(r[xi[ox]] * (256 - xf[ox]) + r[xj[ox]] * xf[ox]);
            have[k[q]] = sr;
        }
        const uint16_t *a = hr[k[0]], *b = hr[k[1]];
        const uint32_t fy = yf[oy], gy = 256 - fy;
        uint16_t *o = out + yy * stride + x0;
        for (int ox = 0; ox < dw; ox++) o[ox] = lut[(a[ox] * gy + b[ox] * fy) >> 16];
    }
}
