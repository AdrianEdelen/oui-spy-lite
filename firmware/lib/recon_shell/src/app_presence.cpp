/**
 * app_presence.cpp - PRESENCE: the mesh's sensors on their own, to watch them (the user: "in its
 * modules we want presence as one so we can isolate those sensors and watch em. they still come in
 * as detections on the recon if we are there too").
 *
 * Each mesh sensor the Recon hears (sense_store.h, from their SENSE frames) has a card: its name,
 * someone there or nobody and for how long, heart rate and breathing, how far, the light, how many
 * people, when it was last heard; two to a page, swipe for more. A card opens the sensor: its cone
 * from above (the radar at the bottom, its field of view out to its range, a dot ring each metre,
 * the arc inside which it reads heart and breathing), each person where it puts them, and its
 * readings beside it; swipe left or right for the next sensor, down for the cards. With one sensor
 * the module opens straight on it. What a sensor catches still comes in as a detection like any
 * other (the catch log, LIVE, DASH, the alerts): this is a place to watch them, nothing is taken away.
 *
 * A sensor open has three views, a hold on the screen stepping through them and round again (the user:
 * "long holding the cone ... will go to tracker mode ... then if we long hold that screen, it will go to
 * the cone maximized with readouts properly placed, and one more long hold goes back to main view"):
 * its cone and readings; its motion tracker, full screen (tracker_view.h, as SENSORS has it for the kit
 * on the Grove port), its knock and contact tone on the buzzer, heart rate and breathing in its bar; and
 * its cone on the whole screen, its readings in the four corners the cone leaves. The top button held
 * steps on, the bottom one held back (as FPV's views); a tap on either full-screen view goes back to the
 * cone (nothing drawn over the cone to say so: the user's); swipe left or right (or the bottom button) for the
 * next radar's, its name in a toast (neither has a header); in the tracker the top button turns its
 * sound off or on again (kept). On the cards a hold is the shell's: up a menu.
 *
 * Buttons: the bottom one the next page (or sensor), the top one opens the page's first card (or
 * goes back to the cards). Redrawn when a frame comes in, and once a second for the times.
 *
 * Radar arrays (radar_array_core.h; the app groups the radars of one printed mount and says each one's
 * facing, `rarray set`, kept here in NVS): with any, PRESENCE opens on a grid of big buttons, one an array
 * and SENSORS for the cards above. An array opens its round view: one circle, the array in the middle and
 * its front up, a dot ring each metre out to its radars' reach, each radar's cone edges faint, and every
 * person its radars place now turned by that radar's facing into the array's frame; one person two radars
 * place at the same time and place is one dot. Only placings count: the people a radar's own gate agreed
 * on (sensor-node mr60_core.h), never its word alone. Its name, how many, the radars heard and the nearest
 * beside it. Swipe left or right (or the bottom button) for the next array, down (or the top button) for
 * the grid; a USR2 double backs out one level, as on every screen.
 */
#include <Arduino.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <Preferences.h>

#include "apps.h"
#include "array_tracker_view.h"
#include "ui_pages.h"
#include "radar_array_core.h"
#include "rb_dash.h"
#include "rb_mesh.h"   /* rbmesh_track_lines: the `tracker` line */
#include "sense_store.h"
#include "shell.h"
#include "tracker_view.h"
#include "ui_kit.h"
#include "ui_bar.h"
#include "rb_out_redirect.h"   /* last: Serial is the console (USB checked, the phone, MCP): the `tracker` line */

#define PER_PAGE 2
#define CARD_Y   (UI_HDR_H + 3)
#define CARD_H   (UI_BODY_H - CARD_Y)               /* 126: down to the bottom bar */
#define CARD_W   ((LCD_W - 2 * UI_EDGE - 4) / 2)   /* 154 */

static int s_open = -1;   /* the sensor open (its place in sense_store), -1: the cards */
static int s_page;        /* the cards' page */
enum { V_CONE, V_TRACKER, V_MAX, V_COUNT };
static int s_view;        /* the sensor open as: its cone and readings, its motion tracker, its cone on the whole screen */
static uint32_t s_gen = 0xFFFFFFFFu, s_drawnMs;
/* The cone views draw the whole screen (about 45 ms): a radar's people now come up to ten times a second
 * (its TRACK frames), so these follow them at most this often; the motion tracker takes every one. */
#define CONE_MIN_MS 200

enum { ST_THERE, ST_EMPTY, ST_UNSAID, ST_LOST, ST_STALE };

/* Someone there only while its reports keep coming (a report a second while someone is: SENSE_FRESH_MS
 * since the last at most); said, but no report since: no report, never someone there. */
static int state_of(const sense_rec_t *r, uint32_t now)
{
    if (!sense_store_live(r, now)) return ST_LOST;
    if (r->pres == 1) return (uint32_t)(now - r->heard_ms) <= SENSE_FRESH_MS ? ST_THERE : ST_STALE;
    return r->pres == 0 ? ST_EMPTY : ST_UNSAID;
}

/* Nothing current to show: not heard, or said someone but no report since. */
static bool quiet(int st) { return st == ST_LOST || st == ST_STALE; }

static const char *word_of(int st)
{
    return st == ST_THERE ? "SOMEONE" : st == ST_EMPTY ? "NOBODY" : st == ST_LOST ? "NOT HEARD" : st == ST_STALE ? "NO REPORT" : "LISTENING";
}

/* Its name: the node's alias, else its id (dash_node_name's pointer may be the id passed in). */
static void name_of(const sense_rec_t *r, char *out, size_t cap)
{
    char id[7];
    snprintf(id, sizeof id, "%02X%02X%02X", r->id[0], r->id[1], r->id[2]);
    strlcpy(out, dash_node_name(id), cap);
}

/* Its name in one or two lines of size 2, w px wide (never smaller, never cut): its id instead when
 * an alias will not go in two. The line count. */
static int name_lines(const sense_rec_t *r, int w, char lines[2][UI_WRAP_LEN])
{
    char name[40];
    name_of(r, name, sizeof name);
    int n = ui_wrap(name, 2, w, lines, 2);
    if (n) return n;
    snprintf(lines[0], UI_WRAP_LEN, "%02X%02X%02X", r->id[0], r->id[1], r->id[2]);
    return 1;
}

/* How long, in a word the screen can hold: "12 S", "3 MIN", "2 H", "4 D". */
static void span(uint32_t ms, char *out, size_t cap)
{
    uint32_t s = ms / 1000;
    if (s < 60) snprintf(out, cap, "%u S", (unsigned)s);
    else if (s < 3600) snprintf(out, cap, "%u MIN", (unsigned)(s / 60));
    else if (s < 86400) snprintf(out, cap, "%u H", (unsigned)(s / 3600));
    else snprintf(out, cap, "%u D", (unsigned)(s / 86400));
}

static void val(float v, int dec, const char *unit, char *out, size_t cap)
{
    if (isnan(v)) snprintf(out, cap, "--");
    else snprintf(out, cap, "%.*f%s%s", dec, (double)v, unit[0] ? " " : "", unit);
}

static void people(const sense_rec_t *r, int st, char *out, size_t cap)
{
    if (quiet(st)) snprintf(out, cap, "--");
    else if (r->n > 0) snprintf(out, cap, "%d", r->n);
    else if (r->n == 0 || r->pres == 0) snprintf(out, cap, "NONE");
    else snprintf(out, cap, r->pres == 1 ? "YES" : "--");
}

/* A label in the dim and its value in white after it, from x; where it ends. */
static int kv(ui_canvas_t *c, int x, int y, const char *label, const char *value)
{
    uc_text(c, x, y, label, 2, C_DIM);
    x += shell_text_w(label, 2) + 6;
    uc_text(c, x, y, value, 2, C_WHITE);
    return x + shell_text_w(value, 2);
}

/* ---------------------------------------------------------------- the cards */
static void card(ui_canvas_t *c, int x, int y, int w, int h, const sense_rec_t *r, uint32_t now)
{
    int st = state_of(r, now);
    ui_block(c, x, y, w, h, st == ST_THERE ? UI_LIVE : st == ST_LOST ? UI_OFF : UI_NORMAL);
    char nl[2][UI_WRAP_LEN], t[40], a[16], b[16];
    int n = name_lines(r, w - 8, nl);
    for (int i = 0; i < n; i++) uc_text_c(c, x, w, y + (n == 1 ? 11 : 4) + i * 14, nl[i], 2, C_WHITE);
    if (!strcmp(r->kind,"cardputer")) {
        const bool fresh=now-r->heard_ms<12000;
        uc_text_c(c,x,w,y+34,"CARDPUTER",2,C_ACCENT);
        if (fresh) {
            val(r->cpz.cpu,1,"C",a,sizeof a);
            val(r->cpz.bat,0,"%",b,sizeof b);
            snprintf(t,sizeof t,"%s  %s",a,b);
            uc_text_c(c,x,w,y+55,t,ui_fit(t,w-8,2),C_WHITE);
            uc_text_c(c,x,w,y+75,r->cpz.oak==1?"OAK DEPTH":r->cpz.pluto==2?"PLUTO IIO":"CONNECTED",2,C_DIM);
        } else uc_text_c(c,x,w,y+55,"OFFLINE",2,C_DIM);
        return;
    }
    const char *word = word_of(st);
    uc_text_c(c, x, w, y + 30, word, ui_fit(word, w - 8, 4), st == ST_THERE ? C_ACCENT : C_DIM);
    if (quiet(st)) {
        if (r->seen_ms) {
            span(now - r->seen_ms, a, sizeof a);
            snprintf(t, sizeof t, "SEEN %s AGO", a);
            uc_text_c(c, x, w, y + 53, t, ui_fit(t, w - 8, 2), C_DIM);
        }
    } else if (r->pres >= 0) {
        span(now - r->since_ms, a, sizeof a);
        snprintf(t, sizeof t, "FOR %s", a);
        uc_text_c(c, x, w, y + 53, t, 2, C_DIM);
    }
    if (!quiet(st)) {
        int col2 = x + w / 2 + 2;
        val(r->hr, 0, "", a, sizeof a);
        val(r->br, 0, "", b, sizeof b);
        kv(c, x + 8, y + 67, "HR", a);
        kv(c, col2, y + 67, "BR", b);
        val(sense_store_people(r, now) ? r->dist : NAN, 1, "M", a, sizeof a);   /* never an old distance */
        if (r->lux >= 0) snprintf(b, sizeof b, "%ld LX", (long)r->lux);
        else snprintf(b, sizeof b, "-- LX");
        uc_text(c, x + 8, y + 81, a, 2, C_WHITE);
        uc_text(c, col2, y + 81, b, 2, C_WHITE);
        people(r, st, a, sizeof a);
        kv(c, x + 8, y + 95, "PEOPLE", a);
    }
    span(now - r->heard_ms, a, sizeof a);
    snprintf(t, sizeof t, "HEARD %s AGO", a);
    if (!quiet(st)) uc_text_c(c, x, w, y + h - 15, t, ui_fit(t, w - 8, 2), C_DARK);
    else uc_text_c(c, x, w, y + 80, t, ui_fit(t, w - 8, 2), C_DIM);
}

