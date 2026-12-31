/**
 * sdr_ident.c - what a signal on the SDR is. See sdr_ident.h and SDR.md "Identification".
 *
 * The thresholds are from real signals received by a Recon's C5 (2026-11-14): the 2.4 and 5 GHz
 * Wi-Fi of a neighbourhood (channels 1, 4, 8, 11, 36/80, 60/80, 149, 153, 161), BLE advertising,
 * an 802.15.4 network on 2440 MHz, LTE downlinks in B1/B66, and an analog FPV transmitter on A1
 * (5865 MHz) a few metres away. The host tests run these recordings through this file.
 */
#include "sdr_ident.h"
#include "sdr_bands.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LIVE_WIN_MS   2000u     /* the live view decides every 2 s */
#define SWEEP_WIN     32u       /* a sweep's step: 8 passes of 4 frames */
#define DC_MHZ        0.5       /* the LO's own spike, left out */
#define KSIG          4.0f      /* over the noise: 4 sigma of the sum */

/* FPV: analog FM video */
#define FPV_HALF      12.0
#define FPV_HALF_SW   10.0      /* in a sweep: its steps 20 MHz apart, every channel within 10 MHz of one's LO */
#define FPV_PE        0.97
#define FPV_LONG_S    0.4
#define FPV_JIT_DB    6.0       /* the C5's snapshots of a real VTX vary about 3 dB frame to frame */
#define FPV_CONC      0.30      /* the snapshots' concentration, at most (and moving: FPV_MOVE) ... */
#define FPV_MOVE      1.35      /* MHz: the snapshots' peak wanders that far (an FM picture's carrier) */
#define FPV_TIGHT     0.09      /* ... or this narrow, moving or not. A real VTX's snapshots: 0.04-0.086;
                                 * the board's 5920 MHz clock line beside a busy 20 MHz signal: 0.10-0.26
                                 * and fixed. A sweep's step before its window is full: this alone */
#define FPV_TOL       4.0
#define FPV_SNR_DB    12.0
#define FPV_ALT_MHZ   1.5       /* channels this near the carrier's centre are named with it */
/* Wi-Fi */
#define WIDE_MHZ      13.0
#define BRIDGE_MHZ    1.0
#define MARGIN_MHZ    3.0
#define W20_MIN       14.0
#define W20_MAX       19.5
#define WIFI_TOL      1.5
#define WIFI_QUIET    0.03
#define WIFI_VOTES    2
#define PLAIN_MIN     3
/* BLE */
#define BLE_CORE      0.8
#define BLE_SIDE      6.0
#define BLE_GUARD     1.5
#define BLE_DENSE     31.62f    /* 15 dB */
#define BLE_CEN       0.3
#define BLE_EVENTS    5
#define BLE_SHORT     0.9
#define BLE_W20_MIN   0.6
#define BLE_W20_MAX   2.0
#define BLE_SNR_DB    12.0
/* cell */
#define CELL_W        3.0
#define CELL_PE       0.2
/* the C5's mirror image of a strong signal */
#define GHOST         100.0f    /* 20 dB */

/* ------------------------------------------------------------------ tables */
static const char *const k_fpv_bands[] = { "fpvr", "fpvf", "fpva", "fpvb", "fpve", "fpvl" };

typedef struct { uint16_t mhz; const char *name; } wch_t;

static int wifi20(double mhz, wch_t *out)
{
    /* 2.4 GHz: 1 .. 13 */
    if (mhz >= 2400 && mhz <= 2480) {
        static const char *const n24[] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13" };
        int ch = (int)lround((mhz - 2407) / 5.0);
        if (ch >= 1 && ch <= 13) {
            out->mhz = (uint16_t)(2407 + 5 * ch);
            out->name = n24[ch - 1];
            return 1;
        }
        return 0;
    }
    static const struct { uint16_t mhz; const char *name; } k5[] = {
        { 5180, "36" }, { 5200, "40" }, { 5220, "44" }, { 5240, "48" }, { 5260, "52" }, { 5280, "56" }, { 5300, "60" },
        { 5320, "64" }, { 5500, "100" }, { 5520, "104" }, { 5540, "108" }, { 5560, "112" }, { 5580, "116" },
        { 5600, "120" }, { 5620, "124" }, { 5640, "128" }, { 5660, "132" }, { 5680, "136" }, { 5700, "140" },
        { 5720, "144" }, { 5745, "149" }, { 5765, "153" }, { 5785, "157" }, { 5805, "161" }, { 5825, "165" },
        { 5845, "169" }, { 5865, "173" }, { 5885, "177" }, { 5955, "6E1" }, { 5975, "6E5" }, { 5995, "6E9" } };
    double bd = 1e9;
    int best = -1;
    for (unsigned i = 0; i < sizeof k5 / sizeof k5[0]; ++i) {
        double d = fabs(mhz - k5[i].mhz);
        if (d < bd) {
            bd = d;
            best = (int)i;
        }
    }
    if (best < 0 || bd > 10) return 0;
    out->mhz = k5[best].mhz;
    out->name = k5[best].name;
    return 1;
}

