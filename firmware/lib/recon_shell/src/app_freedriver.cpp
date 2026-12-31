/**
 * app_freedriver.cpp - FREEDRIVER: the open networks around, and which of them really reach the internet
 * (freedriver.h; the C5 checks them, one at a time, only while CHECK is on, and CHECK is off at every
 * start). Two views of the same networks: the LIST, here, and the MAP (freedriver_map.h), which the list's
 * header has at its right; LIST on the map comes back.
 *
 * The LIST, in pages above the bottom bar. The first has CHECK, and beside it what the check does now, live:
 *
 *     FREEDRIVER                        SETUP          MAP
 *     +---------+ +------------------------------------+
 *     |  CHECK  | |           CONNECTED TO             |
 *     |   ON    | |           HARBOR GUEST             |
 *     |         | | [ CONNECT ][ ADDRESS ]  INTERNET   |
 *     +---------+ +------------------------------------+
 *     (v) HARBOR MAIN
 *         INTERNET WORKS                         -43 DBM
 *     -----------------------------------------------------
 *     (!) LIBRARY
 *         SIGN-IN PAGE                         120 M AWAY
 *
 * The live part names the network being tried (CONNECTING TO, CONNECTED TO) with the three steps of a check
 * under it, each filled once it is done, the one under way lit (TRY 2 there: the second try to join); then
 * the result for 12 s, large, with the step it got to (DROVE PAST IT when the road left a check no time: no
 * answer of the network's, and it stays NOT CHECKED YET); between checks what is heard and how many have
 * internet; with CHECK off what CHECK does; and when the C5 is not free, whose it is. A tap on it opens the
 * network it names.
 *
 * Under it the two best networks, then four a page, swiped left and right (the bar's dots say which page;
 * right from the first is the MAP): those whose internet works first, then those with a sign-in page, then
 * the ones that go nowhere, the ones not checked yet last; within each, those heard now the strongest first,
 * then the nearest, then the newest (freedriver.h). The access points of one name near each other are one row.
 * A row is as DASH's lists have them, a faint rule between two and no outline (the theme's colour goes round
 * buttons): the map's mark (a tick, a !, a cross, a dot), its name whole, and under it what was found and its
 * signal while it is heard, else how far off it is, else how long ago. A tap opens its page: what was found
 * and when, how far the check got, why it failed, where a sign-in page is, its channel and signal, and CHECK
 * NOW, which checks that one at once, CHECK on or off (greyed while it is not heard, or the C5 is not free).
 * CHECK itself is only ever turned on by hand: its switch here, the app's, or `net on`. MAP on a network's
 * page puts the map on it.
 *
 * SETUP: MIN SIGNAL (in -dBm) and RETRY AFTER (in minutes), typed on the number pad, CHECK ALL AGAIN and
 * FORGET ALL. On a C5 whose scanner is from before FREEDRIVER the screen says it needs newer C5 firmware,
 * and CHECK is greyed.
 *
 * The hardware buttons work as in a menu: USR2 highlights the next button or row (the header's SETUP and MAP
 * first, on to the next page after the last), USR1 presses it (the first press shows where). Back (the bottom
 * button twice, a hold, or a swipe right on a network, SETUP or the map): a network to where it was opened
 * from, the list or the map; the map to the list, or to the network it was opened on; SETUP to the list; the
 * list out to the tiles.
 */
#include <Arduino.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "apps.h"
#include "netcheck_core.h"
#include "freedriver.h"
#include "freedriver_map.h"
#include "freedriver_words.h"
#include "shell.h"
#include "ui_bar.h"
#include "ui_kit.h"
#include "ui_pages.h"

/* CHECK, a network's page and SETUP: a grid, as a menu's (ui_menu.cpp) */
#define G_GAP 4
#define G_W   100
#define G_H   UI_TH                                       /* 61: down to the bottom bar */
#define G_X0  ((LCD_W - 3 * G_W - 2 * G_GAP) / 2)         /* 6 */
#define G_Y0  (UI_HDR_H + 3)
#define G_W2  (2 * G_W + G_GAP)                           /* 204: two wide (the live part, a network's page) */
#define S_W   ((LCD_W - 2 * G_X0 - G_GAP) / 2)            /* 152: SETUP's, two a row */
#define LIVE_X (G_X0 + G_W + G_GAP)                       /* 110 */

/* The steps of a check, under the live part's words and on a network's page */
#define STEP_W 61                                         /* CONNECT and ADDRESS: 54, and 3 to 4 a side ... */
#define STEP_W3 69                                        /* ... INTERNET: 62 */
#define STEP_H 14
#define STEP_X ((G_W2 - 2 * STEP_W - STEP_W3 - 2 * 2) / 2)   /* 4: from the block's side */

/* The networks: rows of two lines of size 2, a faint rule over each but a page's first */
#define ROW_H    30
#define ROW_X    UI_EDGE
#define ROW_W    (LCD_W - 2 * UI_EDGE)
#define ROW_TX   (UI_EDGE + 7)                            /* the mark's left side */
#define ROW_NX   (ROW_TX + 26)                            /* its text: a name's 32 characters end at 291 of 309 */
#define FIRST_Y  (G_Y0 + G_H + G_GAP)                     /* 86: the first page's, under CHECK */
#define LIST_Y   (G_Y0 + 3)                               /* 24: the other pages' */
#define FIRST_N  2        /* networks on the first page */
#define PAGE_N   4        /* ... and on each page after it */
#define SLOTS    4        /* the first page: CHECK, the live part, two networks; the others: four networks */
#define REDRAW_MS 250

/* The header's words */
#define HDR_X2   (UI_SAFE_X + 10 * 8 + 8)                 /* what follows FREEDRIVER */
#define MAP_X    (LCD_W - UI_SAFE_X - 22)                 /* the word's own width */
#define SETUP_X  (MAP_X - 72)
#define SETUP_HX (SETUP_X - 20)                           /* a tap from here on is SETUP's ... */
#define MAP_HX   (MAP_X - 18)                             /* ... and from here MAP's */
#define HDR_HIT  (G_Y0 + 5)                               /* ... down to here: a little over the live part's top */

enum { V_LIST, V_NET, V_MAP, V_SETUP };