static void draw_cards(ui_canvas_t *c, int n, uint32_t now)
{
    int pages = (n + PER_PAGE - 1) / PER_PAGE;
    if (s_page >= pages) s_page = pages - 1;
    char right[16];
    snprintf(right, sizeof right, "%d SENSORS", n);
    ui_header(c, "PRESENCE", NULL, right, C_DIM);
    for (int k = 0; k < PER_PAGE; k++) {
        const sense_rec_t *r = sense_store_at(s_page * PER_PAGE + k);
        if (!r) break;
        card(c, UI_EDGE + k * (CARD_W + 4), CARD_Y, CARD_W, CARD_H, r, now);
    }
    ui_bar_dots(pages, s_page);
}

/* ---------------------------------------------------------------- one sensor */
/* Its cone from above, the radar at (ox, oy) facing up, as big as up px above it and half px either side of
 * it let it: a dot ring each metre, the arc inside which it reads heart and breathing, its edges and arc,
 * each person where it puts them (kept inside x0..x1, y0..oy). big: the whole screen's, its people bigger
 * and its range said by its readings, not over the top of its arc. */
static void cone_at(ui_canvas_t *c, const sense_rec_t *r, int st, bool ppl, int ox, int oy, int up, int half_w, int x0, int x1, int y0, bool big)
{
    const float fov = isnan(r->fov) ? 120.0f : r->fov, rng = isnan(r->rng) ? 6.0f : r->rng;
    const float half = fminf(fov, 359.0f) / 2 * (float)M_PI / 180;
    const float across = half >= (float)M_PI / 2 ? 1.0f : sinf(half);
    const float sc = fminf((float)up / rng, (float)half_w / (rng * across));   /* px a metre */
    auto at = [&](float a, float m, int *x, int *y) {
        *x = ox + (int)lroundf(m * sc * sinf(a));
        *y = oy - (int)lroundf(m * sc * cosf(a));
    };
    /* a dot ring each metre, faint */
    for (int m = 1; m < (int)ceilf(rng); m++)
        for (float a = -half; a <= half + 1e-4f; a += (big ? 3 : 5) * (float)M_PI / 180) {
            int x, y;
            at(a, (float)m, &x, &y);
            uc_fill(c, x, y, 2, 2, C_DARK);
        }
    /* the arc inside which it reads heart and breathing, in the title colour */
    if (!isnan(r->vr) && r->vr < rng) {
        int px = 0, py = 0;
        for (int i = 0; i <= 48; i++) {
            int x, y;
            at(-half + 2 * half * i / 48, r->vr, &x, &y);
            if (i) uc_line(c, px, py, x, y, 1, C_TITLE);
            px = x, py = y;
        }
        char t[16];
        val(r->vr, 1, "M", t, sizeof t);
        uc_text_c(c, ox - 40, 80, oy - (int)lroundf(r->vr * sc) - 13, t, 2, C_TITLE);
    }
    /* the cone: its edges and its arc */
    int lx, ly, rx, ry, px = 0, py = 0;
    at(-half, rng, &lx, &ly);
    at(half, rng, &rx, &ry);
    if (fov < 359) {
        uc_line(c, ox, oy, lx, ly, 2, C_ACCENT);
        uc_line(c, ox, oy, rx, ry, 2, C_ACCENT);
    }
    for (int i = 0; i <= 60; i++) {
        int x, y;
        at(-half + 2 * half * i / 60, rng, &x, &y);
        if (i) uc_line(c, px, py, x, y, 2, C_ACCENT);
        px = x, py = y;
    }
    if (!big) {
        char t[16];
        val(rng, rng == floorf(rng) ? 0 : 1, "M", t, sizeof t);
        uc_text_c(c, ox - 40, 80, oy - (int)lroundf(rng * sc) - 13, t, 2, C_DIM);
    }
    /* each person where it puts them, only while its people are current (sense_store_people: never old
     * ones); one moving ringed */
    const int pr = big ? 7 : 5;
    if (ppl)
        for (int i = 0; i < r->ntg; i++) {
            int x = ox + (int)lroundf(r->tg[i][0] * sc), y = oy - (int)lroundf(r->tg[i][1] * sc);
            if (x < x0 || x > x1 || y < y0 || y > oy) continue;   /* outside its box: not drawn over the rest */
            if (fabsf(r->tg[i][2]) > 0.15f) uc_ring(c, x, y, pr + 4, pr + 2, C_ACCENT);
            uc_ring(c, x, y, pr + 1, -1, C_BLACK);
            uc_ring(c, x, y, pr, -1, C_WHITE);
        }
    /* the radar */
    uc_ring(c, ox, oy, 5, -1, C_BLACK);
    uc_ring(c, ox, oy, 4, -1, C_ACCENT);
}

/* In the box left of its readings, under its name and what it says (top: their foot), the radar on the
 * bottom bar's edge. */
#define CONE_OY (UI_BODY_H - 6)
static void cone(ui_canvas_t *c, const sense_rec_t *r, int st, bool ppl, int top)
{
    cone_at(c, r, st, ppl, 84, CONE_OY, CONE_OY - top - 18, 78, 8, 160, top, false);   /* its range said 5 px under top */
}

/* A reading in a corner of the whole-screen cone: its label small and dim at y, its value big under it and
 * its unit after it on its foot; right: from x leftwards. */
static void corner(ui_canvas_t *c, int x, int y, const char *label, const char *value, const char *unit, int size, bool right)
{
    int lw = shell_text_w(label, 2), vw = shell_text_w(value, size), uw = unit[0] ? shell_text_w(unit, 2) + 4 : 0;
    uc_text(c, right ? x - lw : x, y, label, 2, C_DIM);
    int vx = right ? x - vw - uw : x, vy = y + 13;
    uc_text(c, vx, vy, value, size, C_WHITE);
    if (uw) uc_text(c, vx + vw + 4, vy + 5 * size - 10, unit, 2, C_DIM);
}

/* Its cone over the whole screen above the bottom bar, the radar at its foot in the middle; what it says
 * now over the top of its arc; heart rate and breathing big in the top corners (in from the panel's
 * curve); how far and how many in the bottom ones, under its edges; the light over how many. */
static void draw_max(ui_canvas_t *c, int i, uint32_t now)
{
    const sense_rec_t *r = sense_store_at(i);
    if (!r) return;
    int st = state_of(r, now);
    const bool q = quiet(st);
    const int oy = UI_BODY_H - 6, low = UI_BODY_H - 30;   /* low: the bottom corners' labels, their values to the bar */
    cone_at(c, r, st, sense_store_people(r, now), LCD_W / 2, oy, oy - 20, LCD_W / 2 - 12, 0, LCD_W, 18, true);
    char a[24], t[40];
    const char *word = word_of(st);
    if (!q && r->pres >= 0) {
        span(now - r->since_ms, a, sizeof a);
        snprintf(t, sizeof t, "%s %s", word, a);
    } else snprintf(t, sizeof t, "%s", word);
    uc_text_c(c, 64, LCD_W - 128, 4, t, ui_fit(t, LCD_W - 128, 2), st == ST_THERE ? C_ACCENT : C_DIM);
    val(q ? NAN : r->hr, 0, "", a, sizeof a);
    corner(c, UI_SAFE_X, 4, "HEART", a, "BPM", 4, false);
    val(q ? NAN : r->br, 0, "", a, sizeof a);
    corner(c, LCD_W - UI_SAFE_X, 4, "BREATH", a, "/MIN", 4, true);
    val(sense_store_people(r, now) ? r->dist : NAN, 2, "", a, sizeof a);
    corner(c, 6, low, "AWAY", a, "M", 3, false);
    people(r, st, a, sizeof a);
    corner(c, LCD_W - 6, low, "PEOPLE", a, "", 3, true);
    if (!q && r->lux >= 0) snprintf(a, sizeof a, "%ld LX", (long)r->lux);
    else snprintf(a, sizeof a, "-- LX");
    uc_text(c, LCD_W - 6 - shell_text_w(a, 2), low - 14, a, 2, C_DIM);
}

