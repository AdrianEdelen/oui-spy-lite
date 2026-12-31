/**
 * fox_map.cpp - the hunt on the map: the fox track as the layer of FOXHUNTER's MAP (fox_hunt.cpp,
 * on app_dash.cpp's map: dash_embed_map_layer), drawn at the map's own pace from what
 * fox_track.cpp keeps and the sweeps' crossing (fox_fix.cpp):
 *   the track     a 2 px line from second to second, its colour its signal there (each second
 *                 smoothed over 2 s either side, as the hot spot is), from the theme's accent at
 *                 this hunt's weakest to its title colour at its strongest; a stretch of 10 s or
 *                 more with no point dashed (nothing was heard there with a fix); a step within a
 *                 pixel of the last one drawn passed over, so a long track costs what its length on
 *                 screen does
 *   the hot spot  a diamond in the title colour, black round it, its signal beside it (LABELS)
 *   the centroid  a white cross
 *   the fit       a dashed white ring, its radius the fit's error, a white dot in its middle
 *   the sweeps    FOXGEO's: each sweep's place a dot in the accent, its bearing a dashed line once
 *                 north is known, where they cross a ring of its error in the title colour
 * NO GPS FIX in the corner while the board has none: no point goes on the track until it does.
 * The map frames (FIT) the track, those places and the board.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "fox_sweep.h"
#include "fox_track.h"
#include "launcher.h"
#include "map_tiles.h"
#include "rb_gps.h"
#include "shell.h"
#include "ui_kit.h"

#define LEVELS  8                    /* the track's colours, weak to strong */
#define FIT_MAX 500.0f               /* m: a fit less sure than this is not drawn */

static uint16_t s_col[LEVELS];
static float s_th[LEVELS - 1];       /* the smoothed powers (mW) where each colour above the first begins */

static uint8_t chan(float v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : lroundf(v)); }

/* The theme's two colours and the steps between them, each step as bright as the two are (a plain
 * blend of two bright colours can go grey half way). */
static void colours(void)
{
    const rgb_t a = ui_theme_accent_rgb(), b = ui_theme_title_rgb();
    const float va = fmaxf(a.r, fmaxf(a.g, a.b)), vb = fmaxf(b.r, fmaxf(b.g, b.b));
    for (int k = 0; k < LEVELS; ++k) {
        float f = (float)k / (LEVELS - 1);
        float r = a.r + (b.r - a.r) * f, g = a.g + (b.g - a.g) * f, bl = a.b + (b.b - a.b) * f;
        float have = fmaxf(r, fmaxf(g, bl)), want = va + (vb - va) * f;
        if (have > 0) {
            r *= want / have;
            g *= want / have;
            bl *= want / have;
        }
        s_col[k] = rgb565_swapped(chan(r), chan(g), chan(bl));
    }
}

/* This hunt's range of smoothed powers in LEVELS steps, 10 dB at the least (a flat track is not
 * spread over every colour). */
static void steps(const ft_track_t *t)
{
    float lo = t->smin, hi = t->smax;
    if (!(lo > 0) || hi < lo) lo = hi = 1e-9f;
    if (hi < lo * 10.0f) {
        float mid = sqrtf(lo * hi);
        lo = mid / 3.16227766f;
        hi = mid * 3.16227766f;
    }
    for (int k = 1; k < LEVELS; ++k) s_th[k - 1] = lo * powf(hi / lo, (float)k / LEVELS);
}

static int level(float smw)
{
    int k = 0;
    while (k < LEVELS - 1 && smw >= s_th[k]) k++;
    return k;
}

static int clampi(float v) { return v < -1e6f ? -1000000 : v > 1e6f ? 1000000 : (int)lroundf(v); }

static void xy(int32_t lat7, int32_t lon7, int *x, int *y)
{
    double fx, fy;
    dash_map_xy(lat7 / 1e7, lon7 / 1e7, &fx, &fy);
    *x = clampi((float)fmax(-1e6, fmin(1e6, fx)));
    *y = clampi((float)fmax(-1e6, fmin(1e6, fy)));
}