static bool wifi_band(double mhz) { return (mhz >= 2401 && mhz <= 2484) || (mhz >= 5150 && mhz <= 5895) || (mhz >= 5925 && mhz <= 6000); }

/* ------------------------------------------------------------------ helpers */
static double bin_mhz(const sdr_ident_t *t, int i) { return t->lo + (i + 0.5) * t->bw; }
static bool usable(const sdr_ident_t *t, int i)
{
    double d = fabs(bin_mhz(t, i) - t->c);
    return d <= t->half && d >= DC_MHZ;
}

static int cmp_f(const void *a, const void *b)
{
    float x = *(const float *)a, y = *(const float *)b;
    return x < y ? -1 : x > y;
}

/* The median of n floats (reorders them). */
static float median(float *v, unsigned n)
{
    if (!n) return 0;
    qsort(v, n, sizeof *v, cmp_f);
    return n & 1 ? v[n / 2] : 0.5f * (v[n / 2 - 1] + v[n / 2]);
}

static float hist_median(const uint16_t *h, unsigned total, float step)
{
    if (!total) return 1e9f;
    unsigned acc = 0;
    for (unsigned i = 0; i < SDR_ID_HIST; ++i) {
        acc += h[i];
        if (acc * 2 >= total) return (i + 0.5f) * step;
    }
    return SDR_ID_HIST * step;
}

static void set_lut(sdr_ident_t *t)
{
    for (int c = 0; c < 256; ++c) t->lut[c] = powf(10.0f, (c - (int)t->floor) / 20.0f);
}

static void set_thresholds(sdr_ident_t *t)
{
    for (unsigned j = 0; j < t->nsub; ++j) t->sthr[j] = KSIG * sqrtf((float)(t->scount[j] ? t->scount[j] : 1)) * t->sd;
}

static void clear_window(sdr_ident_t *t)
{
    unsigned nb = (unsigned)(t->i1 - t->i0);
    if (nb > t->maxbins) nb = t->maxbins;
    memset(t->s1, 0, nb * sizeof *t->s1);
    memset(t->s2, 0, nb * sizeof *t->s2);
    memset(t->cs, 0, nb * sizeof *t->cs);
    memset(t->mx, 0, nb);
    t->frames = 0;
    for (unsigned h = 0; h < t->nfpv; ++h) {
        sdr_id_fpv_t *f = &t->fpv[h];
        f->pres = f->run = f->longest = f->nj = f->nc = 0;
        f->ps1 = f->ps2 = 0;
        f->prev = false;
        memset(f->jit, 0, sizeof f->jit);
        memset(f->conc, 0, sizeof f->conc);
    }
    t->nwifi = t->nplain = t->plain_all = 0;
    for (unsigned b = 0; b < t->nble; ++b) {
        sdr_id_ble_t *e = &t->ble[b];
        e->ev = e->runs = e->shortr = e->run = 0;
        memset(e->spec, 0, sizeof e->spec);
        memset(e->snr, 0, sizeof e->snr);
    }
}

/* ------------------------------------------------------------------ setup */
sdr_ident_t *sdr_ident_new(unsigned max_bins, unsigned max_frames, void *(*alloc)(size_t), void (*release)(void *))
{
    if (!alloc) alloc = malloc;
    if (!release) release = free;
    sdr_ident_t *t = (sdr_ident_t *)alloc(sizeof *t);
    if (!t) return NULL;
    memset(t, 0, sizeof *t);
    t->maxbins = max_bins;
    t->cap = max_frames;
    t->s1 = (float *)alloc(max_bins * sizeof(float));
    t->s2 = (float *)alloc(max_bins * sizeof(float));
    t->cs = (uint32_t *)alloc(max_bins * sizeof(uint32_t));
    t->lin = (float *)alloc(max_bins * sizeof(float));
    t->mx = (uint8_t *)alloc(max_bins);
    t->tmp = (float *)alloc(max_bins * sizeof(float));
    t->mask = (uint64_t(*)[2])alloc(max_frames * sizeof(uint64_t[2]));
    if (!t->s1 || !t->s2 || !t->cs || !t->lin || !t->mx || !t->tmp || !t->mask) {
        sdr_ident_free(t, release);
        return NULL;
    }
    return t;
}

void sdr_ident_free(sdr_ident_t *t, void (*release)(void *))
{
    if (!t) return;
    if (!release) release = free;
    release(t->s1);
    release(t->s2);
    release(t->cs);
    release(t->lin);
    release(t->mx);
    release(t->tmp);
    release(t->mask);
    release(t);
}