static void draw_one(ui_canvas_t *c, int i, int n, uint32_t now)
{
    const sense_rec_t *r = sense_store_at(i);
    if (!r) return;
    int st = state_of(r, now);
    char right[16] = "", a[16];
    if (n > 1) snprintf(right, sizeof right, "%d OF %d", i + 1, n);
    if (!strcmp(r->kind,"cardputer")) {
        const auto &v=r->cpz;
        char title[32];
        snprintf(title,sizeof title,"CARDPUTER %02X%02X%02X",r->id[0],r->id[1],r->id[2]);
        ui_header(c,title,NULL,right,C_DIM);
        if (now-r->heard_ms>=12000) {
            uc_text_c(c,0,LCD_W,70,"OFFLINE",3,C_DIM);
            return;
        }
        const char *names[]={"CPU","BATTERY","USB","GROVE","ENV IV","PLUTO","LEFT MM","MID MM","RIGHT MM"};
        char values[9][20]={};
        val(v.cpu,1,"C",values[0],20);
        val(v.bat,0,"%",values[1],20);
        val(v.usb,0,"",values[2],20);
        snprintf(values[3],20,"%s",isnan(v.i2c)?"--":v.i2c==1?"I2C":"UART");
        if (isfinite(v.temp)&&isfinite(v.rh)) snprintf(values[4],20,"%.1fC %.0f%%",v.temp,v.rh);
        else strcpy(values[4],"--");
        strcpy(values[5],v.pluto==2?"IIO":v.pluto==1?"USB":"--");
        const float ranges[]={v.l,v.c,v.r};
        for(int j=0;j<3;j++) val(v.oak==1 && now-r->heard_ms<6000?ranges[j]:NAN,0,"",values[6+j],20);
        int width=(LCD_W-2*UI_EDGE-6)/3,height=(UI_BODY_H-CARD_Y-6)/3;
        for (int j=0;j<9;j++) {
            int x=UI_EDGE+(j%3)*(width+3),y=CARD_Y+(j/3)*(height+3);
            ui_block(c,x,y,width,height,UI_NORMAL);
            uc_text_c(c,x,width,y+3,names[j],ui_fit(names[j],width-6,2),C_DIM);
            uc_text_c(c,x,width,y+height-18,values[j],ui_fit(values[j],width-6,3),C_WHITE);
        }
        return;
    }
    ui_header(c, "PRESENCE", NULL, right, C_DIM);
    /* its name and what it says now, over its cone */
    char nl[2][UI_WRAP_LEN];
    int nn = name_lines(r, 156, nl), ty = CARD_Y + 1;
    for (int k = 0; k < nn; k++, ty += 14) uc_text_c(c, 6, 156, ty, nl[k], 2, C_WHITE);
    const char *word = word_of(st);
    int ws = ui_fit(word, 156, 3);
    uc_text_c(c, 6, 156, ty, word, ws, st == ST_THERE ? C_ACCENT : C_DIM);
    cone(c, r, st, sense_store_people(r, now), ty + 5 * ws);

    /* its readings: three rows of two, down to the bottom bar */
    const int x0 = 168, tw = (LCD_W - UI_EDGE - x0 - 4) / 2, th = (UI_BODY_H - CARD_Y - 2 * 3) / 3;
    struct { const char *label; char value[16]; int state; } tiles[6];
    people(r, st, tiles[0].value, sizeof tiles[0].value);
    tiles[0].label = "PEOPLE";
    tiles[0].state = st == ST_THERE ? UI_LIVE : UI_NORMAL;
    if (quiet(st)) {
        tiles[1].label = "HEARD";
        span(now - r->heard_ms, a, sizeof a);
        snprintf(tiles[1].value, sizeof tiles[1].value, "%s", a);
    } else {
        tiles[1].label = r->pres == 1 ? "THERE" : "EMPTY";
        if (r->pres >= 0) span(now - r->since_ms, tiles[1].value, sizeof tiles[1].value);
        else snprintf(tiles[1].value, sizeof tiles[1].value, "--");
    }
    tiles[1].state = UI_NORMAL;
    tiles[2].label = "HEART";
    val(quiet(st) ? NAN : r->hr, 0, "", tiles[2].value, sizeof tiles[2].value);
    tiles[3].label = "BREATH";
    val(quiet(st) ? NAN : r->br, 0, "", tiles[3].value, sizeof tiles[3].value);
    tiles[4].label = "AWAY";
    val(sense_store_people(r, now) ? r->dist : NAN, 1, "M", tiles[4].value, sizeof tiles[4].value);
    tiles[5].label = "LIGHT";
    if (!quiet(st) && r->lux >= 0) snprintf(tiles[5].value, sizeof tiles[5].value, "%ld LX", (long)r->lux);
    else snprintf(tiles[5].value, sizeof tiles[5].value, "--");
    for (int k = 2; k < 6; k++) tiles[k].state = UI_NORMAL;
    for (int k = 0; k < 6; k++) {
        int x = x0 + (k % 2) * (tw + 4), y = CARD_Y + (k / 2) * (th + 3);
        ui_tile(c, x, y, tw, th, tiles[k].state, tiles[k].label, C_DIM, tiles[k].value, C_WHITE);
    }
}

/* ---------------------------------------------------------------- none heard */
static void draw_none(ui_canvas_t *c)
{
    ui_header(c, "PRESENCE", NULL, "NONE HEARD", C_DIM);
    /* two blocks on the main menu's two rows */
    const int y1 = UI_GY0, y2 = UI_GY0 + UI_TH + UI_GY;
    ui_block(c, 4, y1, LCD_W - 8, UI_TH, UI_NORMAL);
    uc_text_c(c, 4, LCD_W - 8, y1 + 7, "NO SENSORS HEARD", 3, C_WHITE);
    ui_text_box(c, 12, y1 + 25, LCD_W - 24, 32, "A RADAR NODE ON THE FLEET SHOWS UP HERE BY ITSELF", 2, C_DIM);
    ui_block(c, 4, y2, LCD_W - 8, UI_TH, UI_NORMAL);
    uc_text_c(c, 4, LCD_W - 8, y2 + 7, "SEEED MR60BHA2 60 GHZ RADAR", 2, C_ACCENT);
    ui_text_box(c, 12, y2 + 22, LCD_W - 24, 34, "SOMEONE THERE, HEART RATE, BREATHING, HOW FAR, THE LIGHT", 2, C_DIM);
}

/* ---------------------------------------------------------------- radar arrays */
enum { M_SENSORS, M_PICK, M_ARRAY, M_MEMBERS, M_EDIT };
static int s_mode;        /* the cards and sensors (as before arrays), the arrays' grid, one array's round view, its
                           * radars one by one, an array made or changed */
static bool s_alien;      /* an array's look: the motion tracker, round (kept), else the plain round view */
static uint32_t s_rev;    /* the arrays changed on this screen (kept): the app takes the Recon's when it moved */
static bool s_fromArr;    /* a radar opened from its array's list: back goes there */
static int s_mpage;       /* the array's radars' page */
static int s_arr;         /* the array open */
static int s_sel = -1;    /* the grid's button the buttons have picked (-1: none yet) */
static uint32_t s_raGen;  /* ra_gen() drawn */
static uint32_t s_raMask; /* arrays_mask() drawn */
static bool s_raLoaded;

/* The arrays from NVS, once (the console's first `rarray`, or PRESENCE opened). */
static void ra_load(void)
{
    if (s_raLoaded) return;
    s_raLoaded = true;
    Preferences p;
    if (!p.begin("rarray", true)) return;   /* never saved: none */
    uint8_t b[RA_PACK_MAX];
    size_t n = p.getBytesLength("a");
    if (n && n <= sizeof b && p.getBytes("a", b, n) == n) ra_unpack(b, n);
    s_alien = p.getBool("look", false);
    s_rev = p.getUInt("rev", 0);
    p.end();
}

/* The look kept, and a change made on this screen counted (`rarray` says it: the app takes the Recon's). */
static void ra_keep(bool rev)
{
    Preferences p;
    if (!p.begin("rarray", false)) return;
    if (rev) p.putUInt("rev", ++s_rev);
    p.putBool("look", s_alien);
    p.end();
}

static bool ra_save(void)
{
    uint8_t b[RA_PACK_MAX];
    size_t n = ra_pack(b, sizeof b);
    if (!n) return false;
    Preferences p;
    if (!p.begin("rarray", false)) return false;
    bool ok = ra_count() ? p.putBytes("a", b, n) == n : (p.remove("a"), true);
    p.end();
    return ok;
}

static const sense_rec_t *rec_of(const uint8_t id[3])
{
    for (int i = 0, n = sense_store_count(); i < n; i++) {
        const sense_rec_t *r = sense_store_at(i);
        if (r && !memcmp(r->id, id, 3)) return r;
    }
    return NULL;
}

/* An array now: its people (each radar's placings turned into its frame, one person two radars place at
 * the same time and place one dot), its radars heard, and its reach (the farthest of their ranges, metres). */
typedef struct {
    ra_dot_t dot[RA_PTS];
    int n, heard;
    float reach;
    uint32_t at;   /* the newest placing among them */
} ra_now_t;

