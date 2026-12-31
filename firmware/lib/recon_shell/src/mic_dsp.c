/**
 * mic_dsp.c - the ROTOR MIC module's signal processing (mic_dsp.h). Plain C, host-tested
 * (test/host/mic_dsp_test.cpp): the FFT against a plain DFT, a sine's level and bin, a rotor-like
 * harmonic comb, the silence floor, the trigger, the folding.
 */
#include "mic_dsp.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ------------------------------------------------------------ DC blocker */
void mic_dc_init(mic_dc_t *d, float r)
{
    d->r = r;
    d->x1 = d->y1 = 0.0f;
}

void mic_dc_run(mic_dc_t *d, const int16_t *in, int16_t *out, int n)
{
    float x1 = d->x1, y1 = d->y1, r = d->r;
    for (int i = 0; i < n; ++i) {
        float x = (float)in[i];
        float y = x - x1 + r * y1;
        x1 = x;
        y1 = y;
        float o = y < 0.0f ? y - 0.5f : y + 0.5f;
        out[i] = o > 32767.0f ? 32767 : o < -32768.0f ? -32768 : (int16_t)o;
    }
    d->x1 = x1;
    d->y1 = y1;
}

/* ------------------------------------------------------------ the FFT */
#define M MIC_BINS                           /* the complex FFT's size */
#define LOG2M 10

bool mic_fft_init(mic_fft_t *f, void *(*alloc)(size_t bytes))
{
    memset(f, 0, sizeof *f);
    f->win = (float *)alloc(MIC_FFT_N * sizeof(float));
    f->cs = (float *)alloc(M / 2 * sizeof(float));
    f->sn = (float *)alloc(M / 2 * sizeof(float));
    f->scs = (float *)alloc(M * sizeof(float));
    f->ssn = (float *)alloc(M * sizeof(float));
    f->rev = (uint16_t *)alloc(M * sizeof(uint16_t));
    f->z = (float *)alloc(2 * M * sizeof(float));
    if (!f->win || !f->cs || !f->sn || !f->scs || !f->ssn || !f->rev || !f->z) return false;
    for (int i = 0; i < MIC_FFT_N; ++i) f->win[i] = (float)(0.5 - 0.5 * cos(2.0 * M_PI * i / MIC_FFT_N));
    for (int k = 0; k < M / 2; ++k) {        /* exp(-2 pi i k / M) */
        f->cs[k] = (float)cos(2.0 * M_PI * k / M);
        f->sn[k] = (float)-sin(2.0 * M_PI * k / M);
    }
    for (int k = 0; k < M; ++k) {            /* exp(-2 pi i k / N) */
        f->scs[k] = (float)cos(2.0 * M_PI * k / MIC_FFT_N);
        f->ssn[k] = (float)-sin(2.0 * M_PI * k / MIC_FFT_N);
    }
    for (int i = 0; i < M; ++i) {
        unsigned r = 0;
        for (int b = 0; b < LOG2M; ++b)
            if (i & (1 << b)) r |= 1u << (LOG2M - 1 - b);
        f->rev[i] = (uint16_t)r;
    }
    return true;
}

/* In place, radix 2, decimation in time: z already in bit-reversed order. */
static void fft_c(const mic_fft_t *f, float *z)
{
    for (int len = 2; len <= M; len <<= 1) {
        int half = len >> 1, step = M / len;
        for (int i = 0; i < M; i += len) {
            for (int j = 0; j < half; ++j) {
                float wr = f->cs[j * step], wi = f->sn[j * step];
                float *a = z + 2 * (i + j), *b = z + 2 * (i + j + half);
                float tr = b[0] * wr - b[1] * wi, ti = b[0] * wi + b[1] * wr;
                b[0] = a[0] - tr;
                b[1] = a[1] - ti;
                a[0] += tr;
                a[1] += ti;
            }
        }
    }
}

/* The power of every bin, as dB (db) or codes (codes): whichever is not NULL. */
static void fft_power(mic_fft_t *f, const int16_t *x, float *db, uint8_t *codes)
{
    /* z[n] = x[2n] + i x[2n+1], windowed and scaled to full scale = 1, in bit-reversed order */
    const float s = 1.0f / 32768.0f;
    for (int n = 0; n < M; ++n) {
        int r = f->rev[n];
        f->z[2 * r] = x[2 * n] * s * f->win[2 * n];
        f->z[2 * r + 1] = x[2 * n + 1] * s * f->win[2 * n + 1];
    }
    fft_c(f, f->z);
    /* the split: X[k] = E[k] + W^k O[k], E = (Z[k] + conj Z[M-k]) / 2, O = -i (Z[k] - conj Z[M-k]) / 2.
     * A sine of amplitude A centred in bin k gives |X[k]| = A N / 4 (Hann's sum is N / 2). */
    const float norm = 16.0f / ((float)MIC_FFT_N * (float)MIC_FFT_N);
    for (int k = 0; k < M; ++k) {
        int kc = k ? M - k : 0;
        float zr = f->z[2 * k], zi = f->z[2 * k + 1], cr = f->z[2 * kc], ci = -f->z[2 * kc + 1];
        float er = 0.5f * (zr + cr), ei = 0.5f * (zi + ci);
        float dr = 0.5f * (zr - cr), di = 0.5f * (zi - ci);
        float or_ = di, oi = -dr;                    /* -i (dr + i di) */
        float wr = f->scs[k], wi = f->ssn[k];
        float xr = er + or_ * wr - oi * wi, xi = ei + or_ * wi + oi * wr;
        float p = (xr * xr + xi * xi) * norm;
        float d = p > 1e-20f ? 10.0f * log10f(p) : -200.0f;
        if (db) db[k] = d;
        if (codes) codes[k] = mic_code(d);
    }
}

