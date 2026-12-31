/**
 * fox_track_core.c - the fox track's points, its pages, its lines and what is worked out from
 * it (fox_track_core.h).
 */
#include "fox_track_core.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* 10^(-d / 10) for d = 0 .. 127: the power of a reading of -d dBm, mW */
static const float k_mw[128] = {
    1.0f, 0.794328235f, 0.630957344f, 0.501187234f, 0.398107171f, 0.316227766f, 0.251188643f, 0.199526231f,
    0.158489319f, 0.125892541f, 0.1f, 0.0794328235f, 0.0630957344f, 0.0501187234f, 0.0398107171f, 0.0316227766f,
    0.0251188643f, 0.0199526231f, 0.0158489319f, 0.0125892541f, 0.01f, 0.00794328235f, 0.00630957344f, 0.00501187234f,
    0.00398107171f, 0.00316227766f, 0.00251188643f, 0.00199526231f, 0.00158489319f, 0.00125892541f, 0.001f, 0.000794328235f,
    0.000630957344f, 0.000501187234f, 0.000398107171f, 0.000316227766f, 0.000251188643f, 0.000199526231f, 0.000158489319f, 0.000125892541f,
    0.0001f, 7.94328235e-05f, 6.30957344e-05f, 5.01187234e-05f, 3.98107171e-05f, 3.16227766e-05f, 2.51188643e-05f, 1.99526231e-05f,
    1.58489319e-05f, 1.25892541e-05f, 1e-05f, 7.94328235e-06f, 6.30957344e-06f, 5.01187234e-06f, 3.98107171e-06f, 3.16227766e-06f,
    2.51188643e-06f, 1.99526231e-06f, 1.58489319e-06f, 1.25892541e-06f, 1e-06f, 7.94328235e-07f, 6.30957344e-07f, 5.01187234e-07f,
    3.98107171e-07f, 3.16227766e-07f, 2.51188643e-07f, 1.99526231e-07f, 1.58489319e-07f, 1.25892541e-07f, 1e-07f, 7.94328235e-08f,
    6.30957344e-08f, 5.01187234e-08f, 3.98107171e-08f, 3.16227766e-08f, 2.51188643e-08f, 1.99526231e-08f, 1.58489319e-08f, 1.25892541e-08f,
    1e-08f, 7.94328235e-09f, 6.30957344e-09f, 5.01187234e-09f, 3.98107171e-09f, 3.16227766e-09f, 2.51188643e-09f, 1.99526231e-09f,
    1.58489319e-09f, 1.25892541e-09f, 1e-09f, 7.94328235e-10f, 6.30957344e-10f, 5.01187234e-10f, 3.98107171e-10f, 3.16227766e-10f,
    2.51188643e-10f, 1.99526231e-10f, 1.58489319e-10f, 1.25892541e-10f, 1e-10f, 7.94328235e-11f, 6.30957344e-11f, 5.01187234e-11f,
    3.98107171e-11f, 3.16227766e-11f, 2.51188643e-11f, 1.99526231e-11f, 1.58489319e-11f, 1.25892541e-11f, 1e-11f, 7.94328235e-12f,
    6.30957344e-12f, 5.01187234e-12f, 3.98107171e-12f, 3.16227766e-12f, 2.51188643e-12f, 1.99526231e-12f, 1.58489319e-12f, 1.25892541e-12f,
    1e-12f, 7.94328235e-13f, 6.30957344e-13f, 5.01187234e-13f, 3.98107171e-13f, 3.16227766e-13f, 2.51188643e-13f, 1.99526231e-13f,
};

#define K_6DB 0.251188643f                   /* 6 dB under, as a power ratio */
#define WMAX  5                              /* a second weighs its readings, up to 5 */

float ft_mw(int rssi)
{
    if (rssi > 0) rssi = 0;
    if (rssi < -127) rssi = -127;
    return k_mw[-rssi];
}

const char *ft_kind_name(int kind)
{
    static const char *const k[FT_KINDS] = { "ble", "wifi", "zigbee", "fpv", "sdr", "probe" };
    return kind >= 0 && kind < FT_KINDS ? k[kind] : "ble";
}

const char *ft_gsrc_name(int gsrc) { return gsrc == FT_GPS_ONBOARD ? "onboard" : "phone"; }

