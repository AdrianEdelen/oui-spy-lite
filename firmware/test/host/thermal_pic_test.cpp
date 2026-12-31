// thermal_pic_test: the SENSORS screen's thermal picture (lib/recon_shell/src/thermal_pic.h) held to part 1's
// (8c55994f; as measured on a Recon, its normal view's canvas 8.9 ms and push 15.2 ms a frame):
//   exact   every view, normal (168 x 126 of a 32 x 24 camera), maximized (196 x 147), blocky (160 x 120 and
//           192 x 144), an 8 x 8 and a 16 x 12 camera, odd sizes, a single row or column, clipped at the
//           canvas's top and bottom, pixel for pixel against part 1's renderer as it was committed (the sizes it
//           drew; the maximized and blocky ones against part 2's, 164bf213, which added them), over random frames
//           and the ramps;
//   speed   (with --speed, built without the sanitizers and optimized as the image is) each view's frame no
//           slower than THERMAL_PIC_BUDGET of part 1's normal one: the best of TRIALS runs of FRAMES frames
//           each, the same frames for both. A draw grown back past part 1's fails here before a board sees it
//           (the board counts its own: `grove thermal`, "over the draw budget").
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "thermal_pic.h"

static int fails = 0, checks = 0;
#define CHECKF(c, ...)                                              \
    do {                                                            \
        checks++;                                                   \
        if (!(c)) {                                                 \
            fails++;                                                \
            printf("FAIL %s:%d ", __FILE__, __LINE__);              \
            printf(__VA_ARGS__);                                    \
            printf("\n");                                           \
        }                                                           \
    } while (0)

#define CW 320                 /* the Recon's canvas: the panel */
#define CH 172
#define THERMAL_PIC_BUDGET 0.9 /* a view's frame against part 1's normal one, at most */
#define TRIALS 15
#define FRAMES 300

/* ------------------------------------------------------------ part 1's renderer, as committed (8c55994f) */
#define P1_MAXW 192
#define P1_MAXH 126
static void p1_axis(int o, int dn, int n, int16_t *i, uint16_t *f)
{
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

static void p1_pic(uint16_t *cpx, int cw, int ch, const uint8_t *px, int w, int h, int dw, int dh, int x0, int y0,
                   const uint16_t *lut)
{
    static int16_t xi[P1_MAXW], yi[P1_MAXH];
    static uint16_t xf[P1_MAXW], yf[P1_MAXH];
    if (dw > P1_MAXW || dh > P1_MAXH) return;
    for (int o = 0; o < dw; o++) p1_axis(o, dw, w, &xi[o], &xf[o]);
    for (int o = 0; o < dh; o++) p1_axis(o, dh, h, &yi[o], &yf[o]);
    for (int oy = 0; oy < dh; oy++) {
        int yy = y0 + oy;
        if (yy < 0 || yy >= ch) continue;
        const uint8_t *r0 = px + yi[oy] * w, *r1 = h > 1 ? r0 + w : r0;
        int fy = yf[oy];
        uint16_t *out = cpx + yy * cw + x0;
        for (int ox = 0; ox < dw; ox++) {
            int i = xi[ox], j = w > 1 ? i + 1 : i, fx = xf[ox];
            int t = r0[i] * (256 - fx) + r0[j] * fx;
            int b = r1[i] * (256 - fx) + r1[j] * fx;
            out[ox] = lut[(t * (256 - fy) + b * fy) >> 16];
        }
    }
}

/* -------------------------------------------- part 2's (164bf213), which added blocky: its reference for that */
static void p2_pic(uint16_t *cpx, int cw, int ch, const uint8_t *px, int w, int h, int dw, int dh, int x0, int y0,
                   const uint16_t *lut, bool blocky)
{
    static int16_t xi[THERMAL_PIC_MAXW], yi[THERMAL_PIC_MAXH];
    static uint16_t xf[THERMAL_PIC_MAXW], yf[THERMAL_PIC_MAXH];
    if (dw > THERMAL_PIC_MAXW || dh > THERMAL_PIC_MAXH) return;
    for (int o = 0; o < dw; o++) thermal_pic_axis(o, dw, w, blocky, &xi[o], &xf[o]);
    for (int o = 0; o < dh; o++) thermal_pic_axis(o, dh, h, blocky, &yi[o], &yf[o]);
    for (int oy = 0; oy < dh; oy++) {
        int yy = y0 + oy;
        if (yy < 0 || yy >= ch) continue;
        const uint8_t *r0 = px + yi[oy] * w, *r1 = h > 1 && yi[oy] < h - 1 ? r0 + w : r0;
        int fy = yf[oy];
        uint16_t *out = cpx + yy * cw + x0;
        for (int ox = 0; ox < dw; ox++) {
            int i = xi[ox], j = w > 1 && i < w - 1 ? i + 1 : i, fx = xf[ox];
            int t = r0[i] * (256 - fx) + r0[j] * fx;
            int b = r1[i] * (256 - fx) + r1[j] * fx;
            out[ox] = lut[(t * (256 - fy) + b * fy) >> 16];
        }
    }
}

/* The reference for a view: part 1's renderer where it drew that size (smoothed, up to its 192 x 126 tables),
 * else part 2's, which added the maximized and blocky views (its smoothing is part 1's, its tables larger). */
static int ref_pic(uint16_t *cpx, const uint8_t *px, int w, int h, int dw, int dh, int x0, int y0, const uint16_t *lut,
                   bool blocky)
{
    if (!blocky && dw <= P1_MAXW && dh <= P1_MAXH) {
        p1_pic(cpx, 320, 172, px, w, h, dw, dh, x0, y0, lut);
        return 1;
    }
    p2_pic(cpx, 320, 172, px, w, h, dw, dh, x0, y0, lut, blocky);
    return 2;
}

static uint32_t s_rng = 12345;
static uint32_t rnd(void)
{
    s_rng = s_rng * 1664525u + 1013904223u;
    return s_rng >> 8;
}

static uint16_t s_lut[256];
static void lut_init(void)
{
    for (int i = 0; i < 256; i++) s_lut[i] = (uint16_t)(rnd() & 0xFFFF);   /* any colours: each byte its own */
}

/* A camera frame: random, a ramp each way, or smooth noise (what a scene looks like). */
static void frame(uint8_t *px, int w, int h, int kind)
{
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            int v;
            switch (kind) {
            case 0: v = (int)(rnd() & 255); break;
            case 1: v = w > 1 ? x * 255 / (w - 1) : 128; break;
            case 2: v = h > 1 ? y * 255 / (h - 1) : 128; break;
            default: v = 128 + (int)((x * 37 + y * 53 + (int)(rnd() % 9)) % 120) - 60; break;
            }
            px[y * w + x] = (uint8_t)v;
        }
}

