/**
 * freedriver_map.cpp - FREEDRIVER's networks on the map (freedriver_map.h): a layer over DASH's MAP
 * (launcher.h dash_layer_t), drawn at the map's own pace, up to 28 frames a second under a finger. Which mark a
 * network gets, where the marks of one place go, the names beside them and what a tap is on are
 * fd_pins_core.c's. A network's place is worked out once (a sine and a log in double) and the marks are laid
 * out again only when a network or the zoom changes; a frame adds one offset to each and draws those on
 * the screen.
 */
#include "freedriver_map.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <math.h>
#include <string.h>

#include "fd_pins_core.h"
#include "freedriver.h"
#include "freedriver_words.h"
#include "launcher.h"
#include "map_tiles.h"
#include "rb_gps.h"
#include "ui_kit.h"
#include "ms_time.h"

#define PICK_MS 10000UL                  /* how long USR2's pick stays */
#define TOP     14                       /* px at the map's top that FIT leaves free: a pin stands over its place */
#define FOOT    16                       /* its foot, the scale bar's and the tiles' credit's: no name goes there */
#define BAND_H  30                       /* the picked network's band: two lines of size 2 */
#define NAMES   16                       /* names shown at once, at most */

struct Place { uint8_t b[6]; double lat, lon, u, v; };
struct Pins {
    Place at[FREEDRIVER_ROWS];           /* each network's place, by its slot (freedriver_at) */
    fp_net_t net[FREEDRIVER_ROWS];       /* those that have one */
    uint8_t slot[FREEDRIVER_ROWS];       /* ... and the slot of each */
    fp_mark_t mark[FREEDRIVER_ROWS];     /* their marks as last drawn, the best first; a mark's net is its slot */
};
static Pins *P;                          /* PSRAM, made when the map first opens */
static int s_nets;                       /* networks with a place */
static int s_marks;                      /* marks on the map: the last frame's */
static uint32_t s_gen;                   /* freedriver_gen() they were taken at */
static bool s_relay;                     /* one came, went, moved or was found out: lay them out again */
static double s_world;                   /* the world's width in pixels they were laid out at */
static double s_lat0, s_lat1, s_lon0, s_lon1;   /* what they take up */
static int s_ox, s_oy;                   /* the first one's place on the screen, this frame: the marks count from it */

static bool s_on;
static bool s_onNet;                     /* opened on one network: FIT frames it and this Recon */
static uint8_t s_onB[6];
static bool s_picked;                    /* the one named in the band */
static uint8_t s_pickB[6];
static uint32_t s_pickMs;                /* when USR2 picked it, 0: it stays (the map was opened on it) */
static bool s_low;                       /* its band is at the map's foot: its pin is up where the band goes else */
static bool s_tapped;
static uint8_t s_netB[6];
static int s_follow0;                    /* the main MAP's FOLLOW before this map opened */

static const freedriver_row_t *picked(void) { return s_picked ? freedriver_by(s_pickB) : nullptr; }

static uint8_t kind_of(const freedriver_row_t *r)
{
    switch (nc_group(r->res, r->iw)) {
        case 0: return FP_INET;
        case 1: return FP_PORTAL;
        case 5: return FP_OPEN;
    }
    return FP_FAIL;
}

/* The networks that have a place, taken again when any of them has changed. */
static void nets(void)
{
    const uint32_t g = freedriver_gen();
    if (!P || g == s_gen) return;
    s_gen = g;
    int n = 0;
    for (int i = 0; const freedriver_row_t *r = freedriver_at(i); ++i) {
        if (i >= FREEDRIVER_ROWS) break;
        if (!r->fix) continue;
        Place &p = P->at[i];
        if (memcmp(p.b, r->b, 6) || p.lat != r->lat || p.lon != r->lon) {
            memcpy(p.b, r->b, 6);
            p.lat = r->lat;
            p.lon = r->lon;
            fp_world(r->lat, r->lon, &p.u, &p.v);
            s_relay = true;
        }
        const uint8_t kind = kind_of(r);
        if (n >= s_nets || P->slot[n] != i || P->net[n].kind != kind) s_relay = true;
        P->slot[n] = (uint8_t)i;
        P->net[n] = fp_net_t{ kind, (uint32_t)i, p.u, p.v };
        if (!n || p.lat < s_lat0) s_lat0 = p.lat;
        if (!n || p.lat > s_lat1) s_lat1 = p.lat;
        if (!n || p.lon < s_lon0) s_lon0 = p.lon;
        if (!n || p.lon > s_lon1) s_lon1 = p.lon;
        ++n;
    }
    if (n != s_nets) s_relay = true;
    s_nets = n;
}

static int px(double v) { return v > -1e8 ? (v < 1e8 ? (int)lround(v) : 100000000) : -100000000; }

