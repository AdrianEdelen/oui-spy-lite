/**
 * drone_pick_core.c - see drone_pick_core.h.
 */
#include "drone_pick_core.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* Addresses compared without case (DASH writes them one way, a console line may another). */
static int keycmp(const char *a, const char *b)
{
    a = a ? a : "";
    b = b ? b : "";
    for (;; ++a, ++b) {
        int x = (unsigned char)*a, y = (unsigned char)*b;
        if (x >= 'A' && x <= 'Z') x += 'a' - 'A';
        if (y >= 'A' && y <= 'Z') y += 'a' - 'A';
        if (x != y || !x) return x - y;
    }
}

bool dp_live(uint32_t now, uint32_t last, uint32_t live_ms) { return now - last < live_ms; }

/* a above b in SKY SPY's list: first heard more lately, then by address */
static bool above(const dp_drone_t *a, const dp_drone_t *b, uint32_t now)
{
    uint32_t aa = now - a->first, ab = now - b->first;
    if (aa != ab) return aa < ab;
    return keycmp(a->key, b->key) < 0;
}

int dp_order(const dp_drone_t *ds, int n, uint32_t now, uint32_t live_ms, int *out)
{
    int k = 0;
    if (n > DP_MAX) n = DP_MAX;
    for (int i = 0; i < n; ++i) {
        if (!dp_live(now, ds[i].last, live_ms)) continue;
        int j = k++;
        while (j > 0 && above(&ds[i], &ds[out[j - 1]], now)) {
            out[j] = out[j - 1];
            --j;
        }
        out[j] = i;
    }
    return k;
}

int dp_first(const dp_drone_t *ds, int n, uint32_t now, uint32_t live_ms)
{
    int ord[DP_MAX];
    int k = dp_order(ds, n, now, live_ms, ord);
    for (int i = 0; i < k; ++i)
        if (ds[ord[i]].pos) return ord[i];
    return k ? ord[0] : -1;
}

int dp_step(const dp_drone_t *ds, int n, uint32_t now, uint32_t live_ms, const char *cur, uint32_t cur_first, int dir)
{
    int ord[DP_MAX];
    int k = dp_order(ds, n, now, live_ms, ord);
    if (!k) return -1;
    if (!cur || !cur[0]) return dir >= 0 ? ord[0] : ord[k - 1];
    for (int i = 0; i < k; ++i)
        if (!keycmp(ds[ord[i]].key, cur)) return ord[(i + (dir >= 0 ? 1 : k - 1)) % k];
    /* not live: the live ones above where it would be, then the one after it or before */
    const dp_drone_t c = { cur, cur_first, 0, false };
    int j = 0;
    while (j < k && above(&ds[ord[j]], &c, now)) ++j;
    return dir >= 0 ? ord[j % k] : ord[(j + k - 1) % k];
}

int dp_place(const dp_drone_t *ds, int n, uint32_t now, uint32_t live_ms, const char *cur, int *count)
{
    int ord[DP_MAX];
    int k = dp_order(ds, n, now, live_ms, ord);
    if (count) *count = k;
    for (int i = 0; cur && cur[0] && i < k; ++i)
        if (!keycmp(ds[ord[i]].key, cur)) return i + 1;
    return 0;
}

double dp_dist_m(double la1, double lo1, double la2, double lo2)
{
    const double r = 6371000.0, k = M_PI / 180.0;
    double dla = (la2 - la1) * k, dlo = (lo2 - lo1) * k;
    double a = sin(dla / 2) * sin(dla / 2) + cos(la1 * k) * cos(la2 * k) * sin(dlo / 2) * sin(dlo / 2);
    return 2 * r * atan2(sqrt(a), sqrt(1 - a));
}

void dp_dist(char *out, size_t n, double m)
{
    if (!(m >= 0) || m > 1e9) snprintf(out, n, "?");   /* no number: a position that is not one */
    else if (m < 1000) snprintf(out, n, "%dM", (int)lround(m));
    else if (m < 10000) snprintf(out, n, "%.1fKM", m / 1000);
    else snprintf(out, n, "%dKM", (int)lround(m / 1000));
}

/* ------------------------------------------------------------ the band */
typedef struct {
    char (*lines)[DP_LINE_LEN];
    uint8_t *ink;
    int n, cols;
    bool over;                  /* more than DP_LINES */
} out_t;