/* A radius of m metres at lat, in pixels: 6 at the least, so a tight one still shows. */
static int px_of(float m, double lat)
{
    double r = m / dash_map_mpp(lat);
    return r < 6 ? 6 : r > 1e6 ? 1000000 : (int)lround(r);
}

static void diamond(int x, int y, int r, uint16_t c)
{
    for (int j = -r; j <= r; ++j) {
        int w = r - abs(j);
        dash_map_fill(x - w, y + j, 2 * w + 1, 1, c);
    }
}

static void cross(int x, int y, int r, uint16_t c, uint16_t edge)
{
    dash_map_fill(x - r - 1, y - 1, 2 * r + 3, 3, edge);
    dash_map_fill(x - 1, y - r - 1, 3, 2 * r + 3, edge);
    dash_map_fill(x - r, y, 2 * r + 1, 1, c);
    dash_map_fill(x, y - r, 1, 2 * r + 1, c);
}

/* The sweeps' bearings and where they cross (FOXGEO), under the track. */
static void sweeps(void)
{
    int n = fsw_log_count();
    for (int i = 0; i < n; ++i) {
        fsw_fix_t f;
        float tb;
        if (!fsw_log_get(i, &f, &tb) || isnan(tb)) continue;
        int x, y;
        xy((int32_t)lround(f.lat * 1e7), (int32_t)lround(f.lon * 1e7), &x, &y);
        float a = tb * (float)M_PI / 180.0f;
        dash_map_line(x, y, x + (int)lroundf(4000 * sinf(a)), y - (int)lroundf(4000 * cosf(a)), C_ACCENT, true, false);
    }
    fsw_est_t e;
    fsw_estimate(&e);
    if (e.ok) {
        int x, y;
        xy((int32_t)lround(e.lat * 1e7), (int32_t)lround(e.lon * 1e7), &x, &y);
        int r = px_of(e.err_m, e.lat);
        dash_map_ring(x, y, r + 1, C_BLACK, false);
        dash_map_ring(x, y, r, C_TITLE, false);
        cross(x, y, 4, C_TITLE, C_BLACK);
    }
    for (int i = 0; i < n; ++i) {
        fsw_fix_t f;
        float tb;
        if (!fsw_log_get(i, &f, &tb)) continue;
        int x, y;
        xy((int32_t)lround(f.lat * 1e7), (int32_t)lround(f.lon * 1e7), &x, &y);
        dash_map_disc(x, y, 4, C_BLACK);
        dash_map_disc(x, y, 3, C_ACCENT);
    }
}

/* The track: second to second, by its signal. The oldest point is the reference; every other is
 * placed from it by the map's scale there (a degree's pixels east and north, worked out once a
 * draw), so an hour of points is a multiply each, not a Mercator sum: within a few kilometres of
 * it that is within a pixel at any zoom the map has. */
static void track(const ft_track_t *t)
{
    const int n = ft_count(t);
    if (!n) return;
    const ft_pt_t *r0 = ft_at(t, 0);
    double rx, ry, ex, ey, nx, ny;
    const double la0 = r0->lat7 / 1e7, lo0 = r0->lon7 / 1e7;
    dash_map_xy(la0, lo0, &rx, &ry);
    dash_map_xy(la0, lo0 + 0.001, &ex, &ey);
    dash_map_xy(la0 + 0.001, lo0, &nx, &ny);
    const float kx = (float)((ex - rx) / 10000.0), ky = (float)((ny - ry) / 10000.0);   /* px per 1e-7 deg */
    const float fx0 = (float)fmax(-1e7, fmin(1e7, rx)), fy0 = (float)fmax(-1e7, fmin(1e7, ry));
    int px = 0, py = 0, mlv = 0;
    uint32_t pms = 0;
    bool gap = false;
    for (int k = 0; k < n; ++k) {
        const ft_pt_t *p = ft_at(t, k);
        int x = clampi(fx0 + (float)((int64_t)p->lon7 - r0->lon7) * kx), y = clampi(fy0 + (float)((int64_t)p->lat7 - r0->lat7) * ky);
        int lv = level(p->smw);
        if (!k) {
            px = x;
            py = y;
            mlv = lv;
            pms = p->ms;
            continue;
        }
        if (p->ms - pms >= FT_GAP_MS) gap = true;   /* nothing heard with a fix for 10 s: dashed */
        pms = p->ms;
        if (lv > mlv) mlv = lv;                      /* the strongest of what it passes over shows */
        if (abs(x - px) <= 1 && abs(y - py) <= 1 && k + 1 < n) continue;
        dash_map_line(px, py, x, y, s_col[mlv], gap, true);
        px = x;
        py = y;
        mlv = lv;
        gap = false;
    }
    if (n == 1) {
        dash_map_disc(px, py, 3, C_BLACK);
        dash_map_disc(px, py, 2, s_col[mlv]);
    }
}