static bool s_open;
static uint8_t s_view;                 /* V_*: the list, a network's page (s_detB), the map or SETUP */
static bool s_overMap;                 /* the page was opened on the map: back to it, as it was */
static bool s_mapOn;                   /* the map was opened from a network's page (s_mapB): back to that */
static int s_page;
#define SEL_SETUP 8
#define SEL_MAP   9
#define SEL_CHECK 5
static int s_sel = -1;                 /* the slot the hardware buttons picked, SEL_* the header's or CHECK NOW, -1 none */
static uint8_t s_detB[6], s_mapB[6];
static uint32_t s_drawn[SLOTS];        /* what each slot shows (a hash), to draw only a change */
static uint32_t s_hdr;
static int s_dots = -1;
static uint32_t s_tickMs;

/* ------------------------------------------------------------ helpers */
static uint32_t fnv(uint32_t h, const void *p, size_t n)
{
    const uint8_t *b = (const uint8_t *)p;
    for (size_t i = 0; i < n; ++i) h = (h ^ b[i]) * 16777619u;
    return h;
}
static uint32_t fnvs(uint32_t h, const char *s) { return fnv(h, s, strlen(s) + 1); }
#define FNV0 2166136261u

static int pages(void)
{
    int n = freedriver_count();
    return n <= FIRST_N ? 1 : 1 + (n - FIRST_N + PAGE_N - 1) / PAGE_N;
}

/* What slot k of this page holds: a network (>= 0), or one of these. */
enum { W_NONE = -100, W_CHECK = -1, W_LIVE = -2 };
static int slot_what(int k)
{
    if (k < 0 || k >= SLOTS) return W_NONE;
    if (!s_page && k < 2) return k ? W_LIVE : W_CHECK;
    const int i = s_page ? FIRST_N + (s_page - 1) * PAGE_N + k : k - 2;
    return i < freedriver_count() ? i : W_NONE;
}

static void slot_rect(int k, int *x, int *y, int *w, int *h)
{
    if (!s_page && k < 2) {
        *x = k ? LIVE_X : G_X0;
        *y = G_Y0;
        *w = k ? G_W2 : G_W;
        *h = G_H;
        return;
    }
    *x = ROW_X;
    *y = s_page ? LIST_Y + k * ROW_H : FIRST_Y + (k - 2) * ROW_H;
    *w = ROW_W;
    *h = ROW_H;
}

/* The nearest of this page's slots: the gaps and the panel's curved edges take taps too, as a menu's. */
static int slot_hit(int x, int y)
{
    if (!s_page && y < FIRST_Y - G_GAP / 2) return x < LIVE_X - G_GAP / 2 ? 0 : 1;
    const int y0 = s_page ? LIST_Y : FIRST_Y, n = s_page ? PAGE_N : FIRST_N;
    int k = y < y0 ? 0 : (y - y0) / ROW_H;
    if (k >= n) k = n - 1;
    return s_page ? k : 2 + k;
}

static const freedriver_row_t *detail_row(void) { return freedriver_by(s_detB); }

#define TB_MAX 10
/* t in lines of w px at size s, broken at a space or after : . - / _ where a line has one, else (a word
 * longer than a line) where the line ends; hard: always where it ends. How many lines, 0 when it needs
 * more than max. */
static int lay(const char *t, int s, int w, char lines[][UI_WRAP_LEN], int max, bool hard)
{
    int per = (w + s) / (4 * s), n = 0;           /* 4 px a character at size 1 */
    if (per > UI_WRAP_LEN - 1) per = UI_WRAP_LEN - 1;
    if (per < 1) return 0;
    for (;;) {
        while (*t == ' ') ++t;
        if (!*t) return n;
        if (n >= max) return 0;
        int k = (int)strlen(t);
        if (k > per) {
            k = per;
            for (int i = per; i > 0 && !hard; --i)
                if (t[i] == ' ' || strchr(":.-/_", t[i - 1])) {
                    k = i;
                    break;
                }
        }
        memcpy(lines[n], t, (size_t)k);
        lines[n++][k] = 0;
        t += k;
    }
}

/* Lines of text in a box, centred, whole at the largest size up to smax that takes them: wrapped as
 * ui_text_box does, down to size 2; else with a long word broken where its line ends, then with every
 * line full, again from smax to 2 (a long name still reads); else at size 1. Nothing is cut. */
static void text_box(ui_canvas_t *c, int x, int y, int w, int h, const char *const *src, int nsrc, int smax,
                     uint16_t col)
{
    char lines[TB_MAX][UI_WRAP_LEN];
    for (int pass = 0; pass < 6; ++pass) {
        int how = pass % 3, hi = pass < 3 ? smax : 1, lo = pass < 3 ? 2 : 1;
        for (int s = hi; s >= lo; --s) {
            int max = (h + 2 * s) / (7 * s), n = 0;
            if (max > TB_MAX) max = TB_MAX;
            bool ok = true;
            for (int i = 0; i < nsrc && ok; ++i) {
                if (!src[i] || !src[i][0]) continue;
                int k = how ? lay(src[i], s, w, &lines[n], max - n, how == 2)
                            : ui_wrap(src[i], s, w, &lines[n], max - n);
                if (!k) ok = false;
                n += k;
            }
            if (!ok || !n) continue;
            int th = n * 7 * s - 2 * s, ty = y + (h - th) / 2;
            for (int i = 0; i < n; ++i) uc_text_c(c, x, w, ty + i * 7 * s, lines[i], s, col);
            return;
        }
    }
}

static void caps(char *t)
{
    for (; *t; ++t)
        if (*t >= 'a' && *t <= 'z') *t = (char)(*t - 'a' + 'A');
}

/* A network's mark, as its pin on the map: a tick, a !, a cross, or a dot. */
static void mark_draw(ui_canvas_t *c, int cx, int cy, const freedriver_row_t *r, uint16_t bg)
{
    const uint16_t col = fd_word_col(r);
    const int g = nc_group(r->res, r->iw);
    if (g > 4) {
        uc_ring(c, cx, cy, 4, -1, col);
        return;
    }
    uc_ring(c, cx, cy, 9, -1, col);
    if (g) uc_ring(c, cx, cy, 7, -1, bg);
    const uint16_t ink = g ? col : C_BLACK;
    fd_glyph(!g ? k_fd_tick : g == 1 ? k_fd_bang : k_fd_cross, cx, cy,
             [c, ink](int x, int y, int w, int h) { uc_fill(c, x, y, w, h, ink); });
}

