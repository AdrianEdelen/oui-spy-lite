// map_dots_test - the MAP's wardriven devices as dots (lib/recon_shell/src/map_dots.h), painted newest
// first a pixel each once, against the discs they replaced (app_dash.cpp's disc() and fill(), oldest
// first, clipped to the map's window): the same canvas, pixel for pixel, for scattered dots, dots on
// top of one another (a session zoomed out), dots at and past the window's edges, both sizes; and
// how many pixels each way wrote.
#include "map_dots.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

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

enum { W = 320, H = 172, MX = 4, MY = 21, MW = 266, MH = 126 };
static const uint16_t TITLE = 0x07e0, BLACK = 0x0000;
static long s_writes;

// app_dash.cpp's, as they were: fill() clipped to the map's window, disc() a row at a time.
static uint16_t *cv;
static void fill(int x, int y, int w, int h, uint16_t c)
{
    if (x < MX) { w -= MX - x; x = MX; }
    if (y < MY) { h -= MY - y; y = MY; }
    if (x + w > MX + MW) w = MX + MW - x;
    if (y + h > MY + MH) h = MY + MH - y;
    for (int j = 0; j < h; ++j) {
        uint16_t *p = cv + (y + j) * W + x;
        for (int i = 0; i < w; ++i) p[i] = c, s_writes++;
    }
}
static void disc(int cx, int cy, int r, uint16_t c)
{
    for (int j = -r; j <= r; ++j) {
        int w = (int)sqrtf((float)(r * r - j * j) + 0.5f);
        fill(cx - w, cy + j, 2 * w + 1, 1, c);
    }
}

struct Pt { int x, y; };

static void one(std::vector<Pt> &pts, int r, std::mt19937 &rng, const char *what)
{
    static std::vector<uint16_t> base;
    std::vector<uint16_t> a, b;
    if (base.empty())
        for (int i = 0; i < W * H; ++i) base.push_back((uint16_t)(rng() | 0x0821) & 0xF7DE);   // tiles: never the dots' colours
    // the old way: oldest first
    a = base;
    cv = a.data();
    s_writes = 0;
    for (const Pt &p : pts) {
        disc(p.x, p.y, r + 1, BLACK);
        disc(p.x, p.y, r, TITLE);
    }
    const long oldWrites = s_writes;
    // map_dots: newest first
    b = base;
    std::vector<uint32_t> mask(MH * map_dots_words(MW), 0), mids(MH * map_dots_words(MW), 0);
    map_dots_t d;
    map_dots_setup(&d, r);
    map_dots_win_t w = { b.data(), W, MX, MY, MW, MH, mask.data(), mids.data(), TITLE, BLACK };
    for (size_t i = pts.size(); i-- > 0;) map_dots_paint(&d, &w, pts[i].x, pts[i].y);
    long diff = 0, newWrites = 0;
    for (int i = 0; i < W * H; ++i) {
        if (a[i] != b[i]) diff++;
        if (b[i] != base[i]) newWrites++;
    }
    CHECK(diff == 0, "%s, r %d, %zu dots: %ld pixels differ", what, r, pts.size(), diff);
    static int shown;
    if (shown++ < 6)
        printf("%s, r %d, %zu dots: the discs wrote %ld pixels, map_dots %ld\n", what, r, pts.size(), oldWrites, newWrites);
}

int main()
{
    std::mt19937 rng(20261211);
    for (int round = 0; round < 300; ++round) {
        for (int r : { 2, 4 }) {
            std::vector<Pt> pts;
            // scattered over the window and 4 px past it (drawRadar's cull)
            int n = 1 + (int)(rng() % 400);
            for (int i = 0; i < n; ++i)
                pts.push_back({ MX - 4 + (int)(rng() % (MW + 8)), MY - 4 + (int)(rng() % (MH + 8)) });
            one(pts, r, rng, "scattered");
            // a session zoomed out: thousands on a few dozen pixels, many on the same one
            pts.clear();
            n = 2000 + (int)(rng() % 18000);
            int cx = MX + (int)(rng() % MW), cy = MY + (int)(rng() % MH), sp = 2 + (int)(rng() % 60);
            for (int i = 0; i < n; ++i)
                pts.push_back({ cx + (int)(rng() % (2 * sp + 1)) - sp, cy + (int)(rng() % (2 * sp + 1)) - sp });
            one(pts, r, rng, "piled");
            // on the edges and corners
            pts.clear();
            for (int i = 0; i < 200; ++i) {
                int x = (rng() & 1) ? MX - 4 + (int)(rng() % 9) : MX + MW - 5 + (int)(rng() % 9);
                int y = MY - 4 + (int)(rng() % (MH + 8));
                if (rng() & 1) std::swap(x, y), x = MX + (int)(rng() % MW), y = (rng() & 1) ? MY - 4 + (int)(rng() % 9) : MY + MH - 5 + (int)(rng() % 9);
                pts.push_back({ x, y });
            }
            one(pts, r, rng, "edges");
            // in a column down each place a disc's row can sit in the mask's words
            pts.clear();
            for (int i = 0; i < 300; ++i) pts.push_back({ MX + i % MW, MY + (int)(rng() % MH) });
            one(pts, r, rng, "columns");
        }
    }
    // a lone dot of each size at every place of the window and round it
    for (int r = 1; r <= MAP_DOTS_RMAX; ++r)
        for (int y = MY - r - 2; y <= MY + MH + r + 2; y += y < MY + 8 || y > MY + MH - 9 ? 1 : 13)
            for (int x = MX - r - 2; x <= MX + MW + r + 2; ++x) {
                std::vector<Pt> pt = { { x, y } };
                one(pt, r, rng, "one dot");
            }
    printf("map_dots_test: %ld checks, %ld failed\n", checks, fails);
    return fails ? 1 : 0;
}
