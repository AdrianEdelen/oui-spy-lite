/**
 * voice_net_test.cpp - what makes a voice readable out of the Recon's beeper (lib/recon_shell/src/voice_net.c, taken in
 * whole for its small sums): each of its sums against the plain one, and the net against the one it was learned with.
 *
 *   spectrum   its fast transform against the plain one, there and back
 *   small      2 to the x, the curve, eight bits
 *   bands      a tone's level lands in the two bands it is between, all of it
 *   nothing    all gains at 0 dB: what went in comes out, VNET_LATE later, whatever the pieces
 *   gains      one up and one down: a tone there is, one beside it a bit, one far off not; under the first one 24 dB an
 *              octave less
 *   think      the net's sums with its own numbers in plain ones, over a made-up voice; and the gains the learning net
 *              set for the same sound (voice_net_want.h)
 *   over       what comes next has nothing of what went before in it
 *   cut        against the plain sums: what is past the ends, through the band filter, back in; twice; the pieces it
 *              comes in; never past the ends
 *
 * Built and run by run_tests.sh.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <algorithm>
#include <cmath>
#include <random>
#include <vector>

extern "C" {
#include "../../lib/recon_shell/src/voice_net.c"
}
#include "voice_net_want.h"

static int g_checks, g_fails;
#define CHECK(ok, ...)                                                  \
    do {                                                                \
        ++g_checks;                                                     \
        if (!(ok)) {                                                    \
            ++g_fails;                                                  \
            printf("FAIL %s:%d %s: ", __FILE__, __LINE__, #ok);         \
            printf(__VA_ARGS__);                                        \
            printf("\n");                                               \
        }                                                               \
    } while (0)

static vnet_t v;
static double db(double x) { return 20 * log10(x + 1e-12); }

static void t_spectrum(void)
{
    vnet_init(&v);
    std::mt19937 r(1);
    std::uniform_real_distribution<float> u(-1, 1);
    double off = 0, back = 0;
    for (int turn = 0; turn < 20; ++turn) {
        float x[VNET_N], z[2 * BINS];
        for (float &a : x) a = turn < VNET_N / 2 && turn % 2 ? cosf(PI2 * (float)(turn * (&a - x)) / VNET_N) : u(r);
        memcpy(z, x, sizeof x);
        to_spec(&v, z);
        for (int b = 0; b < BINS; ++b) {
            double re = 0, im = 0;
            for (int i = 0; i < VNET_N; ++i) re += x[i] * cos(2 * M_PI * b * i / VNET_N), im -= x[i] * sin(2 * M_PI * b * i / VNET_N);
            off = std::max(off, std::max(fabs(re - z[2 * b]), fabs(im - z[2 * b + 1])));
        }
        from_spec(&v, z);
        for (int i = 0; i < VNET_N; ++i) back = std::max(back, (double)fabsf(z[i] - x[i]));
    }
    CHECK(off < 2e-4, "a bin is off by %.6f", off);
    CHECK(back < 1e-5, "there and back: %.7f", back);
}

static void t_small(void)
{
    vnet_init(&v);
    double off = 0;
    for (double x = -60; x < 60; x += 0.00917) off = std::max(off, fabs(two_to((float)x) / pow(2, (float)x) - 1));
    CHECK(off < 2e-4, "2 to the x: off by %.6f of it", off);
    off = 0;
    for (double x = -30; x < 30; x += 0.00317) off = std::max(off, fabs(sig(&v, (float)x) - 1 / (1 + exp(-x))));
    CHECK(off < 6e-4, "the curve: off by %.6f", off);
    const float x[16] = { 0, 1, -1, 0.4f, -0.4f, 0.004f, -0.004f, 9, -9, 127 / 32.0f, -127 / 32.0f, 4, -4, 0.0157f, 2.5f, -2.5f };
    int8_t to[16];
    eight(x, 32, to, 16);
    for (int i = 0; i < 16; ++i) {
        const double want = std::max(-127.0, std::min(127.0, (double)x[i] * 32));
        CHECK(fabs(to[i] - want) <= 0.501, "%.3f in eight bits: %d", x[i], to[i]);
    }
    /* sixteen weights at a time give what one at a time does: every row of it is whole sixteens, at such an address */
    CHECK(!((uintptr_t)v.num & 15) && !((uintptr_t)v.num->x & 15) && !((uintptr_t)v.num->h & 15) && !((uintptr_t)v.num->o & 15) && VNET_HID % 16 == 0 && VNET_ROW % 16 == 0,
          "where the weights are");
    for (int m = 0; m < 3; ++m)
        for (int i = 0; i < VNET_HID; ++i)
            for (int k = VNET_BANDS; k < VNET_ROW; ++k) CHECK(!v.num->x[m][i][k], "a weight for a band there is not");
}

