// lcd_rows_test - what of a canvas goes to the panel (lib/recon_shell/src/lcd_rows.h), as
// shell_lcd_blit_changed sends it: the bands sent onto a copy of the screen make it the canvas, pixel
// for pixel, for a map that moved (its window shifted, the rest as it was), a few dots, single
// pixels, whole-screen changes and nothing changed at all; only rows that changed go, with at most
// LCD_ROWS_GAP of the others between two of them, and no wider than what changed in a band.
// How much a pan sends against the whole screen is printed.
#include "lcd_rows.h"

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

enum { W = 320, H = 172, MX = 4, MY = 21, MW = 266, MH = 126 };   // the screen, the MAP's window on it

struct Band { int x, y, w, h; };

// canvas (stride W, from ox, oy) against was (W x H): the bands, checked, applied; the pixels sent.
static long sendAll(const std::vector<uint16_t> &cv, int ox, int oy, int w, int h, std::vector<uint16_t> &was, const char *what)
{
    const std::vector<uint16_t> before = was;
    std::vector<Band> bands;
    long px = 0;
    lcd_rows_changed(cv.data() + (size_t)oy * W + ox, W, was.data() + (size_t)oy * W + ox, W, w, h,
                     [&](int x, int y, int bw, int bh) {
                         bands.push_back({ x, y, bw, bh });
                         px += (long)bw * bh;
                         CHECK(x >= 0 && y >= 0 && bw > 0 && bh > 0 && x + bw <= w && y + bh <= h, "%s: band out of it", what);
                         for (int r = y; r < y + bh; ++r)           // what lcd_send does: the panel and the copy
                             memcpy(was.data() + (size_t)(oy + r) * W + ox + x, cv.data() + (size_t)(oy + r) * W + ox + x,
                                    (size_t)bw * 2);
                     });
    bool same = true;
    for (int r = 0; r < h && same; ++r) same = !memcmp(&was[(size_t)(oy + r) * W + ox], &cv[(size_t)(oy + r) * W + ox], (size_t)w * 2);
    CHECK(same, "%s: the copy is not the canvas after it", what);
    // each band: its first and last rows changed, no run of more than LCD_ROWS_GAP rows the same
    // inside, its columns no wider than what changed
    for (const Band &b : bands) {
        int run = 0, maxRun = 0, lo = w, hi = -1;
        for (int r = b.y; r < b.y + b.h; ++r) {
            int l = -1, e = -1;
            for (int x = 0; x < w; ++x)
                if (before[(size_t)(oy + r) * W + ox + x] != cv[(size_t)(oy + r) * W + ox + x]) { if (l < 0) l = x; e = x; }
            if (l < 0) { run++; maxRun = std::max(maxRun, run); }
            else { run = 0; lo = std::min(lo, l); hi = std::max(hi, e); }
            if (r == b.y || r == b.y + b.h - 1) CHECK(l >= 0, "%s: a band's edge row did not change", what);
        }
        CHECK(maxRun <= LCD_ROWS_GAP, "%s: %d rows the same inside a band", what, maxRun);
        CHECK(b.x == lo && b.x + b.w - 1 == hi, "%s: a band %d..%d wide for a change %d..%d", what, b.x, b.x + b.w - 1, lo, hi);
    }
    // rows outside every band did not change
    for (int r = 0; r < h; ++r) {
        bool in = false;
        for (const Band &b : bands) in |= r >= b.y && r < b.y + b.h;
        if (!in) CHECK(!memcmp(&before[(size_t)(oy + r) * W + ox], &cv[(size_t)(oy + r) * W + ox], (size_t)w * 2),
                       "%s: row %d changed and was not sent", what, r);
    }
    return px;
}

int main()
{
    std::mt19937 rng(20261211);
    std::vector<uint16_t> cv(W * H), was(W * H);
    auto noise = [&](std::vector<uint16_t> &v) { for (auto &p : v) p = (uint16_t)(rng() & 3 ? 0x2104 : rng()); };   // a map's: mostly flat
    long panPx = 0, pans = 0;
    for (int round = 0; round < 400; ++round) {
        noise(cv);
        was = cv;
        CHECK(sendAll(cv, 0, 0, W, H, was, "nothing changed") == 0, "an unchanged screen sent pixels");
        // the map moved: its window a few pixels on, the rest as it was
        std::vector<uint16_t> big((MW + 64) * (MH + 64));
        noise(big);
        auto paint = [&](int dx, int dy) {
            for (int y = 0; y < MH; ++y)
                memcpy(&cv[(size_t)(MY + y) * W + MX], &big[(size_t)(y + 32 + dy) * (MW + 64) + 32 + dx], MW * 2);
        };
        paint(0, 0);
        was = cv;
        paint((int)(rng() % 31) - 15, (int)(rng() % 31) - 15);
        panPx += sendAll(cv, 0, 0, W, H, was, "a pan");
        pans++;
        // a few dots and single pixels anywhere, at odd offsets of an odd-sized rectangle
        was = cv;
        for (int i = 0, n = 1 + (int)(rng() % 12); i < n; ++i) cv[rng() % (W * H)] ^= (uint16_t)(1 + rng() % 0xfffe);
        sendAll(cv, 0, 0, W, H, was, "dots");
        was = cv;
        const int ox = 1 + (int)(rng() % 20), oy = 1 + (int)(rng() % 20), w = 1 + (int)(rng() % (W - 40)), h = 1 + (int)(rng() % (H - 40));
        for (int i = 0, n = 1 + (int)(rng() % 30); i < n; ++i)
            cv[(size_t)(oy + rng() % h) * W + ox + rng() % w] ^= 0x0841;
        sendAll(cv, ox, oy, w, h, was, "a rectangle of it");
        // everything new
        noise(cv);
        sendAll(cv, 0, 0, W, H, was, "a new screen");
    }
    printf("a pan of up to 15 pixels: %ld pixels sent on average, %.0f%% of the screen\n", panPx / pans, 100.0 * panPx / pans / (W * H));
    printf("lcd_rows_test: %ld checks, %ld failed\n", checks, fails);
    return fails ? 1 : 0;
}