void ft_acc_add(ft_acc_t *a, int kind, int rssi)
{
    if (kind < 0 || kind >= FT_KINDS || rssi >= 0 || rssi < -127 || a->n == 0xffff) return;
    if (!a->n || rssi > a->max) a->max = (int8_t)rssi;
    a->n++;
    a->cnt[kind]++;
    a->mw += k_mw[-rssi];
}

/* ---------------------------------------------------------------------- the ring */
void ft_init(ft_track_t *t, ft_pt_t *ring, int cap)
{
    memset(t, 0, sizeof *t);
    t->ring = ring;
    t->cap = ring && cap > 0 ? cap : 0;
    t->next_i = 1;
    t->hot = -1;
}

void ft_hunt(ft_track_t *t, uint32_t h)
{
    t->head = t->n = 0;
    t->h = h;
    t->nofix = 0;
    t->hot = -1;
    t->smin = t->smax = 0;
    memset(t->bb, 0, sizeof t->bb);
    memset(&t->cen, 0, sizeof t->cen);
    t->ver++;
}

int ft_count(const ft_track_t *t) { return t->n; }

const ft_pt_t *ft_at(const ft_track_t *t, int k) { return k >= 0 && k < t->n ? &t->ring[(t->head + k) % t->cap] : NULL; }

static ft_pt_t *at(ft_track_t *t, int k) { return &t->ring[(t->head + k) % t->cap]; }

uint32_t ft_last_i(const ft_track_t *t) { return t->n ? ft_at(t, t->n - 1)->i : 0; }

static float wgt(const ft_pt_t *p) { return (float)(p->n < WMAX ? p->n : WMAX); }

/* Point k's power with the seconds within FT_SMOOTH_MS either side of it. */
static float smooth_at(const ft_track_t *t, int k)
{
    const ft_pt_t *p = ft_at(t, k);
    float s = wgt(p) * p->mw, w = wgt(p);
    for (int j = k - 1; j >= 0; --j) {
        const ft_pt_t *q = ft_at(t, j);
        if (p->ms - q->ms > FT_SMOOTH_MS) break;
        s += wgt(q) * q->mw;
        w += wgt(q);
    }
    for (int j = k + 1; j < t->n; ++j) {
        const ft_pt_t *q = ft_at(t, j);
        if (q->ms - p->ms > FT_SMOOTH_MS) break;
        s += wgt(q) * q->mw;
        w += wgt(q);
    }
    return s / w;
}

/* A longitude difference, in 1e-7 deg, the short way round. */
static int64_t dlon7(int32_t a, int32_t b)
{
    int64_t d = (int64_t)a - b;
    if (d > 1800000000LL) d -= 3600000000LL;
    else if (d < -1800000000LL) d += 3600000000LL;
    return d;
}

static int32_t wrap_lon7(int64_t v)
{
    while (v >= 1800000000LL) v -= 3600000000LL;
    while (v < -1800000000LL) v += 3600000000LL;
    return (int32_t)v;
}

/* The hot spot, the range, the box and the centroid, from the smoothed powers: one look at every
 * point (an hour of them is 3600, a few microseconds each). */
static void survey(ft_track_t *t)
{
    t->hot = -1;
    memset(&t->cen, 0, sizeof t->cen);
    if (!t->n) return;
    const ft_pt_t *p0 = ft_at(t, 0);
    t->smin = t->smax = p0->smw;
    t->bb[0] = t->bb[2] = p0->lat7;
    t->bb[1] = t->bb[3] = p0->lon7;
    t->hot = 0;
    for (int k = 1; k < t->n; ++k) {
        const ft_pt_t *p = ft_at(t, k);
        if (p->smw > t->smax) { t->smax = p->smw; t->hot = k; }
        if (p->smw < t->smin) t->smin = p->smw;
        if (p->lat7 < t->bb[0]) t->bb[0] = p->lat7;
        if (p->lat7 > t->bb[2]) t->bb[2] = p->lat7;
        if (p->lon7 < t->bb[1]) t->bb[1] = p->lon7;
        if (p->lon7 > t->bb[3]) t->bb[3] = p->lon7;
    }
    /* in float, from the hot spot (this chip's floating point is single: an hour of points in
     * double would be a few milliseconds a second); a kilometre off is 1e5 of these units, kept to
     * a centimetre */
    const ft_pt_t *hp = ft_at(t, t->hot);
    const float best = hp->smw, cut = best * K_6DB;
    float sw = 0, sy = 0, sx = 0, sp = 0;
    int n = 0;
    for (int k = 0; k < t->n; ++k) {
        const ft_pt_t *p = ft_at(t, k);
        if (p->smw < cut) continue;
        float w = p->smw / best;
        sw += w;
        sy += w * (float)((int64_t)p->lat7 - hp->lat7);
        sx += w * (float)dlon7(p->lon7, hp->lon7);
        sp += p->smw;
        n++;
    }
    t->cen.ok = true;
    t->cen.n = n;
    t->cen.lat7 = (int32_t)((int64_t)hp->lat7 + llroundf(sy / sw));
    t->cen.lon7 = wrap_lon7((int64_t)hp->lon7 + llroundf(sx / sw));
    t->cen.rssi = 10.0f * log10f(sp / n);
    t->cen.i = 0;
}

