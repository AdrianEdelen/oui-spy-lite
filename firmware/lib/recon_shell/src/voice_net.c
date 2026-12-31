/**
 * voice_net.c - makes a voice readable out of the Recon's beeper (voice_net.h).
 */
#ifdef __XTENSA__
#pragma GCC optimize ("O2")          /* (a few hundred microseconds, every 8 ms) */
#endif

#include "voice_net.h"

#include <math.h>
#include <string.h>

#include "voice_net_data.h"

#define RATE  16000.0f
#define PI2   6.2831853f
#define HOP   VNET_HOP
#define BINS  VNET_BINS

/* ------------------------------------------------------------ the small sums */
/* 2 to the x, within two ten-thousandths; x from -60 on. */
static inline float two_to(float x)
{
    const int i = (int)(x + 64) - 64;
    const float f = x - (float)i;
    union { float f; int32_t i; } u = { 1 + f * (0.6931472f + f * (0.2402265f + f * (0.0555051f + f * (0.0096181f + f * 0.0013333f)))) };
    u.i += i * (1 << 23);
    return u.f;
}

/* A row of weights by what they are to weigh, 8 bits each, both at an address of sixteens: n of them, sixteens too. */
static inline float row(const int8_t *w, const int8_t *x, int n)
{
    int32_t s = 0;
#ifdef __XTENSA__                    /* (the S3's own: sixteen in three steps) */
    __asm__ volatile("ee.zero.accx");
    do __asm__ volatile("ee.vld.128.ip q0, %0, 16\n\tee.vld.128.ip q1, %1, 16\n\tee.vmulas.s8.accx q0, q1" : "+r"(w), "+r"(x) : : "memory");
    while (n -= 16);
    __asm__ volatile("ee.srs.accx %0, %1, 0" : "=r"(s) : "r"(0));
#else
    do s += *w++ * *x++;
    while (--n);
#endif
    return (float)s;
}

/* n numbers to 8 bits: `of` each. */
static inline void eight(const float *x, float of, int8_t *to, int n)
{
    for (int i = 0; i < n; ++i) {
        const float v = x[i] * of;
        to[i] = (int8_t)(v > 127 ? 127 : v < -127 ? -127 : (int)(v + (v < 0 ? -0.5f : 0.5f)));
    }
}

static inline float sig(const vnet_t *v, float x)
{
    x = (x < -7.99f ? -7.99f : x > 7.99f ? 7.99f : x) * 16 + 128;
    const int i = (int)x;
    return v->sig[i] + (x - (float)i) * (v->sig[i + 1] - v->sig[i]);
}

/* The transform of HOP complex numbers, in place. way: 1 to the spectrum, -1 back (not divided). */
static void fft(const vnet_t *v, float *z, float way)
{
    for (int i = 0, j = 0; i < HOP; ++i) {           /* (j: i with its bits the other way round) */
        if (j > i) {
            const float a = z[2 * i], b = z[2 * i + 1];
            z[2 * i] = z[2 * j];
            z[2 * i + 1] = z[2 * j + 1];
            z[2 * j] = a;
            z[2 * j + 1] = b;
        }
        int m = HOP / 2;
        for (; m && (j & m); m >>= 1) j ^= m;
        j |= m;
    }
    for (int half = 1; half < HOP; half *= 2) {
        const int step = HOP / (2 * half);
        for (int k = 0; k < half; ++k) {
            const float c = v->turn[2 * k * step], s = -way * v->turn[2 * k * step + 1];
            float *a = z + 2 * k, *b = a + 2 * half;
            int n = step;
            do {
                const float x = b[0] * c - b[1] * s, y = b[0] * s + b[1] * c;
                b[0] = a[0] - x;
                b[1] = a[1] - y;
                a[0] += x;
                a[1] += y;
                a += 4 * half;
                b += 4 * half;
            } while (--n);
        }
    }
}

/* 2 HOP samples to BINS of their spectrum (re, im), and back, in place: z has room for 2 BINS. */
static void to_spec(const vnet_t *v, float *z)
{
    fft(v, z, 1);
    z[2 * HOP] = z[0];
    z[2 * HOP + 1] = z[1];
    for (int k = 0; k <= HOP / 2; ++k) {
        float *a = z + 2 * k, *b = z + 2 * (HOP - k);
        const float er = 0.5f * (a[0] + b[0]), ei = 0.5f * (a[1] - b[1]), dr = 0.5f * (a[1] + b[1]), di = 0.5f * (b[0] - a[0]);
        const float c = v->split[2 * k], s = v->split[2 * k + 1], tr = dr * c + di * s, ti = di * c - dr * s;
        a[0] = er + tr;
        a[1] = ei + ti;
        b[0] = er - tr;
        b[1] = ti - ei;
    }
}