void mic_fft_db(mic_fft_t *f, const int16_t *x, float *db) { fft_power(f, x, db, NULL); }

void mic_fft_codes(mic_fft_t *f, const int16_t *x, uint8_t *codes) { fft_power(f, x, NULL, codes); }

/* ------------------------------------------------------------ floor and peak */
uint8_t mic_floor(const uint8_t *codes, int lo, int hi, int pct)
{
    if (lo < 0) lo = 0;
    if (hi <= lo) return 0;
    uint16_t h[256];
    memset(h, 0, sizeof h);
    for (int i = lo; i < hi; ++i) h[codes[i]]++;
    int want = (hi - lo) * pct / 100, seen = 0;
    for (int v = 0; v < 256; ++v) {
        seen += h[v];
        if (seen > want) return (uint8_t)v;
    }
    return 255;
}

int mic_peak(const uint8_t *codes, int lo, int hi, float *bin)
{
    if (lo < 1) lo = 1;
    if (hi <= lo) return -1;
    int k = lo;
    for (int i = lo + 1; i < hi; ++i)
        if (codes[i] > codes[k]) k = i;
    float a = codes[k - 1], b = codes[k], c = codes[k + 1];
    float den = a - 2.0f * b + c, d = 0.0f;
    if (den < 0.0f) d = 0.5f * (a - c) / den;
    if (d > 0.5f) d = 0.5f;
    if (d < -0.5f) d = -0.5f;
    if (bin) *bin = k + d;
    return codes[k];
}

/* ------------------------------------------------------------ folding */
void mic_fold_map(int bins, float bin_hz, float span_hz, int ncols, int16_t *k0, int16_t *k1)
{
    for (int c = 0; c < ncols; ++c) {
        /* the bins centred in this column, so each bin is in one column only (a line stays one
         * column wide); none when columns are narrower than bins: the one under its middle */
        float f0 = span_hz * c / ncols, f1 = span_hz * (c + 1) / ncols;
        int a = (int)ceilf(f0 / bin_hz - 1e-4f), b = (int)ceilf(f1 / bin_hz - 1e-4f) - 1;
        if (b < a) a = b = (int)floorf((f0 + f1) * 0.5f / bin_hz + 0.5f);
        if (a >= bins) a = b = -1;
        else if (b >= bins) b = bins - 1;
        k0[c] = (int16_t)a;
        k1[c] = (int16_t)b;
    }
}

void mic_fold_mapped(const uint8_t *codes, const int16_t *k0, const int16_t *k1, uint8_t *cols, int ncols)
{
    for (int c = 0; c < ncols; ++c) {
        int a = k0[c], b = k1[c];
        if (a < 0) {
            cols[c] = 0;
            continue;
        }
        uint8_t m = codes[a];
        for (int k = a + 1; k <= b; ++k)
            if (codes[k] > m) m = codes[k];
        cols[c] = m;
    }
}

void mic_fold(const uint8_t *codes, int bins, float bin_hz, float span_hz, uint8_t *cols, int ncols)
{
    int16_t k0[MIC_FOLD_MAX], k1[MIC_FOLD_MAX];
    if (ncols > MIC_FOLD_MAX) ncols = MIC_FOLD_MAX;
    mic_fold_map(bins, bin_hz, span_hz, ncols, k0, k1);
    mic_fold_mapped(codes, k0, k1, cols, ncols);
}

int mic_hz_col(float hz, float span_hz, int ncols)
{
    if (hz < 0.0f || hz > span_hz) return -1;
    int c = (int)(hz * ncols / span_hz);
    return c >= ncols ? ncols - 1 : c;
}

/* ------------------------------------------------------------ the scope */
int mic_trigger(const int16_t *s, int n, int want, int hyst)
{
    int last = n - want;
    if (last < 1) return 0;
    int found = -1;
    bool armed = false;
    for (int t = 1; t <= last; ++t) {
        if (s[t - 1] < -hyst) armed = true;
        if (armed && s[t - 1] < 0 && s[t] >= 0) {
            found = t;
            armed = false;
        }
    }
    return found >= 0 ? found : last;
}

void mic_scope_cols(const int16_t *s, int n, int ncols, int16_t *mn, int16_t *mx)
{
    for (int c = 0; c < ncols; ++c) {
        int i0 = (int)((long)n * c / ncols), i1 = (int)((long)n * (c + 1) / ncols);
        if (i1 <= i0) i1 = i0 + 1;
        int16_t lo = s[i0], hi = s[i0];
        for (int i = i0 + 1; i <= i1 && i < n; ++i) {     /* and the next slice's first: no gaps */
            if (s[i] < lo) lo = s[i];
            if (s[i] > hi) hi = s[i];
        }
        mn[c] = lo;
        mx[c] = hi;
    }
}

float mic_rms_db(const int16_t *s, int n)
{
    if (n <= 0) return -140.0f;
    double acc = 0.0;
    for (int i = 0; i < n; ++i) acc += (double)s[i] * s[i];
    double rms = sqrt(acc / n) / 32768.0;
    if (rms <= 1e-7) return -140.0f;
    float db = (float)(20.0 * log10(rms * 1.41421356237));
    return db < -140.0f ? -140.0f : db;
}

float mic_peak_db(const int16_t *s, int n)
{
    int m = 0;
    for (int i = 0; i < n; ++i) {
        int a = s[i] < 0 ? -s[i] : s[i];
        if (a > m) m = a;
    }
    if (!m) return -140.0f;
    return (float)(20.0 * log10(m / 32768.0));
}