static void array_now(const ra_array_t *a, uint32_t now, ra_now_t *o)
{
    ra_pt_t pts[RA_PTS];
    int np = 0;
    o->heard = 0;
    o->reach = 0;
    o->at = 0;
    for (int k = 0; k < a->n; k++) {
        const sense_rec_t *r = rec_of(a->r[k].id);
        float rng = r && !isnan(r->rng) ? r->rng : 6.0f;
        if (rng > o->reach) o->reach = rng;
        if (!r) continue;
        if (sense_store_live(r, now)) o->heard++;
        if (!sense_store_people(r, now)) continue;   /* only while its frames say them: never old ones */
        for (int i = 0; i < r->ntg && np < RA_PTS; i++) {
            ra_rotate((float)a->r[k].facing, r->tg[i][0], r->tg[i][1], &pts[np].x, &pts[np].y);
            pts[np].radar = (uint8_t)k;
            pts[np].at = r->tg_ms ? r->tg_ms : r->heard_ms;
            if (pts[np].at > o->at) o->at = pts[np].at;
            np++;
        }
    }
    if (o->reach <= 0) o->reach = 6.0f;
    o->n = ra_merge(pts, np, RA_MERGE_M, RA_MERGE_MS, o->dot, RA_PTS);
}

/* An array's name as the screen writes it (capitals, as every name here). */
static void ra_name(const ra_array_t *a, char *out, size_t cap)
{
    size_t i = 0;
    for (; a->name[i] && i + 1 < cap; i++) out[i] = (char)toupper((unsigned char)a->name[i]);
    out[i] = 0;
}

/* What an array says now, in a word: "2 PEOPLE", "1 PERSON", "NOBODY", "NOT HEARD". */
static void ra_word(const ra_now_t *o, char *out, size_t cap)
{
    if (!o->heard) snprintf(out, cap, "NOT HEARD");
    else if (!o->n) snprintf(out, cap, "NOBODY");
    else snprintf(out, cap, o->n == 1 ? "1 PERSON" : "%d PEOPLE", o->n);
}

/* The grid: a button an array, NEW ARRAY while there is room, then SENSORS (the cards above). Shown with an
 * array kept, or two radars heard to make one of. */
static int pick_new(void) { return ra_count() < RA_ARRAYS ? ra_count() : -1; }
static int pick_sensors(void) { return ra_count() + (pick_new() >= 0 ? 1 : 0); }
static int pick_slots(void) { return pick_sensors() + 1; }
static bool pick_shown(void) { return ra_count() > 0 || sense_store_count() >= 2; }

static void draw_pick(ui_canvas_t *c, uint32_t now)
{
    char right[16];
    snprintf(right, sizeof right, "%d ARRAY%s", ra_count(), ra_count() == 1 ? "" : "S");
    ui_header(c, "PRESENCE", NULL, right, C_DIM);
    const int slots = pick_slots();
    for (int k = 0; k < slots && k < 6; k++) {
        int x, y;
        ui_grid_rect(k, &x, &y);
        char label[RA_NAME], value[16];
        int state;
        uint16_t vcol;
        if (k == pick_new()) {
            snprintf(label, sizeof label, "NEW ARRAY");
            snprintf(value, sizeof value, "+");
            state = k == s_sel ? UI_SEL : UI_NORMAL;
            vcol = C_ACCENT;
        } else if (k < ra_count()) {
            ra_now_t o;
            array_now(ra_at(k), now, &o);
            ra_name(ra_at(k), label, sizeof label);
            ra_word(&o, value, sizeof value);
            state = k == s_sel ? UI_SEL : o.n ? UI_LIVE : UI_NORMAL;
            vcol = o.n ? C_ACCENT : C_DIM;
        } else {
            snprintf(label, sizeof label, "SENSORS");
            snprintf(value, sizeof value, "%d HEARD", sense_store_count());
            state = k == s_sel ? UI_SEL : UI_NORMAL;
            vcol = C_DIM;
        }
        ui_button(c, x, y, UI_TW, UI_TH, state, label, C_TITLE, value, vcol);
    }
}

/* The round view's four tiles on the right (RADARS, NEAREST, ALIEN, EDIT): where they were drawn, for a tap. */
enum { T_RADARS, T_NEAR, T_LOOK, T_EDIT, T_TILES };
static int16_t s_tile[T_TILES][4];

/* One array's round view: the circle on the left, its front up; its name and readings on the right. */
static void draw_array(ui_canvas_t *c, int i, uint32_t now)
{
    const ra_array_t *a = ra_at(i);
    if (!a) return;
    ra_now_t o;
    array_now(a, now, &o);
    const int R = (UI_BODY_H - 8) / 2, cx = 8 + R, cy = UI_BODY_H / 2;
    const float sc = (float)R / o.reach;   /* px a metre */
    auto at = [&](float deg, float m, int *x, int *y) {
        float b = deg * (float)M_PI / 180;
        *x = cx + (int)lroundf(m * sc * sinf(b));
        *y = cy - (int)lroundf(m * sc * cosf(b));
    };
    /* each radar's cone, its edges faint, out to its reach */
    for (int k = 0; k < a->n; k++) {
        const sense_rec_t *r = rec_of(a->r[k].id);
        float fov = r && !isnan(r->fov) ? r->fov : 120.0f, rng = r && !isnan(r->rng) ? r->rng : 6.0f;
        if (fov >= 359) continue;
        for (int e = -1; e <= 1; e += 2) {
            int x, y;
            at((float)a->r[k].facing + e * fov / 2, rng, &x, &y);
            uc_line(c, cx, cy, x, y, 1, C_DARK);
        }
    }
    /* a dot ring each metre */
    for (int m = 1; m < (int)ceilf(o.reach); m++)
        for (int d = 0; d < 360; d += 6) {
            int x, y;
            at((float)d, (float)m, &x, &y);
            uc_fill(c, x, y, 2, 2, C_DARK);
        }
    /* its reach, and its front: a notch at the top */
    int px = 0, py = 0;
    for (int d = 0; d <= 360; d += 4) {
        int x, y;
        at((float)d, o.reach, &x, &y);
        if (d) uc_line(c, px, py, x, y, 2, C_ACCENT);
        px = x, py = y;
    }
    uc_line(c, cx, cy - R - 3, cx, cy - R + 7, 2, C_ACCENT);
    /* its people: a white dot each, ringed black (one dot however many of its radars place them) */
    for (int k = 0; k < o.n; k++) {
        int x = cx + (int)lroundf(o.dot[k].x * sc), y = cy - (int)lroundf(o.dot[k].y * sc);
        if (hypotf(o.dot[k].x, o.dot[k].y) > o.reach) continue;   /* past its reach: not drawn over the rest */
        uc_ring(c, x, y, 7, -1, C_BLACK);
        uc_ring(c, x, y, 6, -1, C_WHITE);
    }
    /* the array */
    uc_ring(c, cx, cy, 5, -1, C_BLACK);
    uc_ring(c, cx, cy, 4, -1, C_ACCENT);

    /* the right: its name, what it says, then its readings */
    const int x0 = cx + R + 10, w = LCD_W - UI_SAFE_X - x0;
    char name[RA_NAME], nl[2][UI_WRAP_LEN], t[24];
    ra_name(a, name, sizeof name);
    int nn = ui_wrap(name, 2, w, nl, 2), ty = 6;
    if (!nn) {
        snprintf(nl[0], UI_WRAP_LEN, "ARRAY %d", i + 1);
        nn = 1;
    }
    for (int k = 0; k < nn; k++, ty += 14) uc_text_c(c, x0, w, ty, nl[k], 2, C_WHITE);
    ra_word(&o, t, sizeof t);
    int ws = ui_fit(t, w, 3);
    uc_text_c(c, x0, w, ty + 2, t, ws, o.n ? C_ACCENT : C_DIM);
    const int top = ty + 2 + 5 * ws + 6, tw = (LCD_W - UI_EDGE - x0 - 4) / 2, th = (UI_BODY_H - 4 - top - 4) / 2;
    float nearest = NAN;
    for (int k = 0; k < o.n; k++) {
        float d = hypotf(o.dot[k].x, o.dot[k].y);
        if (isnan(nearest) || d < nearest) nearest = d;
    }
    char v1[16], v2[16];
    snprintf(v1, sizeof v1, "%d OF %d", o.heard, a->n);
    val(nearest, 1, "M", v2, sizeof v2);
    const int tx[T_TILES] = { x0, x0 + tw + 4, x0, x0 + tw + 4 }, tyy[T_TILES] = { top, top, top + th + 4, top + th + 4 };
    for (int k = 0; k < T_TILES; k++) {
        s_tile[k][0] = (int16_t)tx[k], s_tile[k][1] = (int16_t)tyy[k], s_tile[k][2] = (int16_t)tw, s_tile[k][3] = (int16_t)th;
    }
    ui_tile(c, tx[T_RADARS], tyy[T_RADARS], tw, th, UI_NORMAL, "RADARS", C_DIM, v1, o.heard == a->n ? C_WHITE : C_YELLOW);
    ui_tile(c, tx[T_NEAR], tyy[T_NEAR], tw, th, o.n ? UI_LIVE : UI_NORMAL, "NEAREST", C_DIM, v2, C_WHITE);
    ui_tile(c, tx[T_LOOK], tyy[T_LOOK], tw, th, UI_NORMAL, "LOOK", C_DIM, "ALIEN", C_ACCENT);
    ui_tile(c, tx[T_EDIT], tyy[T_EDIT], tw, th, UI_NORMAL, "ARRAY", C_DIM, "EDIT", C_ACCENT);
    if (ra_count() > 1) ui_bar_dots(ra_count(), i);
}


/* Its tile at (x, y), T_TILES none. */
static int tile_at(int x, int y)
{
    for (int k = 0; k < T_TILES; k++)
        if (x >= s_tile[k][0] && x < s_tile[k][0] + s_tile[k][2] && y >= s_tile[k][1] && y < s_tile[k][1] + s_tile[k][3]) return k;
    return T_TILES;
}