static void t_bands(void)
{
    vnet_init(&v);
    double least = 9, most = 0;
    for (int b = 0; b < BINS; ++b) {
        const double f = b * RATE / VNET_N, in = v.band[b] < 0 ? 0 : (v.band[b] < VNET_BANDS ? v.tri[b] : 0) + (v.band[b] > 0 ? 1 - v.tri[b] : 0);
        if (f > 250 && f < 7000) least = std::min(least, in), most = std::max(most, in);
        if (b) CHECK(v.band[b] >= v.band[b - 1] || v.band[b] < 0, "bin %d is in band %d, the one before in %d", b, v.band[b], v.band[b - 1]);
    }
    CHECK(least > 0.9999 && most < 1.0001, "a bin counts %.4f to %.4f in all", least, most);
    for (int i = 0; i < VNET_BANDS; ++i) CHECK(v.norm[i] > 0 && std::isfinite(v.norm[i]), "band %d: %.3f", i, v.norm[i]);
}

/* The gains set by hand: g0 alone, whatever is heard. */
static void by_hand(std::vector<std::pair<int, float>> up)
{
    vnet_init(&v);
    memset(v.num->os, 0, sizeof v.num->os);
    memset(v.num->ob, 0, sizeof v.num->ob);
    memset(v.num->g0, 0, sizeof v.num->g0);
    for (float &u : v.under) u = 0;
    for (const auto &a : up) v.num->g0[a.first] = a.second;
}

static std::vector<float> through(const std::vector<float> &x)
{
    std::vector<float> y(x.size());
    for (size_t i = 0; i + VNET_BLOCK <= x.size(); i += VNET_BLOCK) vnet_run(&v, &x[i], &y[i]);
    return y;
}

static void t_nothing(void)
{
    by_hand({});
    std::mt19937 r(2);
    std::normal_distribution<float> n(0, 0.1f);
    std::vector<float> x(64 * 400);
    for (float &a : x) a = n(r);
    const auto y = through(x);
    double off = 0;
    for (size_t i = VNET_LATE; i + 64 < x.size(); ++i) off = std::max(off, (double)fabsf(y[i] - x[i - VNET_LATE]));
    CHECK(off < 1e-4, "nothing done to it: off by %.6f", off);
    for (int i = 0; i < VNET_LATE; ++i) off = std::max(off, (double)fabsf(y[(size_t)i]) - 1e-5);
    CHECK(off < 1e-4, "before it: %.6f", off);
}

static double tone(double hz)
{
    std::vector<float> x(64 * 250);
    for (size_t i = 0; i < x.size(); ++i) x[i] = (float)(0.1 * sin(2 * M_PI * hz * (double)i / RATE));
    vnet_over(&v, true);
    const auto y = through(x);
    double e = 0;
    int n = 0;
    for (size_t i = 4000; i + 640 < y.size(); ++i) e += y[i] * y[i], ++n;
    return db(sqrt(2 * e / n) / 0.1);
}

static void t_gains(void)
{
    /* (the gains' places: 2900 Hz is the eighth, 5200 the thirteenth) */
    by_hand({ { 7, 12 }, { 12, -9 } });
    CHECK(fabs(v.num->at[7] - 2900) < 1 && fabs(v.num->at[12] - 5200) < 1, "%.0f, %.0f", v.num->at[7], v.num->at[12]);
    const double a = tone(2900), b = tone(5200), c = tone(1400), d = tone(2750), e = tone(4000);
    CHECK(a > 10 && a < 12.1 && b < -8 && b > -9.1, "2900 Hz %.1f dB, 5200 Hz %.1f dB", a, b);          /* (a bin is 62.5 Hz wide) */
    CHECK(fabs(c) < 0.1 && fabs(e) < 0.3 && d > 4 && d < 9, "1400 Hz %.2f dB, 4000 Hz %.2f, 2750 Hz %.1f", c, e, d);
    vnet_init(&v);
    const double lo = v.under[(int)(400 / 62.5 + 0.5)], at = v.num->at[0];
    CHECK(fabs(lo + 24 * log2(at / 375)) < 0.1, "375 Hz: %.1f dB under the first gain's", lo);
    CHECK(v.under[(int)(at / 62.5) + 1] == 0 && v.under[BINS - 1] == 0, "over it nothing");
}

/* The sound the learning net was asked about too (tools/voice_net/export.py). */
static std::vector<float> made_up(void)
{
    std::vector<float> x(16000);
    for (int i = 0; i < 16000; ++i) {
        const double t = i / 16000.0, w = 2 * M_PI * t, a = 0.5 - 0.5 * cos(5 * w);
        x[(size_t)i] = (float)(a * (0.10 * sin(220 * w) + 0.06 * sin(1310 * w + 1) + 0.05 * sin(2870 * w + 2)) + (1 - a) * 0.03 * sin(5000 * w + 40 * sin(37 * w)));
    }
    return x;
}