bool ft_close(ft_track_t *t, const ft_acc_t *a, uint32_t sec_ms, const ft_fix_t *fix)
{
    if (!a || !a->n) return false;
    if (!fix) {
        t->nofix++;
        t->ver++;
        return false;
    }
    if (!t->ring || t->cap <= 0) return false;
    bool dropped = false;
    uint32_t gone_ms = 0;
    if (t->n == t->cap) {                        /* full: the oldest goes */
        gone_ms = at(t, 0)->ms;
        t->head = (t->head + 1) % t->cap;
        t->n--;
        dropped = true;
    }
    ft_pt_t *p = &t->ring[(t->head + t->n) % t->cap];
    memset(p, 0, sizeof *p);
    p->i = t->next_i++;
    if (!t->next_i) t->next_i = 1;
    p->ms = sec_ms;
    p->lat7 = fix->lat7;
    p->lon7 = fix->lon7;
    p->acc_dm = !(fix->acc > 0) ? 0 : fix->acc >= 6553.5f ? 65535 : (uint16_t)lroundf(fix->acc * 10.0f);
    p->gsrc = fix->gsrc;
    p->n = a->n;
    p->mw = a->mw / a->n;
    int r = (int)lroundf(10.0f * log10f(p->mw));
    p->rssi = (int8_t)(r > -1 ? -1 : r < -127 ? -127 : r);
    p->max = a->max;
    int best = 0;
    for (int k = 1; k < FT_KINDS; ++k)
        if (a->cnt[k] > a->cnt[best]) best = k;
    p->kind = (uint8_t)best;
    t->n++;
    /* the seconds whose neighbours changed: the newest and those within 2 s before it, and after a
     * drop those within 2 s after the one that went */
    for (int k = t->n - 1; k >= 0; --k) {
        ft_pt_t *q = at(t, k);
        if (sec_ms - q->ms > FT_SMOOTH_MS) break;
        q->smw = smooth_at(t, k);
    }
    for (int k = 0; dropped && k < t->n; ++k) {
        ft_pt_t *q = at(t, k);
        if (q->ms - gone_ms > FT_SMOOTH_MS) break;
        q->smw = smooth_at(t, k);
    }
    survey(t);
    t->ver++;
    return true;
}

int ft_after(const ft_track_t *t, uint32_t since, int max, int *first, bool *more)
{
    int lo = 0, hi = t->n;                       /* the first with an index over since */
    while (lo < hi) {
        int mid = (lo + hi) / 2;
        if (ft_at(t, mid)->i > since) hi = mid;
        else lo = mid + 1;
    }
    int c = t->n - lo;
    if (max < 0) max = 0;
    *more = c > max;
    if (c > max) c = max;
    *first = lo;
    return c;
}

bool ft_hot(const ft_track_t *t, ft_spot_t *out)
{
    memset(out, 0, sizeof *out);
    if (t->hot < 0 || t->hot >= t->n) return false;
    const ft_pt_t *p = ft_at(t, t->hot);
    out->ok = true;
    out->lat7 = p->lat7;
    out->lon7 = p->lon7;
    out->rssi = 10.0f * log10f(p->smw);
    out->i = p->i;
    out->n = 1;
    return true;
}

bool ft_centroid(const ft_track_t *t, ft_spot_t *out)
{
    *out = t->cen;
    return out->ok;
}