/* One array as the motion tracker, round (array_tracker_view.h): thirty frames a second. */
static void draw_alien(int i, uint32_t now)
{
    const ra_array_t *a = ra_at(i);
    if (!a) return;
    ra_now_t o;
    array_now(a, now, &o);
    static array_tracker_in_t in;
    memset(&in, 0, sizeof in);
    static char name[RA_NAME];
    ra_name(a, name, sizeof name);
    if (!name[0]) snprintf(name, sizeof name, "ARRAY %d", i + 1);
    in.name = name;
    in.nface = a->n;
    for (int k = 0; k < a->n; k++) in.face[k] = a->r[k].facing;
    in.reach = o.reach;
    in.heard = o.heard;
    in.nradars = a->n;
    for (int k = 0; k < o.n && k < RA_PTS; k++) {
        if (hypotf(o.dot[k].x, o.dot[k].y) > o.reach) continue;   /* past its reach: not drawn on its rim */
        in.dot[in.ndot][0] = o.dot[k].x;
        in.dot[in.ndot][1] = o.dot[k].y;
        in.ndot++;
    }
    in.at = o.at;
    array_tracker_frame(&in, now);
}

/* The look's memory: the round tracker's buffers only while it is on the screen. False: no memory for it. */
static bool alien_ready(void)
{
    bool want = s_mode == M_ARRAY && s_alien;
    if (want && !array_tracker_is_open() && !array_tracker_open()) {
        shell_toast("NO MEMORY FOR THE TRACKER", C_TITLE, 1500);
        s_alien = false;
        return false;
    }
    if (!want && array_tracker_is_open()) array_tracker_close();
    return want;
}

/* ------------------------------------------------ an array's radars, one by one (each in its own views) */
#define PER_GRID 6

static void draw_members(ui_canvas_t *c, uint32_t now)
{
    const ra_array_t *a = ra_at(s_arr);
    if (!a) return;
    char name[RA_NAME], right[16];
    ra_name(a, name, sizeof name);
    snprintf(right, sizeof right, "%d RADARS", a->n);
    ui_header(c, name[0] ? name : "ARRAY", NULL, right, C_DIM);
    const int pages = (a->n + PER_GRID - 1) / PER_GRID;
    if (s_mpage >= pages) s_mpage = 0;
    for (int k = 0; k < PER_GRID; k++) {
        int i = s_mpage * PER_GRID + k;
        if (i >= a->n) break;
        int x, y;
        ui_grid_rect(k, &x, &y);
        const sense_rec_t *r = rec_of(a->r[i].id);
        char label[40], value[20];
        if (r) name_of(r, label, sizeof label);
        else snprintf(label, sizeof label, "%02X%02X%02X", a->r[i].id[0], a->r[i].id[1], a->r[i].id[2]);
        int st = r ? state_of(r, now) : ST_LOST;
        bool ppl = r && sense_store_people(r, now);
        snprintf(value, sizeof value, "%d DEG %s", a->r[i].facing, r ? (ppl ? "SOMEONE" : quiet(st) ? word_of(st) : "") : "NOT HEARD");
        ui_button(c, x, y, UI_TW, UI_TH, i == s_sel ? UI_SEL : ppl ? UI_LIVE : UI_NORMAL, label, C_TITLE, value,
                  ppl ? C_ACCENT : C_DIM);
    }
    if (pages > 1) ui_bar_dots(pages, s_mpage);
}

static bool set_view(int v);

/* Its radar i opened in its own views (its cone, its tracker, as from the cards); back comes here. */
static void open_member(int i)
{
    const ra_array_t *a = ra_at(s_arr);
    if (!a || i < 0 || i >= a->n) return;
    for (int k = 0, n = sense_store_count(); k < n; k++) {
        const sense_rec_t *r = sense_store_at(k);
        if (r && !memcmp(r->id, a->r[i].id, 3)) {
            s_sel = i;
            s_mode = M_SENSORS;
            s_open = k;
            s_page = k / PER_PAGE;
            set_view(V_CONE);
            s_fromArr = true;
            return;
        }
    }
    shell_toast("NOT HEARD YET", C_TITLE, 1200);
}

/* ------------------------------------------------ an array made or changed here */
static ra_array_t s_ed;   /* the array as it is being made */
static int s_edSlot;      /* where it goes: an array's slot, or ra_count() for a new one */
static int s_epage;
static int s_padK;        /* the radar the number pad is for */

enum { E_RADAR, E_SPREAD, E_NAME, E_SAVE, E_DELETE };
typedef struct {
    int kind;
    uint8_t id[3];
} e_item_t;
#define E_MAX (RA_RADARS + SENSE_STORE_MAX + 4)

static int ed_has(const uint8_t id[3])
{
    for (int k = 0; k < s_ed.n; k++)
        if (!memcmp(s_ed.r[k].id, id, 3)) return k;
    return -1;
}

/* What the editor's grid holds: its radars, then the radars heard that are not in it, then its actions. */
static int ed_items(e_item_t *it)
{
    int n = 0;
    for (int k = 0; k < s_ed.n; k++) {
        it[n].kind = E_RADAR;
        memcpy(it[n++].id, s_ed.r[k].id, 3);
    }
    for (int i = 0, m = sense_store_count(); i < m && n < E_MAX - 4; i++) {
        const sense_rec_t *r = sense_store_at(i);
        if (!r || ed_has(r->id) >= 0 || (r->kind[0] && strcmp(r->kind, "radar"))) continue;
        it[n].kind = E_RADAR;
        memcpy(it[n++].id, r->id, 3);
    }
    it[n++].kind = E_SPREAD;
    it[n++].kind = E_NAME;
    it[n++].kind = E_SAVE;
    if (s_edSlot < ra_count()) it[n++].kind = E_DELETE;
    return n;
}

static void edit_open(int slot)
{
    memset(&s_ed, 0, sizeof s_ed);
    if (slot < ra_count()) s_ed = *ra_at(slot);
    s_edSlot = slot;
    s_epage = 0;
    s_mode = M_EDIT;
}

static void draw_edit(ui_canvas_t *c)
{
    char right[16];
    snprintf(right, sizeof right, "%d IN", s_ed.n);
    ui_header(c, s_edSlot < ra_count() ? "EDIT ARRAY" : "NEW ARRAY", NULL, right, C_DIM);
    static e_item_t it[E_MAX];
    int n = ed_items(it), pages = (n + PER_GRID - 1) / PER_GRID;
    if (s_epage >= pages) s_epage = pages - 1;
    const char *armed = ui_confirm_pending();
    for (int k = 0; k < PER_GRID; k++) {
        int i = s_epage * PER_GRID + k;
        if (i >= n) break;
        int x, y;
        ui_grid_rect(k, &x, &y);
        char label[40], value[RA_NAME + 8];
        int state = UI_NORMAL;
        uint16_t vcol = C_ACCENT;
        switch (it[i].kind) {
        case E_RADAR: {
            int at = ed_has(it[i].id);
            char id[7];
            snprintf(id, sizeof id, "%02X%02X%02X", it[i].id[0], it[i].id[1], it[i].id[2]);
            snprintf(label, sizeof label, "%s", dash_node_name(id));
            if (at >= 0) {
                snprintf(value, sizeof value, "%d DEG", s_ed.r[at].facing);
                state = UI_LIVE;
            } else {
                snprintf(value, sizeof value, "ADD");
                vcol = C_DIM;
            }
            break;
        }
        case E_SPREAD:
            snprintf(label, sizeof label, "SPREAD");
            snprintf(value, sizeof value, "EVENLY");
            break;
        case E_NAME: {
            snprintf(label, sizeof label, "NAME");
            ra_array_t t = s_ed;
            ra_name(&t, value, sizeof value);
            if (!value[0]) {
                snprintf(value, sizeof value, "NONE");
                vcol = C_DIM;
            }
            break;
        }
        case E_SAVE:
            snprintf(label, sizeof label, "SAVE");
            snprintf(value, sizeof value, s_ed.n ? "DONE" : "PICK A RADAR");
            if (!s_ed.n) vcol = C_DIM;
            break;
        default:
            snprintf(label, sizeof label, "DELETE");
            if (armed && !strcmp(armed, "DELETE ARRAY")) {
                snprintf(value, sizeof value, "TAP AGAIN");
                state = UI_ARMED;
            } else snprintf(value, sizeof value, "ARRAY");
            vcol = C_YELLOW;
        }
        ui_button(c, x, y, UI_TW, UI_TH, state, label, C_TITLE, value, vcol);
    }
    if (pages > 1) ui_bar_dots(pages, s_epage);
}

static void draw(void);

static void pad_done(const char *text, bool ok)
{
    if (ok && s_padK >= 0 && s_padK < s_ed.n) {
        if (!text || !text[0]) {   /* none: out of the array */
            memmove(&s_ed.r[s_padK], &s_ed.r[s_padK + 1], sizeof s_ed.r[0] * (size_t)(s_ed.n - s_padK - 1));
            s_ed.n--;
        } else s_ed.r[s_padK].facing = (int16_t)(atoi(text) % 360);
    }
    draw();
}

static void facing_pad(int k)
{
    char init[8];
    snprintf(init, sizeof init, "%d", s_ed.r[k].facing);
    s_padK = k;
    ui_numpad_open("FACING DEG NONE: OUT", init, 3, pad_done);
}

