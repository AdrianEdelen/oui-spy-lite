// map_fx_test - the MAP's places in fixed point (lib/recon_shell/src/map_fx.h) against the sums in
// double they replace in app_dash.cpp: world() and offPx() for a latitude and longitude (a drone's
// path, a label), and the session's u * k - centre (the wardriven devices). The same pixel, or the
// next one where the double lands on a half or the place's 2^32 units are coarser than a pixel
// (a quarter of one at zoom 22), at every zoom, near the centre and far off it; far offsets held at
// +-10^8 on the right side; no overflow at the world's edges.
#include "map_fx.h"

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

// app_dash.cpp's, as they were.
static void world(double la, double lo, int z, double &wx, double &wy)
{
    double n = ldexp(256, z), s = sin(fmax(-85.0511, fmin(85.0511, la)) * M_PI / 180);
    wx = (lo + 180.0) / 360.0 * n;
    wy = (0.5 - log((1 + s) / (1 - s)) / (4 * M_PI)) * n;
}
static int offPx(double v) { return v > -1e8 ? (v < 1e8 ? (int)lround(v) : 100000000) : -100000000; }

int main()
{
    std::mt19937_64 rng(20261211);
    std::uniform_real_distribution<double> lat(-85.0, 85.0), lon(-180.0, 180.0), near(-400.0, 400.0), unit(0.0, 1.0);
    long same = 0, next = 0;

    // A latitude and longitude, placed once, then drawn at each zoom: as world() + offPx did.
    for (int i = 0; i < 20000; ++i) {
        double la = lat(rng), lo = lon(rng);
        uint32_t u, v;
        mfx_place(la, lo, &u, &v);
        for (int z = 2; z <= 22; ++z) {
            double wx, wy;
            world(la, lo, z, wx, wy);
            double n = ldexp(256, z);
            // a centre near the place (on the screen) and one anywhere in the world
            double cx[2] = { wx + near(rng), unit(rng) * n }, cy[2] = { wy + near(rng), unit(rng) * n };
            for (int k = 0; k < 2; ++k) {
                int ex = offPx(wx - cx[k]), ey = offPx(wy - cy[k]);
                int gx = mfx_off(mfx_world(u, z), mfx_centre(cx[k])), gy = mfx_off(mfx_world(v, z), mfx_centre(cy[k]));
                int dx = abs(gx - ex), dy = abs(gy - ey);
                CHECK(dx <= 1 && dy <= 1, "z%d place %d: double %d,%d fixed %d,%d", z, i, ex, ey, gx, gy);
                if (!dx && !dy) same++;
                else next++;
            }
        }
    }

    // The session's own units (u * k - centre): the same sum, only the centre rounded to 1/256 px.
    for (int i = 0; i < 20000; ++i) {
        uint32_t u = (uint32_t)rng(), v = (uint32_t)rng();
        for (int z = 2; z <= 22; ++z) {
            const double k = ldexp(256, z - 32), n = ldexp(256, z);
            double cx = u * k + near(rng), cy = (i & 1) ? v * k + near(rng) : unit(rng) * n;
            int ex = offPx(u * k - cx), ey = offPx(v * k - cy);
            int gx = mfx_off(mfx_world(u, z), mfx_centre(cx)), gy = mfx_off(mfx_world(v, z), mfx_centre(cy));
            CHECK(abs(gx - ex) <= 1 && abs(gy - ey) <= 1, "session z%d: double %d,%d fixed %d,%d", z, ex, ey, gx, gy);
            // on the screen it is the same pixel unless the double sits on a half
            double fx = u * k - cx;
            if (fabs(fx - floor(fx) - 0.5) > 0.01 && fabs(fx) < 1e6) CHECK(gx == ex, "session z%d x %.3f: %d vs %d", z, fx, gx, ex);
        }
    }

    // What is in view, in 32 bits (mfx_range), and where (mfx_near): as |mfx_world - centre| <= half
    // and mfx_off say, for places anywhere, about the view's edges and at the world's.
    long in = 0, out = 0;
    for (int i = 0; i < 60000; ++i) {
        const int z = (int)(rng() % (MFX_ZMAX + 1));
        const double n = ldexp(256, z);
        const int64_t m = (int64_t)(1 + rng() % 400) << 8;
        double c = unit(rng) * n;
        if (i % 4 == 1) c = near(rng);                    // over the world's west or north edge
        if (i % 4 == 2) c = n + near(rng);                // and the other
        if (i % 40 == 3) c = -1000 - unit(rng) * 1e6;     // wholly off it
        if (i % 40 == 7) c = n + 1000 + unit(rng) * 1e6;
        const int64_t cf = mfx_centre(c);
        uint32_t lo = 0, span = 0;
        const bool some = mfx_range(cf, m, z, &lo, &span);
        auto at = [&](double px) {                        // a place near world pixel px
            double p = fmin(4294967295.0, fmax(0.0, ldexp(px, 24 - z)));
            return (uint32_t)p;
        };
        for (int k = 0; k < 24; ++k) {
            uint32_t p = k < 4    ? (uint32_t)rng()
                         : k < 12 ? at(c + near(rng))
                         : k < 18 ? at(c - m / 256.0) + (uint32_t)(int)(rng() % 9) - 4
                                  : at(c + m / 256.0) + (uint32_t)(int)(rng() % 9) - 4;
            if (k == 2) p = 0;
            if (k == 3) p = 0xFFFFFFFFu;
            const int64_t d = mfx_world(p, z) - cf;
            const bool want = d <= m && -d <= m, got = some && p - lo <= span;
            CHECK(want == got, "range z%d c %.2f m %lld u %u: %d, not %d", z, c, (long long)m, p, got, want);
            if (want) CHECK(mfx_near(p, z, cf) == mfx_off(mfx_world(p, z), cf), "near z%d u %u", z, p);
            (want ? in : out)++;
        }
    }
    CHECK(in > 100000 && out > 100000, "the ranges were barely tried: %ld in, %ld out", in, out);

    // Far off: held at +-10^8, its side kept; the world's corners at the deepest zoom don't overflow.
    for (int z = 0; z <= MFX_ZMAX; ++z) {
        const double n = ldexp(256, z);
        for (uint32_t u : { 0u, 1u, 0x80000000u, 0xFFFFFFFFu }) {
            for (double c : { 0.0, n / 2, n }) {
                int g = mfx_off(mfx_world(u, z), mfx_centre(c));
                double e = u * ldexp(256, z - 32) - c;
                if (e >= 1e8) CHECK(g == MFX_FAR, "far z%d u %u: %d", z, u, g);
                else if (e <= -1e8) CHECK(g == -MFX_FAR, "far z%d u %u: %d", z, u, g);
                else CHECK(abs(g - (int)lround(e)) <= 1, "edge z%d u %u c %.0f: %d vs %.1f", z, u, c, g, e);
            }
        }
    }

    // Placing: the poles held at 85.0511 as world() holds them, the antimeridian at the edges.
    uint32_t u, v;
    mfx_place(90, -180, &u, &v);
    CHECK(u == 0 && v < (1u << 16), "north west corner %u %u", u, v);   /* 85.0511, a hair inside the edge */
    mfx_place(-90, 180, &u, &v);
    CHECK(u == 0xFFFFFFFFu && v > 0xFFFFFFFFu - (1u << 16), "south east corner %u %u", u, v);
    mfx_place(0, 0, &u, &v);
    CHECK(u == 0x80000000u && (v == 0x80000000u || v == 0x7FFFFFFFu), "null island %u %u", u, v);

    if (fails) {
        printf("%ld of %ld checks failed\n", fails, checks);
        return 1;
    }
    printf("%ld checks: each place the double's pixel (%ld) or the next (%ld), far ones held, no overflow\n", checks, same,
           next);
    return 0;
}
