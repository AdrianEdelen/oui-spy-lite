/**
 * app_talk.cpp - TALK (its tile a walkie-talkie): push to talk (talk.h).
 *
 *   +------------------------------------------------+
 *   | TALK                           CH 4  2427 MHZ  |
 *   | +----------------------------+ +---------------+ |
 *   | |        HOLD TO TALK         | | FREQ          | |
 *   | |     OR THE TOP BUTTON       | | MESH          | |
 *   | |    1A2B3C 12 S AGO          | +------+ +------+ |
 *   | |   ___/\___  the band       | |CHIRP | |VOICE | |
 *   | |   :::::::   its waterfall  | |  ON  | |  ON  | |
 *   | |   1    6    11             | |      | |      | |
 *   | +----------------------------+ +------+ +------+ |
 *   +------------------------------------------------+
 *
 * The big button is held to talk (the finger on it, or the bottom button held, from the moment it goes
 * down): red while this Recon talks, lit in the theme's accent with the talker's name and signal
 * while another does, yellow BUSY when a press is refused. Under its words the 2.4 GHz band as the
 * SDR draws one: TALK's channel marked, a hump there as frames come in (its height the signal, red
 * while this Recon sends), and the last 2.4 s as a waterfall in the SDR's colours.
 *
 * The header says the frequency TALK is on, always: CH and MHz (NO RADIO in red when nothing can
 * send there, CLEAR in yellow when the fleet has no key and the voice goes unsealed).
 *
 * FREQ opens a page of big buttons: MESH (the mesh's own channel, which every fleet node hears) and
 * channels 1 to 11, each with its MHz; the one in use lit. A tap picks it and comes back. CHIRP: the
 * piezo's notes when an over comes in, ends, or a press is refused. VOICE: who talks is heard out of
 * the piezo itself, live, on any screen (piezo_voice.h); APP while a phone or a Mac listening to TALK
 * plays it. The C5 parks on TALK's channel while this screen is open.
 *
 * Out: a swipe down from the right-hand buttons, or both buttons; the bottom one twice goes back one
 * level (FREQ's page to this screen, this screen out). The top one twice turns every light off and on
 * (shell.cpp), as on every screen. Two quick taps on the big button are two presses, not the way out
 * (shell_keypad).
 */
#include <Arduino.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "apps.h"
#include "rb_dash.h"
#include "rb_mesh.h"
#include "shell.h"
#include "talk.h"
#include "talk_core.h"
#include "ui_bar.h"
#include "ui_kit.h"
#include "ui_menu.h"

/* ------------------------------------------------------------ layout */
#define PTT_X   4
#define PTT_Y   (UI_HDR_H + 3)                /* 21 */
#define PTT_W   208
#define PTT_H   (UI_BODY_H - PTT_Y)           /* 126: 21 .. 146, ending where the bottom bar starts */
#define SIDE_X  (PTT_X + PTT_W + 4)           /* 216 */
#define SIDE_W  (LCD_W - 4 - SIDE_X)          /* 100 */
#define SIDE_H  ((PTT_H - 4) / 2)             /* 61: the menus' two rows */
#define HALF_W  ((SIDE_W - 4) / 2)            /* 48: CHIRP and VOICE, one beside the other */
#define TITLE_Y (PTT_Y + 6)                   /* the big words, size 3 */
#define SUB_Y   (PTT_Y + 26)                  /* the words under them */
#define LINE_Y  (PTT_Y + 40)                  /* the last talker, the over's time */
#define BAND_X  (PTT_X + 10)                  /* the band strip */
#define BAND_W  (PTT_W - 20)                  /* 188 px for 2400 .. 2484 MHz */
#define SPEC_Y  (PTT_Y + 56)
#define SPEC_H  24
#define WF_Y    (SPEC_Y + SPEC_H + 2)
#define WF_ROWS 24                            /* 2.4 s, a slot a row */
#define LBL_Y   (WF_Y + WF_ROWS + 2)
#define BAND_H  (LBL_Y + 11 - SPEC_Y)
#define F_LO    2400
#define F_HI    2484

/* what the big button shows */
enum { V_IDLE, V_TX, V_RX, V_BUSY, V_LETGO };