/* ------------------------------------------------------------------------ lines */
int ft_fmt_deg7(char *out, size_t cap, int32_t v7)
{
    uint32_t a = v7 < 0 ? (uint32_t)0 - (uint32_t)v7 : (uint32_t)v7;
    return snprintf(out, cap, "%s%lu.%07lu", v7 < 0 ? "-" : "", (unsigned long)(a / 10000000u), (unsigned long)(a % 10000000u));
}

int ft_fmt_pt(char *out, size_t cap, uint32_t h, const ft_pt_t *p, uint32_t now_ms)
{
    char la[16], lo[16];
    ft_fmt_deg7(la, sizeof la, p->lat7);
    ft_fmt_deg7(lo, sizeof lo, p->lon7);
    return snprintf(out, cap,
                    "FOXPT {\"h\":%lu,\"i\":%lu,\"ago\":%lu,\"src\":\"%s\",\"rssi\":%d,\"max\":%d,\"n\":%u,\"lat\":%s,"
                    "\"lon\":%s,\"acc\":%u.%u,\"gsrc\":\"%s\"}\n",
                    (unsigned long)h, (unsigned long)p->i, (unsigned long)(uint32_t)(now_ms - p->ms), ft_kind_name(p->kind),
                    p->rssi, p->max, (unsigned)p->n, la, lo, (unsigned)(p->acc_dm / 10), (unsigned)(p->acc_dm % 10),
                    ft_gsrc_name(p->gsrc));
}

int ft_fmt_ok(char *out, size_t cap, uint32_t h, int count, uint32_t last, bool more, uint32_t nofix)
{
    return snprintf(out, cap, "OK fox track %lu %d %lu %d %lu", (unsigned long)h, count, (unsigned long)last, more ? 1 : 0,
                    (unsigned long)nofix);
}

/* ---------------------------------------------------------------- the grid fit */
/* in the fit's inner loop: inline whatever the optimiser thinks (-Os made it a call a sum) */
static inline __attribute__((always_inline)) float log2_fast(float x)
{
    union {
        float f;
        uint32_t u;
    } v;
    v.f = x;
    float e = (float)(int32_t)((v.u >> 23) & 0xff) - 127.0f;
    v.u = (v.u & 0x007fffffu) | 0x3f800000u;     /* the mantissa, 1 .. 2 */
    float t = v.f - 1.0f;                         /* log2(1 + t): a cubic, exact at 0 and 1 */
    return e + t * (1.422866821f + t * (-0.582089233f + t * 0.159222412f));
}

float ft_log2(float x) { return log2_fast(x); }

#define LOG2_100 6.64385619f

/* The grid of a stage, square round the box's middle: the fine one the box and 10 m (or 15 %) round
 * it, the wide one 1.5 times the box round it (100 m at least, 800 at most). */
static void grid_at(ft_fit_t *f, int stage)
{
    float pad = stage ? f->span * 1.5f : f->span * 0.15f;
    if (stage) pad = pad < 100.0f ? 100.0f : pad > 800.0f ? 800.0f : pad;
    else if (pad < 10.0f) pad = 10.0f;
    const float size = f->span + 2.0f * pad;
    f->stage = stage;
    f->cell = size / FT_FIT_G;
    f->x0 = -size / 2.0f;
    f->y0 = -size / 2.0f;
    f->next = 0;
}