/* ------------------------------------------------------------ the steps of a check */
enum { STEP_NOT, STEP_NOW, STEP_YES, STEP_NO, STEP_ASK };
typedef struct {
    uint8_t s[3];         /* CONNECT, ADDRESS, INTERNET: STEP_* */
    uint8_t tries;        /* CONNECT under way: which try */
    bool on;              /* there is anything to show */
} steps_t;

/* How far a check of r is, or got: from what the C5 does now when it is on r, else from its result, res; cut: that
 * was one cut short, which got as far as l->got and failed at nothing. */
static steps_t steps_of(const freedriver_row_t *r, const freedriver_live_t *l, int res, bool cut)
{
    steps_t t;
    memset(&t, 0, sizeof t);
    int at = -1;                                  /* the step under way, or the one it got to */
    uint8_t how = STEP_NOW;
    if (l->r && l->at >= FDL_JOIN && l->at <= FDL_WEB && (l->r == r || freedriver_checking_net(r))) {
        at = l->at - FDL_JOIN;
        t.tries = l->tries;
    } else if (cut) {
        at = l->got, how = STEP_NOT;
    } else {
        switch (res) {
        case NC_INET: at = 2, how = STEP_YES; break;
        case NC_PORTAL: at = 2, how = STEP_ASK; break;
        case NC_NOUPLINK: at = 2, how = STEP_NO; break;
        case NC_NODHCP: at = 1, how = STEP_NO; break;
        case NC_NOJOIN: at = 0, how = STEP_NO; break;
        }
    }
    t.on = at >= 0;
    for (int i = 0; i < at; ++i) t.s[i] = STEP_YES;
    if (t.on) t.s[at] = how;
    return t;
}

/* Done: filled in the theme's colour; under way: lit; a sign-in page: filled in its other colour; the one it
 * failed at: red; not reached: faint. */
static void steps_draw(ui_canvas_t *c, int x, int y, const steps_t *t)
{
    static const char *const k[3] = { "CONNECT", "ADDRESS", "INTERNET" };
    static const int r[4] = { 3, 3, 3, 3 };
    for (int i = 0; i < 3; ++i) {
        const int w = i < 2 ? STEP_W : STEP_W3;
        char say[12];
        snprintf(say, sizeof say, "%s", t->s[i] == STEP_ASK ? "SIGN-IN" : k[i]);
        if (!i && t->s[0] == STEP_NOW && t->tries > 1) snprintf(say, sizeof say, "TRY %u", (unsigned)t->tries);
        uint16_t bg = 0, ink = t->s[i] == STEP_NO ? C_RED : C_DIM;
        if (t->s[i] == STEP_YES) bg = C_ACCENT, ink = C_BLACK;
        else if (t->s[i] == STEP_ASK) bg = C_TITLE, ink = C_BLACK;
        else if (t->s[i] == STEP_NOW) bg = C_DARK, ink = C_WHITE;
        if (bg) {
            uc_fill(c, x, y, w, STEP_H, bg);
            uc_round(c, x, y, w, STEP_H, r, 0, bg, bg, ui_block_bg(UI_NORMAL));
        }
        uc_text_c(c, x, w, y + (STEP_H - 10) / 2, say, 2, ink);
        x += w + 2;
    }
}

/* ------------------------------------------------------------ the live part */
typedef struct {
    char big[20];         /* the line at the top, size 3 when it fits */
    uint16_t col;
    char name[33];        /* the network's */
    steps_t t;
    char l[4][32];        /* else up to four lines */
    int n;
} live_t;

/* The networks heard now, by the rows below (the C5's own count is of the last few seconds: one far off would come
 * and go in it); *weak: CHECK passes every one of them by, under MIN SIGNAL and not checked before. */
static int heard_now(bool *weak)
{
    int n = 0;
    bool w = true;
    for (int i = 0; i < freedriver_count(); ++i) {
        const freedriver_net_t *t = freedriver_net(i);
        if (!t || !t->heard) continue;
        ++n;
        if (t->r->res != NC_NONE || t->rssi >= freedriver_min_rssi()) w = false;
    }
    *weak = n && w;
    if (!freedriver_count()) n = freedriver_open_heard();   /* (their names are on the way) */
    return n > 99 ? 99 : n;
}

