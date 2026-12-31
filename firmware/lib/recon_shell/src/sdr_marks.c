/**
 * sdr_marks.c - marks on the SDR's spectrum. See sdr_marks.h.
 */
#include "sdr_marks.h"
#include "sdr_bands.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* ------------------------------------------------------------------ channels */
int sdr_wifi_channel(double mhz, uint16_t *at)
{
    if (mhz >= 2400 && mhz <= 2495) {
        if (fabs(mhz - 2484) <= 4) {
            if (at) *at = 2484;
            return 14;
        }
        int ch = (int)lround((mhz - 2407) / 5.0);
        if (ch < 1 || ch > 13 || fabs(mhz - (2407 + 5 * ch)) > 3) return -1;
        if (at) *at = (uint16_t)(2407 + 5 * ch);
        return ch;
    }
    /* the bottom of Wi-Fi 6E (UNII-5): channel 1 is 5955 MHz, the 20 MHz channels 4 apart */
    if (mhz >= 5943) {
        int ch = (int)lround((mhz - 5950) / 5.0);
        ch = ((ch - 1 + 2) / 4) * 4 + 1;                /* the nearest 20 MHz channel: 1, 5, 9 */
        if (ch < 1 || ch > 9 || fabs(mhz - (5950 + 5 * ch)) > 6) return -1;
        if (at) *at = (uint16_t)(5950 + 5 * ch);
        return 1000 + ch;
    }
    /* 5 GHz, the 20 MHz channels: 36-64, 100-144, 149-177 */
    static const uint8_t k_ch5[] = { 36, 40, 44, 48, 52, 56, 60, 64, 100, 104, 108, 112, 116, 120, 124, 128,
                                     132, 136, 140, 144, 149, 153, 157, 161, 165, 169, 173, 177 };
    int best = -1;
    double bd = 6.0;
    for (unsigned i = 0; i < sizeof k_ch5; ++i) {
        double d = fabs(mhz - (5000 + 5 * k_ch5[i]));
        if (d <= bd) {
            bd = d;
            best = k_ch5[i];
        }
    }
    if (best >= 0 && at) *at = (uint16_t)(5000 + 5 * best);
    return best;
}

int sdr_ble_channel(double mhz, uint16_t *at)
{
    if (mhz < 2401 || mhz > 2481) return -1;
    int k = (int)lround((mhz - 2402) / 2.0);            /* 0 .. 39, by frequency */
    double f = 2402 + 2.0 * k;
    if (k < 0 || k > 39 || fabs(mhz - f) > 0.8) return -1;
    if (at) *at = (uint16_t)f;
    if (k == 0) return 37;                              /* the advertising channels */
    if (k == 12) return 38;
    if (k == 39) return 39;
    return k <= 11 ? k - 1 : k - 2;                     /* 2404..2424 = 0..10, 2428..2478 = 11..36 */
}

/* The FPV bands in the order a name is preferred when channels of several bands are about as
 * near (Raceband first, the most used). */
static const char *const k_fpv_pref[] = { "fpvr", "fpvf", "fpva", "fpvb", "fpve", "fpvl" };

const char *sdr_fpv_channel(double mhz, double tol_mhz, uint16_t *at)
{
    const char *best = NULL;
    double bs = 1e9;
    for (unsigned p = 0; p < sizeof k_fpv_pref / sizeof k_fpv_pref[0]; ++p) {
        const sdr_band_t *band = sdr_band_at(sdr_band_find(k_fpv_pref[p]));
        if (!band) continue;
        for (int i = 0; i < band->nch; ++i) {
            double d = fabs(band->ch[i].mhz - mhz);
            double score = d + 0.25 * p;                /* a quarter MHz a place in the order */
            if (d <= tol_mhz && score < bs) {
                bs = score;
                best = band->ch[i].name;
                if (at) *at = band->ch[i].mhz;
            }
        }
    }
    return best;
}

const char *sdr_mark_kind_id(char k)
{
    return k == SDR_MARK_FPV ? "fpv" : k == SDR_MARK_CELL ? "cell" : k == SDR_MARK_WIFI ? "wifi" : "ble";
}
const char *sdr_mark_kind_name(char k)
{
    return k == SDR_MARK_FPV ? "FPV" : k == SDR_MARK_CELL ? "CELL" : k == SDR_MARK_WIFI ? "WIFI" : "BLE";
}

/* ------------------------------------------------------------------ persistence */
void sdr_marks_reset(sdr_marks_t *t)
{
    if (t) memset(t, 0, sizeof *t);
}