static int s_view = -1;
static char s_shownPeer[34];
static int s_shownSide = -1;
static char s_shownHdr[40];
static char s_shownLine[48];
static uint32_t s_shownBand;                  /* what the strip showed (a hash) */
static float s_hump;                          /* the hump's height, 0..1, easing down between frames */
static bool s_humpSent;
static uint32_t s_bandMs, s_lineMs, s_hdrMs;
static uint32_t s_tickMs, s_gapMax, s_gapMs;
static bool s_menu, s_close;

static int view_now(void)
{
    int st = talk_state();
    if (st == TALK_TX) return V_TX;
    if (st == TALK_RX) return V_RX;
    if (st == TALK_BUSY) return V_BUSY;
    if (talk_refused()) return V_LETGO;
    return V_IDLE;
}

/* The talker's name: its alias (DASH's) when it fits maxw at size 2, else its id (whole, never cut). */
static void peer_name(char *out, size_t n, int maxw = PTT_W - 16)
{
    char id[7];
    talk_peer(id);
    if (!id[0]) {
        out[0] = 0;
        return;
    }
    const char *nm = dash_node_name(id);
    snprintf(out, n, "%s", nm && nm[0] && shell_text_w(nm, 2) <= maxw ? nm : id);
}

/* A button block's background for a state (ui_kit.cpp's ui_button_block). */
static uint16_t block_bg(int state)
{
    return state == UI_LIVE ? ui_live_px : state == UI_ALERT ? UI_NAVY_ALERT : rgb(K_NAVY);
}

static int view_state(int v)
{
    return v == V_TX ? UI_ALERT : v == V_RX ? UI_LIVE : v == V_BUSY || v == V_LETGO ? UI_ARMED : UI_NORMAL;
}

/* -100 dBm (nothing) .. -35 dBm (next to it) to 0..1 */
static float rssi_unit(int r)
{
    float u = (r + 100) / 65.0f;
    return u < 0.0f ? 0.0f : u > 1.0f ? 1.0f : u;
}

static int band_x(int mhz) { return BAND_X + (mhz - F_LO) * BAND_W / (F_HI - F_LO); }

/* ------------------------------------------------------------ parts */
static void header_text(char *o, size_t n, uint16_t *col)
{
    unsigned ch = talk_channel(), mhz = talk_mhz();
    if (talk_radio() == 0) {
        snprintf(o, n, "CH %u %u MHZ NO RADIO", ch, mhz);
        *col = C_RED;
    } else if (!talk_sealed()) {
        snprintf(o, n, "CH %u %u MHZ CLEAR", ch, mhz);
        *col = C_YELLOW;
    } else {
        snprintf(o, n, "CH %u  %u MHZ", ch, mhz);
        *col = C_TITLE;
    }
}

static void draw_header(ui_canvas_t *c)
{
    char t[40];
    uint16_t col;
    header_text(t, sizeof t, &col);
    ui_header(c, "TALK", "", t, col);
    snprintf(s_shownHdr, sizeof s_shownHdr, "%s", t);
}

/* The line under the big button's words: the over's time while one goes on, else who talked last
 * and when, or what keeps this Recon from it. */
static void line_text(int v, char *o, size_t n, uint16_t *col)
{
    *col = C_DIM;
    o[0] = 0;
    if (v == V_TX || v == V_RX) {
        uint32_t ms = talk_over_ms();
        snprintf(o, n, "%lu.%lu S", (unsigned long)(ms / 1000), (unsigned long)(ms / 100 % 10));
        *col = C_WHITE;
        return;
    }
    if (!talk_mesh_up()) {
        snprintf(o, n, "MESH IS OFF");
        *col = C_RED;
        return;
    }
    uint32_t ago = talk_ago_ms();
    char name[34];
    peer_name(name, sizeof name, PTT_W - 16 - shell_text_w(" 59 MIN AGO", 2));
    if (ago && name[0]) {
        uint32_t s = ago / 1000;
        if (s < 60) snprintf(o, n, "%s %lu S AGO", name, (unsigned long)s);
        else if (s < 3600) snprintf(o, n, "%s %lu MIN AGO", name, (unsigned long)(s / 60));
        else snprintf(o, n, "%s %lu H AGO", name, (unsigned long)(s / 3600));
        return;
    }
    if (talk_muted() || !talk_chirp()) {
        snprintf(o, n, talk_muted() ? "BUZZER MUTED" : "NO CHIRPS");
        *col = C_YELLOW;
    }
}

