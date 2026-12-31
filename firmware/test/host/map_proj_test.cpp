// map_proj_test - the MAP's projection for a frame (lib/recon_shell/src/map_proj.h) against the sums
// in double it replaced in app_dash.cpp, world() and offPx(): views anywhere in the world at every
// zoom (2-22), places on the screen and just off it, from 1e-7 degree points (a drone's path) and
// from degrees (names, markers): the same pixel or the next (a double that lands near a half);
// on the screen within a quarter of a pixel below it; the cube's band (lim7) at least 4 km north and
// south from zoom 6 in (5 km at zoom 22 at Mercator's edge, the narrowest); places three screens
// off and more off the screen on the same side; NaN far off; latitudes past Mercator's edge held at
// it, as world() holds them; garbage off the mesh far off, no overflow.
#include "map_proj.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>

static long checks = 0, fails = 0;
#define CHECK(c, ...)                                                       \
    do {                                                                    \
        ++checks;                                                           \
        if (!(c)) {                                                         \
            if (++fails <= 40) {                                            \
                printf("FAIL %s:%d: ", __FILE__, __LINE__);                 \
                printf(__VA_ARGS__);                                        \
                printf("\n");                                               \
            }                                                               \
        }                                                                   \
    } while (0)

// app_dash.cpp's, as they were (MP_W 266, MP_H 126: the map's half sizes and its 4 px margin).
static void world(double la, double lo, int z, double &wx, double &wy)
{
    double n = ldexp(256, z), s = sin(fmax(-85.0511, fmin(85.0511, la)) * M_PI / 180);
    wx = (lo + 180.0) / 360.0 * n;
    wy = (0.5 - log((1 + s) / (1 - s)) / (4 * M_PI)) * n;
}
static int offPx(double v) { return v > -1e8 ? (v < 1e8 ? (int)lround(v) : 100000000) : -100000000; }
static void unworld(double wx, double wy, int z, double &la, double &lo)
{
    double n = ldexp(256, z);
    lo = wx / n * 360.0 - 180.0;
    la = atan(sinh(M_PI * (1 - 2 * wy / n))) * 180 / M_PI;
}
static const int HW = 133 + 4, HH = 63 + 4;

