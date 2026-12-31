/**
 * skyspy_map.cpp - SKY SPY's drones on the map (skyspy_map.h): a layer over DASH's MAP
 * (dash_embed_map_drone, launcher.h) that keeps the map on the drone picked and draws a band and two
 * buttons over it. Which drone, the next and the one before, and the band's words come from
 * drone_pick_core.c; the drones from DASH's table (rb_dash.h), as SKY SPY's list reads them.
 *
 * In the map's own part of the screen (0..269 x 20..159; the strip of + - FIT ME BACK to its right
 * is DASH's):
 *   the band     across the top, a line of size-2 text a row (32 characters), as tall as its lines
 *                (two or three); its frame the title colour's, 2 px, while the map is on its drone
 *   PREV, NEXT   two buttons at the foot, between the scale bar (bottom left, to x 66) and the
 *                tiles' credit (bottom right, its tap from x 231), which stay as they are; dim
 *                while there is no other live drone to go to
 * DASH frames, centres and follows in the map between the two (dash_layer_t top and bottom).
 */
#include "skyspy_map.h"

#include <Arduino.h>
#include <string.h>
#include <strings.h>

#include "drone_pick_core.h"
#include "launcher.h"
#include "rb_dash.h"
#include "rb_gps.h"
#include "ui_kit.h"

#define BAND_COLS 32                     /* characters a band line holds: 32 * 8 - 2 = 254 px of its 266 */
#define BAND_TOP  46                     /* the band's room at the map's top: three lines and its gaps */
#define BT_W      76                     /* PREV and NEXT */
#define BT_H      30
#define BT_X      70                     /* PREV from here; NEXT ends at 228 */
#define BT_GAP    6
#define FOOT      (BT_H + 4)             /* their room at the map's foot */

static bool s_on;
static void (*s_back)(void);
static char s_sel[18];                   /* the drone picked, its own address; "" none */
static uint32_t s_selFirst;              /* when it was first heard: its place once it is quiet or gone */
static int s_bandH;                      /* the band's height as last drawn (its tap) */

struct Rect { int x, y, w, h; };

static bool in(const Rect &r, int x, int y, int pad)
{
    return x >= r.x - pad && x < r.x + r.w + pad && y >= r.y - pad && y < r.y + r.h + pad;
}

static void layout(Rect &band, Rect &prev, Rect &next, int lines)
{
    int mx, my, mw, mh;
    dash_map_rect(&mx, &my, &mw, &mh);
    band = { mx + 2, my + 2, mw - 4, lines * 12 + 6 };
    prev = { mx + BT_X, my + mh - BT_H - 2, BT_W, BT_H };
    next = { mx + BT_X + BT_W + BT_GAP, my + mh - BT_H - 2, BT_W, BT_H };
}

/* DASH's drones for the core: their addresses, when first and last heard, a position or not. */
static int table(DashDrone **dr, dp_drone_t *ds)
{
    int n = dash_drones(dr);
    for (int i = 0; i < n; ++i) ds[i] = dp_drone_t{ dr[i]->mac, dr[i]->first, dr[i]->last, (dr[i]->has & DASH_H_LOC) != 0 };
    return n;
}

/* The map on drone d (NULL: on none), framed round it again. */
static void pick(const DashDrone *d)
{
    strlcpy(s_sel, d ? d->mac : "", sizeof(s_sel));
    s_selFirst = d ? d->first : 0;
    dash_map_focus(s_sel);
}

/* NEXT (dir 1) or PREV (-1): the live drone after or before this one in SKY SPY's order. */
static void step(int dir)
{
    DashDrone *dr[DASH_DRONES];
    dp_drone_t ds[DASH_DRONES];
    const uint32_t now = millis();
    int n = table(dr, ds), count = 0;
    int place = dp_place(ds, n, now, DASH_LIVE_MS, s_sel, &count);
    if (count - (place ? 1 : 0) < 1) {   /* no other live drone to go to */
        shell_beep(700, 30);
        return;
    }
    shell_beep(1600, 15);
    pick(dr[dp_step(ds, n, now, DASH_LIVE_MS, s_sel, s_selFirst, dir)]);
}

/* The drone picked, kept right: one put on from DASH's own drone card (ON MAP), one now heard as
 * one drone under another of its addresses, one gone from DASH's table or none yet (the first live
 * one, the way the map opens). */