static void draw_line(ui_canvas_t *c, int v)
{
    char t[48];
    uint16_t col;
    line_text(v, t, sizeof t, &col);
    uc_fill(c, PTT_X + 4, LINE_Y, PTT_W - 8, 12, block_bg(view_state(v)));
    if (t[0]) uc_text_c(c, PTT_X, PTT_W, LINE_Y + 1, t, 2, col);
    snprintf(s_shownLine, sizeof s_shownLine, "%s", t);
}

/* The band: a spectrum with TALK's channel's hump, its waterfall, the channels' numbers. */
static void draw_band(ui_canvas_t *c, int v)
{
    const uint16_t *pal = ui_heat();          /* the SDR's colours: the theme's heat scale */
    uint16_t bg = block_bg(view_state(v));
    uc_fill(c, BAND_X, SPEC_Y, BAND_W, BAND_H, bg);
    int ch = talk_channel(), fc = 2407 + 5 * ch;
    /* the spectrum: the floor, every channel's tick, TALK's in the accent, the hump over it */
    uc_fill(c, BAND_X, SPEC_Y + SPEC_H - 1, BAND_W, 1, C_DARK);
    for (int k = 1; k <= 11; ++k) {
        int x = band_x(2407 + 5 * k);
        uc_fill(c, x, SPEC_Y + SPEC_H - 4, 1, 3, k == ch ? C_ACCENT : C_DARK);
    }
    if (s_hump > 0.01f) {
        uint16_t col = s_humpSent ? C_RED : C_ACCENT;
        int x0 = band_x(fc - 10), x1 = band_x(fc + 10);
        for (int x = x0; x <= x1; ++x) {
            float t = (float)(x - (x0 + x1) / 2) / ((x1 - x0) / 2.0f);   /* -1 .. 1 across the channel */
            float h = s_hump * cosf(t * 1.5707963f) * cosf(t * 1.5707963f);
            int hp = (int)lroundf(h * (SPEC_H - 2));
            if (hp > 0) uc_fill(c, x, SPEC_Y + SPEC_H - 1 - hp, 1, hp, col);
        }
    }
    /* the waterfall: a slot a row, the newest on top */
    int8_t r[WF_ROWS];
    uint8_t sent[WF_ROWS];
    int n = talk_rf(r, sent, WF_ROWS);
    int x0 = band_x(fc - 9), x1 = band_x(fc + 9);
    for (int k = 0; k < n; ++k) {
        if (r[k] == -128 && !sent[k]) continue;
        uint16_t col = sent[k] ? C_RED : pal ? pal[40 + (int)(rssi_unit(r[k]) * 215.0f)] : C_ACCENT;
        uc_fill(c, x0, WF_Y + k, x1 - x0 + 1, 1, col);
    }
    /* the channels' numbers: 1, 6, 11 and TALK's own, in the accent */
    char t[4];
    for (int k : { 1, 6, 11 }) {
        if (k == ch) continue;
        snprintf(t, sizeof t, "%d", k);
        int x = band_x(2407 + 5 * k);
        uc_text(c, x - shell_text_w(t, 2) / 2, LBL_Y, t, 2, C_DIM);
    }
    snprintf(t, sizeof t, "%d", ch);
    uc_text(c, band_x(fc) - shell_text_w(t, 2) / 2, LBL_Y, t, 2, C_ACCENT);
}

/* What the strip shows now, as one number: redrawn when it changes. */
static uint32_t band_key(void)
{
    int8_t r[WF_ROWS];
    uint8_t sent[WF_ROWS];
    int n = talk_rf(r, sent, WF_ROWS);
    uint32_t h = 2166136261u ^ (uint32_t)talk_channel();
    for (int k = 0; k < n; ++k) h = (h ^ (uint8_t)r[k] ^ (sent[k] << 8)) * 16777619u;
    h = (h ^ (uint32_t)lroundf(s_hump * 50.0f)) * 16777619u;
    return h ^ (s_humpSent ? 0x80000000u : 0);
}

