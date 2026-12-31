// map_text_test.cpp - outlined text on the map (lib/recon_shell/src/map_text_core.c), each pixel worked out
// once: pixel for pixel what nine draws of shell.cpp's own shell_text_to make (text_cut.h, which run_tests.sh
// cuts from it), eight in the outline's colour a pixel off each way and then the text. Every character alone,
// long and short lines with spaces and bytes the font has not got, on any background, in any two colours (the
// shell's C_BLACK is a shade above none), at every size the map could use, run off each side of the map's part of the canvas, and nothing outside that part touched. Prints
// how much quicker it is here.
//
//   test/host/run_tests.sh
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <chrono>
#include <random>
#include <string>
#include <vector>

#include "font3x5.h"
#include "font_aa_data.h"
#include "map_text_core.h"
#include "text_cut.h"

static int checks, fails;

static const int STRIDE = 320, H = 172, WX = 4, WY = 21, WW = 266, WH = 126;   /* the canvas, the map on it */

/* As app_dash.cpp drew it. */
static void nine(uint16_t *m, int x, int y, const char *t, int s, uint16_t c, uint16_t e)
{
    for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx)
            if (dx || dy) shell_text_to(m, STRIDE, WW, WH, x + dx, y + dy, t, s, e);
    shell_text_to(m, STRIDE, WW, WH, x, y, t, s, c);
}

static const uint8_t *glyphs(int s) { return font_aa_px + font_aa_off[s - FONT_AA_SMIN]; }

static void same(const std::vector<uint16_t> &bg, int x, int y, const std::string &t, int s, uint16_t c, uint16_t e = C_BLACK)
{
    std::vector<uint16_t> a = bg, b = bg;
    nine(a.data() + WY * STRIDE + WX, x, y, t.c_str(), s, c, e);
    map_text(b.data() + WY * STRIDE + WX, STRIDE, WW, WH, x, y, t.c_str(), glyphs(s), s, c, e);
    ++checks;
    if (a == b) return;
    if (++fails > 10) return;
    for (size_t i = 0; i < a.size(); ++i)
        if (a[i] != b[i]) {
            printf("FAIL '%s' size %d at %d, %d in %04x on %04x: pixel %d, %d is %04x, nine draws %04x (on %04x)\n", t.c_str(), s,
                   x, y, c, e, (int)(i % STRIDE) - WX, (int)(i / STRIDE) - WY, b[i], a[i], bg[i]);
            return;
        }
}

int main()
{
    std::mt19937 g(2026);
    std::vector<uint16_t> noise(STRIDE * H), flat(STRIDE * H, 0xFFFF);
    for (auto &p : noise) p = (uint16_t)g();

    /* each character alone and beside another, on a busy map and on white, where a step of rounding shows */
    for (int s = 2; s <= 4; ++s)
        for (int ch = 1; ch < 256; ++ch) {
            same(noise, 40, 40, std::string(1, (char)ch), s, 0xFFFF);
            same(flat, 40, 40, std::string(1, (char)ch), s, 0xFFFF);
            same(noise, 40, 40, std::string("W") + (char)ch + "g", s, (uint16_t)g(), ch & 1 ? 0 : (uint16_t)g());
        }
    /* lines of any length, spaces in them, anywhere on the map or over its edges */
    for (int run = 0; run < 6000; ++run) {
        const int n = (int)(g() % 40), s = run % 4 ? 2 : 3 + (int)(g() % 3);
        std::string t;
        for (int i = 0; i < n; ++i) t += g() % 5 ? (char)(33 + g() % 94) : g() % 8 ? ' ' : (char)(128 + g() % 128);
        for (auto &p : noise)
            if (!(g() & 7)) p = (uint16_t)g();
        same(noise, (int)(g() % 360) - 60, (int)(g() % 170) - 22, t, s, run & 1 ? (uint16_t)0xFFFF : (uint16_t)g(),
             run % 3 ? C_BLACK : (uint16_t)g());
    }
    /* each edge exactly: the outline just off, just on */
    for (int s = 2; s <= 3; ++s)
        for (int d = -3; d <= 3; ++d) {
            const std::string t = "FOLLOWING";
            const int w = (int)t.size() * 4 * s, h = 5 * s + 1;
            same(noise, d, 30, t, s, 0xFFFF);
            same(noise, WW - w + d, 30, t, s, 0xFFFF);
            same(noise, 30, d, t, s, 0xFFFF);
            same(noise, 30, WH - h + d, t, s, 0xFFFF);
            same(noise, -w + d, -h + d, t, s, 0xFFFF);
            same(noise, WW + d, WH + d, t, s, 0xFFFF);
        }
    same(noise, 10, 10, "", 2, 0xFFFF);
    same(noise, -100000000, 10, "FAR OFF", 2, 0xFFFF);
    same(noise, 10, 100000000, "FAR OFF", 2, 0xFFFF);

    std::vector<uint16_t> c = noise;
    auto time = [&](void (*f)(uint16_t *, int, int, const char *, int, uint16_t, uint16_t)) {
        auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 4000; ++i) f(c.data() + WY * STRIDE + WX, 10 + i % 50, 10 + i % 90, "HARBOR GUEST", 2, 0xFFFF, C_BLACK);
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    };
    const double was = time(nine), now = time([](uint16_t *m, int x, int y, const char *t, int s, uint16_t k, uint16_t e) {
        map_text(m, STRIDE, WW, WH, x, y, t, glyphs(s), s, k, e);
    });
    printf("%d pictures, %d not the same; %.1f times as quick here\n", checks, fails, was / now);
    return fails ? 1 : 0;
}