static void from_spec(const vnet_t *v, float *z)
{
    for (int k = 0; k <= HOP / 2; ++k) {
        float *a = z + 2 * k, *b = z + 2 * (HOP - k);
        const float er = a[0] + b[0], ei = a[1] - b[1], dr = a[0] - b[0], di = a[1] + b[1];
        const float c = v->split[2 * k], s = v->split[2 * k + 1], tr = dr * c - di * s, ti = di * c + dr * s;
        a[0] = er - ti;
        a[1] = ei + tr;
        b[0] = er + ti;
        b[1] = tr - ei;
    }
    fft(v, z, -1);
    for (int i = 0; i < 2 * HOP; ++i) z[i] *= 0.5f / HOP;
}

/* ------------------------------------------------------------ the net */
static float mel(float f) { return 2595 * log10f(1 + f / 700); }

void vnet_init(vnet_t *v)
{
    memset(v, 0, sizeof *v);
    v->num = (vnet_num_t *)(((uintptr_t)v->room + 15) & ~(uintptr_t)15);
    memcpy(v->num, &k_num, sizeof k_num);
    const float *k_at = v->num->at;
    for (int i = 0; i < VNET_N; ++i) v->win[i] = sinf(PI2 / 2 * (float)i / VNET_N);
    for (int i = 0; i < HOP / 2; ++i) {
        v->turn[2 * i] = cosf(PI2 * (float)i / HOP);
        v->turn[2 * i + 1] = sinf(PI2 * (float)i / HOP);
    }
    for (int i = 0; i <= HOP / 2; ++i) {
        v->split[2 * i] = cosf(PI2 * (float)i / VNET_N);
        v->split[2 * i + 1] = sinf(PI2 * (float)i / VNET_N);
    }
    for (int i = 0; i <= 256; ++i) v->sig[i] = 1 / (1 + expf(8 - (float)i / 16));
    /* 24 bands, as far apart as an ear has them, each a triangle into its neighbours' middles */
    const float lo = mel(150), by = (mel(7800) - lo) / (VNET_BANDS + 1);
    float edge[VNET_BANDS + 2];
    for (int i = 0; i < VNET_BANDS + 2; ++i) edge[i] = 700 * (powf(10, (lo + by * (float)i) / 2595) - 1);
    float sum[VNET_BANDS + 1] = { 0 };
    for (int b = 0; b < BINS; ++b) {
        const float f = (float)b * RATE / VNET_N;
        int i = -1;
        while (i < VNET_BANDS + 1 && f >= edge[i + 1]) ++i;
        v->band[b] = (int8_t)(i < 0 || i > VNET_BANDS ? -1 : i);
        if (v->band[b] < 0) continue;
        v->tri[b] = (f - edge[i]) / (edge[i + 1] - edge[i]);
        if (i < VNET_BANDS) sum[i] += v->tri[b];
        if (i > 0) sum[i - 1] += 1 - v->tri[b];
    }
    for (int i = 0; i < VNET_BANDS; ++i) v->norm[i] = 1 / sum[i];
    /* between two gains in straight lines over the octaves; under the first one 24 dB down an octave */
    for (int b = 0; b < BINS; ++b) {
        const float f = log2f(fmaxf((float)b * RATE / VNET_N, 60));
        int k = 0;
        while (k < VNET_GAINS - 2 && f > log2f(k_at[k + 1])) ++k;
        const float a = log2f(k_at[k]), p = (f - a) / (log2f(k_at[k + 1]) - a);
        v->gain[b] = (int8_t)k;
        v->part[b] = p > 1 ? 1 : p > 0 ? p : 0;
        v->under[b] = p < 0 && k == 0 ? -24 * (a - f) : 0;
    }
}

void vnet_over(vnet_t *v, bool all)
{
    memset(v->in, 0, sizeof v->in);
    memset(v->over, 0, sizeof v->over);
    memset(v->out, 0, sizeof v->out);
    memset(v->spec, 0, sizeof v->spec);
    if (all) memset(v->h, 0, sizeof v->h);
    v->fill = 0;
}