void fox_map_draw(void)
{
    colours();
    double la, lo;
    float acc;
    int mx, my, mw, mh;
    dash_map_rect(&mx, &my, &mw, &mh);
    if (!gpsFix(la, lo, acc)) dash_map_text(mx + 4, my + 3, "NO GPS FIX", C_WHITE);
    sweeps();
    const ft_track_t *t = fox_track_now();
    if (!t) return;
    fox_track_want_fit();
    steps(t);
    track(t);
    int x, y;
    ft_fitres_t f;
    if (fox_track_fit(&f) && f.err <= FIT_MAX) {
        xy(f.lat7, f.lon7, &x, &y);
        int r = px_of(f.err, f.lat7 / 1e7);
        dash_map_ring(x, y, r, C_WHITE, true);
        dash_map_disc(x, y, 3, C_BLACK);
        dash_map_disc(x, y, 2, C_WHITE);
    }
    ft_spot_t s;
    if (ft_centroid(t, &s)) {
        xy(s.lat7, s.lon7, &x, &y);
        cross(x, y, 4, C_WHITE, C_BLACK);
    }
    if (ft_hot(t, &s)) {
        xy(s.lat7, s.lon7, &x, &y);
        diamond(x, y, 7, C_BLACK);
        diamond(x, y, 5, C_TITLE);
        if (map_opt(MO_LABELS) && x >= mx && x < mx + mw && y >= my && y < my + mh) {   /* with its diamond on the map */
            const ft_pt_t *hp = ft_at(t, t->hot);
            bool db = hp && (hp->kind == FT_FPV || hp->kind == FT_SDR);   /* FPV's and the SDR's own scale, as WALK shows it */
            char l[16];
            snprintf(l, sizeof l, db ? "%d DB" : "%d", (int)lroundf(s.rssi) + (db ? 100 : 0));
            /* whole on the map: right of the diamond, else left of it; never cut at an edge */
            int tw = shell_text_w(l, 2), lx = x + 10 + tw <= mx + mw - 2 ? x + 10 : x - 10 - tw, ly = y - 5;
            ly = ly < my + 2 ? my + 2 : ly > my + mh - 12 ? my + mh - 12 : ly;
            if (lx >= mx + 2) dash_map_text(lx, ly, l, C_TITLE);
        }
    }
}

int fox_map_frame(double *lat, double *lon, int max)
{
    int n = 0;
    auto add = [&](double a, double b) {
        if (n < max) {
            lat[n] = a;
            lon[n] = b;
            n++;
        }
    };
    const ft_track_t *t = fox_track_now();
    if (t && ft_count(t)) {
        add(t->bb[0] / 1e7, t->bb[1] / 1e7);
        add(t->bb[2] / 1e7, t->bb[3] / 1e7);
        ft_fitres_t f;
        if (fox_track_fit(&f) && f.err <= FIT_MAX) add(f.lat7 / 1e7, f.lon7 / 1e7);
    }
    fsw_est_t e;
    fsw_estimate(&e);
    if (e.ok) add(e.lat, e.lon);
    for (int i = 0, k = fsw_log_count(); i < k; ++i) {
        fsw_fix_t f;
        float tb;
        if (fsw_log_get(i, &f, &tb)) add(f.lat, f.lon);
    }
    double la, lo;
    float acc;
    if (gpsFix(la, lo, acc)) add(la, lo);
    return n;
}