void sdr_ident_view(sdr_ident_t *t, double lo_mhz, double fs_mhz, unsigned n, double half_mhz, bool sweep)
{
    if (!t || !n || fs_mhz <= 0) return;
    if (t->n == n && t->c == lo_mhz && t->bw == fs_mhz / n && t->half == half_mhz && t->sweep == sweep) return;
    t->n = n;
    t->c = lo_mhz;
    t->bw = fs_mhz / n;
    t->lo = lo_mhz - fs_mhz / 2;
    t->half = half_mhz;
    t->sweep = sweep;
    t->sub_mhz = t->bw <= 0.16 ? 0.5 : 1.0;
    t->fpv_half = sweep ? FPV_HALF_SW : FPV_HALF;
    t->ready = false;
    t->floor = 0;
    /* the usable bins: within half of the LO */
    int i0 = -1, i1 = -1;
    for (int i = 0; i < (int)n; ++i) {
        if (fabs(bin_mhz(t, i) - t->c) <= half_mhz) {
            if (i0 < 0) i0 = i;
            i1 = i + 1;
        }
    }
    if (i0 < 0 || (unsigned)(i1 - i0) > t->maxbins) {
        t->n = 0;                                   /* more than it was made for: not identified */
        return;
    }
    t->i0 = i0;
    t->i1 = i1;
    /* sub-bands from the low edge of the usable window */
    t->nsub = (unsigned)(2 * half_mhz / t->sub_mhz);
    if (t->nsub > SDR_ID_SUBS) t->nsub = SDR_ID_SUBS;
    for (unsigned j = 0; j < t->nsub; ++j) {
        double fa = t->c - half_mhz + j * t->sub_mhz, fb = fa + t->sub_mhz;
        int a = -1, b = -1, cnt = 0;
        for (int i = i0; i < i1; ++i) {
            double f = bin_mhz(t, i);
            if (f < fa || f >= fb || !usable(t, i)) continue;
            if (a < 0) a = i;
            b = i + 1;
            ++cnt;
        }
        t->sa[j] = (int16_t)(a < 0 ? 0 : a);
        t->sb[j] = (int16_t)(a < 0 ? 0 : b);
        t->scount[j] = (uint8_t)(cnt > 255 ? 255 : cnt);
        t->sdc[j] = cnt < 2;
    }
    /* FPV channels whose +-12 MHz is in view */
    t->nfpv = 0;
    for (unsigned p = 0; p < sizeof k_fpv_bands / sizeof k_fpv_bands[0]; ++p) {
        const sdr_band_t *band = sdr_band_at(sdr_band_find(k_fpv_bands[p]));
        if (!band) continue;
        for (int i = 0; i < band->nch && t->nfpv < SDR_ID_FPV; ++i) {
            double ch = band->ch[i].mhz;
            if (fabs(ch - t->c) + t->fpv_half > half_mhz) continue;
            sdr_id_fpv_t *f = &t->fpv[t->nfpv++];
            memset(f, 0, sizeof *f);
            f->mhz = band->ch[i].mhz;
            snprintf(f->name, sizeof f->name, "%s", band->ch[i].name);
            f->a = (int)ceil((ch - t->fpv_half - (t->c - half_mhz)) / t->sub_mhz - 1e-9);
            f->b = (int)floor((ch + t->fpv_half - (t->c - half_mhz)) / t->sub_mhz + 1e-9);
            if (f->a < 0) f->a = 0;
            if (f->b > (int)t->nsub) f->b = (int)t->nsub;
            for (int j = f->a; j < f->b; ++j)
                if (!t->sdc[j]) f->nbins += t->scount[j];
        }
    }
    /* BLE advertising channels with +-6 MHz in view, at a fine enough resolution */
    t->nble = 0;
    static const struct { uint16_t mhz; uint8_t ch; } k_adv[] = { { 2402, 37 }, { 2426, 38 }, { 2480, 39 } };
    for (unsigned i = 0; i < 3 && t->bw <= 0.16; ++i) {
        double ch = k_adv[i].mhz;
        if (fabs(ch - t->c) + BLE_SIDE > half_mhz || t->nble >= SDR_ID_BLE) continue;
        sdr_id_ble_t *e = &t->ble[t->nble];
        memset(e, 0, sizeof *e);
        e->mhz = k_adv[i].mhz;
        e->ch = k_adv[i].ch;
        e->c0 = e->c1 = e->s0 = e->s1 = -1;
        for (int k = i0; k < i1; ++k) {
            double f = bin_mhz(t, k);
            if (fabs(f - ch) <= BLE_CORE) {
                if (e->c0 < 0) e->c0 = k;
                e->c1 = k + 1;
            }
            if (fabs(f - ch) <= BLE_SIDE) {
                if (e->s0 < 0) e->s0 = k;
                e->s1 = k + 1;
            }
        }
        if (e->c0 < 0 || e->s0 < 0 || e->s1 - e->s0 > SDR_ID_SIDE) continue;
        t->nble++;
    }
    clear_window(t);
}