/* This frame's marks: laid out again when they must be, and where the first one's place is on the screen. */
static void lay_out(void)
{
    const double world = 256.0 * 156543.03392 / dash_map_mpp(0);
    if (s_relay || world != s_world) {
        s_relay = false;
        s_world = world;
        fp_layout(P->net, s_nets, world, P->net[0].u, P->net[0].v, P->mark);
        for (int i = 0; i < s_nets; ++i) P->mark[i].net = P->slot[P->mark[i].net];
        s_marks = s_nets;
    }
    double x, y;
    const Place &a = P->at[P->slot[0]];
    dash_map_xy(a.lat, a.lon, &x, &y);
    s_ox = px(x);
    s_oy = px(y);
}

static const freedriver_row_t *row_of(const fp_mark_t &m) { return freedriver_at(m.net); }

/* The picked network's band: over the map's top, or at its foot while its pin is up there. */
static fp_box_t band(void)
{
    int mx, my, mw, mh;
    dash_map_rect(&mx, &my, &mw, &mh);
    const int top = my + 2, foot = my + mh - 2 - BAND_H, near = 12;
    const freedriver_row_t *r = picked();
    for (int i = 0; r && i < s_marks; ++i) {
        if (row_of(P->mark[i]) != r) continue;
        const int y = s_oy + P->mark[i].hy;
        if (y >= my && y < top + BAND_H + near) s_low = true;
        else if (y < my + mh && y >= foot - near) s_low = false;
        break;
    }
    return fp_box_t{ mx + 2, s_low ? foot : top, mw - 4, BAND_H };
}

/* ------------------------------------------------------------ the marks */
static void glyph(const fd_glyph_t &g, int cx, int cy, uint16_t c)
{
    fd_glyph(g, cx, cy, [c](int x, int y, int w, int h) { dash_map_fill(x, y, w, h, c); });
}

/* The line from a pin's head down to its place: 2 px, a black one either side. */
static void stem(int x0, int y0, int x1, int y1, uint16_t c)
{
    const int ox = abs(x1 - x0) >= abs(y1 - y0) ? 0 : 1, oy = 1 - ox;
    dash_map_line(x0 - ox, y0 - oy, x1 - ox, y1 - oy, C_BLACK, false, false);
    dash_map_line(x0 + 2 * ox, y0 + 2 * oy, x1 + 2 * ox, y1 + 2 * oy, C_BLACK, false, false);
    dash_map_line(x0, y0, x1, y1, c, false, true);
}

static void mark(const fp_mark_t &m, bool pick)
{
    const freedriver_row_t *r = row_of(m);
    if (!r) return;
    const int x = s_ox + m.x, y = s_oy + m.y, hx = s_ox + m.hx, hy = s_oy + m.hy, R = fp_radius(m.kind, m.pin);
    const uint16_t c = fd_word_col(r);
    if (m.pin) {
        dash_map_disc(x, y, 3, C_BLACK);
        stem(hx, hy, x, y, c);
        dash_map_disc(x, y, 2, c);
    }
    if (pick) {
        dash_map_disc(hx, hy, R + 4, C_BLACK);
        dash_map_disc(hx, hy, R + 3, C_WHITE);
    }
    dash_map_disc(hx, hy, R + 1, C_BLACK);
    dash_map_disc(hx, hy, R, c);
    if (!m.pin || m.kind == FP_OPEN) return;
    if (m.kind == FP_INET) {
        glyph(k_fd_tick, hx, hy, C_BLACK);
        return;
    }
    dash_map_disc(hx, hy, m.kind == FP_PORTAL ? R - 2 : R - 1, C_BLACK);
    glyph(m.kind == FP_PORTAL ? k_fd_bang : k_fd_cross, hx, hy, c);
}

/* The names of those that reach the internet, each by its pin, whole, where there is room: clear of the
 * words in the corner (FOLLOWING or ours, at cy) and of the band, when there is one. */
static void names(int mx, int my, int mw, int mh, int cy, const fp_box_t *over)
{
    const fp_box_t in = { mx + 3 - s_ox, my + 3 - s_oy, mw - 6, mh - 3 - FOOT };
    fp_box_t taken[NAMES + 2];
    int nt = 0;
    taken[nt++] = fp_box_t{ mx - s_ox, cy - 4 - s_oy, 5 + 10 * 8, 17 };
    if (over) taken[nt++] = fp_box_t{ over->x - s_ox, over->y - 1 - s_oy, over->w, over->h + 2 };
    const int most = nt + NAMES;
    for (int i = 0; i < s_marks && P->mark[i].kind == FP_INET && nt < most; ++i) {
        const fp_mark_t &m = P->mark[i];
        const freedriver_row_t *r = row_of(m);
        fp_box_t b;
        if (!r || !r->ssid[0]) continue;
        if (s_ox + m.hx < mx || s_ox + m.hx >= mx + mw || s_oy + m.hy < my || s_oy + m.hy >= my + mh) continue;
        if (!fp_label(P->mark, s_marks, i, shell_text_w(r->ssid, 2) + 2, 12, in, taken, nt, &b)) continue;
        dash_map_text(s_ox + b.x + 1, s_oy + b.y + 1, r->ssid, C_WHITE);
        taken[nt++] = b;
    }
}