struct View {
    const char *name;
    int w, h, dw, dh, x0, y0;
    bool blocky;
};

static const View k_views[] = {
    { "normal", 32, 24, 168, 126, 4, 21, false },
    { "maximized", 32, 24, 196, 147, 62, 0, false },
    { "normal blocky", 32, 24, 160, 120, 4, 24, true },
    { "maximized blocky", 32, 24, 192, 144, 64, 1, true },
    { "8 x 8 normal", 8, 8, 126, 126, 4, 21, false },
    { "8 x 8 maximized", 8, 8, 147, 147, 86, 0, false },
    { "8 x 8 blocky", 8, 8, 120, 120, 4, 24, true },
    { "16 x 12 normal", 16, 12, 168, 126, 4, 21, false },
    { "16 x 12 blocky", 16, 12, 160, 120, 4, 24, true },
    { "odd", 31, 23, 167, 125, 5, 22, false },
    { "odd blocky", 31, 23, 155, 115, 5, 22, true },
    { "a row", 32, 1, 168, 6, 4, 60, false },
    { "a column", 1, 24, 6, 126, 4, 21, false },
    { "clipped above", 32, 24, 168, 126, 4, -40, false },
    { "clipped below", 32, 24, 196, 147, 62, 100, false },
    { "clipped blocky", 32, 24, 192, 144, 64, 120, true },
};
#define NVIEWS (int)(sizeof k_views / sizeof k_views[0])

static uint16_t s_a[CW * CH], s_b[CW * CH];
static uint8_t s_px[32 * 24];

