#pragma once
/* map_fx.h - the MAP's places in fixed point (app_dash.cpp).
 *
 * A place is Web Mercator over the whole world, 0 .. 2^32 each way (u east from 180 W, v south
 * from 85.0511 N): map_points.h's session units. The view's centre is in world pixels at its zoom
 * with 8 bits of fraction, so a place on the screen is a shift and a subtraction. The map drew each
 * wardriven device, each point of a drone's path and each label with sums in double (soft float on
 * the S3, a thousand cycles and more a point, a sine and a log for a path's), every frame: a session
 * holds up to 20,000 devices and a flight up to 8,000 points. Placed once, in these units, a frame
 * costs a few integer steps a point.
 *
 * Plain C, nothing from Arduino: the host tests check it against the doubles it replaces
 * (test/host/map_fx_test.cpp). */
#include <math.h>
#include <stdint.h>

#define MFX_ZMAX 24                       /* past this the shift runs out (the map stops at 22) */
#define MFX_FAR  100000000                /* a screen offset held within +-10^8 px, as the map's offPx */

/* A latitude and longitude as a place (map_points.cpp's sums for the session, the same). */
static inline void mfx_place(double lat, double lon, uint32_t *u, uint32_t *v)
{
    double s = sin(fmax(-85.0511, fmin(85.0511, lat)) * M_PI / 180);
    double x = (lon + 180.0) / 360.0, y = 0.5 - log((1 + s) / (1 - s)) / (4 * M_PI);
    *u = (uint32_t)fmin(4294967295.0, fmax(0.0, ldexp(x, 32)));
    *v = (uint32_t)fmin(4294967295.0, fmax(0.0, ldexp(y, 32)));
}

/* A place's world pixels at zoom z (0 .. MFX_ZMAX), 8 bits of fraction. */
static inline int64_t mfx_world(uint32_t u, int z)
{
    return z <= 16 ? (int64_t)(u >> (16 - z)) : (int64_t)u << (z - 16);
}

/* The view's centre (world pixels at its zoom, a double) in the same units. */
static inline int64_t mfx_centre(double c)
{
    return (int64_t)llround(c * 256.0);
}

/* The places whose world pixels (mfx_world) are within m of c at zoom z, both with its 8 bits: those
 * with (uint32_t)(u - *lo) <= *span, one 32-bit subtraction and a compare a place. False: none. */
static inline bool mfx_range(int64_t c, int64_t m, int z, uint32_t *lo, uint32_t *span)
{
    int64_t a = c - m, b = c + m;                         /* world pixels, both ends in */
    if (b < 0 || m < 0) return false;
    if (a < 0) a = 0;
    if (z <= 16) {
        const int s = 16 - z;
        if (a > (int64_t)(0xFFFFFFFFu >> s)) return false;
        a <<= s;
        b = b >= (int64_t)(0xFFFFFFFFu >> s) ? 0xFFFFFFFFll : ((b + 1) << s) - 1;
    } else {
        const int s = z - 16;
        a = (a + ((int64_t)1 << s) - 1) >> s;
        b >>= s;
        if (b > 0xFFFFFFFFll) b = 0xFFFFFFFFll;
        if (a > b) return false;
    }
    *lo = (uint32_t)a;
    *span = (uint32_t)(b - a);
    return true;
}

/* Screen pixels from the centre to a place in view (mfx_range's): mfx_off(mfx_world(u, z), c) in 32
 * bits, the difference being small. */
static inline int mfx_near(uint32_t u, int z, int64_t c)
{
    const uint32_t w = z <= 16 ? u >> (16 - z) : u << (z - 16);
    return ((int32_t)(w - (uint32_t)c) + 128) >> 8;
}

/* Screen pixels from the centre to world point w (mfx_world), rounded as lround rounds a
 * positive offset, held within +-MFX_FAR. */
static inline int mfx_off(int64_t w, int64_t c)
{
    const int64_t d = w - c, far = (int64_t)MFX_FAR << 8;
    if (d >= far) return MFX_FAR;
    if (d <= -far) return -MFX_FAR;
    return (int)((d + 128) >> 8);
}