static void live_text(live_t *v)
{
    memset(v, 0, sizeof *v);
    v->col = C_WHITE;
    auto line = [v](const char *t) { snprintf(v->l[v->n++], sizeof v->l[0], "%s", t); };
    freedriver_live_t l;
    freedriver_live(&l);
    int done, inet;
    freedriver_tally(&done, &inet);
    char t[32];
    switch (l.at) {
    case FDL_JOIN: strlcpy(v->big, "CONNECTING TO", sizeof v->big); break;
    case FDL_ADDR: case FDL_WEB: strlcpy(v->big, "CONNECTED TO", sizeof v->big); break;
    case FDL_DONE:
        strlcpy(v->big, l.cut ? fd_cut(l.r->why) : fd_result(l.res), sizeof v->big);
        v->col = l.res == NC_INET ? C_ACCENT : l.res == NC_PORTAL ? C_TITLE : C_WHITE;
        break;
    case FDL_LOOK:
        strlcpy(v->big, l.r ? "NEXT" : "LOOKING", sizeof v->big);
        if (l.r) break;
        {
            bool weak;
            const int n = heard_now(&weak);
            if (weak) snprintf(t, sizeof t, "%d OPEN, TOO WEAK TO TRY", n);
            else if (n) snprintf(t, sizeof t, "%d OPEN HEARD NOW", n);
            else snprintf(t, sizeof t, "NO OPEN NETWORK HERE %s", freedriver_count() ? "NOW" : "YET");
            line(t);
            if (done) {
                snprintf(t, sizeof t, "%d OF %d HAVE INTERNET", inet, done);
                line(t);
            } else if (weak) {                    /* CHECK NOW takes one whatever its signal */
                line(n == 1 ? "TAP IT, THEN CHECK NOW" : "TAP ONE, THEN CHECK NOW");
            }
        }
        break;
    case FDL_PAUSED: case FDL_NOC5:               /* whose it is (24 characters a line, two of them) */
        strlcpy(v->big, !l.who && l.at == FDL_NOC5 ? "C5 NOT READY" : freedriver_on() ? "PAUSED" : "C5 BUSY", sizeof v->big);
        if (l.who == FDW_TALK_APP) snprintf(t, sizeof t, "THE PHONE'S TALK HAS IT");
        else if (l.who) snprintf(t, sizeof t, "%s HAS THE C5", freedriver_who_name(l.who));
        else snprintf(t, sizeof t, "%s", l.at == FDL_NOC5 ? "ITS SCANNER IS NOT UP" : "A MODE IS USING THE C5");
        line(t);
        if (l.who && freedriver_on()) line("GOES ON WHEN IT IS DONE");
        break;
    case FDL_SILENT:
        strlcpy(v->big, "C5 SILENT", sizeof v->big);
        line("IT DOES NOT ANSWER");
        break;
    case FDL_OLD:
        strlcpy(v->big, "UPDATE THE C5", sizeof v->big);
        line("IT HAS NO FREEDRIVER:");
        line("UPDATE IT IN THE APP");
        break;
    case FDL_FAULT:
        strlcpy(v->big, "C5 FAULT", sizeof v->big);
        v->col = C_RED;
        line(l.fault && l.fault[0] ? l.fault : "ITS WI-FI FAILED");
        caps(v->l[0]);
        line(freedriver_on() ? "TRIES AGAIN IN A MINUTE" : "PRESS CHECK NOW AGAIN");
        break;
    default:                                      /* CHECK off */
        if (done) {
            strlcpy(v->big, "CHECK IS OFF", sizeof v->big);
            snprintf(t, sizeof t, "%d OF %d HAVE INTERNET", inet, done);
            line(t);
            break;
        }
        line("TURN CHECK ON: IT TRIES");
        line("EACH OPEN NETWORK AND");
        line("SAYS IF ITS INTERNET");
        line("REALLY WORKS");
        break;
    }
    if (!l.r) return;
    strlcpy(v->name, fd_name(l.r), sizeof v->name);
    v->t = steps_of(l.r, &l, l.res, l.cut);
}

static void live_draw(bool sel)
{
    ui_canvas_t *c = ui_screen();
    const int x = LIVE_X, y = G_Y0, w = G_W2 - 8;
    live_t v;
    live_text(&v);
    ui_block(c, x, y, G_W2, G_H, UI_NORMAL);      /* a read-out: a faint frame (the theme's colour goes round buttons) */
    if (sel) ui_button_block(c, x, y, G_W2, G_H, UI_SEL);
    /* its name whole: size 3 on one line, else size 2 on one, else size 2 on two (32 characters), the words
     * over those at size 2 too */
    const int s = v.name[0] ? ui_fit(v.name, w, 3) : 3;
    if (v.big[0]) uc_text_c(c, x, G_W2, s > 1 ? y + 5 : y + 4, v.big, s > 1 ? ui_fit(v.big, w, 3) : 2, v.col);
    if (!v.name[0]) {
        const int y0 = v.big[0] ? y + 27 : y + 4;
        for (int i = 0; i < v.n; ++i) uc_text_c(c, x, G_W2, y0 + i * 14, v.l[i], 2, C_WHITE);
        return;
    }
    if (s > 1) uc_text_c(c, x, G_W2, s == 3 ? y + 24 : y + 27, v.name, s, C_WHITE);
    else {
        char l[2][UI_WRAP_LEN];
        int n = lay(v.name, 2, w, l, 2, false);
        if (!n) n = lay(v.name, 2, w, l, 2, true);
        for (int i = 0; i < n; ++i) uc_text_c(c, x, G_W2, y + 17 + i * 13, l[i], 2, C_WHITE);
    }
    if (v.t.on) steps_draw(c, x + STEP_X, y + G_H - STEP_H - 3, &v.t);
}

/* ------------------------------------------------------------ the list */
/* No network yet: why, where the first page's rows go, when the live part does not say it. */
static bool hint_up(void) { return !s_page && !freedriver_count(); }
static const char *hint(void)
{
    freedriver_live_t l;
    freedriver_live(&l);
    if (freedriver_open_heard() > 0) return "THEIR NAMES ARE COMING";
    return l.at == FDL_OFF ? "NO OPEN NETWORK HEARD YET" : "";
}

static uint32_t slot_sig(int k)
{
    const int what = slot_what(k);
    uint32_t h = fnv(FNV0, &what, sizeof what);
    const bool sel = k == s_sel;
    h = fnvs(fnv(h, &sel, sizeof sel), k == 2 && hint_up() ? hint() : "");
    if (what == W_CHECK) {
        const bool on = freedriver_on(), old = freedriver_old();
        h = fnv(fnv(h, &on, sizeof on), &old, sizeof old);
    } else if (what == W_LIVE) {
        live_t v;
        live_text(&v);
        h = fnv(h, &v, sizeof v);
    } else if (what >= 0) {
        const freedriver_net_t *w = freedriver_net(what);
        if (!w) return h;
        char num[20];
        fd_num(w->r, w->heard, w->rssi, num, sizeof num);
        h = fnv(h, w->r->b, 6);
        h = fnvs(h, w->r->ssid);
        h = fnvs(h, fd_word(w->r, w->heard, w->rssi));
        h = fnvs(h, num);
        h = fnv(h, &w->r->res, 1);
    }
    return h | 1u;
}

/* A network's row: its mark, its name, under it what was found and its signal, its distance or its age. */
static void net_row(ui_canvas_t *c, int y, const freedriver_net_t *w, bool ruled, bool sel)
{
    if (ruled) uc_fill(c, ROW_TX, y, LCD_W - 2 * ROW_TX, 1, C_DARK);
    if (sel) ui_button_block(c, ROW_X, y + 1, ROW_W, ROW_H - 1, UI_SEL);   /* what USR1 opens */
    char num[20];
    fd_num(w->r, w->heard, w->rssi, num, sizeof num);
    mark_draw(c, ROW_TX + 9, y + ROW_H / 2 + 1, w->r, sel ? ui_block_bg(UI_SEL) : C_BLACK);
    uc_text(c, ROW_NX, y + 4, fd_name(w->r), 2, C_WHITE);         /* (clear of the rules and of the pick's frame alike) */
    uc_text(c, ROW_NX, y + 17, fd_word(w->r, w->heard, w->rssi), 2, fd_word_col(w->r));
    uc_text_r(c, LCD_W - ROW_TX, y + 17, num, 2, C_WHITE);
}