/* The hump: the newest slot's signal (or this Recon sending), easing down over about a second. */
static void hump_tick(void)
{
    int8_t r[1];
    uint8_t sent[1];
    if (!talk_rf(r, sent, 1)) return;
    float want = sent[0] ? 0.8f : r[0] != -128 ? 0.15f + 0.85f * rssi_unit(r[0]) : 0.0f;
    if (want >= s_hump) {
        s_hump = want;
        s_humpSent = sent[0] != 0;
    } else {
        s_hump *= 0.82f;
    }
}

static void draw_ptt(ui_canvas_t *c, int v)
{
    int st = view_state(v);
    ui_button_block(c, PTT_X, PTT_Y, PTT_W, PTT_H, st);
    char name[34];
    peer_name(name, sizeof name);
    const int cx = PTT_X, cw = PTT_W;
    switch (v) {
    case V_TX:
        uc_text_c(c, cx, cw, TITLE_Y, "TALKING", 3, C_RED);
        uc_text_c(c, cx, cw, SUB_Y, talk_tx_from_app() ? "FROM THE APP" : "LET GO TO END", 2, C_WHITE);
        break;
    case V_RX: {
        int s = shell_text_w(name, 3) <= cw - 12 ? 3 : 2;
        uc_text_c(c, cx, cw, TITLE_Y, name, s, C_TITLE);
        char t[32];
        int r = talk_rssi();
        if (r) snprintf(t, sizeof t, "TALKING  %d DBM", r);
        else snprintf(t, sizeof t, "TALKING");
        uc_text_c(c, cx, cw, SUB_Y, t, 2, C_ACCENT);
        break;
    }
    case V_BUSY:
    case V_LETGO:
        uc_text_c(c, cx, cw, TITLE_Y, "BUSY", 3, C_YELLOW);
        if (v == V_BUSY && name[0]) {
            char t[48], who[34];
            peer_name(who, sizeof who, cw - 16 - shell_text_w(" TALKING", 2));
            snprintf(t, sizeof t, "%s TALKING", who);
            uc_text_c(c, cx, cw, SUB_Y, t, 2, C_WHITE);
        } else {
            uc_text_c(c, cx, cw, SUB_Y, "LET GO, PRESS AGAIN", 2, C_WHITE);
        }
        break;
    default:
        uc_text_c(c, cx, cw, TITLE_Y, "HOLD TO TALK", 3, C_TITLE);
        uc_text_c(c, cx, cw, SUB_Y, "OR THE TOP BUTTON", 2, C_DIM);
        break;
    }
    draw_line(c, v);
    draw_band(c, v);
    s_shownBand = band_key();
    s_view = v;
    snprintf(s_shownPeer, sizeof s_shownPeer, "%s", name);
}

static int side_key(void)
{
    return talk_freq() | (talk_chirp() ? 0x100 : 0) | (talk_muted() ? 0x200 : 0) | (talk_voice() ? 0x400 : 0) | (talk_app_plays() ? 0x800 : 0);
}

/* CHIRP or VOICE: lit while on; what it says when on. */
static void draw_switch(ui_canvas_t *c, int x, const char *name, bool on, const char *says, uint16_t col)
{
    ui_button(c, x, PTT_Y + SIDE_H + 4, HALF_W, SIDE_H, on ? UI_LIVE : UI_NORMAL, name, C_TITLE, on ? says : "OFF", on ? col : C_WHITE);
}

static void draw_side(ui_canvas_t *c)
{
    char f[12];
    if (talk_freq()) snprintf(f, sizeof f, "CH %u", talk_freq());
    else snprintf(f, sizeof f, "MESH");
    ui_button(c, SIDE_X, PTT_Y, SIDE_W, SIDE_H, UI_NORMAL, "FREQ", C_TITLE, f, C_WHITE);
    const char *says = talk_muted() ? "MUTED" : "ON";
    const uint16_t col = talk_muted() ? C_YELLOW : C_ACCENT;
    draw_switch(c, SIDE_X, "CHIRP", talk_chirp(), says, col);
    draw_switch(c, SIDE_X + HALF_W + 4, "VOICE", talk_voice(), talk_app_plays() ? "APP" : says, talk_app_plays() ? C_ACCENT : col);
    s_shownSide = side_key();
}