static void gains(float *g)                          /* the ones it set last */
{
    int8_t h8[VNET_HID];
    eight(v.h, VNET_HONE, h8, VNET_HID);
    for (int k = 0; k < VNET_GAINS; ++k) {
        double s = 0;
        for (int i = 0; i < VNET_HID; ++i) s += v.num->o[k][i] * h8[i];
        g[k] = (float)(v.num->g0[k] + K_SPAN * tanh((v.num->ob[k] + v.num->os[k] * s) / 4));
    }
}

static void t_think(void)
{
    vnet_init(&v);
    const auto x = made_up();
    std::vector<double> h(VNET_HID);
    double off = 0, far = 0, sum = 0;
    int n = 0, at = 0;
    for (int hop = 0; hop < 124; ++hop) {
        /* what it hears, in plain sums */
        double e[VNET_BANDS] = {}, in[VNET_N];
        for (int i = 0; i < VNET_N; ++i) {
            const int k = (hop - 1) * HOP + i;
            in[i] = (k < 0 ? 0 : x[(size_t)k]) * sin(M_PI * i / VNET_N);
        }
        for (int b = 0; b < BINS; ++b) {
            double re = 0, im = 0;
            for (int i = 0; i < VNET_N; ++i) re += in[i] * cos(2 * M_PI * b * i / VNET_N), im += in[i] * sin(2 * M_PI * b * i / VNET_N);
            const double p = re * re + im * im;
            if (v.band[b] < 0) continue;
            if (v.band[b] < VNET_BANDS) e[v.band[b]] += v.tri[b] * p;
            if (v.band[b] > 0) e[v.band[b] - 1] += (1 - v.tri[b]) * p;
        }
        for (int i = 0; i < VNET_BANDS; ++i) e[i] = (log10(e[i] * v.norm[i] + 1e-6) + 1.5) / 1.5;
        /* the net, nothing rounded */
        const auto *w = v.num;
        std::vector<double> to(VNET_HID);
        for (int i = 0; i < VNET_HID; ++i) {
            double s[3], m[3];
            for (int k = 0; k < 3; ++k) {
                s[k] = m[k] = 0;
                for (int j = 0; j < VNET_BANDS; ++j) s[k] += w->x[k][i][j] * e[j] * VNET_XONE;
                for (int j = 0; j < VNET_HID; ++j) m[k] += w->h[k][i][j] * h[(size_t)j] * VNET_HONE;
                s[k] *= w->xs[k][i], m[k] *= w->hs[k][i];
            }
            const double r = 1 / (1 + exp(-(w->b[0][i] + s[0] + m[0]))), z = 1 / (1 + exp(-(w->b[1][i] + s[1] + m[1])));
            to[(size_t)i] = (1 - z) * tanh(w->b[2][i] + s[2] + r * (w->b[3][i] + m[2])) + z * h[(size_t)i];
        }
        h = to;
        float y[VNET_BLOCK], g[VNET_GAINS];
        vnet_run(&v, &x[(size_t)(hop * HOP)], y);
        vnet_run(&v, &x[(size_t)(hop * HOP + VNET_BLOCK)], y);
        gains(g);
        for (int k = 0; k < VNET_GAINS; ++k) {
            double s = 0;
            for (int i = 0; i < VNET_HID; ++i) s += w->o[k][i] * h[(size_t)i] * VNET_HONE;
            const double want = w->g0[k] + K_SPAN * tanh((w->ob[k] + w->os[k] * s) / 4);
            off = std::max(off, fabs(g[k] - want));
        }
        if (at < WANT_N && hop == WANT_AT[at]) {
            for (int k = 0; k < VNET_GAINS; ++k) far = std::max(far, fabs((double)g[k] - WANT[at][k])), sum += pow(g[k] - WANT[at][k], 2), ++n;
            ++at;
        }
    }
    CHECK(off < 1.5, "its gains against plain sums: %.2f dB off at the most", off);
    CHECK(at == WANT_N && sqrt(sum / n) < 0.6 && far < 2.5, "against the net as it was learned: %.2f dB off, %.2f at the most (%d looks)", sqrt(sum / n), far, at);
    printf("the net: %.2f dB off plain sums at the most, %.2f dB off the one that was learned (at the most %.2f)\n", off, sqrt(sum / n), far);
}