/* ------------------------------------------------------------------ one frame */
static void wide_event(sdr_ident_t *t, int a, int last)
{
    const double base = t->c - t->half, sub = t->sub_mhz;
    double lo = base + a * sub, hi = base + (last + 1) * sub, w = hi - lo, cen = (lo + hi) / 2;
    if (w < WIDE_MHZ || !wifi_band(cen)) return;
    float in[SDR_ID_SUBS];
    unsigned nin = 0;
    for (int j = a; j <= last; ++j)
        if (!t->sdc[j]) in[nin++] = t->e[j];
    if (!nin) return;
    float med = median(in, nin);
    int m = (int)lround(MARGIN_MHZ / sub);
    bool bounded = a - m >= 0 && last + m < (int)t->nsub;
    if (bounded) {
        float l = 0, r = 0;
        int nl = 0, nr = 0;
        for (int j = a - m; j < a; ++j)
            if (!t->sdc[j]) {
                l += t->e[j];
                ++nl;
            }
        for (int j = last + 1; j <= last + m; ++j)
            if (!t->sdc[j]) {
                r += t->e[j];
                ++nr;
            }
        bounded = nl && nr && l / nl <= med / 10 && r / nr <= med / 10;
    }
    wch_t ch;
    if (bounded && w >= W20_MIN && w <= W20_MAX && wifi20(cen, &ch) && fabs(ch.mhz - cen) <= WIFI_TOL) {
        for (unsigned i = 0; i < t->nwifi; ++i)
            if (t->wifi[i].mhz == ch.mhz) {
                t->wifi[i].votes++;
                return;
            }
        if (t->nwifi < SDR_ID_WIFI) {
            t->wifi[t->nwifi].mhz = ch.mhz;
            snprintf(t->wifi[t->nwifi].name, sizeof t->wifi[0].name, "%s", ch.name);
            t->wifi[t->nwifi].votes = 1;
            t->nwifi++;
        }
        return;
    }
    t->plain_all++;
    if (t->nplain < SDR_ID_PLAIN) {
        t->plo[t->nplain] = (float)lo;
        t->phi[t->nplain] = (float)hi;
        t->nplain++;
    }
}

