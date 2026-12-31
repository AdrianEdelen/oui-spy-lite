/**
 * mic_rotor.c - a possible rotor in the ROTOR MIC module's waterfall rows (mic_rotor.h).
 */
#include "mic_rotor.h"

#include <math.h>
#include <string.h>

#define PK_MAX   40                  /* tonal peaks kept from a spectrum, the strongest */
#define PK_MIN   6                   /* a peak's rise over both its sides, codes (3 dB: a far rotor's lines in wind) */
#define PK_CAP   30.0f               /* a harmonic counts at most this (15 dB) in a score */
#define TOL      0.015f              /* a harmonic is where it should be to 1.5 % (or 0.8 bin) */
#define NEAR     0.08f               /* a track follows its comb within 8 % (a drone speeding up or slowing) */

typedef struct {
    float f;                         /* Hz */
    float p;                         /* rise over its sides, codes */
} pk_t;

/* The tonal peaks of c[0 .. n-1], sorted by frequency: local maxima at least PK_MIN over the
 * mean of both sides' bins 3 and 4 away (a Hann window's main lobe is 2 bins wide), placed between
 * bins by a parabola. The mean, not the higher side: a rotor's low lines sit on a slope (wind,
 * traffic, a room's or a loudspeaker's bass: 20 dB of tilt under 300 Hz), and against the higher
 * side they never stood out. */
static int peaks(const uint8_t *c, int n, float bh, pk_t *pk)
{
    int k0 = (int)(70.0f / bh), k1 = n - 5, np = 0;
    if (k0 < 5) k0 = 5;
    for (int k = k0; k < k1; ++k) {
        int v = c[k];
        if (v < c[k - 1] || v <= c[k + 1]) continue;
        int l = c[k - 4] + c[k - 3], r = c[k + 3] + c[k + 4];
        int p2 = 2 * v - (l + r) / 2;
        if (p2 < 2 * PK_MIN) continue;
        float a = c[k - 1], b = (float)v, d = c[k + 1], den = a - 2.0f * b + d, off = 0.0f;
        if (den < 0.0f) off = 0.5f * (a - d) / den;
        if (off > 0.5f) off = 0.5f;
        if (off < -0.5f) off = -0.5f;
        pk_t e = { (k + off) * bh, p2 * 0.5f };
        if (np < PK_MAX) {
            pk[np++] = e;
        } else {                     /* full: it takes the weakest one's place */
            int w = 0;
            for (int i = 1; i < np; ++i)
                if (pk[i].p < pk[w].p) w = i;
            if (e.p > pk[w].p) pk[w] = e;
        }
    }
    for (int i = 1; i < np; ++i) {   /* by frequency (the replacing may have mixed them) */
        pk_t e = pk[i];
        int j = i - 1;
        while (j >= 0 && pk[j].f > e.f) {
            pk[j + 1] = pk[j];
            --j;
        }
        pk[j + 1] = e;
    }
    return np;
}

/* The peak nearest f, -1 if none within tol. */
static int nearest(const pk_t *pk, int np, float f, float tol)
{
    int lo = 0, hi = np;
    while (lo < hi) {                /* the first peak at or above f */
        int m = (lo + hi) / 2;
        if (pk[m].f < f) lo = m + 1;
        else hi = m;
    }
    int best = -1;
    float bd = tol;
    for (int j = lo - 1; j <= lo; ++j) {
        if (j < 0 || j >= np) continue;
        float d = fabsf(pk[j].f - f);
        if (d <= bd) {
            bd = d;
            best = j;
        }
    }
    return best;
}

static float tol_at(float f, float bh)
{
    float t = TOL * f;
    return t < 0.8f * bh ? 0.8f * bh : t;
}

/* The comb over f0: its score and what it found. The harmonics found add their rise (capped),
 * the missing ones cost 3 dB among the first six and 1 dB above: a comb with gaps loses to the
 * one with none (the octave below a real fundamental has every other line missing). */