static void slot_draw(int k)
{
    ui_canvas_t *c = ui_screen();
    int x, y, w, h;
    slot_rect(k, &x, &y, &w, &h);
    const int what = slot_what(k);
    uc_fill(c, x, y, w, h, C_BLACK);
    const bool sel = k == s_sel;
    if (what == W_NONE) {
        if (k == 2 && hint_up()) uc_text_c(c, 0, LCD_W, FIRST_Y + ROW_H - 10, hint(), 2, C_DIM);
    } else if (what == W_CHECK) {                 /* a switch, as a menu's: lit while on, greyed on an older C5 */
        const bool on = freedriver_on(), old = freedriver_old();
        ui_button(c, x, y, G_W, G_H, sel ? UI_SEL : old ? UI_OFF : on ? UI_LIVE : UI_NORMAL, "CHECK", old ? C_DIM : C_TITLE,
                  on ? "ON" : "OFF", on ? C_ACCENT : C_DIM);
    } else if (what == W_LIVE) {
        live_draw(sel);
    } else if (const freedriver_net_t *n = freedriver_net(what)) {
        net_row(c, y, n, k != (s_page ? 0 : 2), sel);
    }
}

/* ------------------------------------------------------------ the header */
/* FREEDRIVER, and beside it what the check does now where the live part does not say it; at the right SETUP
 * and MAP on the list, MAP on a network's page, LIST on SETUP (a tap near each). */
static const char *hdr_state(uint16_t *col)
{
    bool busy;
    const char *st = freedriver_state(col, &busy);
    return s_view == V_NET || (s_view == V_LIST && s_page) ? st : "";
}

static uint32_t header_sig(void)
{
    uint16_t col;
    const char *st = hdr_state(&col);
    const int sel = s_sel >= SEL_SETUP ? s_sel : 0;
    return fnvs(fnv(fnv(fnv(FNV0, &col, sizeof col), &sel, sizeof sel), &s_view, sizeof s_view), st) | 1u;
}

static void header_draw(bool push)
{
    ui_canvas_t *c = ui_screen();
    uint16_t col;
    const char *st = hdr_state(&col);
    uc_fill(c, 0, 0, LCD_W, UI_HDR_H, C_BLACK);
    uc_text(c, UI_SAFE_X, 4, "FREEDRIVER", 2, C_CYAN);   /* where a menu's name goes */
    auto tab = [c](int x, const char *t, bool sel) {
        if (sel) ui_button_block(c, x - 5, 0, shell_text_w(t, 2) + 10, UI_HDR_H, UI_SEL);
        uc_text(c, x, 4, t, 2, C_CYAN);
    };
    if (s_view == V_SETUP) {
        uc_text(c, HDR_X2, 4, "SETUP", 2, C_TITLE);
        tab(LCD_W - UI_SAFE_X - shell_text_w("LIST", 2), "LIST", s_sel == SEL_MAP);
    } else {
        uc_text(c, HDR_X2, 4, st, 2, col);
        if (s_view == V_LIST) tab(SETUP_X, "SETUP", s_sel == SEL_SETUP);
        tab(MAP_X, "MAP", s_sel == SEL_MAP);
    }
    s_hdr = header_sig();
    if (push) ui_push(0, 0, LCD_W, UI_HDR_H);
}

/* ------------------------------------------------------------ a network's page */
/*     NAME (two wide)              RESULT, WHEN
 *     HOW FAR IT GOT               CHECK NOW
 *     WHAT IS KNOWN (two wide)                   */
#define DL_N   6
#define DL_LEN 96
typedef struct {
    const char *word;
    uint16_t col;
    char when[20];
    steps_t t;
    char l[DL_N][DL_LEN];
    int n;
    const char *btn, *val;                        /* CHECK NOW: its label and what is under it */
    uint8_t state;                                /* ... UI_* */
} detail_t;

static void detail_line(detail_t *d, const char *fmt, ...)
{
    if (d->n >= DL_N) return;
    va_list a;
    va_start(a, fmt);
    vsnprintf(d->l[d->n++], DL_LEN, fmt, a);
    va_end(a);
}