void sdr_ident_frame(sdr_ident_t *t, const uint8_t *rf, uint32_t now_ms)
{
    if (!t || !t->n || !rf || t->frames >= t->cap) return;
    const int i0 = t->i0, i1 = t->i1;
    if (!t->frames) t->t0 = now_ms;
    t->t1 = now_ms;
    if (!t->ready && !t->frames && !t->floor) {
        /* the first frame of a view sets the scale: its 20th percentile */
        unsigned hist[256] = { 0 }, cnt = 0;
        for (int i = i0; i < i1; ++i)
            if (usable(t, i)) {
                hist[rf[i]]++;
                ++cnt;
            }
        unsigned acc = 0;
        for (int c = 0; c < 256; ++c) {
            acc += hist[c];
            if (acc * 5 >= cnt) {
                t->floor = (uint8_t)(c ? c : 1);
                break;
            }
        }
        set_lut(t);
    }
    float *lin = t->lin;
    for (int i = i0; i < i1; ++i) {
        const int k = i - i0;
        if (!usable(t, i)) {
            lin[k] = 0;
            continue;
        }
        const uint8_t c = rf[i];
        const float v = t->lut[c];
        lin[k] = v;
        t->s1[k] += v;
        t->s2[k] += v * v;
        t->cs[k] += c;
        if (c > t->mx[k]) t->mx[k] = c;
    }
    const unsigned fi = t->frames++;
    if (!t->ready) return;

    /* sub-bands: energy over the noise, and which are lit */
    const float mu = t->mu;
    uint64_t m0 = 0, m1 = 0;
    bool lit[SDR_ID_SUBS];
    for (unsigned j = 0; j < t->nsub; ++j) {
        float e = 0;
        for (int i = t->sa[j]; i < t->sb[j]; ++i) e += lin[i - i0] - mu;
        t->e[j] = e;
        lit[j] = !t->sdc[j] && e > t->sthr[j];
        if (lit[j]) {
            if (j < 64) m0 |= 1ull << j;
            else m1 |= 1ull << (j - 64);
        }
    }
    t->mask[fi][0] = m0;
    t->mask[fi][1] = m1;

    /* wideband events: lit sub-bands at once, gaps of 1 MHz bridged, the LO's bridged */
    const int gap = (int)lround(BRIDGE_MHZ / t->sub_mhz);
    for (int j = 0; j < (int)t->nsub;) {
        if (!lit[j]) {
            ++j;
            continue;
        }
        int a = j, last = j;
        while (j < (int)t->nsub && j <= last + gap) {
            if (lit[j] || (t->sdc[j] && j > a)) last = j;
            ++j;
        }
        wide_event(t, a, last);
        j = last + 1;
    }

    /* FPV channels */
    for (unsigned h = 0; h < t->nfpv; ++h) {
        sdr_id_fpv_t *f = &t->fpv[h];
        float e = 0, sq = 0, sq2 = 0, top = 0;
        int ns = 0, at = -1;
        for (int j = f->a; j < f->b; ++j) {
            if (t->sdc[j]) continue;
            e += t->e[j];
            float q = t->e[j] > 0 ? t->e[j] : 0;
            sq += q;
            sq2 += q * q;
            if (q > top) {
                top = q;
                at = j;
            }
            ++ns;
        }
        const bool present = e > KSIG * sqrtf((float)(f->nbins ? f->nbins : 1)) * t->sd;
        if (present) {
            f->pres++;
            if (++f->run > f->longest) f->longest = f->run;
            const float db = 10.0f * log10f(e);
            if (f->prev) {
                float d = fabsf(db - f->prev_db) / 0.1f;
                f->jit[d >= SDR_ID_HIST ? SDR_ID_HIST - 1 : (int)d]++;
                f->nj++;
            }
            f->prev_db = db;
            if (at >= 0) {
                const float pos = (float)(t->c - t->half + (at + 0.5) * t->sub_mhz);
                f->ps1 += pos;
                f->ps2 += pos * pos;
            }
            if (ns && sq2 > 0) {
                float pr = sq * sq / sq2 / ns * 64.0f;
                f->conc[pr >= SDR_ID_HIST ? SDR_ID_HIST - 1 : (int)pr]++;
                f->nc++;
            }
        } else {
            f->run = 0;
        }
        f->prev = present;
    }

    /* BLE advertising channels */
    for (unsigned b = 0; b < t->nble; ++b) {
        sdr_id_ble_t *e = &t->ble[b];
        float ec = 0, eg = 0, qs = 0, qf = 0, cmax = 0;
        int nc = 0, ng = 0;
        for (int i = e->s0; i < e->s1; ++i) {
            const double f = bin_mhz(t, i);
            const float x = lin[i - i0] - mu;
            if (!usable(t, i)) continue;
            if (i >= e->c0 && i < e->c1) {
                ec += x;
                ++nc;
                if (x > 0) {
                    qs += x;
                    qf += x * (float)(f - e->mhz);
                }
                if (lin[i - i0] > cmax) cmax = lin[i - i0];
            } else if (fabs(f - e->mhz) >= BLE_GUARD) {
                eg += x;
                ++ng;
            }
        }
        bool ev = false;
        if (nc && ng && ec > KSIG * sqrtf((float)nc) * t->sd) {
            const float dc = ec / nc, dg = eg > 0 ? eg / ng : 0;
            const float off = qs > 0 ? qf / qs : 99;
            ev = dg <= dc / BLE_DENSE && fabsf(off) <= BLE_CEN;
        }
        if (ev) {
            e->ev++;
            e->run++;
            for (int i = e->s0; i < e->s1; ++i) e->spec[i - e->s0] += lin[i - i0] - mu;
            float s = mu > 0 ? 10.0f * log10f(cmax / mu) : 0;
            e->snr[s < 0 ? 0 : s >= SDR_ID_HIST ? SDR_ID_HIST - 1 : (int)s]++;
        } else if (e->run) {
            e->runs++;
            if (e->run <= 2) e->shortr++;
            e->run = 0;
        }
    }
}

bool sdr_ident_due(const sdr_ident_t *t, uint32_t now_ms)
{
    if (!t || !t->n || !t->frames) return false;
    if (t->frames >= t->cap) return true;
    if (!t->ready) return t->sweep ? t->frames >= 8 : now_ms - t->t0 >= 300;    /* the noise first, briefly */
    if (t->sweep) return t->frames >= SWEEP_WIN;
    return now_ms - t->t0 >= LIVE_WIN_MS;
}

/* ------------------------------------------------------------------ the window */
static double mean_max(const sdr_ident_t *t, double lo, double hi, double *at)
{
    double best = 0, bf = 0;
    for (int i = t->i0; i < t->i1; ++i) {
        const double f = bin_mhz(t, i);
        if (f < lo || f > hi || !usable(t, i)) continue;
        const double m = t->lin[i - t->i0];
        if (m > best) {
            best = m;
            bf = f;
        }
    }
    if (at) *at = bf;
    return best;
}

/* The C5's mirror image of something 20 dB stronger on the other side of its LO. */
static bool ghost(const sdr_ident_t *t, double cen, double w)
{
    const double mc = 2 * t->c - cen;
    if (fabs(mc - t->c) + w / 2 > t->half) return false;
    const double here = mean_max(t, cen - w / 2, cen + w / 2, NULL);
    const double there = mean_max(t, mc - w / 2, mc + w / 2, NULL);
    return there >= here * GHOST;
}