static void name_done(const char *text, bool ok)
{
    if (ok && text) {
        char t[RA_NAME];
        size_t w = 0;
        for (const char *p = text; *p && w + 1 < sizeof t; p++)
            if (*p >= 0x20 && *p < 0x7f && *p != '"' && *p != '\\') t[w++] = *p;
        while (w && t[w - 1] == ' ') w--;
        t[w] = 0;
        const char *b = t;
        while (*b == ' ') b++;
        if (*b) snprintf(s_ed.name, sizeof s_ed.name, "%s", b);
    }
    draw();
}

/* A tap on the editor's item i. */
static void edit_tap(int i)
{
    static e_item_t it[E_MAX];
    int n = ed_items(it);
    if (i < 0 || i >= n) return;
    switch (it[i].kind) {
    case E_RADAR: {
        int at = ed_has(it[i].id);
        if (at < 0) {
            if (s_ed.n >= RA_RADARS) {
                shell_toast("8 RADARS AT MOST", C_TITLE, 1200);
                return;
            }
            at = s_ed.n++;
            memcpy(s_ed.r[at].id, it[i].id, 3);
            s_ed.r[at].facing = (int16_t)((360 * at + s_ed.n / 2) / s_ed.n % 360);
        }
        facing_pad(at);
        return;
    }
    case E_SPREAD:
        for (int k = 0; k < s_ed.n; k++) s_ed.r[k].facing = (int16_t)((360 * k + s_ed.n / 2) / s_ed.n % 360);
        break;
    case E_NAME:
        ui_kb_open("ARRAY NAME", s_ed.name, RA_NAME - 1, name_done);
        return;
    case E_SAVE: {
        if (!s_ed.n) {
            shell_toast("PICK A RADAR", C_TITLE, 1200);
            return;
        }
        if (!s_ed.name[0]) snprintf(s_ed.name, sizeof s_ed.name, "Array %d", s_edSlot + 1);
        int ch = ra_set(s_edSlot, &s_ed);
        if (ch < 0) {
            shell_toast("NOT SAVED", C_TITLE, 1500);
            return;
        }
        if (ch && !ra_save()) shell_toast("NOT SAVED", C_TITLE, 1500);
        else {
            if (ch) ra_keep(true);
            shell_toast("SAVED", C_CYAN, 1000);
        }
        s_arr = s_edSlot;
        s_mode = M_ARRAY;
        break;
    }
    default:
        if (!ui_confirm("DELETE ARRAY")) break;
        if (ra_del(s_edSlot)) {
            ra_save();
            ra_keep(true);
        }
        s_sel = -1;
        s_mode = M_PICK;
    }
    draw();
}

static void edit_cancel(void)
{
    s_mode = s_edSlot < ra_count() ? M_ARRAY : M_PICK;
    s_arr = s_edSlot < ra_count() ? s_edSlot : s_arr;
}

/* Which arrays have anyone now, a bit each: drawn again the moment they come or go. */
static uint32_t arrays_mask(uint32_t now)
{
    uint32_t m = 0;
    for (int i = 0; i < ra_count(); i++) {
        ra_now_t o;
        array_now(ra_at(i), now, &o);
        if (o.n) m |= 1u << i;
    }
    return m;
}

/* rarray: the arrays kept (radar_array_core.h), as the app sends them.
 *   rarray [list]                    OK rarray {"arrays":[{"name":"Porch","r":[["6BF500",0],["770904",120]]}]}
 *   rarray set <slot> <ID:deg,...> <name>   into slot (0..count: count adds one); OK rarray set <slot> 0|1 (1 changed)
 *   rarray del <slot>, rarray clear
 * Names and facings only, never a place. */
static bool rarray_console(const String &rest)
{
    ra_load();
    String r = rest;
    r.trim();
    if (!r.length() || r == "list") {
        static char out[RA_ARRAYS * 160 + 40];
        size_t w = (size_t)snprintf(out, sizeof out, "OK rarray {\"rev\":%lu,\"arrays\":[", (unsigned long)s_rev);
        for (int i = 0; i < ra_count() && w < sizeof out; i++) {
            const ra_array_t *a = ra_at(i);
            w += (size_t)snprintf(out + w, sizeof out - w, "%s{\"name\":\"%s\",\"r\":[", i ? "," : "", a->name);
            for (int k = 0; k < a->n && w < sizeof out; k++)
                w += (size_t)snprintf(out + w, sizeof out - w, "%s[\"%02X%02X%02X\",%d]", k ? "," : "", a->r[k].id[0], a->r[k].id[1],
                                      a->r[k].id[2], a->r[k].facing);
            if (w < sizeof out) w += (size_t)snprintf(out + w, sizeof out - w, "]}");
        }
        if (w < sizeof out) snprintf(out + w, sizeof out - w, "]}");
        Serial.println(out);
        return true;
    }
    if (r == "clear") {
        bool had = ra_count() > 0;
        ra_clear();
        if (had && !ra_save()) Serial.println("ERR rarray: not saved");
        else Serial.println("OK rarray clear");
        return true;
    }
    int sp = r.indexOf(' ');
    String sub = sp > 0 ? r.substring(0, sp) : r, arg = sp > 0 ? r.substring(sp + 1) : String("");
    arg.trim();
    if (sub == "del" && arg.length()) {
        int slot = arg.toInt();
        if (!(arg == "0" || slot > 0) || !ra_del(slot)) Serial.println("ERR rarray: no such array");
        else if (!ra_save()) Serial.println("ERR rarray: not saved");
        else Serial.printf("OK rarray del %d\n", slot);
        return true;
    }
    if (sub == "set") {
        int s2 = arg.indexOf(' ');
        String ss = s2 > 0 ? arg.substring(0, s2) : String(""), spec = s2 > 0 ? arg.substring(s2 + 1) : String("");
        int slot = ss.toInt();
        ra_array_t a;
        if (!(ss == "0" || slot > 0) || !ra_parse(spec.c_str(), &a)) {
            Serial.println("ERR usage: rarray set <slot> <ID:deg,ID:deg,...> <name> (facing 0-359, up to 8 radars, a name of 1-23)");
            return true;
        }
        int ch = ra_set(slot, &a);
        if (ch < 0) Serial.printf("ERR rarray: slot %d (%d kept, %d at most)\n", slot, ra_count(), RA_ARRAYS);
        else if (ch && !ra_save()) Serial.println("ERR rarray: not saved");
        else Serial.printf("OK rarray set %d %d\n", slot, ch);
        return true;
    }
    Serial.println("ERR usage: rarray [list], rarray set <slot> <ID:deg,...> <name>, rarray del <slot>, rarray clear");
    return true;
}

/* ---------------------------------------------------------------- its views */
/* The sensor open as v; the tracker's art made for it (memory short: it stays as it was) or let go. */
static bool set_view(int v)
{
    if (v == V_TRACKER && s_view != V_TRACKER) {
        if (!tracker_view_open()) {
            shell_toast("NO MEMORY FOR THE TRACKER", C_TITLE, 1500);
            return false;
        }
    } else if (v != V_TRACKER && s_view == V_TRACKER) tracker_view_close();
    s_view = v;
    return true;
}

/* On (dir 1) or back (-1) through its views, round again; past the tracker, were its memory short. */
static void step_view(int dir)
{
    int v = (s_view + dir + V_COUNT) % V_COUNT;
    if (!set_view(v)) set_view((v + dir + V_COUNT) % V_COUNT);
}

/* The sensor whose views are up: the only one, or the one opened; -1: the cards (or none). */
static int shown_of(int n) { return n == 1 ? 0 : s_open; }

/* A hold is its own while a sensor is up (the shell's: up a menu, on the cards). */
static bool presence_holds(void)
{
    if (s_mode != M_SENSORS) return false;   /* the arrays' grid and round view: the shell's */
    int n = sense_store_count();
    return n > 0 && shown_of(n) >= 0;
}

/* With more than one radar, whose it is, as a full-screen view opens or moves on: neither has a header. */
static void tracker_whose(int n)
{
    const sense_rec_t *r = n >= 2 ? sense_store_at(s_open) : NULL;
    if (!r) return;
    char name[40];
    name_of(r, name, sizeof name);
    shell_toast(name, C_CYAN, 1200);
}

/* The radar's newest report for the tracker: its people only while a frame has said them within
 * SENSE_PEOPLE_MS; past it, or not heard, it is silent (the tracker says so, shows nobody, pings nothing).
 * A mesh radar stands where it was put, so the Recon's gyro has nothing to add. */
static void tracker_now(const sense_rec_t *r, uint32_t now)
{
    tracker_in_t in;
    memset(&in, 0, sizeof in);
    in.silent = sense_store_silent(r, now);
    in.there = !in.silent && sense_store_people(r, now);
    in.dist = r->dist;
    in.hr = r->hr;
    in.br = r->br;
    in.ntg = r->ntg < TRACKER_VIEW_TG ? r->ntg : TRACKER_VIEW_TG;
    for (int k = 0; k < in.ntg; k++) {
        in.tg[k][0] = r->tg[k][0];
        in.tg[k][1] = r->tg[k][1];
    }
    in.range = isnan(r->rng) ? 6.0f : r->rng;
    in.at = r->tg_ms ? r->tg_ms : r->heard_ms;   /* when its people were last said: each a new reading for the tracker */
    tracker_view_frame(&in, false, now);
}

/* Which sensors' people are current (sense_store_people), a bit each: drawn again the moment one's come or go,
 * never left on a cone past their time */
static uint32_t s_pplMask;