/* What a network's page says, the most telling first, made once for its drawing and its hash alike. */
static void detail_text(const freedriver_row_t *r, detail_t *d)
{
    memset(d, 0, sizeof *d);
    const bool heard = freedriver_heard(r), now = freedriver_checking_net(r);
    freedriver_live_t l;
    freedriver_live(&l);
    d->word = fd_word(r, heard, r->rssi);
    d->col = fd_word_col(r);
    d->t = steps_of(r, &l, r->res, false);
    if (!now && r->checkMs) fd_ago(r->checkMs, d->when, sizeof d->when);
    else if (!now && heard) snprintf(d->when, sizeof d->when, "HEARD NOW");
    const bool since = r->last != NC_NONE;        /* a try since then did not get onto it: why is that one's */
    if (since) detail_line(d, "LAST TRY: %s", r->why[0] ? r->why : fd_result(r->last));
    if (r->host[0]) detail_line(d, "SIGN IN AT %s", r->host);
    else if (!since && r->why[0] && r->res == NC_NOJOIN && r->tries > 1)
        detail_line(d, "WHY: %s, %u TRIES", r->why, (unsigned)r->tries);
    else if (!since && r->why[0]) detail_line(d, "WHY: %s", r->why);
    if (!r->checkMs && nc_iw_says(r->iw) == NC_PORTAL) detail_line(d, "IT SAYS: SIGN IN FIRST");
    else if (!r->checkMs && nc_iw_says(r->iw) == NC_NOUPLINK) detail_line(d, "INTERNET NOT PROMISED");
    detail_line(d, "CHANNEL %u, %d DBM%s", (unsigned)r->ch, (int)r->rssi, heard ? "" : " LAST");
    if (!r->checkMs && !heard) {
        char t[16];
        fd_ago(r->seenMs, t, sizeof t);
        detail_line(d, "LAST HEARD %s", t);
    }
    bool here;
    const float dm = freedriver_dist(r, &here);
    if (dm >= 0 && !here) {
        char m[16];
        fd_dist_text(dm, m, sizeof m);
        detail_line(d, "%s AWAY", m);
    } else if (!r->fix) {
        detail_line(d, "NO GPS FIX: NOT ON MAP");     /* when it was heard (it gets a place with the next) */
    }
    if (r->checkMs && r->took) detail_line(d, "THE CHECK TOOK %.1f S", r->took / 1000.0f);
    for (int i = 0; i < d->n; ++i) caps(d->l[i]);   /* (our words and a host: a name, whose case counts, is above) */
    /* CHECK NOW, or why not */
    uint16_t col;
    bool busy;
    d->btn = "CHECK NOW";
    d->val = "";
    d->state = UI_NORMAL;
    if (now) d->val = freedriver_state(&col, &busy), d->state = UI_LIVE;
    else if (freedriver_asked(r->b)) d->val = "NEXT", d->state = UI_LIVE;
    else if (freedriver_unready()[0]) d->val = freedriver_unready(), d->state = UI_OFF;
    else if (!freedriver_hear(r)) d->val = "NOT HEARD", d->state = UI_OFF;
    else d->val = freedriver_missed(r->b);        /* a press that came to nothing: why, and it can be pressed again */
}

static uint32_t detail_sig(void)
{
    const freedriver_row_t *r = detail_row();
    if (!r) return FNV0;
    detail_t d;
    detail_text(r, &d);
    uint32_t h = fnvs(FNV0, r->ssid);
    h = fnvs(fnvs(fnvs(h, d.word), d.btn), d.val);
    h = fnvs(fnv(fnv(fnv(h, &d.col, sizeof d.col), &d.t, sizeof d.t), &d.state, 1), d.when);
    for (int i = 0; i < d.n; ++i) h = fnvs(h, d.l[i]);
    h = fnv(h, &s_sel, sizeof s_sel);
    return h | 1u;
}

static void detail_draw(void)
{
    ui_canvas_t *c = ui_screen();
    const freedriver_row_t *r = detail_row();
    uc_fill(c, 0, UI_HDR_H, LCD_W, UI_BAR_Y - UI_HDR_H, C_BLACK);
    if (!r) return;
    const int x1 = G_X0, x3 = G_X0 + 2 * (G_W + G_GAP), y1 = G_Y0, y2 = G_Y0 + G_H + G_GAP;
    /* What is known of it in read-outs' faint frames: the theme's colour goes round its one button alone.
     * Its name, large: */
    ui_block(c, x1, y1, G_W2, G_H, UI_NORMAL);
    const char *name = fd_name(r);
    text_box(c, x1 + 4, y1 + 3, G_W2 - 8, G_H - 6, &name, 1, 3, C_WHITE);
    detail_t d;
    detail_text(r, &d);
    /* what was found, when */
    ui_block(c, x3, y1, G_W, G_H, UI_NORMAL);
    text_box(c, x3 + 4, y1 + 5, G_W - 8, 34, &d.word, 1, 2, d.col);
    uc_text_c(c, x3, G_W, y1 + G_H - 16, d.when, 2, C_WHITE);
    /* how far the check got, then what is known of it: as many of its lines as fit at size 2, whole (the app
     * has them all) */
    ui_block(c, x1, y2, G_W2, G_H, UI_NORMAL);
    const int top = d.t.on ? STEP_H + 4 : 0, h = G_H - 6 - top;
    if (d.t.on) steps_draw(c, x1 + STEP_X, y2 + 4, &d.t);
    const char *src[DL_N];
    int ns = 0, room = (h + 4) / 14;
    for (int i = 0; i < d.n; ++i) {
        char l[TB_MAX][UI_WRAP_LEN];
        const int k = lay(d.l[i], 2, G_W2 - 8, l, room, false);
        if (!k) continue;
        src[ns++] = d.l[i];
        room -= k;
    }
    text_box(c, x1 + 4, y2 + 3 + top, G_W2 - 8, h, src, ns, 2, C_WHITE);
    ui_button(c, x3, y2, G_W, G_H, s_sel == SEL_CHECK ? UI_SEL : d.state, d.btn, d.state == UI_OFF ? C_DIM : C_TITLE, d.val,
              d.state == UI_OFF ? C_DIM : C_ACCENT);
}

/* ------------------------------------------------------------ SETUP */
enum { SU_RSSI, SU_RETRY, SU_AGAIN, SU_FORGET, SU_N };

static uint32_t setup_sig(void)
{
    const int v[5] = { freedriver_min_rssi(), freedriver_retry_min(), freedriver_on(), s_sel, freedriver_at(0) != nullptr };
    return fnv(FNV0, v, sizeof v) | 1u;
}

static void setup_draw(void)
{
    ui_canvas_t *c = ui_screen();
    uc_fill(c, 0, UI_HDR_H, LCD_W, UI_BAR_Y - UI_HDR_H, C_BLACK);
    for (int k = 0; k < SU_N; ++k) {
        const int x = G_X0 + (k & 1) * (S_W + G_GAP), y = G_Y0 + (k >> 1) * (G_H + G_GAP);
        char v[20] = "";
        const char *t = "FORGET ALL";
        bool off = false;
        if (k == SU_RSSI) {
            t = "MIN SIGNAL";
            snprintf(v, sizeof v, "%d DBM", freedriver_min_rssi());
        } else if (k == SU_RETRY) {
            t = "RETRY AFTER";
            const int m = freedriver_retry_min();
            if (m >= 60 && m % 60 == 0) snprintf(v, sizeof v, "%d H", m / 60);
            else snprintf(v, sizeof v, "%d MIN", m);
        } else if (k == SU_AGAIN) {
            t = "CHECK ALL AGAIN";
            off = !freedriver_on();               /* (turning CHECK on does just that) */
            if (off) snprintf(v, sizeof v, "CHECK IS OFF");
        } else {
            off = !freedriver_at(0);
        }
        ui_button(c, x, y, S_W, G_H, k == s_sel ? UI_SEL : off ? UI_OFF : UI_NORMAL, t, off ? C_DIM : C_TITLE, v,
                  off ? C_DIM : C_WHITE);
    }
}