static double quiet(const sdr_ident_t *t, double lo, double hi)
{
    uint64_t b0 = 0, b1 = 0;
    for (unsigned j = 0; j < t->nsub; ++j) {
        const double fa = t->c - t->half + j * t->sub_mhz, fb = fa + t->sub_mhz;
        if (fb <= lo || fa >= hi || t->sdc[j]) continue;
        if (j < 64) b0 |= 1ull << j;
        else b1 |= 1ull << (j - 64);
    }
    if (!b0 && !b1) return 0;
    unsigned q = 0;
    for (unsigned k = 0; k < t->frames; ++k)
        if (!(t->mask[k][0] & b0) && !(t->mask[k][1] & b1)) ++q;
    return t->frames ? (double)q / t->frames : 0;
}

static uint8_t db_of(const sdr_ident_t *t, double lo, double hi)
{
    int m = 0;
    for (int i = t->i0; i < t->i1; ++i) {
        const double f = bin_mhz(t, i);
        if (f >= lo && f <= hi && usable(t, i) && t->mx[i - t->i0] > m) m = t->mx[i - t->i0];
    }
    int d = (m - (int)t->floor) / 2;
    return (uint8_t)(d < 0 ? 0 : d > 99 ? 99 : d);
}

static void put(sdr_mark_t *out, int max, int *n, char k, double mhz, const char *l, uint8_t db, double w)
{
    if (*n >= max) return;
    sdr_mark_t *m = &out[(*n)++];
    memset(m, 0, sizeof *m);
    m->k = k;
    m->mhz = (uint16_t)lround(mhz);
    snprintf(m->l, sizeof m->l, "%s", l ? l : "");
    m->db = db;
    m->w = (uint8_t)(w + 0.5 > 99 ? 99 : w < 0 ? 0 : w + 0.5);
}

static bool near_fpv(const double *fc, int nf, double x)
{
    for (int i = 0; i < nf; ++i)
        if (fabs(x - fc[i]) <= FPV_HALF + 10) return true;     /* its 24 MHz and 10 more each side */
    return false;
}

/* The next window's noise and scale, from this one's quiet half of the bins. */
static void next_noise(sdr_ident_t *t)
{
    const unsigned K = t->frames;
    const int i0 = t->i0, i1 = t->i1;
    float *tmp = t->tmp;
    const unsigned cap = t->maxbins;
    unsigned nu = 0;
    for (int i = i0; i < i1 && nu < cap; ++i)
        if (usable(t, i)) tmp[nu++] = t->s1[i - i0] / K;
    if (!nu) return;
    float med = median(tmp, nu);
    double s1 = 0, s2 = 0;
    unsigned nq = 0;
    for (int i = i0; i < i1; ++i) {
        if (!usable(t, i) || t->s1[i - i0] / K > med) continue;
        s1 += t->s1[i - i0];
        s2 += t->s2[i - i0];
        ++nq;
    }
    if (!nq) return;
    double mu = s1 / ((double)K * nq), var = s2 / ((double)K * nq) - mu * mu;
    double sd = sqrt(var > 1e-12 ? var : 1e-12);
    /* the scale: the 20th percentile of the bins' mean codes */
    nu = 0;
    for (int i = i0; i < i1 && nu < cap; ++i)
        if (usable(t, i)) tmp[nu++] = (float)t->cs[i - i0] / K;
    qsort(tmp, nu, sizeof *tmp, cmp_f);
    int fl = (int)lroundf(tmp[nu / 5]);
    if (fl < 1) fl = 1;
    if (fl > 250) fl = 250;
    const double scale = pow(10.0, ((int)t->floor - fl) / 20.0);
    t->mu = (float)(mu * scale);
    t->sd = (float)(sd * scale);
    t->floor = (uint8_t)fl;
    set_lut(t);
    set_thresholds(t);
    t->ready = true;
}

/* FPV from the frames of the window so far (t->lin: each bin's mean over them, set by the caller):
 * present in 97% of the frames (a sweep's step: every one), the longest run 0.4 s (the live view),
 * the snapshots' jitter and concentration medians from at least minj of them, centred within 4 MHz
 * of a channel, 12 dB over the noise; one carrier named by its nearest channel. Its centres go into
 * fpv_c (Wi-Fi is never named over them). */
static int fpv_marks(sdr_ident_t *t, sdr_mark_t *out, int max, int n, double *fpv_c, int *nf, unsigned minj, double conc_max,
                     double move_min)