int main()
{
    std::mt19937_64 rng(20261211);
    std::uniform_real_distribution<double> unit(0.0, 1.0);
    long same = 0, next = 0, two = 0, worst22 = 0, past = 0;
    double band6 = 1e30;   // the narrowest band (km north and south) from zoom 6 in
    double worstSub = 0;   // the worst below the pixel, on the screen within the band
    double sumErr = 0;
    long nErr = 0;

    for (int z = 2; z <= 22; ++z) {
        const double n = ldexp(256, z);
        const int tol = 1;
        for (int i = 0; i < 4000; ++i) {
            // a view: its middle anywhere, the far north and south included
            double cx = unit(rng) * n, cy = unit(rng) * n;
            if (i % 50 == 0) cy = (i % 100 == 0 ? 0.002 : 0.998) * n;   // at Mercator's edge
            double clat, clon;
            unworld(cx, cy, z, clat, clon);
            map_proj_t p;
            map_proj_setup(&p, z, cx, cy, clat, clon);
            if (z >= 6 && p.lim7 * 1e-7 * 111.32 < band6) band6 = p.lim7 * 1e-7 * 111.32;
            for (int j = 0; j < 8; ++j) {
                // a place on the screen or a little off it
                double ox = (unit(rng) * 2 - 1) * (HW + 30), oy = (unit(rng) * 2 - 1) * (HH + 30);
                double la, lo;
                unworld(cx + ox, cy + oy, z, la, lo);
                if (lo >= 180.0 || lo < -180.0) continue;   // past the antimeridian: neither wraps
                const int32_t lat7 = (int32_t)lround(la * 1e7), lon7 = (int32_t)lround(lo * 1e7);
                double wx, wy;
                world(lat7 / 1e7, lon7 / 1e7, z, wx, wy);   // a drone's path: world(lat7 / 1e7, lon7 / 1e7)
                int ex = offPx(wx - cx), ey = offPx(wy - cy), gx, gy;
                map_proj7(&p, lat7, lon7, &gx, &gy);
                int e = std::max(abs(gx - ex), abs(gy - ey));
                CHECK(e <= tol, "z%d 1e-7 place: double %d,%d fast %d,%d", z, ex, ey, gx, gy);
                if (e == 0) same++;
                else if (e == 1) next++;
                else two++;
                if (z == 22 && e > worst22) worst22 = e;
                if (abs(lat7 - p.lat7) > p.lim7) past++;
                {   // how far off below the pixel, on the screen, within the cube's band
                    const int32_t l7 = std::max(-MAP_PROJ_LAT7, std::min(MAP_PROJ_LAT7, lat7));
                    double fx = p.ox + (double)p.b1 * (double)((int64_t)lon7 - p.lon7);
                    double a = (double)(l7 - p.lat7);
                    double fy = p.oy + ((p.a3 * a + p.a2) * a + p.a1) * a;
                    if (fabs(wx - cx) < HW && fabs(wy - cy) < HH && abs(l7 - p.lat7) <= p.lim7) {
                        if (fabs(fx - (wx - cx)) > worstSub) worstSub = fabs(fx - (wx - cx));
                        if (fabs(fy - (wy - cy)) > worstSub) worstSub = fabs(fy - (wy - cy));
                        sumErr += fabs(fx - (wx - cx)) + fabs(fy - (wy - cy));
                        nErr += 2;
                    }
                }
                // names and markers: from degrees
                world(la, lo, z, wx, wy);
                ex = offPx(wx - cx);
                ey = offPx(wy - cy);
                map_proj(&p, la, lo, &gx, &gy);
                e = std::max(abs(gx - ex), abs(gy - ey));
                CHECK(e <= tol, "z%d degrees place: double %d,%d fast %d,%d", z, ex, ey, gx, gy);
            }
            for (int j = 0; j < 4; ++j) {
                // a place anywhere: three screens off and more, it stays off, on the same side
                double la = (unit(rng) * 2 - 1) * 85.0, lo = (unit(rng) * 2 - 1) * 180.0;
                double wx, wy;
                world(la, lo, z, wx, wy);
                const double dx = wx - cx, dy = wy - cy;
                if (fabs(dx) < 3 * HW && fabs(dy) < 3 * HH) continue;
                int gx, gy;
                map_proj(&p, la, lo, &gx, &gy);
                const bool off = abs(gx) > HW || abs(gy) > HH;
                CHECK(off, "z%d far place on the screen: double %.0f,%.0f fast %d,%d", z, dx, dy, gx, gy);
                if (fabs(dx) >= 3 * HW) CHECK((gx > 0) == (dx > 0), "z%d far place east-west: %.0f vs %d", z, dx, gx);
                if (fabs(dy) >= 3 * HH) CHECK((gy > 0) == (dy > 0), "z%d far place north-south: %.0f vs %d", z, dy, gy);
            }
        }
    }

    // NaN far off; past Mercator's edge held at it, as world() holds it
    {
        map_proj_t p;
        double n = ldexp(256, 10), cx = 0.3 * n, cy = 0.01 * n, la, lo;
        unworld(cx, cy, 10, la, lo);
        map_proj_setup(&p, 10, cx, cy, la, lo);
        int gx, gy;
        map_proj(&p, NAN, 10.0, &gx, &gy);
        CHECK(gx == -MAP_PROJ_FAR && gy == -MAP_PROJ_FAR, "NaN: %d,%d", gx, gy);
        map_proj(&p, 10.0, NAN, &gx, &gy);
        CHECK(gx == -MAP_PROJ_FAR && gy == -MAP_PROJ_FAR, "NaN lon: %d,%d", gx, gy);
        double wx, wy;
        world(89.9, lo, 10, wx, wy);
        map_proj(&p, 89.9, lo, &gx, &gy);
        CHECK(abs(gy - offPx(wy - cy)) <= 1, "past the edge: double %d fast %d", offPx(wy - cy), gy);
        map_proj7(&p, 899000000, (int32_t)lround(lo * 1e7), &gx, &gy);
        CHECK(abs(gy - offPx(wy - cy)) <= 1, "past the edge (1e-7): double %d fast %d", offPx(wy - cy), gy);
        map_proj7(&p, INT32_MIN, INT32_MAX, &gx, &gy);   // garbage off the mesh: far, no overflow
        CHECK(abs(gx) > HW || abs(gy) > HH, "garbage place on the screen: %d,%d", gx, gy);
    }

    CHECK(band6 >= 4.0, "the cube's band from zoom 6 in: %.1f km", band6);
    CHECK(worstSub <= 0.25, "below the pixel on the screen: %.3f px", worstSub);
    printf("places: %ld the same pixel, %ld the next, %ld more; worst at z22 %ld; %ld past the cube's band; "
           "on the screen off by %.4f px on average, %.3f at worst; the band from z6 in at least %.1f km\n",
           same, next, two, worst22, past, nErr ? sumErr / nErr : 0.0, worstSub, band6);
    printf("map_proj_test: %ld checks, %ld failed\n", checks, fails);
    return fails ? 1 : 0;
}