static void keep(void)
{
    const char *f = dash_map_focused();
    if (f[0] && strcasecmp(f, s_sel)) {
        const DashDrone *d = dash_drone_by(f);
        if (d) {
            strlcpy(s_sel, d->mac, sizeof(s_sel));
            s_selFirst = d->first;
            if (strcasecmp(f, s_sel)) dash_map_focus(s_sel);   /* by its own address, as DASH draws it */
        }
    }
    const DashDrone *d = s_sel[0] ? dash_drone_by(s_sel) : nullptr;
    if (d && strcasecmp(d->mac, s_sel)) {
        const bool on = !strcasecmp(dash_map_focused(), s_sel);
        strlcpy(s_sel, d->mac, sizeof(s_sel));
        if (on) dash_map_focus(s_sel);
    } else if (!d) {
        DashDrone *dr[DASH_DRONES];
        dp_drone_t ds[DASH_DRONES];
        int n = table(dr, ds), i = dp_first(ds, n, millis(), DASH_LIVE_MS);
        if (i >= 0) pick(dr[i]);
        else if (s_sel[0]) pick(nullptr);
    }
}

/* ------------------------------------------------------------ the layer */
/* What the map frames: on its drone, it and its pilot; else (after FIT or a drag, or while the drone
 * has sent no position) every live drone with a position, their pilots, and this Recon. */
static int frame(double *lat, double *lon, int max)
{
    int n = 0;
    auto add = [&](double a, double b) {
        if (n < max) {
            lat[n] = a;
            lon[n] = b;
            n++;
        }
    };
    const DashDrone *d = s_sel[0] ? dash_drone_by(s_sel) : nullptr;
    if (d && (d->has & DASH_H_LOC) && !strcasecmp(dash_map_focused(), s_sel)) {
        add(d->lat, d->lon);
        if (d->plat || d->plon) add(d->plat, d->plon);
        return n;
    }
    DashDrone *dr[DASH_DRONES];
    int nd = dash_drones(dr);
    const uint32_t now = millis();
    for (int i = 0; i < nd; ++i) {
        if (!dp_live(now, dr[i]->last, DASH_LIVE_MS) || !(dr[i]->has & DASH_H_LOC)) continue;
        add(dr[i]->lat, dr[i]->lon);
        if (dr[i]->plat || dr[i]->plon) add(dr[i]->plat, dr[i]->plon);
    }
    double la, lo;
    float acc;
    if (gpsFix(la, lo, acc)) add(la, lo);
    return n;
}

/* The header: "2 OF 3 LIVE", red while any is live, as SKY SPY's own count. */
static void status(char *out, size_t n, uint16_t *col)
{
    DashDrone *dr[DASH_DRONES];
    dp_drone_t ds[DASH_DRONES];
    int nd = table(dr, ds), count = 0;
    int place = dp_place(ds, nd, millis(), DASH_LIVE_MS, s_sel, &count);
    dp_status(out, n, place, count);
    *col = count ? C_RED : C_CYAN;
}

static bool tap(int x, int y, const char *drone)
{
    Rect band, prev, next;
    layout(band, prev, next, 0);
    band.h = s_bandH;
    if (in(prev, x, y, 3)) {
        step(-1);
        return true;
    }
    if (in(next, x, y, 3)) {
        step(1);
        return true;
    }
    if (s_bandH && in(band, x, y, 0)) {  /* the band: the map back on the drone it names */
        const DashDrone *d = s_sel[0] ? dash_drone_by(s_sel) : nullptr;
        if (d) {
            shell_beep(1600, 15);
            pick(d);
        }
        return true;
    }
    if (drone) {                         /* a drone on the map, or its pilot: on it */
        const DashDrone *d = dash_drone_by(drone);
        if (d) {
            shell_beep(1600, 15);
            pick(d);
        }
        return true;
    }
    return false;
}

static uint16_t inkColour(uint8_t k)
{
    switch (k) {
        case DP_INK_NAME: return C_RED;                         /* a live drone, as SKY SPY lists it */
        case DP_INK_QUIET: case DP_INK_NOTE: return C_DIM;
        case DP_INK_PILOT: case DP_INK_HEAD: return C_TITLE;
        default: return C_WHITE;
    }
}

static void button(ui_canvas_t *c, const Rect &r, const char *label, bool right, bool lit)
{
    ui_button_block(c, r.x, r.y, r.w, r.h, lit ? UI_NORMAL : UI_OFF);
    const uint16_t col = lit ? C_TITLE : C_DARK;
    const int tw = shell_text_w(label, 2), cw = 8, gap = 6, x0 = r.x + (r.w - cw - gap - tw) / 2, cy = r.y + r.h / 2;
    if (right) {
        uc_text(c, x0, cy - 5, label, 2, col);
        ui_chevron(c, x0 + tw + gap + cw / 2, cy, 1, 5, col);
    } else {
        ui_chevron(c, x0 + cw / 2, cy, 0, 5, col);
        uc_text(c, x0 + cw + gap, cy - 5, label, 2, col);
    }
}