/* ------------------------------------------------------------ the whole screen */
static void show_list(void);

static void draw_all(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    if (s_page >= pages()) s_page = pages() - 1;
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    header_draw(false);
    s_dots = -1;
    if (s_view == V_NET) {
        detail_draw();
        s_drawn[0] = detail_sig();
    } else if (s_view == V_SETUP) {
        setup_draw();
        s_drawn[0] = setup_sig();
    } else {
        for (int k = 0; k < SLOTS; ++k) {
            slot_draw(k);
            s_drawn[k] = slot_sig(k);
        }
        s_dots = pages();
        ui_bar_dots(s_dots, s_page);
    }
    ui_push_all();
}

/* Only what changed: the header, each slot on its own (a network's page and SETUP whole). (The map draws
 * itself.) */
static void refresh(void)
{
    if (!s_open || s_view == V_MAP || !ui_screen()->px || ui_kb_active()) return;
    if (s_view == V_LIST && pages() != s_dots) {         /* a page more or fewer: the dots, and the page if it went */
        draw_all();
        return;
    }
    if (header_sig() != s_hdr) header_draw(true);
    if (s_view != V_LIST) {
        if (s_view == V_NET && !detail_row()) {          /* forgotten (`net forget`): back to the list */
            show_list();
            return;
        }
        const uint32_t s = s_view == V_NET ? detail_sig() : setup_sig();
        if (s == s_drawn[0]) return;
        s_drawn[0] = s;
        if (s_view == V_NET) detail_draw();
        else setup_draw();
        ui_push(0, UI_HDR_H, LCD_W, UI_BAR_Y - UI_HDR_H);
        return;
    }
    for (int k = 0; k < SLOTS; ++k) {
        const uint32_t s = slot_sig(k);
        if (s == s_drawn[k]) continue;
        s_drawn[k] = s;
        slot_draw(k);
        int x, y, w, h;
        slot_rect(k, &x, &y, &w, &h);
        ui_push(x, y, w, h);
    }
}

/* ------------------------------------------------------------ input */
static void rssi_done(const char *t, bool ok)
{
    if (ok && t && t[0]) {
        int v = atoi(t);
        if (v > 0) freedriver_set_min_rssi(-(v < 40 ? 40 : v > 95 ? 95 : v));
    }
    draw_all();
}

static void retry_done(const char *t, bool ok)
{
    if (ok && t && t[0]) {
        int v = atoi(t);
        if (v > 0) freedriver_set_retry_min(v > 1440 ? 1440 : v);
    }
    draw_all();
}

/* The views: the list, a network's page (over the map when it was opened there), the map, SETUP. */
static void show_list(void)
{
    freedriver_map_close();
    s_view = V_LIST;
    s_overMap = s_mapOn = false;
    s_sel = -1;
    draw_all();
}

static void open_setup(void)
{
    s_view = V_SETUP;
    s_sel = -1;
    draw_all();
}

static void open_net(const uint8_t *b)
{
    s_overMap = s_view == V_MAP;
    if (s_overMap) freedriver_map_under();
    if (b != s_detB) memcpy(s_detB, b, 6);
    s_view = V_NET;
    s_sel = -1;
    draw_all();
}

/* From the list: every network. From a network's page: on that one, or (the page was opened on the map)
 * the map as it was. */
static void open_map(void)
{
    const bool page = s_view == V_NET;
    s_view = V_MAP;
    s_sel = -1;
    if (s_overMap) {
        s_overMap = false;
        freedriver_map_show();
        return;
    }
    s_mapOn = page;
    if (page) memcpy(s_mapB, s_detB, 6);
    freedriver_map_open(page ? s_mapB : nullptr);
}

/* One level back from a network's page, SETUP or the map. */
static void level_back(void)
{
    if (s_view == V_NET && s_overMap) open_map();
    else if (s_view == V_MAP && s_mapOn) {
        freedriver_map_close();
        s_mapOn = false;
        s_view = V_NET;                           /* (not over a map: its back is the list) */
        memcpy(s_detB, s_mapB, 6);
        s_sel = -1;
        draw_all();
    } else {
        show_list();
    }
}

static void map_did(int what)
{
    if (what == FDM_LIST || what == FDM_BACK) shell_beep(900, 20);
    if (what == FDM_LIST) show_list();
    else if (what == FDM_BACK) level_back();
    else if (what == FDM_NET) open_net(freedriver_map_net());
}

static const freedriver_row_t *live_net(void)     /* the one the live part names */
{
    freedriver_live_t l;
    freedriver_live(&l);
    return l.r;
}

static void press_slot(int k)
{
    const int what = slot_what(k);
    if (what == W_CHECK) {
        if (freedriver_old()) shell_toast("UPDATE THE C5: ITS SCANNER HAS NO FREEDRIVER", C_CYAN, 2500);
        else freedriver_set(!freedriver_on());
        refresh();
    } else if (what == W_LIVE) {
        if (const freedriver_row_t *r = live_net()) open_net(r->b);
    } else if (what >= 0) {
        if (const freedriver_net_t *n = freedriver_net(what)) open_net(n->r->b);
    }
}

static void press_setup(int k)
{
    char init[8];
    if (k == SU_RSSI) {
        snprintf(init, sizeof init, "%d", -freedriver_min_rssi());
        ui_numpad_open("MIN SIGNAL -DBM 40-95", init, 2, rssi_done);
    } else if (k == SU_RETRY) {
        snprintf(init, sizeof init, "%d", freedriver_retry_min());
        ui_numpad_open("RETRY AFTER MIN 1-1440", init, 4, retry_done);
    } else if (k == SU_AGAIN && freedriver_on()) {
        freedriver_again_all();
        shell_toast("EACH ONE IS CHECKED AGAIN", C_CYAN, 2000);
    } else if (k == SU_FORGET && freedriver_at(0)) {
        freedriver_forget();
        shell_toast("THE LIST IS EMPTY", C_CYAN, 2000);
        refresh();
    }
}