/* What it heard (VNET_BANDS) into what it remembers, and the gains (dB) it wants. */
static void think(vnet_t *v, const float *x, float *g)
{
    const vnet_num_t *w = v->num;
    float *h = v->h;
    int8_t x8[VNET_ROW] __attribute__((aligned(16))) = { 0 }, h8[VNET_HID] __attribute__((aligned(16)));
    eight(x, VNET_XONE, x8, VNET_BANDS);
    eight(h, VNET_HONE, h8, VNET_HID);
    for (int i = 0; i < VNET_HID; ++i) {
        const float r = sig(v, w->b[0][i] + w->xs[0][i] * row(w->x[0][i], x8, VNET_ROW) + w->hs[0][i] * row(w->h[0][i], h8, VNET_HID));
        const float z = sig(v, w->b[1][i] + w->xs[1][i] * row(w->x[1][i], x8, VNET_ROW) + w->hs[1][i] * row(w->h[1][i], h8, VNET_HID));
        const float t = w->b[2][i] + w->xs[2][i] * row(w->x[2][i], x8, VNET_ROW) + r * (w->b[3][i] + w->hs[2][i] * row(w->h[2][i], h8, VNET_HID));
        h[i] = (1 - z) * (2 * sig(v, 2 * t) - 1) + z * h[i];
    }
    eight(h, VNET_HONE, h8, VNET_HID);
    for (int k = 0; k < VNET_GAINS; ++k)
        g[k] = w->g0[k] + K_SPAN * (2 * sig(v, 0.5f * (w->ob[k] + w->os[k] * row(w->o[k], h8, VNET_HID))) - 1);
}

static void hop(vnet_t *v)
{
    float z[2 * BINS], e[VNET_BANDS + 1] = { 0 }, g[VNET_GAINS];
    for (int i = 0; i < VNET_N; ++i) z[i] = v->in[i] * v->win[i];
    to_spec(v, z);
    for (int b = 0; b < BINS; ++b) {
        const int i = v->band[b];
        if (i < 0) continue;
        const float p = z[2 * b] * z[2 * b] + z[2 * b + 1] * z[2 * b + 1], up = v->tri[b] * p;
        e[i] += up;
        if (i > 0) e[i - 1] += p - up;
    }
    v->at = v->at < VNET_AHEAD ? v->at + 1 : 0;
    memcpy(v->spec[v->at], z, sizeof z);
    for (int i = 0; i < VNET_BANDS; ++i) e[i] = (log10f(e[i] * v->norm[i] + 1e-6f) + 1.5f) * (1 / 1.5f);
    think(v, e, g);

    const float *s = v->spec[v->at < VNET_AHEAD ? v->at + 1 : 0];            /* the oldest: VNET_AHEAD hops ago */
    for (int b = 0; b < BINS; ++b) {
        const float *k = g + v->gain[b], a = two_to((k[0] + v->part[b] * (k[1] - k[0]) + v->under[b]) * 0.1660964f);
        z[2 * b] = s[2 * b] * a;
        z[2 * b + 1] = s[2 * b + 1] * a;
    }
    from_spec(v, z);
    for (int i = 0; i < HOP; ++i) {
        v->out[i] = v->over[i] + z[i] * v->win[i];
        v->over[i] = z[HOP + i] * v->win[HOP + i];
    }
}

void vnet_run(vnet_t *v, const float *in, float *out)
{
    memcpy(v->in + HOP + v->fill, in, VNET_BLOCK * sizeof(float));
    v->fill += VNET_BLOCK;
    if (v->fill == HOP) {
        hop(v);
        memmove(v->in, v->in + HOP, HOP * sizeof(float));
        v->fill = 0;
        memcpy(out, v->out, VNET_BLOCK * sizeof(float));
    } else {
        memcpy(out, v->out + VNET_BLOCK, VNET_BLOCK * sizeof(float));
    }
}

/* ------------------------------------------------------------ the cut */
void vcut_init(vcut_t *c)
{
    memset(c, 0, sizeof *c);
    for (int i = 0; i < VCUT_TAPS; ++i) c->band[i] = k_cut[i < VCUT_TAPS / 2 ? i : VCUT_TAPS - 1 - i];
}

void vcut_over(vcut_t *c) { memset(c->tail, 0, sizeof c->tail); }

void vcut_run(vcut_t *c, float *x, int n)
{
    float *w = c->work;
    for (int t = 0; t < VCUT_TURNS; ++t) {
        memcpy(w, c->tail[t], sizeof c->tail[t]);
        memset(w + VCUT_TAPS - 1, 0, (size_t)n * sizeof(float));
        for (int i = 0; i < n; ++i) {
            const float u = x[i];
            if (u <= 1 && u >= -1) {
                w[i + VCUT_TAPS / 2] += u;
                continue;
            }
            const float z = u > 0 ? 1 : -1, e = u - z;
            w[i + VCUT_TAPS / 2] += z;
            float *to = w + i;
            const float *h = c->band;
            int k = VCUT_TAPS;
            do *to++ += e * *h++;
            while (--k);
            ++c->peaks;
        }
        memcpy(x, w, (size_t)n * sizeof(float));
        memcpy(c->tail[t], w + n, sizeof c->tail[t]);
    }
    for (int i = 0; i < n; ++i) x[i] = x[i] > 1 ? 1 : x[i] < -1 ? -1 : x[i];
}