static void set_drag_area(void) { shell_drag_area(PTT_X, PTT_Y, PTT_W, PTT_H); }   /* a finger there is held, not swiped */

static void draw_all(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    uint32_t t0 = micros();
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    draw_header(c);
    draw_ptt(c, view_now());
    draw_side(c);
    uint32_t t1 = micros();
    ui_push_all();
    g_talk_draw_us = t1 - t0;
    g_talk_push_us = micros() - t1;
}

/* ------------------------------------------------------------ the channel page */
static int s_dynRow;
static void v_freq_row(char *o, size_t n)
{
    if (s_dynRow == 0) snprintf(o, n, "CH %u", (unsigned)rbmesh_channel());
    else snprintf(o, n, "%u", 2407 + 5 * s_dynRow);
}
static void t_pick_freq(void)
{
    int i = ui_menu_index();
    talk_set_freq((uint8_t)i);
    shell_beep(1600, 20);
    s_close = true;
}
static bool d_freq(int i, ui_mrow_t *out)
{
    static const char *const k_names[12] = { "MESH", "CH 1", "CH 2", "CH 3", "CH 4",  "CH 5",
                                             "CH 6", "CH 7", "CH 8", "CH 9", "CH 10", "CH 11" };
    if (i < 0 || i > 11) return false;
    s_dynRow = i;
    *out = { k_names[i], v_freq_row, t_pick_freq, nullptr, (uint8_t)(i == talk_freq() ? UI_MARK_LIT : UI_MARK_AUTO) };
    return true;
}
static const ui_menu_t k_mfreq = { "FREQ", nullptr, 0, nullptr, 0, d_freq, nullptr, nullptr, 8 };

static void open_freq(void)
{
    s_menu = true;
    s_close = false;
    talk_ptt(TALK_BY_SCREEN | TALK_BY_BUTTON, false);
    shell_drag_area(0, 0, 0, 0);                    /* the page's taps are taps */
    ui_menu_open(&k_mfreq);
    for (int i = 0; i <= 11; ++i)
        if (i == talk_freq()) ui_menu_show_row(i);
    shell_beep(1600, 15);
    ui_menu_draw();
}

static void close_menu(void)
{
    s_menu = false;
    s_close = false;
    set_drag_area();
    s_view = -1;
    draw_all();
}

/* ------------------------------------------------------------ the app */
static void talk_enter(void)
{
    if (ui_theme_redrawing() && s_menu) {
        ui_menu_draw();
        return;
    }
    s_menu = s_close = false;
    set_drag_area();
    shell_keypad(true);                             /* two quick taps there: two presses, not the way out */
    if (!ui_theme_redrawing()) talk_screen(true);
    s_view = -1;
    s_hump = 0.0f;
    draw_all();
}

static void talk_exit(void)
{
    s_menu = false;
    talk_ptt(TALK_BY_SCREEN | TALK_BY_BUTTON, false);
    talk_screen(false);
}