static void exact(void)
{
    for (int v = 0; v < NVIEWS; v++) {
        const View &V = k_views[v];
        int bad = 0, first = -1, part = 0;
        for (int f = 0; f < 40 && !bad; f++) {
            frame(s_px, V.w, V.h, f % 4);
            memset(s_a, 0x5A, sizeof s_a);
            memset(s_b, 0x5A, sizeof s_b);
            part = ref_pic(s_a, s_px, V.w, V.h, V.dw, V.dh, V.x0, V.y0, s_lut, V.blocky);
            thermal_pic_draw(s_b, CW, CH, s_px, V.w, V.h, V.dw, V.dh, V.x0, V.y0, s_lut, V.blocky);
            for (int i = 0; i < CW * CH; i++)
                if (s_a[i] != s_b[i]) {
                    if (first < 0) first = i;
                    bad++;
                }
        }
        CHECKF(!bad, "%s (%d x %d of %d x %d): %d pixels unlike part %d's, the first at %d, %d", V.name, V.dw, V.dh,
               V.w, V.h, bad, part, first % CW, first / CW);
    }
    /* the views one after another (each size's tables made again when it changes), and back */
    int bad = 0;
    for (int r = 0; r < 3; r++)
        for (int v = 0; v < NVIEWS; v++) {
            const View &V = k_views[v];
            frame(s_px, V.w, V.h, 3);
            memset(s_a, 0, sizeof s_a);
            memset(s_b, 0, sizeof s_b);
            ref_pic(s_a, s_px, V.w, V.h, V.dw, V.dh, V.x0, V.y0, s_lut, V.blocky);
            thermal_pic_draw(s_b, CW, CH, s_px, V.w, V.h, V.dw, V.dh, V.x0, V.y0, s_lut, V.blocky);
            bad += memcmp(s_a, s_b, sizeof s_a) != 0;
        }
    CHECKF(!bad, "the views in turn, three times round: %d draws unlike part 1's or 2's", bad);
    /* out of range: nothing drawn */
    memset(s_b, 0, sizeof s_b);
    thermal_pic_draw(s_b, CW, CH, s_px, 32, 24, THERMAL_PIC_MAXW + 1, 100, 0, 0, s_lut, false);
    thermal_pic_draw(s_b, CW, CH, s_px, 32, 24, 100, THERMAL_PIC_MAXH + 1, 0, 0, s_lut, false);
    thermal_pic_draw(s_b, CW, CH, s_px, 0, 24, 100, 100, 0, 0, s_lut, false);
    thermal_pic_draw(s_b, CW, CH, nullptr, 32, 24, 100, 100, 0, 0, s_lut, false);
    int drawn = 0;
    for (int i = 0; i < CW * CH; i++) drawn += s_b[i] != 0;
    CHECKF(!drawn, "sizes out of range, no frame: %d pixels drawn", drawn);
}

/* ------------------------------------------------------------ speed */
typedef void (*draw_fn)(const View &V, const uint8_t *px);

static void d_p1(const View &V, const uint8_t *px) { p1_pic(s_a, CW, CH, px, V.w, V.h, V.dw, V.dh, V.x0, V.y0, s_lut); }
static void d_now(const View &V, const uint8_t *px)
{
    thermal_pic_draw(s_b, CW, CH, px, V.w, V.h, V.dw, V.dh, V.x0, V.y0, s_lut, V.blocky);
}

static void d_p2(const View &V, const uint8_t *px)
{
    p2_pic(s_a, CW, CH, px, V.w, V.h, V.dw, V.dh, V.x0, V.y0, s_lut, V.blocky);
}

static uint8_t s_frames[16][32 * 24];

/* The best of TRIALS runs of FRAMES frames: microseconds a frame. */
static double best_us(draw_fn fn, const View &V)
{
    double best = 1e30;
    for (int t = 0; t < TRIALS; t++) {
        auto a = std::chrono::steady_clock::now();
        for (int f = 0; f < FRAMES; f++) fn(V, s_frames[f & 15]);
        auto b = std::chrono::steady_clock::now();
        double us = std::chrono::duration<double, std::micro>(b - a).count() / FRAMES;
        if (us < best) best = us;
    }
    return best;
}

static void speed(void)
{
    for (int f = 0; f < 16; f++) frame(s_frames[f], 32, 24, 3);
    const View &P1 = k_views[0];                /* part 1's only view: normal, smoothed */
    double p1 = best_us(d_p1, P1);
    printf("part 1 (8c55994f), normal: %.2f us a frame (the budget: %.2f)\n", p1, p1 * THERMAL_PIC_BUDGET);
    for (int v = 0; v < 4; v++) {               /* the Thermal camera's four views */
        const View &V = k_views[v];
        double now = best_us(d_now, V);
        printf("  %-18s %3d x %3d: %.2f us a frame, %.2f of part 1's normal\n", V.name, V.dw, V.dh, now, now / p1);
        CHECKF(now <= p1 * THERMAL_PIC_BUDGET, "%s: %.2f us a frame, over %.2f (%.0f%% of part 1's normal, %.2f us)",
               V.name, now, p1 * THERMAL_PIC_BUDGET, THERMAL_PIC_BUDGET * 100, p1);
    }
    /* the guard tells a slow draw: part 2's as committed (164bf213: all four camera pixels mixed for each screen
     * pixel, the tables made every frame), maximized, is the regression the Recon showed, and fails it */
    const View &M = k_views[1];
    double p2 = best_us(d_p2, M);
    printf("  part 2 (164bf213), maximized: %.2f us a frame, %.2f of part 1's normal: the guard fails it\n", p2, p2 / p1);
    CHECKF(p2 > p1 * THERMAL_PIC_BUDGET, "part 2's maximized draw (%.2f us) passes the guard (%.2f): it tells nothing", p2,
           p1 * THERMAL_PIC_BUDGET);
}

int main(int argc, char **argv)
{
    lut_init();
    const bool fast = argc > 1 && !strcmp(argv[1], "--speed");
    if (fast) speed();
    else exact();
    printf("%d checks, %d failed (%s)\n", checks, fails,
           fast ? "4 views against part 1's normal draw, part 2's caught" : "16 views against part 1's and 2's pixels");
    return fails ? 1 : 0;
}
