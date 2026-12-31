#pragma once
/* map_proj.h - the MAP's projection for one frame, about its view (app_dash.cpp).
 *
 * Web Mercator's latitude is the log of a tangent: a place on the screen was a sine and a log in
 * double, soft float on the S3, tens of microseconds a place, and a frame draws a drone's whole
 * path (up to 8,000 points) and up to 512 names. Expanded about the view's middle, to the cube in
 * latitude (longitude is linear), each place is a few float multiplies on the S3's FPU, from the
 * 1e-7 degree steps the mesh carries a drone's points in. The cube holds within a quarter of a
 * pixel of the sums in double as far north and south of the middle as lim7 (the Lagrange bound of
 * its fourth derivative, worked out each frame): at zoom 22 at least 5 km at Mercator's edge and
 * 39 km within 50 degrees of the equator, wider each zoom out (150 km and more at zoom 2). A place
 * past it is worked out in double, as before. On the screen it is a fifth of a pixel out at zoom 2
 * at worst, a hundredth at zoom 4, nothing to see from zoom 6 in.
 *
 * Plain C, nothing from Arduino: test/host/map_proj_test.cpp checks it against the doubles. */
#include <math.h>
#include <stdint.h>

typedef struct {
    int32_t lat7, lon7;      /* the expansion's middle, 1e-7 degrees */
    int32_t lim7;            /* the cube holds this far north and south of it (1e-7 degrees) */
    float ox, oy;            /* its offset from the view's middle, screen pixels */
    float b1;                /* pixels per 1e-7 degree east */
    float a1, a2, a3;        /* the cube's terms, pixels per 1e-7 degree north (y grows south) */
    double n, cx, cy;        /* the world's size and the view's middle (world pixels): past lim7 */
} map_proj_t;

#define MAP_PROJ_LAT7 850511000      /* 85.0511 degrees: Web Mercator's edge */
#define MAP_PROJ_FAR  100000000      /* an offset held within +-10^8 px, as app_dash's offPx */

/* y's fourth derivative (y = atanh(sin phi)): sec tan (tan^2 + 5 sec^2), growing away from the equator. */
static inline double map_proj_d4(double phi)
{
    const double c = 1 / cos(phi), t = tan(phi);
    return fabs(c * t * (t * t + 5 * c * c));
}

/* At zoom z (a world 256 << z pixels), the view's middle cx, cy in world pixels, at lat, lon to a pixel or so. */
static inline void map_proj_setup(map_proj_t *p, int z, double cx, double cy, double lat, double lon)
{
    const double n = ldexp(256.0, z);
    lat = fmax(-85.0511, fmin(85.0511, lat));
    lon -= 360.0 * floor((lon + 180.0) / 360.0);   /* -180 .. 180 */
    p->lat7 = (int32_t)lround(lat * 1e7);
    p->lon7 = (int32_t)lround(lon * 1e7);
    const double phi = p->lat7 * 1e-7 * M_PI / 180, s = sin(phi);
    const double wx = (p->lon7 * 1e-7 + 180.0) / 360.0 * n, wy = (0.5 - log((1 + s) / (1 - s)) / (4 * M_PI)) * n;
    p->ox = (float)(wx - cx);
    p->oy = (float)(wy - cy);
    /* y = (1/2 - atanh(sin phi) / 2 pi) n: its derivatives sec, sec tan, sec (1 + 2 tan^2), times -n / 2 pi */
    const double k = 1e-7 * M_PI / 180, sec = 1 / cos(phi), t = tan(phi), m = n / (2 * M_PI);
    p->b1 = (float)(n / 3.6e9);
    p->a1 = (float)(-m * sec * k);
    p->a2 = (float)(-m * sec * t * k * k / 2);
    p->a3 = (float)(-m * sec * (1 + 2 * t * t) * k * k * k / 6);
    p->n = n;
    p->cx = cx;
    p->cy = cy;
    /* How far the cube holds: its error is at most m d4(xi) / 24 L^4 (xi within L of the middle), a
     * quarter of a pixel at L = g(L) = (6 / (m d4(|phi| + L)))^(1/4). g falls as L grows, so from the
     * worst case (d4 at Mercator's edge) every second step of L = g(L) stays below where the bound
     * meets a quarter, and each one nearer it. */
    const double top = 85.0511 * M_PI / 180, a = fabs(phi);
    double L = pow(6.0 / (m * map_proj_d4(top)), 0.25);
    for (int i = 0; i < 4; ++i) {
        const double up = pow(6.0 / (m * map_proj_d4(fmin(top, a + L))), 0.25);
        L = pow(6.0 / (m * map_proj_d4(fmin(top, a + up))), 0.25);
    }
    p->lim7 = (int32_t)fmin(2e9, L / k);
}

/* A place in double, as app_dash's world() and offPx() worked it out (past lim7). */
static inline void map_proj_exact(const map_proj_t *p, double lat, double lon, int *dx, int *dy)
{
    const double s = sin(fmax(-85.0511, fmin(85.0511, lat)) * M_PI / 180);
    const double vx = (lon + 180.0) / 360.0 * p->n - p->cx, vy = (0.5 - log((1 + s) / (1 - s)) / (4 * M_PI)) * p->n - p->cy;
    *dx = vx > -1e8 ? (vx < 1e8 ? (int)lround(vx) : MAP_PROJ_FAR) : -MAP_PROJ_FAR;
    *dy = vy > -1e8 ? (vy < 1e8 ? (int)lround(vy) : MAP_PROJ_FAR) : -MAP_PROJ_FAR;
}

/* Screen pixels, rounded half away from zero (as lround), held within +-MAP_PROJ_FAR; NaN far off. */
static inline int map_proj_px(float v)
{
    if (!(v > -1e8f)) return -MAP_PROJ_FAR;
    if (v >= 1e8f) return MAP_PROJ_FAR;
    return (int)(v >= 0 ? v + 0.5f : v - 0.5f);
}

/* A place in 1e-7 degrees: its offset from the view's middle, screen pixels. */
static inline void map_proj7(const map_proj_t *p, int32_t lat7, int32_t lon7, int *dx, int *dy)
{
    if (lat7 > MAP_PROJ_LAT7) lat7 = MAP_PROJ_LAT7;
    if (lat7 < -MAP_PROJ_LAT7) lat7 = -MAP_PROJ_LAT7;
    const int32_t d = lat7 - p->lat7;
    if (d > p->lim7 || d < -p->lim7) {
        map_proj_exact(p, lat7 / 1e7, lon7 / 1e7, dx, dy);
        return;
    }
    const float a = (float)d, b = (float)((int64_t)lon7 - p->lon7);
    *dx = map_proj_px(p->ox + p->b1 * b);
    *dy = map_proj_px(p->oy + ((p->a3 * a + p->a2) * a + p->a1) * a);
}

/* The same from degrees (a NaN lands far off the map, as offPx put it). */
static inline void map_proj(const map_proj_t *p, double lat, double lon, int *dx, int *dy)
{
    if (lat != lat || lon != lon) {
        *dx = *dy = -MAP_PROJ_FAR;
        return;
    }
    lat = fmax(-85.0511, fmin(85.0511, lat));
    const double d = lat * 1e7 - p->lat7;
    if (d > p->lim7 || d < -p->lim7) {
        map_proj_exact(p, lat, lon, dx, dy);
        return;
    }
    const float a = (float)d, b = (float)(lon * 1e7 - p->lon7);
    *dx = map_proj_px(p->ox + p->b1 * b);
    *dy = map_proj_px(p->oy + ((p->a3 * a + p->a2) * a + p->a1) * a);
}