bool ft_fit_begin(ft_fit_t *f, const ft_track_t *t, int kind, uint32_t now_ms)
{
    memset(f, 0, sizeof *f);
    f->state = FT_FIT_DONE;
    f->res.h = t->h;
    f->res.ms = now_ms;
    f->res.upto = ft_last_i(t);
    if (t->n < FT_FIT_MIN_PTS) return false;
    /* the frame: metres from the middle of the track's box */
    f->lat7c = (int32_t)(((int64_t)t->bb[0] + t->bb[2]) / 2);
    f->lon7c = (int32_t)(((int64_t)t->bb[1] + t->bb[3]) / 2);
    f->kx7 = (float)(111320.0 * cos(f->lat7c * 1e-7 * 3.14159265358979 / 180.0) * 1e-7);
    f->ky7 = 110540.0f * 1e-7f;
    const float sx = (float)((int64_t)t->bb[3] - t->bb[1]) * f->kx7, sy = (float)((int64_t)t->bb[2] - t->bb[0]) * f->ky7;
    const float span = sx > sy ? sx : sy;
    if (!(span >= FT_FIT_MIN_SPAN)) return false;
    /* the places: the box cut in squares of b, each the mean of the seconds in it */
    const float b = span / FT_FIT_BINS > 2.0f ? span / FT_FIT_BINS : 2.0f;
    int nbx = (int)(sx / b) + 1, nby = (int)(sy / b) + 1;
    if (nbx > FT_FIT_BINS + 1) nbx = FT_FIT_BINS + 1;
    if (nby > FT_FIT_BINS + 1) nby = FT_FIT_BINS + 1;
    const float xmin = (float)((int64_t)t->bb[1] - f->lon7c) * f->kx7, ymin = (float)((int64_t)t->bb[0] - f->lat7c) * f->ky7;
    for (int k = 0; k < t->n; ++k) {
        const ft_pt_t *p = ft_at(t, k);
        float x = (float)((int64_t)p->lon7 - f->lon7c) * f->kx7, y = (float)((int64_t)p->lat7 - f->lat7c) * f->ky7;
        int bx = (int)((x - xmin) / b), by = (int)((y - ymin) / b);
        bx = bx < 0 ? 0 : bx >= nbx ? nbx - 1 : bx;
        by = by < 0 ? 0 : by >= nby ? nby - 1 : by;
        ft_place_t *s = &f->sp[by * nbx + bx];
        s->x += x;
        s->y += y;
        s->a += p->mw;
        s->w += 1.0f;
    }
    const float inv_s2 = 1.0f / (FT_FIT_SIGMA * FT_FIT_SIGMA);
    float sumw = 0;
    for (int k = 0; k < nbx * nby; ++k) {
        ft_place_t s = f->sp[k];
        if (s.w <= 0) continue;
        ft_place_t *o = &f->sp[f->ns++];
        o->x = s.x / s.w;
        o->y = s.y / s.w;
        o->a = 10.0f * log10f(s.a / s.w);
        o->w = (s.w < WMAX ? s.w : WMAX) * inv_s2;
        sumw += o->w;
    }
    if (f->ns < 3) return false;
    f->span = span;
    grid_at(f, 0);
    /* P0's prior: the phone's tri.dart's (BLE -59, Wi-Fi -40 at 1 m, give or take 10 dB; a probe
     * request is a Wi-Fi station's, so Wi-Fi's); FPV's and the SDR's readings are on their own scale,
     * so theirs is free */
    float p0sd = 10.0f;
    f->p0p = kind == FT_WIFI || kind == FT_PROBE ? -40.0f : -59.0f;
    if (kind == FT_FPV || kind == FT_SDR) {
        f->p0p = 0;
        p0sd = 1000.0f;
    }
    f->wp = 1.0f / (p0sd * p0sd);
    f->sumw = sumw + f->wp;
    f->c = 10.0f * FT_FIT_EXP / LOG2_100;
    f->res.pts = f->ns;
    f->state = FT_FIT_RUN;
    return true;
}

/* At (x, y): the readings' P0 there (*p0) and how far they are from the model, chi^2. Every sum
 * from the first place's value there, so the floats keep their places. */
static float cell_chi(const ft_fit_t *f, float x, float y, float *p0)
{
    float a0 = 0, s1 = 0, s2 = 0;
    for (int q = 0; q < f->ns; ++q) {
        const ft_place_t *s = &f->sp[q];
        float dx = x - s->x, dy = y - s->y, r2 = dx * dx + dy * dy;
        if (r2 < 0.25f) r2 = 0.25f;                 /* 0.5 m, as tri.dart */
        float a = s->a + f->c * log2_fast(r2);      /* the P0 this place says */
        if (!q) a0 = a;
        float d = a - a0;
        s1 += s->w * d;
        s2 += s->w * d * d;
    }
    float dp = f->p0p - a0;
    s1 += f->wp * dp;
    s2 += f->wp * dp * dp;
    if (p0) *p0 = a0 + s1 / f->sumw;
    float chi = s2 - s1 * s1 / f->sumw;
    return chi > 0 ? chi : 0;
}

/* A grid's cells are done: its best cell (*best) and whether that is on the grid's edge. */
static bool grid_best(const ft_fit_t *f, int *best)
{
    const int nc = FT_FIT_G * FT_FIT_G;
    int b = 0;
    for (int c = 1; c < nc; ++c)
        if (f->chi[c] < f->chi[b]) b = c;
    *best = b;
    const int bi = b % FT_FIT_G, bj = b / FT_FIT_G;
    return bi == 0 || bj == 0 || bi == FT_FIT_G - 1 || bj == FT_FIT_G - 1;
}