/* ------------------------------------------------------------ the layer */
static int frame(double *, double *, int);
static void draw(void);
static void status(char *, size_t, uint16_t *);
static bool tap(int, int, const char *);
static void over(void);
static dash_layer_t s_lay = { frame, draw, status, "LIST", tap, over, TOP, 0 };

static int frame(double *lat, double *lon, int max)
{
    s_lay.bottom = map_tiles_none() ? FOOT : 0;   /* DASH's NO MAP TILES block then goes above the scale bar */
    nets();
    int n = 0;
    auto add = [&](double a, double b) {
        if (n < max) {
            lat[n] = a;
            lon[n] = b;
            n++;
        }
    };
    const freedriver_row_t *r = s_onNet ? freedriver_by(s_onB) : nullptr;
    if (r && r->fix) add(r->lat, r->lon);
    else if (s_nets) {                    /* all of them: the corners of what they take up */
        add(s_lat0, s_lon0);
        add(s_lat1, s_lon1);
    }
    double la, lo;
    float acc;
    if (gpsFix(la, lo, acc)) add(la, lo);
    return n;
}

static void draw(void)
{
    int mx, my, mw, mh;
    dash_map_rect(&mx, &my, &mw, &mh);
    if (P) nets();
    if (P && s_nets) lay_out();
    else s_marks = 0;
    const freedriver_row_t *pk = picked();
    const fp_box_t b = band();
    const int cy = my + 4 + (pk && !s_low ? BAND_H + 2 : 0);   /* the corner's words: under a band there */
    const int past = 48;                  /* a head and its place, a ring of spots apart */
    const fp_mark_t *last = nullptr;
    for (int i = s_marks - 1; i >= 0; --i) {
        const fp_mark_t &m = P->mark[i];
        const int x = s_ox + m.x, y = s_oy + m.y;
        if (x < mx - past || x >= mx + mw + past || y < my - past || y >= my + mh + past) continue;
        if (pk && row_of(m) == pk) last = &m;
        else mark(m, false);
    }
    if (last) mark(*last, true);          /* the one picked over the rest */
    double la, lo;
    float acc;
    if (!gpsFix(la, lo, acc)) dash_map_text(mx + 5, cy, "NO GPS FIX", C_WHITE);
    if (map_opt(MO_LABELS)) names(mx, my, mw, mh, cy, pk ? &b : nullptr);
}

static void status(char *out, size_t n, uint16_t *col)
{
    bool busy;
    strlcpy(out, freedriver_state(col, &busy), n);
}

static bool in_band(int x, int y)
{
    if (!picked()) return false;
    const fp_box_t b = band();
    return x >= b.x - 2 && x < b.x + b.w + 2 && y >= b.y - 2 && y < b.y + b.h + 2;
}

static bool tap(int x, int y, const char *)
{
    const freedriver_row_t *r = nullptr;
    if (in_band(x, y)) r = picked();
    else if (P && s_marks) {
        int i = fp_hit(P->mark, s_marks, x - s_ox, y - s_oy);
        if (i >= 0) r = row_of(P->mark[i]);
    }
    if (!r) return false;
    memcpy(s_netB, r->b, 6);
    s_tapped = true;                      /* its page, once DASH is done with the tap (freedriver_map_touch) */
    return true;
}

/* Over all the map draws: the band of the network picked; with none on the map at all, why. */
static void over(void)
{
    ui_canvas_t *c = ui_screen();
    if (const freedriver_row_t *r = picked()) {
        const fp_box_t b = band();
        char num[20];
        const bool heard = freedriver_heard(r);
        fd_num(r, heard, r->rssi, num, sizeof num);
        ui_button_block(c, b.x, b.y, b.w, b.h, UI_SEL);
        uc_text(c, b.x + 6, b.y + 4, fd_name(r), 2, C_WHITE);   /* (32 characters: 254 of its 262 px) */
        uc_text(c, b.x + 6, b.y + 16, fd_word(r, heard, r->rssi), 2, fd_word_col(r));
        uc_text_r(c, b.x + b.w - 6, b.y + 16, num, 2, C_WHITE);
        return;
    }
    if (s_nets) return;
    int mx, my, mw, mh;
    dash_map_rect(&mx, &my, &mw, &mh);
    const char *l[2];
    if (freedriver_at(0)) l[0] = "NO NETWORK HAS A PLACE YET", l[1] = "THEY WERE HEARD WITH NO GPS FIX";
    else fd_hint(l);
    const int n = l[1][0] ? 2 : 1, w = max(shell_text_w(l[0], 2), shell_text_w(l[1], 2));
    const int bw = w + 12, bh = n * 14 + 6, bx = mx + (mw - bw) / 2, by = my + 18;   /* above this Recon's own mark */
    ui_block(c, bx, by, bw, bh, UI_NORMAL);
    for (int i = 0; i < n; ++i) uc_text_c(c, bx, bw, by + 5 + i * 14, l[i], 2, C_WHITE);
}