/* Over all the map draws: the band and the buttons. */
static void over(void)
{
    ui_canvas_t *c = ui_screen();
    const uint32_t now = millis();
    const DashDrone *d = s_sel[0] ? dash_drone_by(s_sel) : nullptr;
    dp_info_t in;
    memset(&in, 0, sizeof(in));
    in.live_ms = DASH_LIVE_MS;
    if (d) {
        const char *al = dash_alias(d->mac);
        in.name = al[0] ? al : d->id[0] ? d->id : d->mac;    /* SKY SPY's name for it */
        in.live = dp_live(now, d->last, DASH_LIVE_MS);
        in.ago_ms = now - d->last;
        in.pos = (d->has & DASH_H_LOC) != 0;
        in.lat = d->lat;
        in.lon = d->lon;
        in.alt = (int)d->hagl ? d->hagl : d->alt;            /* SKY SPY's height: above the ground when sent */
        in.spd = d->spd;
        in.pilot = d->plat || d->plon;
        in.plat = d->plat;
        in.plon = d->plon;
    }
    float acc;
    in.me = gpsFix(in.mlat, in.mlon, acc);
    char l[DP_LINES][DP_LINE_LEN];
    uint8_t ink[DP_LINES];
    const int n = dp_lines(&in, BAND_COLS, l, ink);
    Rect band, prev, next;
    layout(band, prev, next, n);
    const bool on = d && in.pos && !strcasecmp(dash_map_focused(), s_sel);
    ui_button_block(c, band.x, band.y, band.w, band.h, on ? UI_SEL : UI_NORMAL);
    for (int i = 0; i < n; ++i) uc_text(c, band.x + 6, band.y + 4 + i * 12, l[i], 2, inkColour(ink[i]));
    s_bandH = band.h;
    DashDrone *dr[DASH_DRONES];
    dp_drone_t ds[DASH_DRONES];
    int nd = table(dr, ds), count = 0;
    int place = dp_place(ds, nd, now, DASH_LIVE_MS, s_sel, &count);
    const bool lit = count - (place ? 1 : 0) > 0;
    button(c, prev, "PREV", false, lit);
    button(c, next, "NEXT", true, lit);
}

static const dash_layer_t k_layer = { frame, nullptr, status, "BACK", tap, over, BAND_TOP, FOOT };

/* ------------------------------------------------------------ the API */
void skyspy_map_open(const char *title, const char *mac, void (*back)(void))
{
    s_back = back;
    s_on = true;
    s_bandH = 0;
    const DashDrone *d = mac && mac[0] ? dash_drone_by(mac) : nullptr;
    if (!d) {
        DashDrone *dr[DASH_DRONES];
        dp_drone_t ds[DASH_DRONES];
        int n = table(dr, ds), i = dp_first(ds, n, millis(), DASH_LIVE_MS);
        d = i >= 0 ? dr[i] : nullptr;
    }
    strlcpy(s_sel, d ? d->mac : "", sizeof(s_sel));
    s_selFirst = d ? d->first : 0;
    shell_beep(1600, 20);
    dash_embed_map_drone(title, &k_layer, s_sel);
}

bool skyspy_map_active(void) { return s_on; }

void skyspy_map_close(void)
{
    if (!s_on) return;
    s_on = false;
    dash_map_focus(NULL);                /* DASH's own MAP as it was: on no drone */
    dash_embed_close();
}

static void leave(void)
{
    skyspy_map_close();
    shell_beep(900, 20);
    if (s_back) s_back();
}

void skyspy_map_tick(void)
{
    if (!s_on) return;
    keep();
    dash_embed_tick();
    int sw = dash_embed_swipe();
    if (sw == DASH_SW_RIGHT || sw == DASH_SW_LAST || sw == DASH_SW_DOWN) leave();
    else if (sw == DASH_SW_LEFT) step(1);
}

bool skyspy_map_touch(touch_event_t ev, int x, int y)
{
    if (!s_on) return false;
    if (ev == TOUCH_SWIPE_RIGHT || (ev == TOUCH_TAP && y < UI_HDR_H)) {
        leave();
        return true;
    }
    if (ev == TOUCH_SWIPE_LEFT) {
        step(1);
        return true;
    }
    return dash_embed_touch(ev, x, y);
}

bool skyspy_map_button(int btn)
{
    if (!s_on) return false;
    if (btn == 0) step(1);               /* USR1: the next drone */
    else leave();                        /* USR2: back */
    return true;
}

void skyspy_map_redraw(void)
{
    if (s_on) dash_embed_redraw();
}