/* The grid's answer from its cells (the chi^2 turned into the posterior, in place): the best cell
 * refined by the posterior's mean over the 5 x 5 round it, the radius about that holding 68 % of
 * the posterior, the share of the posterior in the grid's outer cells. */
static void grid_answer(ft_fit_t *f, int best, ft_grid_t *g)
{
    const int nc = FT_FIT_G * FT_FIT_G;
    const float cmin = f->chi[best];
    int dof = f->ns + 1 - 3;
    float s2 = dof > 0 ? cmin / dof : 1.0f;
    if (s2 < 1.0f) s2 = 1.0f;
    float tw = 0, edge = 0;
    for (int c = 0; c < nc; ++c) {
        float d = 0.5f * (f->chi[c] - cmin) / s2;
        f->chi[c] = d > 30.0f ? 0.0f : expf(-d);
        tw += f->chi[c];
        int i = c % FT_FIT_G, j = c / FT_FIT_G;
        if (i == 0 || j == 0 || i == FT_FIT_G - 1 || j == FT_FIT_G - 1) edge += f->chi[c];
    }
    const int bi = best % FT_FIT_G, bj = best / FT_FIT_G;
    float lw = 0, mx = 0, my = 0;
    for (int j = bj - 2; j <= bj + 2; ++j)
        for (int i = bi - 2; i <= bi + 2; ++i) {
            if (i < 0 || j < 0 || i >= FT_FIT_G || j >= FT_FIT_G) continue;
            float v = f->chi[j * FT_FIT_G + i];
            lw += v;
            mx += v * (f->x0 + (i + 0.5f) * f->cell);
            my += v * (f->y0 + (j + 0.5f) * f->cell);
        }
    const float x = mx / lw, y = my / lw;
#define RINGS 100
    float hist[RINGS];
    memset(hist, 0, sizeof hist);
    const float maxd = f->cell * FT_FIT_G * 1.4143f;   /* rings of a hundredth of the grid's diagonal */
    for (int c = 0; c < nc; ++c) {
        float v = f->chi[c];
        if (v < 1e-9f * tw) continue;
        float dx = f->x0 + (c % FT_FIT_G + 0.5f) * f->cell - x, dy = f->y0 + (c / FT_FIT_G + 0.5f) * f->cell - y;
        int k = (int)(sqrtf(dx * dx + dy * dy) / maxd * RINGS);
        hist[k < 0 ? 0 : k > RINGS - 1 ? RINGS - 1 : k] += v;
    }
    float acc = 0, r68 = maxd;
    for (int k = 0; k < RINGS; ++k) {
        acc += hist[k];
        if (acc >= 0.68f * tw) {
            r68 = (k + 1) * maxd / RINGS;
            break;
        }
    }
#undef RINGS
    g->ok = true;
    g->x = x;
    g->y = y;
    g->err = r68 > 0.6f * f->cell ? r68 : 0.6f * f->cell;
    g->chimin = cmin;
    g->edge = edge / tw;
}

/* A stage's cells are done. The fine grid's answer kept, the wide grid next; the wide grid's best
 * cell on its edge grows it (its cells again); its answer, then the better of the two. False while
 * there is more to work out. */
static bool fit_finish(ft_fit_t *f)
{
    int best;
    bool edge = grid_best(f, &best);
    if (f->stage == 0) {
        grid_answer(f, best, &f->fine);
        grid_at(f, 1);
        return false;
    }
    if (edge) {
        if (f->grow >= FT_FIT_GROW) return true;    /* further than it can tell: no result */
        f->grow++;
        f->cell *= 2.0f;
        f->x0 *= 2.0f;
        f->y0 *= 2.0f;
        f->next = 0;
        return false;
    }
    grid_answer(f, best, &f->wide);
    /* the fine grid's, where it fits the readings as well as the wide one's best (its cells are
     * finer, so a fox it holds fits better there); its error the wide grid's too when a good share
     * of its posterior runs off its edge (a ridge that goes on past it) */
    const ft_grid_t *g = &f->wide;
    float err = f->wide.err;
    if (f->fine.ok && f->fine.chimin <= f->wide.chimin) {
        g = &f->fine;
        err = f->fine.edge > 0.05f && f->wide.err > f->fine.err ? f->wide.err : f->fine.err;
    }
    f->res.err = err;
    cell_chi(f, g->x, g->y, &f->res.p0);
    f->res.lat7 = (int32_t)((int64_t)f->lat7c + llroundf(g->y / f->ky7));
    f->res.lon7 = wrap_lon7((int64_t)f->lon7c + llroundf(g->x / f->kx7));
    f->res.ok = true;
    return true;
}