static void comb_at(const pk_t *pk, int np, float f0, float bh, mic_comb_t *out)
{
    int H = (int)(MIC_ROTOR_F_HI / f0);
    if (H > MIC_ROTOR_HARM) H = MIC_ROTOR_HARM;
    float score = 0.0f, rise = 0.0f, fw = 0.0f, w = 0.0f, odd = 0.0f, even = 0.0f;
    int m = 0, low = 0;
    uint32_t mask = 0;
    for (int h = 1; h <= H; ++h) {
        float t = h * f0;
        int j = nearest(pk, np, t, tol_at(t, bh));
        if (j < 0) {
            score -= h <= 6 ? 6.0f : 2.0f;
            continue;
        }
        float p = pk[j].p;
        score += p > PK_CAP ? PK_CAP : p;
        rise += p;
        if (h & 1) odd += p;
        else even += p;
        m++;
        if (h <= 4) low++;
        mask |= 1u << (h - 1);
        float wt = h * (p > PK_CAP ? PK_CAP : p);   /* a high harmonic places f0 finer */
        fw += wt * pk[j].f / h;
        w += wt;
    }
    out->f0 = w > 0.0f ? fw / w : f0;
    out->matched = m;
    out->low = low;
    out->rise = m ? rise / m * 0.5f : 0.0f;
    out->score = score;
    out->odd = odd;
    out->even = even;
    out->hmask = mask;
}

/* Four harmonics or more, two of them among the first four (the mean-side peaks find more lines
 * in noise: three could line up by chance). */
static bool usable(const mic_comb_t *c)
{
    return c->matched >= 4 && c->low >= 2 && c->f0 >= MIC_ROTOR_F0_MIN && c->f0 <= MIC_ROTOR_F0_MAX;
}

/* The octave below a rotor: every other line its own, the odd ones faint (noise that happened to
 * sit there). Then the comb at twice it is the rotor's. */
static void octave_up(const pk_t *pk, int np, float bh, mic_comb_t *c)
{
    if (c->odd >= 0.5f * c->even || 2.0f * c->f0 > MIC_ROTOR_F0_MAX) return;
    mic_comb_t up;
    comb_at(pk, np, 2.0f * c->f0, bh, &up);
    if (usable(&up)) *c = up;
}

/* Lines half-way (or a third of the way) between the comb's, as strong as half of its own: its
 * real fundamental is lower (hum, an engine, a voice's comb taken at its second or third
 * harmonic); that one is scored as a comb of its own when it is in range. */
static bool lower_fundamental(const pk_t *pk, int np, const mic_comb_t *c, float bh)
{
    float pmin = c->rise * 2.0f * 0.5f;                      /* half the comb's mean rise, codes */
    if (pmin < PK_MIN) pmin = PK_MIN;
    int H = (int)(MIC_ROTOR_F_HI / c->f0);
    if (H > MIC_ROTOR_HARM) H = MIC_ROTOR_HARM;
    int half = 0, third = 0;
    for (int h = 0; h < H; ++h) {
        float t = (h + 0.5f) * c->f0;
        int j = nearest(pk, np, t, tol_at(t, bh));
        if (j >= 0 && pk[j].p >= pmin) half++;
        for (int q = 1; q <= 2; ++q) {
            t = (h + q / 3.0f) * c->f0;
            j = nearest(pk, np, t, tol_at(t, bh));
            if (j >= 0 && pk[j].p >= pmin) third++;
        }
    }
    if (half >= 2 && 2 * half >= c->matched) return true;
    return third >= 3 && third >= c->matched;
}