/* t as lines of at most cols: broken at the last space that fits, a word longer than a line split,
 * nothing left out. */
static void emit(out_t *o, const char *t, uint8_t ink)
{
    const char *p = t;
    while (*p == ' ') ++p;
    while (*p) {
        size_t rest = strlen(p), take = rest;
        if (rest > (size_t)o->cols) {
            size_t sp = (size_t)o->cols;          /* p[cols] is in the text: a break before it fits */
            while (sp > 0 && p[sp] != ' ') --sp;
            take = sp ? sp : (size_t)o->cols;
        }
        size_t len = take;
        while (len > 0 && p[len - 1] == ' ') --len;
        if (o->n >= DP_LINES) {
            o->over = true;
            return;
        }
        memcpy(o->lines[o->n], p, len);
        o->lines[o->n][len] = 0;
        o->ink[o->n++] = ink;
        p += take;
        while (*p == ' ') ++p;
    }
}

static void ago(char *o, size_t n, uint32_t ms)
{
    uint32_t s = ms / 1000;
    if (s < 60) snprintf(o, n, "%luS", (unsigned long)s);
    else if (s < 3600) snprintf(o, n, "%luM", (unsigned long)(s / 60));
    else snprintf(o, n, "%luH", (unsigned long)(s / 3600));
}

int dp_lines(const dp_info_t *in, int cols, char lines[][DP_LINE_LEN], uint8_t *ink)
{
    out_t o = { lines, ink, 0, cols < DP_LINE_LEN - 1 ? cols : DP_LINE_LEN - 1, false };
    if (o.cols < 8) return 0;
    char b[96], d[24];
    if (!in->name) {
        emit(&o, "NO LIVE DRONES", DP_INK_HEAD);
        snprintf(b, sizeof b, "NONE HEARD IN THE LAST %luS", (unsigned long)(in->live_ms / 1000));
        emit(&o, b, DP_INK_NOTE);
        return o.over ? 0 : o.n;
    }
    emit(&o, in->name[0] ? in->name : "?", in->live ? DP_INK_NAME : DP_INK_QUIET);
    if (!in->live) {
        ago(d, sizeof d, in->ago_ms);
        snprintf(b, sizeof b, "LAST HEARD %s AGO", d);
        emit(&o, b, DP_INK_NOTE);
    } else if (in->pos) {
        /* as SKY SPY's row writes them: whole metres (cut, not rounded), m/s to the nearest */
        float a = isnan(in->alt) ? 0.0f : fmaxf(-99999.0f, fminf(999999.0f, in->alt));
        float s = isnan(in->spd) || in->spd < 0 ? 0.0f : fminf(99999.0f, in->spd);
        if (in->me) {
            dp_dist(d, sizeof d, dp_dist_m(in->mlat, in->mlon, in->lat, in->lon));
            snprintf(b, sizeof b, "ALT %dM  %.0fM/S  %s AWAY", (int)a, s, d);
        } else {
            snprintf(b, sizeof b, "ALT %dM  %.0fM/S  NO GPS FIX", (int)a, s);
        }
        emit(&o, b, DP_INK_DATA);
    } else {
        emit(&o, "NO POSITION FROM THIS DRONE YET", DP_INK_NOTE);
    }
    if (in->pilot) {
        if (in->me) {
            dp_dist(d, sizeof d, dp_dist_m(in->mlat, in->mlon, in->plat, in->plon));
            snprintf(b, sizeof b, "PILOT %s AWAY", d);
        } else if (in->pos) {
            dp_dist(d, sizeof d, dp_dist_m(in->lat, in->lon, in->plat, in->plon));
            snprintf(b, sizeof b, "PILOT %s FROM THE DRONE", d);
        } else {
            snprintf(b, sizeof b, "PILOT %.5f %.5f", in->plat, in->plon);
        }
        emit(&o, b, DP_INK_PILOT);
    }
    return o.over ? 0 : o.n;
}

void dp_status(char *out, size_t n, int place, int count)
{
    if (place > 0) snprintf(out, n, "%d OF %d LIVE", place, count);
    else snprintf(out, n, "%d LIVE", count);
}