/* a snapshot concentration of at most FPV_TIGHT passes; up to conc_max it passes when its peak
 * wanders move_min MHz or more */
{
    const unsigned K = t->frames;
    const double mu = t->mu, sd = t->sd;
    const double dur = (t->t1 - t->t0) / 1000.0;
    const double fps = dur > 0 && K > 1 ? (K - 1) / dur : 128.0;
    const double over = mu * 1.25 + KSIG * sd / sqrt((double)K);
    struct { double cen; int h; } acc[SDR_ID_FPV];
    int na = 0;
    for (unsigned h = 0; h < t->nfpv; ++h) {
        sdr_id_fpv_t *f = &t->fpv[h];
        const double pe = (double)f->pres / K;
        if (pe < FPV_PE) continue;
        if (t->sweep ? f->pres < K : f->longest / fps < FPV_LONG_S) continue;
        if (f->nj < minj || f->nc < minj) continue;
        if (hist_median(f->jit, f->nj, 0.1f) > FPV_JIT_DB) continue;
        const double conc = hist_median(f->conc, f->nc, 1.0f / 64);
        if (conc > conc_max) continue;
        if (conc > FPV_TIGHT) {                                /* less narrow: an FM picture's carrier moves */
            const double pm = f->ps1 / f->pres, pv = f->ps2 / f->pres - pm * pm;
            if (sqrt(pv > 0 ? pv : 0) < move_min) continue;
        }
        double sw = 0, swf = 0, pk = 0;
        for (int i = t->i0; i < t->i1; ++i) {
            const double fr = bin_mhz(t, i);
            if (fabs(fr - f->mhz) > t->fpv_half || !usable(t, i)) continue;
            const double m = t->lin[i - t->i0];
            const double wgt = m - mu > 0 ? m - mu : 0;
            sw += wgt;
            swf += wgt * fr;
            if (m > pk) pk = m;
        }
        if (sw <= 0 || mu <= 0) continue;
        const double cen = swf / sw;
        if (fabs(cen - f->mhz) > FPV_TOL) continue;
        if (10 * log10(pk / mu) < FPV_SNR_DB) continue;
        acc[na].cen = cen;
        acc[na].h = (int)h;
        na++;
    }
    /* one carrier near several channels: named by the nearest, with any within 1.5 MHz */
    bool used[SDR_ID_FPV] = { false };
    for (int i = 0; i < na; ++i) {
        if (used[i]) continue;
        int best = i;
        for (int j = 0; j < na; ++j)
            if (!used[j] && fabs(acc[j].cen - acc[i].cen) <= 2.0 &&
                fabs(t->fpv[acc[j].h].mhz - acc[j].cen) < fabs(t->fpv[acc[best].h].mhz - acc[best].cen))
                best = j;
        const double cen = acc[best].cen;
        char label[16];
        snprintf(label, sizeof label, "%s", t->fpv[acc[best].h].name);
        for (int j = 0; j < na; ++j) {
            if (fabs(acc[j].cen - cen) > 2.0) continue;
            used[j] = true;
            const sdr_id_fpv_t *o = &t->fpv[acc[j].h];
            if (j != best && fabs(o->mhz - cen) <= FPV_ALT_MHZ && strcmp(o->name, t->fpv[acc[best].h].name) &&
                strlen(label) + 1 + strlen(o->name) < sizeof(((sdr_mark_t *)0)->l)) {
                strcat(label, "/");
                strcat(label, o->name);
            }
        }
        /* its width: where its long-run mean stands over the noise */
        double lo = 1e9, hi = -1e9;
        for (int k = t->i0; k < t->i1; ++k) {
            const double fr = bin_mhz(t, k);
            if (fabs(fr - cen) > t->fpv_half || !usable(t, k) || t->lin[k - t->i0] <= over) continue;
            if (fr < lo) lo = fr;
            if (fr > hi) hi = fr;
        }
        const double w = hi > lo ? hi - lo : 0;
        if (ghost(t, cen, w > 4 ? w : 4)) continue;
        put(out, max, &n, SDR_MARK_FPV, t->fpv[acc[best].h].mhz, label, db_of(t, cen - t->fpv_half, cen + t->fpv_half), w);
        if (*nf < SDR_ID_FPV) fpv_c[(*nf)++] = cen;
    }
    return n;
}

int sdr_ident_fpv_now(sdr_ident_t *t, sdr_mark_t *out, int max)
{
    /* the live view: 0.45 s of frames (the 0.4 s run); a sweep's step: a pass's frames, 8 or more */
    if (!t || !t->n || !t->ready || !out || max <= 0) return 0;
    if (t->sweep ? t->frames < 8 : t->t1 - t->t0 < 450) return 0;
    for (int i = t->i0; i < t->i1; ++i) t->lin[i - t->i0] = t->s1[i - t->i0] / t->frames;
    double fpv_c[SDR_ID_FPV];
    int nf = 0;
    /* a sweep's step before its window is full: a pass or two, so the stricter pair */
    return t->sweep && t->frames < SWEEP_WIN ? fpv_marks(t, out, max, 0, fpv_c, &nf, 6, FPV_TIGHT, FPV_MOVE)
                                             : fpv_marks(t, out, max, 0, fpv_c, &nf, 8, FPV_CONC, FPV_MOVE);
}