static void t_over(void)
{
    const auto x = made_up();
    vnet_init(&v);
    const auto a = through(x);
    vnet_over(&v, true);
    const auto b = through(x);
    CHECK(a == b, "after a word before it: another sound");
    /* not the same talker, or the same one with a hole: what he said before the hole is remembered */
    vnet_over(&v, false);
    CHECK(std::any_of(v.h, v.h + VNET_HID, [](float f) { return f != 0; }), "the same talker, forgotten");
    const std::vector<float> still(64 * 20);
    const auto c = through(still);
    CHECK(*std::max_element(c.begin(), c.end()) == 0, "what went before is in it");
    double most = 0;
    std::mt19937 r(3);
    for (int b = 0; b < 4000; ++b) {                 /* whatever comes */
        float in[VNET_BLOCK], out[VNET_BLOCK];
        for (float &f : in) f = b % 100 < 10 ? (r() % 2 ? 1.0f : -1.0f) : b % 100 < 20 ? 0 : (float)((double)r() / 4294967296.0 - 0.5);
        vnet_run(&v, in, out);
        for (float f : out) most = std::isfinite(f) ? std::max(most, (double)fabsf(f)) : 1e9;
    }
    CHECK(most < 1000, "anything at all: %.0f", most);
}

static void t_cut(void)
{
    static vcut_t c;
    std::mt19937 r(4);
    std::normal_distribution<double> n;
    std::vector<double> x(6000);
    double s = 0;
    for (double &a : x) s = 0.6 * s + n(r), a = 0.9 * s;
    /* plain */
    std::vector<double> band(VCUT_TAPS), z(x);
    vcut_init(&c);
    for (int i = 0; i < VCUT_TAPS; ++i) band[(size_t)i] = c.band[i];
    CHECK(c.band[0] == c.band[VCUT_TAPS - 1], "its filter is the same both ways");
    auto at = [&](double hz) {
        double a = 0;
        for (int i = 0; i < VCUT_TAPS; ++i) a += band[(size_t)i] * cos(2 * M_PI * hz * (i - VCUT_TAPS / 2) / 48000);
        return db(fabs(a));
    };
    CHECK(fabs(at(4100)) < 0.3 && fabs(at(8000)) < 0.6 && at(800) < -20 && at(13000) < -20, "its filter: 800 Hz %.1f dB, 4100 %.2f, 8000 %.2f, 13000 %.1f", at(800), at(4100), at(8000), at(13000));
    for (int t = 0; t < VCUT_TURNS; ++t) {
        std::vector<double> y(z.size() + VCUT_TAPS);
        for (size_t i = 0; i < z.size(); ++i) {
            const double in = std::max(-1.0, std::min(1.0, z[i])), e = z[i] - in;
            y[i + VCUT_TAPS / 2] += in;
            for (int k = 0; k < VCUT_TAPS; ++k) y[i + (size_t)k] += e * band[(size_t)k];
        }
        y.resize(z.size());
        z = y;
    }
    for (double &a : z) a = std::max(-1.0, std::min(1.0, a));
    /* (z is as late as it is, the cut takes 47 samples a turn) */
    for (const int piece : { 192, 64, 1, 0 }) {
        vcut_over(&c);
        std::vector<float> y(x.begin(), x.end());
        for (size_t i = 0; i < y.size();) {
            const int k = std::min((int)(y.size() - i), piece ? piece : 1 + (int)(r() % VCUT_MOST));
            vcut_run(&c, &y[i], k);
            i += (size_t)k;
        }
        double off = 0, most = 0;
        for (size_t i = 0; i < y.size(); ++i) off = std::max(off, fabs(y[i] - z[i])), most = std::max(most, (double)fabsf(y[i]));
        CHECK(off < 1e-4 && most <= 1, "in pieces of %d: off by %.6f, at the most %.4f", piece, off, most);
    }
    /* quieter than the ends it goes through as it is */
    vcut_over(&c);
    const uint32_t peaks = c.peaks;
    std::vector<float> q(960), o;
    for (size_t i = 0; i < q.size(); ++i) q[i] = (float)(0.99 * sin(0.3 * (double)i));
    o = q;
    for (size_t i = 0; i < o.size(); i += 192) vcut_run(&c, &o[i], 192);
    double off = 0;
    for (size_t i = VCUT_LATE; i < o.size(); ++i) off = std::max(off, (double)fabsf(o[i] - q[i - VCUT_LATE]));
    CHECK(off == 0 && c.peaks == peaks, "a quiet one: changed by %.6f", off);
}

int main(void)
{
    t_spectrum();
    t_small();
    t_bands();
    t_nothing();
    t_gains();
    t_think();
    t_over();
    t_cut();
    printf("%d of %d checks passed\n", g_checks - g_fails, g_checks);
    return g_fails != 0;
}