bool ft_fit_step(ft_fit_t *f, int budget)
{
    if (f->state != FT_FIT_RUN) return true;
    const int nc = FT_FIT_G * FT_FIT_G;
    if (f->next >= nc) {                            /* a grid's cells done: its answer, a step of its own */
        if (!fit_finish(f)) return false;           /* the wide grid next, or wider: its cells from the next step */
        f->state = FT_FIT_DONE;
        return true;
    }
    while (budget > 0 && f->next < nc) {
        int c = f->next++;
        f->chi[c] = cell_chi(f, f->x0 + (c % FT_FIT_G + 0.5f) * f->cell, f->y0 + (c / FT_FIT_G + 0.5f) * f->cell, NULL);
        budget -= f->ns;
    }
    return false;
}

bool ft_fit_finishing(const ft_fit_t *f) { return f->state == FT_FIT_RUN && f->next >= FT_FIT_G * FT_FIT_G; }

/* -------------------------------------------------------------------- FOXEST */
/* Appends to out (cap) at *o, never past the end. */
static void cat(char *out, size_t cap, size_t *o, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
static void cat(char *out, size_t cap, size_t *o, const char *fmt, ...)
{
    if (*o >= cap) return;
    va_list a;
    va_start(a, fmt);
    int k = vsnprintf(out + *o, cap - *o, fmt, a);
    va_end(a);
    if (k > 0) *o = *o + (size_t)k < cap ? *o + (size_t)k : cap - 1;
}

int ft_fmt_est(char *out, size_t cap, const ft_track_t *t, const ft_fitres_t *fit, uint32_t now_ms)
{
    size_t o = 0;
    char la[16], lo[16];
    if (!cap) return 0;
    out[0] = 0;
    if (!t) {
        cat(out, cap, &o, "FOXEST {\"h\":0,\"n\":0,\"src\":null,\"hot\":null,\"cen\":null,\"fit\":null}\n");
        return (int)o;
    }
    const ft_pt_t *last = t->n ? ft_at(t, t->n - 1) : NULL;
    cat(out, cap, &o, "FOXEST {\"h\":%lu,\"n\":%d,\"src\":", (unsigned long)t->h, t->n);
    if (last) cat(out, cap, &o, "\"%s\"", ft_kind_name(last->kind));
    else cat(out, cap, &o, "null");
    ft_spot_t s;
    if (ft_hot(t, &s)) {
        ft_fmt_deg7(la, sizeof la, s.lat7);
        ft_fmt_deg7(lo, sizeof lo, s.lon7);
        cat(out, cap, &o, ",\"hot\":{\"lat\":%s,\"lon\":%s,\"rssi\":%d,\"i\":%lu}", la, lo, (int)lroundf(s.rssi),
            (unsigned long)s.i);
    } else {
        cat(out, cap, &o, ",\"hot\":null");
    }
    if (ft_centroid(t, &s)) {
        ft_fmt_deg7(la, sizeof la, s.lat7);
        ft_fmt_deg7(lo, sizeof lo, s.lon7);
        cat(out, cap, &o, ",\"cen\":{\"lat\":%s,\"lon\":%s,\"rssi\":%d,\"n\":%d}", la, lo, (int)lroundf(s.rssi), s.n);
    } else {
        cat(out, cap, &o, ",\"cen\":null");
    }
    if (fit && fit->ok && fit->h == t->h) {
        ft_fmt_deg7(la, sizeof la, fit->lat7);
        ft_fmt_deg7(lo, sizeof lo, fit->lon7);
        cat(out, cap, &o, ",\"fit\":{\"lat\":%s,\"lon\":%s,\"err\":%ld,\"p0\":%d,\"pts\":%d,\"ago\":%lu}", la, lo,
            lroundf(fit->err), (int)lroundf(fit->p0), fit->pts, (unsigned long)(uint32_t)(now_ms - fit->ms));
    } else {
        cat(out, cap, &o, ",\"fit\":null");
    }
    cat(out, cap, &o, "}\n");
    return (int)o;
}