int sdr_ident_eval(sdr_ident_t *t, sdr_mark_t *out, int max)
{
    if (!t || !t->n || !t->frames) return 0;
    const unsigned K = t->frames;
    int n = 0;
    if (t->ready && out && max > 0) {
        /* each bin's long-run mean (into lin) */
        for (int i = t->i0; i < t->i1; ++i) t->lin[i - t->i0] = t->s1[i - t->i0] / K;
        const double mu = t->mu, sd = t->sd;
        const double over = mu * 1.25 + KSIG * sd / sqrt((double)K);

        /* FPV: a carrier that never stops, its snapshots narrow peaks */
        double fpv_c[SDR_ID_FPV];
        int nf = 0;
        n = fpv_marks(t, out, max, n, fpv_c, &nf, 8, FPV_CONC, FPV_MOVE);
        /* Wi-Fi: never over an FPV carrier's 24 MHz (and 10 more each side) */
        for (unsigned i = 0; i < t->nwifi; ++i) {
            const double c = t->wifi[i].mhz;
            if (t->wifi[i].votes < WIFI_VOTES || near_fpv(fpv_c, nf, c)) continue;
            if (quiet(t, c - 7, c + 7) < WIFI_QUIET || ghost(t, c, 16)) continue;
            put(out, max, &n, SDR_MARK_WIFI, c, t->wifi[i].name, db_of(t, c - 8, c + 8), 20);
        }
        if (t->plain_all >= PLAIN_MIN && t->nplain) {
            float lo_s[SDR_ID_PLAIN], hi_s[SDR_ID_PLAIN];
            memcpy(lo_s, t->plo, t->nplain * sizeof(float));
            memcpy(hi_s, t->phi, t->nplain * sizeof(float));
            const double lo = median(lo_s, t->nplain), hi = median(hi_s, t->nplain), c = (lo + hi) / 2;
            bool named_inside = false;
            for (unsigned i = 0; i < t->nwifi; ++i)
                if (t->wifi[i].votes >= WIFI_VOTES && t->wifi[i].mhz >= lo && t->wifi[i].mhz <= hi && hi - lo <= 22) named_inside = true;
            if (!named_inside && !near_fpv(fpv_c, nf, c) && quiet(t, lo + 1, hi - 1) >= WIFI_QUIET && !ghost(t, c, hi - lo))
                put(out, max, &n, SDR_MARK_WIFI, c, "", db_of(t, lo, hi), hi - lo);
        }
        /* BLE advertising */
        for (unsigned b = 0; b < t->nble; ++b) {
            sdr_id_ble_t *e = &t->ble[b];
            unsigned runs = e->runs + (e->run ? 1 : 0), shortr = e->shortr + (e->run && e->run <= 2 ? 1 : 0);
            if (e->ev < BLE_EVENTS || !runs || (double)shortr / runs < BLE_SHORT) continue;
            float pk = 0;
            for (int i = 0; i < e->s1 - e->s0; ++i)
                if (e->spec[i] > pk) pk = e->spec[i];
            int w20 = 0;
            for (int i = 0; i < e->s1 - e->s0; ++i)
                if (pk > 0 && e->spec[i] >= pk / 100) ++w20;
            const double w = w20 * t->bw;
            if (w < BLE_W20_MIN || w > BLE_W20_MAX) continue;
            if (hist_median(e->snr, e->ev, 1.0f) < BLE_SNR_DB) continue;
            if (ghost(t, e->mhz, 2)) continue;
            char l[6];
            snprintf(l, sizeof l, "%u", e->ch);
            put(out, max, &n, SDR_MARK_BLE, e->mhz, l, db_of(t, e->mhz - 1, e->mhz + 1), 2);
        }
        /* cell: 3 MHz or more over the noise in a downlink band, present in a fifth of the frames */
        for (int i = t->i0; i < t->i1;) {
            const double fr = bin_mhz(t, i);
            const sdr_cell_t *cb = sdr_cell_at(fr);
            if (!cb || !usable(t, i) || t->lin[i - t->i0] <= over) {
                ++i;
                continue;
            }
            int a = i, last = i;
            while (i < t->i1 && i <= last + 2) {
                if (usable(t, i) && t->lin[i - t->i0] > over && sdr_cell_at(bin_mhz(t, i)) == cb) last = i;
                ++i;
            }
            const double lo = bin_mhz(t, a), hi = bin_mhz(t, last), w = hi - lo + t->bw;
            i = last + 1;
            if (w < CELL_W) continue;
            const double pe = 1.0 - quiet(t, lo, hi);
            if (pe < CELL_PE || ghost(t, (lo + hi) / 2, w)) continue;
            put(out, max, &n, SDR_MARK_CELL, (lo + hi) / 2, cb->name, db_of(t, lo, hi), w);
        }
    }
    next_noise(t);
    clear_window(t);
    return n;
}