static uint32_t people_mask(uint32_t now)
{
    uint32_t m = 0;
    for (int i = 0; i < SENSE_STORE_MAX && i < 32; i++) {
        const sense_rec_t *r = sense_store_at(i);
        if (!r) break;
        if (sense_store_people(r, now)) m |= 1u << i;
    }
    return m;
}

static void draw(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    uint32_t now = millis();
    s_gen = sense_store_gen();
    s_drawnMs = now;
    s_pplMask = people_mask(now);
    s_raGen = ra_gen();
    if ((s_mode == M_ARRAY || s_mode == M_MEMBERS) && s_arr >= ra_count()) s_mode = M_PICK;   /* taken away (`rarray`) */
    if (s_mode == M_PICK && !pick_shown()) s_mode = M_SENSORS;   /* no arrays, and too few radars to make one */
    if (alien_ready()) {                                         /* the round tracker: its frames are its own */
        s_raMask = arrays_mask(now);
        draw_alien(s_arr, now);
        return;
    }
    if (s_mode != M_SENSORS) {
        s_raMask = arrays_mask(now);
        uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
        if (s_mode == M_PICK) draw_pick(c, now);
        else if (s_mode == M_MEMBERS) draw_members(c, now);
        else if (s_mode == M_EDIT) draw_edit(c);
        else draw_array(c, s_arr, now);
        ui_push_all();
        return;
    }
    int n = sense_store_count();
    if (s_open >= n) s_open = n - 1;
    const int cpIndex=shown_of(n);
    if (cpIndex>=0 && sense_store_at(cpIndex) && !strcmp(sense_store_at(cpIndex)->kind,"cardputer") && s_view!=V_CONE)
        set_view(V_CONE);
    if (s_view != V_CONE) {
        int i = shown_of(n);
        if (i >= 0 && sense_store_at(i)) {
            if (s_view == V_TRACKER) {
                tracker_now(sense_store_at(i), now);
                return;
            }
            uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
            draw_max(c, i, now);
            ui_push_all();
            return;
        }
        set_view(V_CONE);                          /* its sensor gone: back to what there is */
    }
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    if (!n) draw_none(c);
    else if (n == 1) draw_one(c, 0, n, now);       /* one sensor: straight to it */
    else if (s_open >= 0) draw_one(c, s_open, n, now);
    else draw_cards(c, n, now);
    ui_push_all();
}

static void presence_enter(void)
{
    ra_load();
    s_open = -1;
    s_page = 0;
    s_view = V_CONE;
    s_mode = pick_shown() ? M_PICK : M_SENSORS;
    s_sel = -1;
    s_fromArr = false;
    draw();
}

static void presence_exit(void)
{
    ui_kb_abort();
    set_view(V_CONE);
    array_tracker_close();
}

static void presence_tick(void)
{
    uint32_t now = millis();
    if (ui_kb_active()) return;              /* the keyboard or the number pad has the screen */
    if (s_mode == M_ARRAY && s_alien) {
        if (array_tracker_due(now)) draw();  /* the round tracker: thirty frames a second, only what changes */
    } else if (s_mode == M_EDIT) {
        if (ra_gen() != s_raGen || now - s_drawnMs >= 1000) draw();   /* the radars heard, DELETE's TAP AGAIN going */
    } else if (s_mode != M_SENSORS) {
        if (ra_gen() != s_raGen || (sense_store_gen() != s_gen && now - s_drawnMs >= CONE_MIN_MS) || now - s_drawnMs >= 1000 ||
            arrays_mask(now) != s_raMask)
            draw();                          /* an array changed, a radar's frame, the times, someone came or went */
    } else if (ra_gen() != s_raGen && ra_count()) {
        draw();                              /* the arrays changed (draw takes it from here) */
    } else if (s_view == V_TRACKER) {
        if (tracker_view_due(now)) draw();   /* thirty frames a second, only what changes */
    } else if ((sense_store_gen() != s_gen && now - s_drawnMs >= CONE_MIN_MS) || now - s_drawnMs >= 1000 ||
               people_mask(now) != s_pplMask) {
        draw();                              /* a frame (five a second at most), the times moving on, or a radar's
                                              * people gone with its word (at once) */
    }
}

/* tracker: how fast each radar's people come and how the motion tracker draws them, since the last call
 * (the bench's: the user, the motion trackers "have to be realtime"). The TRACK lines a second printed for
 * the apps, and those left out while the phone's link was backed up; per radar heard: its TRACK and SENSE
 * frames a second, the TRACK copies let go, the SENSE frames let go as late, the gaps between its TRACK frames (mean, longest), the age of its
 * people; then the tracker's frames a second, how many drawn whole, a frame's time (mean, longest), pixels sent
 * a frame, readings taken up and how long they waited for their frame. Rates and times only, no places. */
bool presence_console(const String &verb, const String &rest)
{
    if (verb == "rarray") return rarray_console(rest);
    if (verb != "tracker") return false;
    if (rest.length()) {
        Serial.println("ERR usage: tracker (since the last: each radar's frames a second and gaps, the tracker's frames and their times)");
        return true;
    }
    static uint32_t at;
    static struct {
        uint8_t id[3];
        uint32_t track, sense, old, late;
    } last[SENSE_STORE_MAX];
    static int nlast;
    static uint32_t lines0, skipped0;
    uint32_t now = millis();
    float secs = at ? (float)(now - at) / 1000.0f : 0.0f;
    uint32_t lines, skipped;
    rbmesh_track_lines(&lines, &skipped);
    static char out[1536];   /* eight radars at about 145 each, and the tracker's */
    size_t w = (size_t)snprintf(out, sizeof out, "TRACKER {\"s\":%.1f,\"lines\":%.1f,\"skipped\":%lu,\"radars\":[",
                                (double)secs, secs > 0 ? (double)(lines - lines0) / secs : 0.0,
                                (unsigned long)(skipped - skipped0));
    lines0 = lines;
    skipped0 = skipped;
    int n = sense_store_count();
    for (int i = 0; i < n && w < sizeof out; i++) {
        const sense_rec_t *r = sense_store_at(i);
        uint32_t t0 = 0, s0 = 0, o0 = 0, l0 = 0;
        for (int j = 0; j < nlast; j++)
            if (!memcmp(last[j].id, r->id, 3)) {
                t0 = last[j].track;
                s0 = last[j].sense;
                o0 = last[j].old;
                l0 = last[j].late;
            }
        uint32_t gmean, gmax, gn;
        sense_store_gaps(i, &gmean, &gmax, &gn);
        float ts = secs > 0 ? (float)(r->n_track - t0) / secs : 0.0f, ss = secs > 0 ? (float)(r->n_sense - s0) / secs : 0.0f;
        long age = r->tg_ms ? (long)(now - r->tg_ms) : -1L;
        w += (size_t)snprintf(out + w, sizeof out - w,
                              "%s{\"node\":\"%02X%02X%02X\",\"track\":%.1f,\"sense\":%.1f,\"old\":%lu,\"late\":%lu,\"gap\":%lu,"
                              "\"gapmax\":%lu,\"gaps\":%lu,\"age\":%ld}",
                              i ? "," : "", r->id[0], r->id[1], r->id[2], (double)ts, (double)ss,
                              (unsigned long)(r->n_old - o0), (unsigned long)(r->n_late - l0), (unsigned long)gmean,
                              (unsigned long)gmax, (unsigned long)gn, age);
    }
    nlast = 0;
    for (int i = 0; i < n && nlast < SENSE_STORE_MAX; i++) {
        const sense_rec_t *r = sense_store_at(i);
        memcpy(last[nlast].id, r->id, 3);
        last[nlast].track = r->n_track;
        last[nlast].sense = r->n_sense;
        last[nlast].old = r->n_old;
        last[nlast].late = r->n_late;
        nlast++;
    }
    tracker_view_stats_t st;
    tracker_view_stats(&st);
    float fs = st.ms ? (float)st.frames * 1000.0f / (float)st.ms : 0.0f;
    if (w < sizeof out)
        snprintf(out + w, sizeof out - w,
                 "],\"draw\":{\"fps\":%.1f,\"frames\":%lu,\"whole\":%lu,\"ms\":%.1f,\"msmax\":%.1f,\"px\":%lu,\"reads\":%lu,"
                 "\"gap\":%lu,\"gapmax\":%lu,\"wait\":%lu,\"waitmax\":%lu}}",
                 (double)fs, (unsigned long)st.frames, (unsigned long)st.whole, st.draw_us / 1000.0, st.draw_us_max / 1000.0,
                 (unsigned long)st.px, (unsigned long)st.reads, (unsigned long)st.gap_ms, (unsigned long)st.gap_ms_max,
                 (unsigned long)st.age_ms, (unsigned long)st.age_ms_max);
    Serial.println(out);
    at = now ? now : 1;
    return true;
}