/* CHECK NOW: that one, at once; or, with that access point not heard, its network's loudest, whose page this
 * is then. Greyed (it says why): nothing. */
static void check_now(void)
{
    const freedriver_row_t *r = detail_row(), *h = r && !freedriver_unready()[0] ? freedriver_hear(r) : nullptr;
    if (!h) {
        shell_beep(700, 30);
        return;
    }
    if (h != r) memcpy(s_detB, h->b, 6);
    freedriver_one(s_detB);
    refresh();
}

static void turn_page(int d)
{
    int p = s_page + d;
    if (p < 0 || p >= pages()) return;
    s_page = p;
    s_sel = -1;
    draw_all();
}

static bool fd_touch(touch_event_t ev, int x, int y)
{
    if (ui_kb_active()) return ui_kb_touch(ev, x, y);   /* MIN SIGNAL's or RETRY AFTER's number pad */
    if (s_view == V_MAP) {
        map_did(freedriver_map_touch(ev, x, y));
        return true;
    }
    const int row = y < G_Y0 + G_H + G_GAP / 2 ? 0 : 1;   /* a network's page and SETUP: two rows of blocks */
    const int hx = s_view == V_LIST ? SETUP_HX : LCD_W / 2;
    if (ev == TOUCH_TAP && (y < G_Y0 - 2 || (x >= hx && y < HDR_HIT))) {   /* the header: SETUP and MAP, or LIST */
        if (x < hx) return true;
        if (s_view == V_SETUP) show_list();
        else if (s_view == V_LIST && x < MAP_HX) open_setup();
        else open_map();
        return true;
    }
    if (s_view != V_LIST) {
        if (ev == TOUCH_SWIPE_RIGHT) level_back();   /* its own back, as a list's detail */
        else if (ev == TOUCH_TAP && s_view == V_SETUP) press_setup(2 * row + (x >= LCD_W / 2));
        else if (ev == TOUCH_TAP && row && x >= G_X0 + G_W2 + G_GAP / 2) check_now();
        return true;
    }
    if (ev == TOUCH_SWIPE_LEFT) turn_page(1);
    else if (ev == TOUCH_SWIPE_RIGHT && !s_page) open_map();   /* left of the first page, as WARDRIVE's */
    else if (ev == TOUCH_SWIPE_RIGHT) turn_page(-1);
    else if (ev == TOUCH_TAP) press_slot(slot_hit(x, y));
    return true;
}

/* USR2 on the list: the header's two, each button and row, and after the last the next page (round to the first). */
static void next_slot(void)
{
    int k = s_sel < 0 ? SEL_SETUP : s_sel == SEL_SETUP ? SEL_MAP : s_sel == SEL_MAP ? 0 : s_sel + 1;
    while (k < SLOTS && (slot_what(k) == W_NONE || (slot_what(k) == W_LIVE && !live_net()))) ++k;
    if (k != SLOTS) {
        s_sel = k;
        refresh();
        return;
    }
    s_page = (s_page + 1) % pages();
    s_sel = s_page ? 0 : SEL_SETUP;
    draw_all();
}

static bool fd_button(int btn, bool long_press)
{
    if (ui_kb_active() || long_press) return ui_kb_active();
    if (s_view == V_MAP) {
        map_did(freedriver_map_button(btn));
        return true;
    }
    if (btn == 0 && s_sel == SEL_SETUP) open_setup();
    else if (btn == 0 && s_sel == SEL_MAP && s_view == V_SETUP) show_list();
    else if (btn == 0 && s_sel == SEL_MAP) open_map();
    else if (s_view == V_NET) {                   /* two buttons here: CHECK NOW, and the header's MAP */
        if (btn == 0 && s_sel == SEL_CHECK) check_now();
        else s_sel = btn == 1 && s_sel == SEL_CHECK ? SEL_MAP : SEL_CHECK;
        refresh();
    } else if (s_view == V_SETUP) {               /* its four, and the header's LIST */
        if (btn == 0 && s_sel >= 0) press_setup(s_sel);
        else s_sel = s_sel < 0 || s_sel == SEL_MAP ? 0 : s_sel + 1 < SU_N ? s_sel + 1 : SEL_MAP;
        refresh();
    } else if (btn == 1) next_slot();
    else if (s_sel >= 0) press_slot(s_sel);
    else {                                        /* the first press shows where the buttons are */
        s_sel = 0;
        refresh();
    }
    return true;
}

static void fd_tick(void)
{
    if (s_view == V_MAP) {
        map_did(freedriver_map_tick());
        return;
    }
    uint32_t now = millis();
    if (now - s_tickMs < REDRAW_MS) return;
    s_tickMs = now;
    refresh();
}

/* Opened (or drawn again: a theme, the PIN box gone): the list, or whatever was up as it was. */
static void fd_enter(void)
{
    if (ui_kb_active()) {
        ui_kb_redraw();
        return;
    }
    if (!s_open) {
        s_open = true;
        s_view = V_LIST;
        s_overMap = s_mapOn = false;
        s_page = 0;
        s_sel = -1;
    }
    freedriver_screen(true);                        /* the C5 lists the open networks it hears */
    if (s_view == V_MAP) freedriver_map_show();
    else draw_all();
}

static void fd_exit(void)
{
    ui_kb_abort();
    freedriver_map_close();
    s_open = false;
    s_view = V_LIST;
    s_sel = -1;
    freedriver_screen(false);                       /* (CHECK stays as it is: it runs with the screen closed) */
}

bool freedriver_open(void) { return s_open; }
bool freedriver_shows_live(void) { return s_open && s_view == V_LIST && !s_page && !ui_kb_active() && shell_screen_on(); }

/* Back one level: a card on the map to the map; a network's page, SETUP or the map to where it was opened
 * from; the list is the top. */
static bool fd_back(void)
{
    if (s_view == V_LIST) return false;
    if (s_view == V_MAP && freedriver_map_back()) return true;
    level_back();
    return true;
}

const App k_app_freedriver = { "FREEDRIVER", fd_enter, fd_exit, fd_tick, fd_touch, fd_button, false, false, NULL, fd_back };