bool mic_rotor_comb(const uint8_t *codes, int nbins, float bin_hz, float near, mic_comb_t *out)
{
    pk_t pk[PK_MAX];
    int np = peaks(codes, nbins, bin_hz, pk);
    mic_comb_t best = { 0 }, bnear = { 0 };
    bool have = false, haveNear = false;
    for (int i = 0; i < np; ++i) {
        for (int n = 1; n <= 6; ++n) {
            float f0 = pk[i].f / n;
            if (f0 < MIC_ROTOR_F0_MIN) break;
            if (f0 > MIC_ROTOR_F0_MAX) continue;
            mic_comb_t c;
            comb_at(pk, np, f0, bin_hz, &c);
            if (!usable(&c)) continue;
            if (lower_fundamental(pk, np, &c, bin_hz)) continue;
            octave_up(pk, np, bin_hz, &c);
            if (!have || c.score > best.score) {
                best = c;
                have = true;
            }
            if (near > 0.0f && fabsf(c.f0 - near) <= NEAR * near && (!haveNear || c.score > bnear.score)) {
                bnear = c;
                haveNear = true;
            }
        }
    }
    if (haveNear) best = bnear;
    if (out) *out = best;
    return have;
}

void mic_rotor_init(mic_rotor_t *r) { memset(r, 0, sizeof *r); }

static int held(const mic_rotor_t *r)
{
    int n = 0;
    for (int i = 0; i < MIC_ROTOR_ROWS; ++i) n += r->hit[i];
    return n;
}

/* The comb's level in one row alone (not the averaged rows, which smooth a voice's syllables and a
 * tune's notes away): the mean of its harmonics' bins, each the highest of the bin and its two
 * neighbours. */
static float row_level(const uint8_t *codes, int n, float bh, const mic_comb_t *c)
{
    float s = 0.0f;
    int k = 0;
    for (int h = 1; h <= MIC_ROTOR_HARM; ++h) {
        if (!(c->hmask & (1u << (h - 1)))) continue;
        int b = (int)(h * c->f0 / bh + 0.5f);
        if (b < 1 || b >= n - 1) continue;
        int v = codes[b];
        if (codes[b - 1] > v) v = codes[b - 1];
        if (codes[b + 1] > v) v = codes[b + 1];
        s += v;
        k++;
    }
    return k ? s / k : 0.0f;
}

/* The comb's level swung: its 10th to 90th percentile over the held rows more than
 * MIC_ROTOR_STEADY (a voice comes and goes with its syllables, a tune with its notes; a rotor's
 * level drifts only as it comes or goes). */
static float level_spread(const mic_rotor_t *r)
{
    float v[MIC_ROTOR_ROWS];
    int n = 0;
    for (int i = 0; i < MIC_ROTOR_ROWS; ++i)
        if (r->hit[i]) v[n++] = r->lv[i];
    if (n < 2) return 0.0f;
    for (int i = 1; i < n; ++i) {
        float e = v[i];
        int j = i - 1;
        while (j >= 0 && v[j] > e) {
            v[j + 1] = v[j];
            --j;
        }
        v[j + 1] = e;
    }
    return v[(n * 9) / 10 >= n ? n - 1 : (n * 9) / 10] - v[n / 10];
}

/* The comb wandered: a held row more than MIC_ROTOR_WANDER from the held rows' mean (a voice
 * glides from syllable to syllable; a rotor stays put or drifts slowly). */
static bool wandered(const mic_rotor_t *r)
{
    float s = 0.0f;
    int n = 0;
    for (int i = 0; i < MIC_ROTOR_ROWS; ++i)
        if (r->hit[i]) {
            s += r->hz[i];
            n++;
        }
    if (!n) return true;
    float mean = s / n;
    for (int i = 0; i < MIC_ROTOR_ROWS; ++i)
        if (r->hit[i] && fabsf(r->hz[i] - mean) > MIC_ROTOR_WANDER * mean) return true;
    return false;
}