static bool arrays_touch(touch_event_t ev, int x, int y)
{
    const int na = ra_count();
    if (s_mode == M_EDIT || s_mode == M_MEMBERS) {   /* pages of big buttons: a tap, a swipe to the next page */
        bool ed = s_mode == M_EDIT;
        int count;
        if (ed) {
            static e_item_t it[E_MAX];
            count = ed_items(it);
        } else count = ra_at(s_arr) ? ra_at(s_arr)->n : 0;
        int pages = (count + PER_GRID - 1) / PER_GRID, &pg = ed ? s_epage : s_mpage;
        int k = ev == TOUCH_TAP ? ui_grid_hit(x, y) : UI_HIT_NONE;
        if (ev == TOUCH_SWIPE_LEFT || k == UI_HIT_NEXT) pg = pages > 1 ? (pg + 1) % pages : pg;
        else if (ev == TOUCH_SWIPE_RIGHT || k == UI_HIT_PREV) pg = pages > 1 ? (pg + pages - 1) % pages : pg;
        else if (ev == TOUCH_TAP && k >= 0) {
            if (ed) {
                edit_tap(pg * PER_GRID + k);
                return true;
            }
            open_member(pg * PER_GRID + k);
        } else return ev == TOUCH_TAP;
        draw();
        return true;
    }
    if (s_mode == M_PICK) {
        if (ev != TOUCH_TAP) return false;   /* swipes and holds: the shell's (up a level) */
        int k = ui_grid_hit(x, y);
        if (k < 0 || k >= pick_slots()) return true;
        s_sel = k;
        if (k == pick_new()) {
            edit_open(na);
        } else if (k < na) {
            s_arr = k;
            s_mode = M_ARRAY;
        } else {
            s_mode = M_SENSORS;
            s_open = -1;
            s_page = 0;
            set_view(V_CONE);
        }
        draw();
        return true;
    }
    /* an array's round view, plain or as the tracker */
    if (ev == TOUCH_SWIPE_LEFT && na > 1) s_arr = (s_arr + 1) % na;
    else if (ev == TOUCH_SWIPE_RIGHT && na > 1) s_arr = (s_arr + na - 1) % na;
    else if (ev == TOUCH_SWIPE_DOWN) {
        s_sel = s_arr;
        s_mode = M_PICK;
    } else if (ev == TOUCH_TAP && s_alien) {   /* the tracker: a tap anywhere, the plain round view */
        s_alien = false;
        ra_keep(false);
    } else if (ev == TOUCH_TAP) {
        int t = tile_at(x, y);
        if (t == T_LOOK) {
            s_alien = true;
            ra_keep(false);
        } else if (t == T_RADARS) {
            s_mode = M_MEMBERS;
            s_mpage = 0;
            s_sel = -1;
        } else if (t == T_EDIT) {
            edit_open(s_arr);
        } else return true;
    } else return false;
    draw();
    return true;
}

static bool presence_touch(touch_event_t ev, int x, int y)
{
    if (ui_kb_active()) return ui_kb_touch(ev, x, y);   /* the name's keyboard, a facing's number pad */
    if (s_mode != M_SENSORS) return arrays_touch(ev, x, y);
    int n = sense_store_count();
    int shown = shown_of(n);                         /* the sensor whose views are up, -1: the cards */
    if (shown >= 0 && ev == TOUCH_HOLD) {            /* a hold: its next view, round again */
        s_open = shown;
        step_view(1);
        if (s_view != V_CONE) tracker_whose(n);
        draw();
        return true;
    }
    if (s_view != V_CONE) {
        if (ev == TOUCH_TAP) set_view(V_CONE);       /* a tap: its cone and readings again */
        else if (n >= 2 && (ev == TOUCH_SWIPE_LEFT || ev == TOUCH_SWIPE_RIGHT)) {
            s_open = ev == TOUCH_SWIPE_LEFT ? (s_open + 1) % n : (s_open + n - 1) % n;
            tracker_whose(n);
        } else return false;
        draw();
        return true;
    }
    if (n < 2) return ev == TOUCH_HOLD || ev == TOUCH_TAP;   /* the shell's swipes: up a level */
    if (s_open >= 0) {
        if (ev == TOUCH_SWIPE_LEFT) s_open = (s_open + 1) % n;
        else if (ev == TOUCH_SWIPE_RIGHT) s_open = (s_open + n - 1) % n;
        else if (ev == TOUCH_SWIPE_DOWN) {
            s_page = s_open / PER_PAGE;
            s_open = -1;
        } else return ev == TOUCH_HOLD || ev == TOUCH_TAP;
        draw();
        return true;
    }
    int pages = (n + PER_PAGE - 1) / PER_PAGE;
    if (ev == TOUCH_SWIPE_LEFT && s_page + 1 < pages) s_page++;
    else if (ev == TOUCH_SWIPE_RIGHT && s_page > 0) s_page--;
    else if (ev == TOUCH_TAP && y >= CARD_Y && y < CARD_Y + CARD_H) {
        int i = s_page * PER_PAGE + (x >= LCD_W / 2 ? 1 : 0);
        if (i >= n) return true;
        s_open = i;
    } else return ev == TOUCH_HOLD || ev == TOUCH_TAP;
    draw();
    return true;
}

static bool arrays_button(int btn, bool long_press)
{
    if (long_press) return false;
    const int na = ra_count();
    if (s_mode == M_EDIT) {                          /* the bottom one: its next page; the top one: back, unsaved */
        static e_item_t it[E_MAX];
        int pages = (ed_items(it) + PER_GRID - 1) / PER_GRID;
        if (btn == 1) s_epage = (s_epage + 1) % pages;
        else edit_cancel();
        draw();
        return true;
    }
    if (s_mode == M_MEMBERS) {                       /* as the grid: the bottom one picks, the top one opens */
        const ra_array_t *a = ra_at(s_arr);
        int n = a ? a->n : 0;
        if (!n) return false;
        if (btn == 1) {
            s_sel = s_sel < 0 ? 0 : (s_sel + 1) % n;
            s_mpage = s_sel / PER_GRID;
        } else if (s_sel < 0) s_sel = 0;
        else open_member(s_sel);
        draw();
        return true;
    }
    if (s_mode == M_ARRAY && s_alien && btn == 0) {  /* the tracker's top one: its sound off or on again, as a radar's */
        tracker_view_sound_toggle();
        return true;
    }
    if (s_mode == M_PICK) {
        if (btn == 1) s_sel = s_sel < 0 ? 0 : (s_sel + 1) % pick_slots();   /* the bottom one: the next button */
        else if (s_sel < 0) s_sel = 0;                                       /* the top one: where they are first, */
        else if (s_sel == pick_new()) edit_open(na);                         /* then opens it */
        else if (s_sel < na) {
            s_arr = s_sel;
            s_mode = M_ARRAY;
        } else {
            s_mode = M_SENSORS;
            s_open = -1;
            s_page = 0;
            set_view(V_CONE);
        }
    } else if (btn == 1) {
        if (na < 2) return false;
        s_arr = (s_arr + 1) % na;                                            /* the bottom one: the next array */
    } else {
        s_sel = s_arr;
        s_mode = M_PICK;                                                     /* the top one: the grid */
    }
    draw();
    return true;
}

static bool presence_button(int btn, bool long_press)
{
    if (ui_kb_active()) return true;                 /* the keyboard or the number pad has the screen */
    if (s_mode != M_SENSORS) return arrays_button(btn, long_press);
    int n = sense_store_count();
    int shown = shown_of(n);
    if (long_press) {                                /* held (its own while a sensor is up): the top one on through */
        if (shown < 0) return false;                 /* its views, the bottom one back */
        s_open = shown;
        step_view(btn == 0 ? 1 : -1);
        if (s_view != V_CONE) tracker_whose(n);
        draw();
        return true;
    }
    if (s_view == V_TRACKER && btn == 0) {           /* the top button: the tracker's sound off or on again */
        tracker_view_sound_toggle();
        return true;
    }
    if (s_view != V_CONE && btn == 1) {              /* the bottom one: the next radar's */
        if (n < 2) return false;
        s_open = (s_open + 1) % n;
        tracker_whose(n);
        draw();
        return true;
    }
    if (n < 2) return false;
    if (s_view != V_CONE) set_view(V_CONE);          /* the whole-screen cone's top one: back to the cards */
    int pages = (n + PER_PAGE - 1) / PER_PAGE;
    if (s_open >= 0) {
        if (btn == 1) s_open = (s_open + 1) % n;
        else {
            s_page = s_open / PER_PAGE;
            s_open = -1;
        }
    } else {
        if (btn == 1) s_page = (s_page + 1) % pages;
        else s_open = s_page * PER_PAGE;
    }
    draw();
    return true;
}

/* Back one level: a radar's other views to its cone and readings, an open radar to the cards (two or
 * more); the cards, or the one radar's cone, are PRESENCE's top, or with arrays the grid is (an array's
 * round view back to it). */
static bool presence_back(void)
{
    if (ui_kb_active()) {                            /* the keyboard or the number pad: as its CANCEL */
        ui_kb_cancel();
        return true;
    }
    if (s_mode == M_PICK) return false;              /* the grid: PRESENCE's top */
    if (s_mode == M_EDIT) edit_cancel();             /* made or changed here: back, unsaved */
    else if (s_mode == M_MEMBERS) s_mode = M_ARRAY;  /* its radars: the array */
    else if (s_mode == M_ARRAY) {                    /* an array: the grid */
        s_sel = s_arr;
        s_mode = M_PICK;
    }
    if (s_mode != M_SENSORS) {
        draw();
        return true;
    }
    if (s_mode == M_PICK) return false;
    int n = sense_store_count();
    if (n >= 1 && s_view != V_CONE) set_view(V_CONE);
    else if (s_fromArr) {                            /* one of an array's radars: its list again */
        s_fromArr = false;
        s_mode = M_MEMBERS;
    } else if (n >= 2 && s_open >= 0) {
        s_page = s_open / PER_PAGE;
        s_open = -1;
    } else if (pick_shown()) {                       /* the sensors' top, with arrays or radars to make one: the grid */
        s_sel = pick_sensors();
        s_mode = M_PICK;
    } else return false;
    draw();
    return true;
}

const App k_app_presence = { "PRESENCE", presence_enter, presence_exit, presence_tick, presence_touch, presence_button, false, false, presence_holds,
                             presence_back };