static bool same(const sdr_mark_t *a, const sdr_mark_t *b)
{
    if (a->k != b->k) return false;
    const int d = a->mhz > b->mhz ? a->mhz - b->mhz : b->mhz - a->mhz;
    switch (a->k) {
    case SDR_MARK_FPV: return d <= 3;                               /* one carrier, whichever channels it was named by */
    case SDR_MARK_WIFI: return d <= 10 && !strcmp(a->l, b->l);      /* one network: named, or not */
    case SDR_MARK_CELL: return d <= 6 && !strcmp(a->l, b->l);       /* one carrier */
    default: return d <= 1 && !strcmp(a->l, b->l);                  /* one advertising channel */
    }
}

static void see(sdr_marks_t *t, const sdr_mark_t *m, uint32_t now)
{
    sdr_mark_slot_t *free_s = NULL, *oldest = NULL;
    for (int i = 0; i < SDR_MARK_SLOTS; ++i) {
        sdr_mark_slot_t *s = &t->s[i];
        if (!s->hits) {
            if (!free_s) free_s = s;
            continue;
        }
        if (same(&s->m, m)) {
            if (s->hits < 255) ++s->hits;
            s->last = now;
            s->m = *m;                                       /* where it is now, and its name there */
            return;
        }
        if (!oldest || (int32_t)(s->last - oldest->last) < 0) oldest = s;
    }
    sdr_mark_slot_t *s = free_s ? free_s : oldest;
    if (!s) return;
    s->m = *m;
    s->hits = 1;
    s->last = now;
}

static int rank(const sdr_mark_t *m) { return (m->k == SDR_MARK_FPV ? 1000 : m->k == SDR_MARK_CELL ? 500 : 0) + m->db; }

void sdr_marks_ingest(sdr_marks_t *t, const sdr_mark_t *m, int n, uint32_t now_ms)
{
    if (!t || !m) return;
    for (int i = 0; i < n; ++i) see(t, &m[i], now_ms);
}

int sdr_marks_current(sdr_marks_t *t, uint32_t now_ms, uint32_t hold_ms, sdr_mark_t *out, int max)
{
    if (!t) return 0;
    sdr_mark_t all[SDR_MARK_SLOTS];
    int n = 0;
    for (int i = 0; i < SDR_MARK_SLOTS; ++i) {
        sdr_mark_slot_t *s = &t->s[i];
        if (!s->hits) continue;
        if (now_ms - s->last > hold_ms) {
            s->hits = 0;                                    /* not named again for a while: forgotten */
            continue;
        }
        int at = n++;                                       /* by rank: FPV first, cell, then the strongest */
        while (at > 0 && rank(&all[at - 1]) < rank(&s->m)) {
            all[at] = all[at - 1];
            --at;
        }
        all[at] = s->m;
    }
    if (n > max) n = max;
    if (out && n > 0) memcpy(out, all, (size_t)n * sizeof *out);
    return out ? n : 0;
}

/* ------------------------------------------------------------------ the FPV scan's finds */
void sdr_fpv_found_reset(sdr_fpv_found_t *f)
{
    if (f) memset(f, 0, sizeof *f);
}

static bool one_carrier(uint16_t a, uint16_t b) { return (a > b ? a - b : b - a) <= SDR_FPV_FOUND_MHZ; }

int sdr_fpv_found(sdr_fpv_found_t *f, const sdr_mark_t *cur, int n, uint32_t tick, uint32_t grace, sdr_mark_t *first)
{
    if (!f) return 0;
    if (!cur || n < 0) n = 0;
    /* the finds still marked, named or not: held, and where they are now */
    for (int j = 0; j < f->n; ++j)
        for (int i = 0; i < n; ++i)
            if (cur[i].k == SDR_MARK_FPV && one_carrier(cur[i].mhz, f->mhz[j])) {
                f->mhz[j] = cur[i].mhz;
                f->last[j] = tick;
                break;
            }
    /* unmarked for more than grace looks: let go */
    int k = 0;
    for (int j = 0; j < f->n; ++j)
        if (tick - f->last[j] <= grace) {
            f->mhz[k] = f->mhz[j];
            f->last[k] = f->last[j];
            ++k;
        }
    f->n = (uint8_t)k;
    /* a transmitter on a channel that no find holds: found */
    int found = 0;
    for (int i = 0; i < n; ++i) {
        if (cur[i].k != SDR_MARK_FPV || !cur[i].l[0]) continue;
        bool held = false;
        for (int j = 0; j < f->n && !held; ++j) held = one_carrier(cur[i].mhz, f->mhz[j]);
        if (held) continue;
        int at = f->n;
        if (at < SDR_FPV_FOUND_MAX) {
            f->n++;
        } else {                                            /* full: the one marked longest ago goes */
            at = 0;
            for (int j = 1; j < f->n; ++j)
                if ((int32_t)(f->last[j] - f->last[at]) < 0) at = j;
        }
        f->mhz[at] = cur[i].mhz;
        f->last[at] = tick;
        if (!found && first) *first = cur[i];
        ++found;
    }
    return found;
}