/* Mains hum: the comb sits on a multiple of 50 or 60 Hz and does not move (a rotor's does). */
static bool is_hum(const mic_rotor_t *r)
{
    float s = 0.0f, s2 = 0.0f;
    int n = 0;
    for (int i = 0; i < MIC_ROTOR_ROWS; ++i) {
        if (!r->hit[i]) continue;
        s += r->hz[i];
        s2 += r->hz[i] * r->hz[i];
        n++;
    }
    if (n < 4) return false;
    float mean = s / n, var = s2 / n - mean * mean, sd = var > 0.0f ? sqrtf(var) : 0.0f;
    if (sd > 0.5f) return false;
    for (int mains = 50; mains <= 60; mains += 10) {
        float k = roundf(mean / mains);
        if (k >= 1.0f && fabsf(mean - k * mains) <= 0.8f) return true;
    }
    return false;
}

void mic_rotor_row(mic_rotor_t *r, const uint8_t *codes, int bins, float bin_hz, uint32_t now_ms, bool abstain)
{
    int n = (int)(MIC_ROTOR_F_HI / bin_hz) + 8;
    if (n > bins) n = bins;
    if (n > MIC_ROTOR_BINS_MAX) n = MIC_ROTOR_BINS_MAX;
    if (bin_hz != r->bin_hz || n != r->nbins) {       /* another rate: start over */
        mic_rotor_init(r);
        r->bin_hz = bin_hz;
        r->nbins = n;
    }
    if (!abstain) {
        memcpy(r->rows[r->ri], codes, (size_t)n);
        r->ri = (r->ri + 1) % MIC_ROTOR_AVG;
        if (r->nrows < MIC_ROTOR_AVG) r->nrows++;
    }
    bool hit = false;
    mic_comb_t c;
    memset(&c, 0, sizeof c);
    if (!abstain && r->nrows == MIC_ROTOR_AVG) {
        uint8_t avg[MIC_ROTOR_BINS_MAX];
        for (int k = 0; k < n; ++k) {
            int s = 0;
            for (int i = 0; i < MIC_ROTOR_AVG; ++i) s += r->rows[i][k];
            avg[k] = (uint8_t)((s + MIC_ROTOR_AVG / 2) / MIC_ROTOR_AVG);
        }
        if (mic_rotor_comb(avg, n, bin_hz, r->f0, &c)) {
            hit = r->f0 > 0.0f && fabsf(c.f0 - r->f0) <= NEAR * r->f0;
            if (!hit && (r->f0 <= 0.0f || (!r->marked && held(r) <= 3))) {   /* a comb elsewhere: follow it */
                memset(r->hit, 0, sizeof r->hit);
                r->f0 = c.f0;
                hit = true;
            }
        }
    }
    if (abstain) return;                               /* a clipped row: nothing learned */
    r->hit[r->pos] = hit ? 1 : 0;
    r->hz[r->pos] = hit ? c.f0 : 0.0f;
    r->lv[r->pos] = hit ? row_level(codes, n, bin_hz, &c) : 0.0f;
    r->pos = (r->pos + 1) % MIC_ROTOR_ROWS;
    if (hit) {
        r->f0 = 0.7f * r->f0 + 0.3f * c.f0;
        r->comb = c;
    }
    int h = held(r);
    r->hum = h >= MIC_ROTOR_NEED && is_hum(r);
    r->spread = level_spread(r);
    if (h >= MIC_ROTOR_NEED && !r->hum && !wandered(r) && r->spread <= MIC_ROTOR_STEADY) {
        if (!r->marked) {
            r->marked = true;
            r->since_ms = now_ms;
        }
        r->last_ms = now_ms;
    } else if (r->marked && now_ms - r->last_ms > MIC_ROTOR_HOLD_MS) {
        r->marked = false;
    }
    if (!h && !r->marked) r->f0 = 0.0f;               /* nothing left of it */
}

bool mic_rotor_mark(const mic_rotor_t *r, uint32_t now_ms, mic_rotor_mark_t *out)
{
    memset(out, 0, sizeof *out);
    if (!r->marked || now_ms - r->last_ms > MIC_ROTOR_HOLD_MS) return false;
    out->on = true;
    out->hz = r->f0;
    out->hmask = r->comb.hmask;
    out->rise = r->comb.rise;
    out->since_ms = r->since_ms;
    out->last_ms = r->last_ms;
    return true;
}