static void talk_tick(void)
{
    uint32_t now = millis();
    if (s_tickMs && now - s_tickMs > s_gapMax) s_gapMax = now - s_tickMs;   /* the longest pass this second */
    s_tickMs = now;
    if (now - s_gapMs >= 1000) {
        g_talk_gap_ms = s_gapMax;
        s_gapMax = 0;
        s_gapMs = now;
    }
    if (s_close) {
        close_menu();
        return;
    }
    if (s_menu) {
        ui_menu_tick();
        return;
    }

    /* held: the finger on the big button (it began there), or the bottom button */
    int x1, y1, x2, y2;
    uint32_t gen;
    talk_ptt(TALK_BY_SCREEN, shell_touches(&x1, &y1, &x2, &y2, &gen) > 0);
    talk_ptt(TALK_BY_BUTTON, shell_button_held(1));

    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    int v = view_now();
    char name[34];
    peer_name(name, sizeof name);
    if (v != s_view || strcmp(name, s_shownPeer)) {   /* the big button anew: its own push */
        uint32_t t0 = micros();
        hump_tick();
        draw_ptt(c, v);
        uint32_t t1 = micros();
        ui_push(PTT_X, PTT_Y, PTT_W, PTT_H);
        g_talk_draw_us = t1 - t0;
        g_talk_push_us = micros() - t1;
        s_bandMs = s_lineMs = now;
        return;                                      /* one big push a pass */
    }
    if (side_key() != s_shownSide) {
        draw_side(c);
        ui_push(SIDE_X, PTT_Y, SIDE_W, PTT_H);
        return;
    }
    if (now - s_hdrMs >= 500) {
        s_hdrMs = now;
        char t[40];
        uint16_t col;
        header_text(t, sizeof t, &col);
        if (strcmp(t, s_shownHdr)) {
            draw_header(c);
            ui_push(0, 0, LCD_W, UI_HDR_H);
            return;
        }
    }
    if (now - s_bandMs >= TALK_RF_SLOT_MS) {       /* the band, ten times a second while anything moves */
        s_bandMs = now;
        hump_tick();
        uint32_t k = band_key();
        if (k != s_shownBand) {
            uint32_t t0 = micros();
            draw_band(c, v);
            uint32_t t1 = micros();
            ui_push(BAND_X, SPEC_Y, BAND_W, BAND_H);
            g_talk_draw_us = t1 - t0;
            g_talk_push_us = micros() - t1;
            s_shownBand = k;
            return;
        }
    }
    if (now - s_lineMs >= 200) {                     /* the time, or the last talker's */
        s_lineMs = now;
        char t[48];
        uint16_t col;
        line_text(v, t, sizeof t, &col);
        if (strcmp(t, s_shownLine)) {
            draw_line(c, v);
            ui_push(PTT_X + 4, LINE_Y, PTT_W - 8, 12);
        }
    }
}

static bool in(int x, int y, int rx, int ry, int rw, int rh) { return x >= rx && x < rx + rw && y >= ry && y < ry + rh; }

static bool talk_touch(touch_event_t ev, int x, int y)
{
    if (s_menu) {
        if (ui_menu_depth() == 0 && ((ev == TOUCH_TAP && y < UI_HDR_H + 2) || (ev == TOUCH_SWIPE_RIGHT && ui_menu_page() == 0))) {
            shell_beep(900, 20);
            s_close = true;
            return true;
        }
        return ui_menu_touch(ev, x, y);
    }
    if (ev == TOUCH_TAP) {
        if (in(x, y, SIDE_X - 2, PTT_Y, SIDE_W + 4, SIDE_H + 2)) {
            open_freq();
        } else if (in(x, y, SIDE_X - 2, PTT_Y + SIDE_H + 2, SIDE_W + 4, LCD_H - (PTT_Y + SIDE_H + 2))) {   /* and the bar's rows under them */
            const bool voice = x >= SIDE_X + HALF_W + 2, on = !(voice ? talk_voice() : talk_chirp());
            if (voice) talk_set_voice(on);
            else talk_set_chirp(on);
            shell_beep(on ? 1800 : 900, 40);
        }
        return true;                                  /* the big button's taps are presses, nothing more */
    }
    return ev == TOUCH_HOLD || ev == TOUCH_SWIPE_LEFT || ev == TOUCH_SWIPE_RIGHT;
}

static bool talk_button(int btn, bool long_press)
{
    if (s_menu) return long_press ? true : ui_menu_button(btn);
    return btn == 1;                                  /* the bottom button is the talk button (talk_tick) */
}

/* Back one level: a submenu to its menu, the menu to the talk screen (closed by the tick, as from its
 * header); the talk screen is TALK's top. */
static bool talk_back(void)
{
    if (!s_menu) return false;
    if (ui_menu_depth() > 0) ui_menu_back();
    else s_close = true;
    return true;
}

const App k_app_talk = { "TALK", talk_enter, talk_exit, talk_tick, talk_touch, talk_button, true, false, NULL, talk_back };