/* ------------------------------------------------------------ the API */
void freedriver_map_open(const uint8_t *on)
{
    if (!P) P = (Pins *)heap_caps_calloc(1, sizeof(Pins), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_nets = s_marks = 0;
    s_gen = freedriver_gen() - 1;         /* taken again */
    s_relay = true;
    s_tapped = false;
    if (!s_on) s_follow0 = map_opt(MO_FOLLOW);
    s_on = true;
    const freedriver_row_t *r = on ? freedriver_by(on) : nullptr;
    s_onNet = s_picked = r && r->fix;
    s_low = false;
    if (s_onNet) {
        memcpy(s_onB, r->b, 6);
        memcpy(s_pickB, r->b, 6);
        s_pickMs = 0;
    }
    double la, lo;
    float acc;
    if (s_onNet) map_set_opt(MO_FOLLOW, 0);
    else if (gpsFix(la, lo, acc)) map_set_opt(MO_FOLLOW, 1);
    shell_beep(1600, 20);
    dash_embed_map_layer("FREEDRIVER", &s_lay);
}

void freedriver_map_close(void)
{
    if (!s_on) return;
    s_on = s_picked = false;
    map_set_opt(MO_FOLLOW, s_follow0);
    dash_embed_close();
}

int freedriver_map_tick(void)
{
    if (s_picked && s_pickMs && millis() - s_pickMs >= PICK_MS) {
        s_picked = false;
        dash_embed_redraw();
    }
    dash_embed_tick();
    switch (dash_embed_swipe()) {
        case DASH_SW_LAST: case DASH_SW_LEFT: return FDM_LIST;
        case DASH_SW_RIGHT: case DASH_SW_DOWN: return FDM_BACK;
    }
    return FDM_NONE;
}

int freedriver_map_touch(touch_event_t ev, int x, int y)
{
    if (ev == TOUCH_SWIPE_LEFT || ev == TOUCH_SWIPE_RIGHT) {   /* off the map's own part, or on a card over it */
        if (dash_embed_touch(ev, x, y) || dash_embed_back()) return FDM_NONE;
        return ev == TOUCH_SWIPE_LEFT ? FDM_LIST : FDM_BACK;
    }
    if (ev == TOUCH_TAP && y < UI_HDR_H) return dash_embed_back() ? FDM_NONE : FDM_LIST;
    s_tapped = false;
    dash_embed_touch(ev, x, y);
    if (!s_tapped) return FDM_NONE;
    s_tapped = false;
    shell_beep(1600, 15);
    return FDM_NET;
}

int freedriver_map_button(int btn)
{
    if (dash_embed_back()) return FDM_NONE;   /* a card over the map: the map again */
    const freedriver_row_t *r = picked();
    if (btn == 0) {
        if (!r) return FDM_LIST;
        memcpy(s_netB, r->b, 6);
        shell_beep(1600, 15);
        return FDM_NET;
    }
    int mx, my, mw, mh, cur = -1, i = -1;
    dash_map_rect(&mx, &my, &mw, &mh);
    if (P && s_marks) {
        for (int k = 0; r && k < s_marks && cur < 0; ++k)
            if (row_of(P->mark[k]) == r) cur = k;
        i = fp_next(P->mark, s_marks, cur, fp_box_t{ mx + 6 - s_ox, my + 6 - s_oy, mw - 12, mh - 12 });   /* (not over the edge) */
    }
    r = i >= 0 ? row_of(P->mark[i]) : nullptr;
    if (!r) {                                 /* none on the map here */
        shell_beep(700, 30);
        return FDM_NONE;
    }
    memcpy(s_pickB, r->b, 6);
    s_picked = true;
    s_low = false;
    s_pickMs = ms_stamp(millis());
    shell_beep(1600, 15);
    dash_embed_redraw();
    return FDM_NONE;
}

bool freedriver_map_back(void) { return dash_embed_back(); }

const uint8_t *freedriver_map_net(void) { return s_netB; }

void freedriver_map_under(void)
{
    map_tiles_active(false);
    shell_drag_area(0, 0, 0, 0);
}

void freedriver_map_show(void)
{
    if (s_picked && s_pickMs) s_pickMs = ms_stamp(millis());   /* back from its page: named a while longer */
    dash_embed_redraw();
}
