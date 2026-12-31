/**
 * app_skey.cpp - SOUND KEY: the fleet key given to, or taken from, the board held next to this one,
 * by the buzzer and the radio (skey_link.h). Opened from MESH > SECURITY (and SETTINGS > MESH > KEY
 * AND NAME), and by the console's `skey give|take` (the phone app's sheet); not a tile on the main menu.
 *
 * The screens, one at a time:
 *   start    two big buttons: GIVE (this Recon's key, its fingerprint under it) and TAKE
 *   giving   what it is doing in a word or two, the key's fingerprint large (the taker shows the same),
 *            a line on what to do, the steps as a strip, STOP (SEND when the taker waits for it: a
 *            giver whose microphone is off sends on its button, as an OUI SPY does)
 *   taking   the same, with the microphone's level while it listens, then the key that came: its
 *            fingerprint large and what it replaces, NOT THIS ONE and TAKE KEY
 *   done     how it ended, AGAIN and DONE
 * Back (a tap on the header, a swipe right): from a session, it stops and the start screen shows;
 * from the start screen, back where it was opened from. Leaving the screen stops the session: a Recon
 * listens only while this screen is up (or while the phone app's sound key sheet is open).
 *
 * The buttons: the bottom one moves the highlight, the top one presses the button highlighted.
 * Colours: the theme's accent for frames, the strip and what is under way, its title colour for
 * labels, white for the key, green for a key given or taken, red for what went wrong; flat.
 */
#include "shell.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "apps.h"
#include "launcher.h"
#include "rb_mesh.h"
#include "skey_link.h"
#include "skey_proto.h"
#include "ui_kit.h"
#include "ui_bar.h"
#include "ui_pages.h"

/* All above the bottom bar (UI_BODY_H): the buttons end where it starts. */
#define BTN_Y     114
#define BTN_H     (UI_BODY_H - BTN_Y)        /* 33 */
#define STRIP_Y   105
#define STRIP_H   6
#define BIG_Y     UI_GY0
#define BIG_H     90
#define KEY_Y     44                         /* the key large, under the title line */
#define HINT_Y    76

static int s_from = -1;           /* the app this screen was opened from */
static uint32_t s_seq = UINT32_MAX;
static int s_sel = -1;            /* the button the bottom button highlighted, -1 none */
static uint32_t s_meterMs;
static int s_meterShown = -1;

typedef enum { B_GIVE, B_TAKE, B_STOP, B_SEND, B_DECLINE, B_ACCEPT, B_AGAIN, B_DONE } btn_t;
static btn_t s_btn[2];
static int s_nbtn;
static bool s_lastGive;           /* AGAIN does what was done last */

void skey_open(void)
{
    int a = shell_active_app();
    if (a == APP_IDX_skey) return;   /* already up (the phone's `skey take` while it shows) */
    s_from = a;
    shell_launch(APP_IDX_skey);
}

/* ---------------------------------------------------------------- text */
static void title_of(const skl_status_t *st, char *o, size_t n, uint16_t *col)
{
    *col = C_ACCENT;
    switch (st->phase) {
        case SKL_G_BEEP: snprintf(o, n, "GIVING"); return;
        case SKL_G_CHECK: snprintf(o, n, "A RECON ANSWERED"); return;
        case SKL_G_PRESS: snprintf(o, n, "PRESS SEND"); return;
        case SKL_G_SEND: snprintf(o, n, "SENDING THE KEY"); return;
        case SKL_T_LISTEN: snprintf(o, n, "LISTENING"); return;
        case SKL_T_HEARD: snprintf(o, n, st->giverRecon ? "HEARD A RECON" : "HEARD THE GIVER"); return;
        case SKL_T_CHECK: snprintf(o, n, "CHECKING KEYS"); return;
        case SKL_T_PRESS: snprintf(o, n, "PRESS THE GIVER'S BUTTON"); return;
        case SKL_T_KEY: snprintf(o, n, "KEY COMING"); return;
        case SKL_T_ASK:
            *col = C_TITLE;
            snprintf(o, n, st->haveFp[0] && !strcmp(st->haveFp, st->fp) ? "THE SAME KEY" : "TAKE THIS KEY?");
            return;
        default: break;
    }
    *col = C_RED;
    switch (st->end) {
        case SKEY_E_GIVEN: *col = C_ACCENT; snprintf(o, n, "GIVEN"); return;
        case SKEY_E_TAKEN:
            *col = st->joined ? C_ACCENT : C_RED;
            snprintf(o, n, st->joined ? "KEY SET" : "KEY REFUSED");
            return;
        case SKEY_E_DECLINED: *col = C_TITLE; snprintf(o, n, "NOT TAKEN"); return;
        case SKEY_E_TIMEOUT: *col = C_YELLOW; snprintf(o, n, st->give || st->heard ? "NO ANSWER" : "NOTHING HEARD"); return;
        case SKEY_E_STOPPED: *col = C_TITLE; snprintf(o, n, "STOPPED"); return;
        case SKEY_E_TWO_GIVERS: *col = C_YELLOW; snprintf(o, n, "TWO GIVERS HEARD"); return;
        case SKEY_E_TWO_TAKERS: *col = C_YELLOW; snprintf(o, n, "TWO TAKERS"); return;
        case SKEY_E_STRANGER: snprintf(o, n, "ANOTHER BOARD ANSWERED"); return;
        case SKEY_E_LEAKED: snprintf(o, n, "THE KEY WENT ELSEWHERE"); return;
        case SKEY_E_ABORTED: *col = C_YELLOW; snprintf(o, n, "THE OTHER SIDE STOPPED"); return;
        case SKEY_E_BAD: snprintf(o, n, "THE KEYS DID NOT CHECK"); return;
        case SKEY_E_BAD_KEY: snprintf(o, n, "NOT A FLEET KEY"); return;
        case SKL_E_MIC: snprintf(o, n, "THE MICROPHONE STOPPED"); return;
        default: snprintf(o, n, "OVER"); return;
    }
}

/* The line under the key: what to do now, or what the end means. */
static void hint_of(const skl_status_t *st, char *o, size_t n)
{
    switch (st->phase) {
        case SKL_G_BEEP: snprintf(o, n, "HOLD THE RECON THAT TAKES IT NEXT TO THIS ONE, ON ITS TAKE SCREEN"); return;
        case SKL_G_CHECK: snprintf(o, n, "ITS SCREEN SHOWS THIS KEY BEFORE IT TAKES IT"); return;
        case SKL_G_PRESS: snprintf(o, n, "THE OTHER RECON SAYS TO PRESS: SEND GIVES IT THE KEY"); return;
        case SKL_G_SEND: snprintf(o, n, "THE OTHER RECON SHOWS THIS KEY: TAKE IT THERE"); return;
        case SKL_T_LISTEN: snprintf(o, n, "GIVE ON THE OTHER RECON, OR HOLD THE OUI SPY'S BUTTON 2 S"); return;
        case SKL_T_HEARD:
        case SKL_T_CHECK: snprintf(o, n, "THE TWO BOARDS CHECK EACH OTHER'S KEYS OVER THE RADIO"); return;
        case SKL_T_PRESS: snprintf(o, n, "ONE PRESS ON THE BOARD THAT BEEPED SENDS THE KEY"); return;
        case SKL_T_KEY: snprintf(o, n, "SEALED FOR THIS RECON ALONE"); return;
        case SKL_T_ASK:
            if (st->haveFp[0] && !strcmp(st->haveFp, st->fp)) snprintf(o, n, "THIS RECON HAS IT ALREADY");
            else if (st->haveFp[0]) snprintf(o, n, "SAME AS ON THE GIVER? IT REPLACES %s", st->haveFp);
            else snprintf(o, n, "SAME AS ON THE GIVER? THE MESH THEN JOINS CHANNEL %u", (unsigned)st->meshCh);
            return;
        default: break;
    }
    switch (st->end) {
        case SKEY_E_GIVEN: snprintf(o, n, "THE OTHER RECON HAS THE KEY"); return;
        case SKEY_E_TAKEN:
            if (st->joined) snprintf(o, n, "THE MESH IS ON IT, CHANNEL %u", (unsigned)st->meshCh);
            else snprintf(o, n, "NOTHING CHANGED");
            return;
        case SKEY_E_DECLINED: snprintf(o, n, "NOTHING CHANGED"); return;
        case SKEY_E_TIMEOUT: snprintf(o, n, "HOLD THE BOARDS CLOSER, IN A QUIET SPOT, AND TRY AGAIN"); return;
        case SKEY_E_TWO_GIVERS: snprintf(o, n, "ONE GIVER AT A TIME: THE OTHER OUT OF EARSHOT"); return;
        case SKEY_E_TWO_TAKERS: snprintf(o, n, "ONE TAKER AT A TIME: THE OTHER OUT OF EARSHOT"); return;
        case SKEY_E_STRANGER: snprintf(o, n, "THE GIVER ANSWERED ANOTHER BOARD: DON'T PRESS ITS BUTTON"); return;
        case SKEY_E_LEAKED: snprintf(o, n, "ANOTHER BOARD GOT THE KEY: MAKE A NEW FLEET KEY FOR THE FLEET"); return;
        case SKEY_E_ABORTED: snprintf(o, n, "NOTHING CHANGED. TRY AGAIN"); return;
        case SKEY_E_BAD:
        case SKEY_E_BAD_KEY: snprintf(o, n, "NOTHING CHANGED. TRY AGAIN"); return;
        case SKL_E_MIC: snprintf(o, n, "NOTHING CHANGED. TRY AGAIN"); return;
        default: o[0] = 0; return;
    }
}

/* The steps as a strip: how many, and which is under way (n: all done). */
static void steps_of(const skl_status_t *st, int *n, int *at)
{
    static const uint8_t give[] = { SKL_G_BEEP, SKL_G_CHECK, SKL_G_SEND };
    static const uint8_t take[] = { SKL_T_LISTEN, SKL_T_HEARD, SKL_T_CHECK, SKL_T_KEY, SKL_T_ASK };
    const uint8_t *s = st->give ? give : take;
    *n = st->give ? 3 : 5;
    uint8_t ph = st->phase == SKL_G_PRESS ? SKL_G_CHECK : st->phase == SKL_T_PRESS ? SKL_T_KEY : st->phase;
    *at = *n;
    for (int i = 0; i < *n; ++i)
        if (s[i] == ph) *at = i;
}

/* ---------------------------------------------------------------- drawing */
static void button_rect(int i, int *x, int *y, int *w, int *h)
{
    int gap = 6, bw = s_nbtn == 1 ? LCD_W - 8 : (LCD_W - 8 - gap) / 2;
    *x = 4 + i * (bw + gap);
    *y = BTN_Y;
    *w = bw;
    *h = BTN_H;
}

static const char *btn_label(btn_t b)
{
    switch (b) {
        case B_STOP: return "STOP";
        case B_SEND: return "SEND KEY";
        case B_DECLINE: return "NOT THIS ONE";
        case B_ACCEPT: return "TAKE KEY";
        case B_AGAIN: return "AGAIN";
        case B_DONE: return "DONE";
        default: return "";
    }
}

static void draw_buttons(ui_canvas_t *c)
{
    for (int i = 0; i < s_nbtn; ++i) {
        int x, y, w, h;
        button_rect(i, &x, &y, &w, &h);
        int state = s_sel == i ? UI_SEL : (s_btn[i] == B_SEND || s_btn[i] == B_ACCEPT) ? UI_LIVE : UI_NORMAL;
        ui_button(c, x, y, w, h, state, btn_label(s_btn[i]), state == UI_LIVE ? ui_ink(UI_LIVE) : C_TITLE, NULL, 0);
    }
}

static void draw_start(ui_canvas_t *c)
{
    ui_header(c, "SOUND KEY", "", "", C_DIM);
    char fp[9];
    bool key = rbmesh_key_set();
    rbmesh_key_fp(fp);
    int bw = (LCD_W - 8 - 6) / 2;
    s_nbtn = 2;
    s_btn[0] = B_GIVE;
    s_btn[1] = B_TAKE;
    ui_button(c, 4, BIG_Y, bw, BIG_H, !key ? UI_OFF : s_sel == 0 ? UI_SEL : UI_NORMAL, "GIVE THIS KEY", C_TITLE,
              key ? fp : "NO KEY", key ? C_WHITE : C_DIM);
    ui_button(c, 4 + bw + 6, BIG_Y, bw, BIG_H, s_sel == 1 ? UI_SEL : UI_NORMAL, "TAKE A KEY", C_TITLE, "LISTEN", C_WHITE);
    ui_text_box(c, 8, BIG_Y + BIG_H + 6, LCD_W - 16, UI_BODY_H - (BIG_Y + BIG_H + 6) - 2, "HOLD THE TWO BOARDS SIDE BY SIDE", 2,
                C_DIM);
}

static void draw_meter(ui_canvas_t *c, float db)
{
    /* the microphone's level: -90 dBFS empty, -30 full, a flat bar in the accent, in a rounded frame */
    int x = 40, y = KEY_Y + 8, w = LCD_W - 80, h = 12;
    uc_fill(c, x - 2, y - 2, w + 4, h + 4, C_BLACK);
    float f = (db + 90.0f) / 60.0f;
    f = f < 0.0f ? 0.0f : f > 1.0f ? 1.0f : f;
    int fw = (int)(f * w);
    if (fw > 0) uc_fill(c, x, y, fw, h, C_ACCENT);
    ui_area_frame(c, x - 2, y - 2, w + 4, h + 4, 1, C_DARK);
    s_meterShown = fw;
}

static void draw_session(ui_canvas_t *c, const skl_status_t *st)
{
    char right[12] = "";
    if (st->channel) snprintf(right, sizeof right, "CH %u", (unsigned)st->channel);
    ui_header(c, "SOUND KEY", st->give ? "GIVE" : "TAKE", right, C_DIM);

    char t[48];
    uint16_t col;
    title_of(st, t, sizeof t, &col);
    ui_text_box(c, 8, BIG_Y, LCD_W - 16, 20, t, 3, col);

    /* the key large (the giver's own; the taker's once it came), else the microphone while it listens */
    bool showKey = st->fp[0] && (st->give || st->phase == SKL_T_ASK || st->phase == SKL_DONE);
    if (showKey) {
        int s = ui_fit(st->fp, LCD_W - 120, 6);
        int w = shell_text_w(st->fp, s), lw = shell_text_w("KEY", 2);
        int x = (LCD_W - w - lw - 10) / 2, y = KEY_Y;
        uc_text(c, x, y + 5 * s - 10, "KEY", 2, C_TITLE);
        uc_text(c, x + lw + 10, y, st->fp, s, C_WHITE);
    } else if (st->phase == SKL_T_LISTEN) {
        draw_meter(c, st->level);
    }

    char h[112];
    hint_of(st, h, sizeof h);
    ui_text_box(c, 8, HINT_Y, LCD_W - 16, 26, h, 2, C_DIM);

    if (st->phase != SKL_DONE) {
        int n, at;
        steps_of(st, &n, &at);
        int gap = 4, sw = (LCD_W - 8 - gap * (n - 1)) / n;
        for (int i = 0; i < n; ++i) {
            /* rounded, as every block: done filled, the one under way framed 2 px, the rest dim */
            int x = 4 + i * (sw + gap), r[4] = { UI_RADIUS, UI_RADIUS, UI_RADIUS, UI_RADIUS };
            uint16_t col = i <= at ? C_ACCENT : C_DARK, in = i < at ? C_ACCENT : C_BLACK;
            int t = i == at ? 2 : 1;
            uc_fill(c, x, STRIP_Y, sw, STRIP_H, in);
            uc_frame(c, x, STRIP_Y, sw, STRIP_H, t, col);
            uc_round(c, x, STRIP_Y, sw, STRIP_H, r, t, in, col, C_BLACK);
        }
    }

    if (st->phase == SKL_T_ASK) {
        s_nbtn = 2;
        s_btn[0] = B_DECLINE;
        s_btn[1] = B_ACCEPT;
    } else if (st->phase == SKL_G_PRESS) {
        s_nbtn = 2;
        s_btn[0] = B_STOP;
        s_btn[1] = B_SEND;
    } else if (st->phase == SKL_DONE) {
        s_nbtn = 2;
        s_btn[0] = B_AGAIN;
        s_btn[1] = B_DONE;
    } else {
        s_nbtn = 1;
        s_btn[0] = B_STOP;
    }
    if (s_sel >= s_nbtn) s_sel = -1;
    draw_buttons(c);
}

static void draw_all(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    skl_status_t st;
    skl_status(&st);
    if (st.phase == SKL_NONE) draw_start(c);
    else draw_session(c, &st);
    s_seq = st.seq;
    ui_push_all();
}

/* ---------------------------------------------------------------- actions */
static void start(bool give)
{
    const char *why = NULL;
    s_lastGive = give;
    s_sel = -1;
    bool ok = give ? skl_give(&why) : skl_take(&why);
    if (!ok) {
        shell_beep(500, 120);
        shell_toast(why ? why : "IT WOULD NOT START", C_RED, 2500);
    }
    draw_all();
}

static void back(void)
{
    shell_beep(900, 20);
    skl_status_t st;
    skl_status(&st);
    if (st.phase != SKL_NONE) {
        skl_stop();
        s_sel = -1;
        draw_all();
        return;
    }
    if (s_from >= 0 && s_from != APP_IDX_skey) shell_launch(s_from);
    else shell_home();
}

static void press(btn_t b)
{
    const char *why = NULL;
    switch (b) {
        case B_GIVE:
            if (!rbmesh_key_set()) {
                shell_toast("NO FLEET KEY TO GIVE: SET ONE IN MESH > SECURITY", C_TITLE, 2500);
                return;
            }
            start(true);
            return;
        case B_TAKE: start(false); return;
        case B_STOP:
            shell_beep(900, 40);
            skl_stop();
            break;
        case B_SEND:
            if (skl_press()) shell_beep(2400, 60);
            break;
        case B_DECLINE: skl_decline(); break;
        case B_ACCEPT:
            if (!skl_accept(&why)) shell_toast(why ? why : "THE KEY WAS NOT SET", C_RED, 2500);
            break;
        case B_AGAIN: start(s_lastGive); return;
        case B_DONE:
            skl_stop();
            back();
            return;
    }
    s_sel = -1;
    draw_all();
}

/* ---------------------------------------------------------------- the app */
static void skey_enter(void)
{
    if (!ui_theme_redrawing()) s_sel = -1;
    s_meterShown = -1;
    draw_all();
}

static void skey_exit(void)
{
    skl_stop();   /* off this screen, no listening and no giving */
    s_sel = -1;
}

static void skey_tick(void)
{
    skl_status_t st;
    skl_status(&st);
    if (st.seq != s_seq) {
        draw_all();
        return;
    }
    uint32_t now = millis();
    if (st.phase == SKL_T_LISTEN && now - s_meterMs >= 120) {
        s_meterMs = now;
        ui_canvas_t *c = ui_screen();
        if (!c->px) return;
        float f = (st.level + 90.0f) / 60.0f;
        int fw = (int)((f < 0.0f ? 0.0f : f > 1.0f ? 1.0f : f) * (LCD_W - 80));
        if (fw != s_meterShown) {
            draw_meter(c, st.level);
            ui_push(36, KEY_Y + 4, LCD_W - 72, 20);   /* the meter and its frame */
        }
    }
}

static bool in(int x, int y, int rx, int ry, int rw, int rh) { return x >= rx && x < rx + rw && y >= ry && y < ry + rh; }

static bool skey_touch(touch_event_t ev, int x, int y)
{
    if (ev == TOUCH_SWIPE_RIGHT || (ev == TOUCH_TAP && y < UI_HDR_H + 2)) {
        back();
        return true;
    }
    if (ev != TOUCH_TAP) return false;   /* (down and the holds: the shell's) */
    skl_status_t st;
    skl_status(&st);
    if (st.phase == SKL_NONE) {
        int bw = (LCD_W - 8 - 6) / 2;
        if (in(x, y, 4, BIG_Y, bw, BIG_H)) press(B_GIVE);
        else if (in(x, y, 4 + bw + 6, BIG_Y, bw, BIG_H)) press(B_TAKE);
        return true;
    }
    for (int i = 0; i < s_nbtn; ++i) {
        int bx, by, bw, bh;
        button_rect(i, &bx, &by, &bw, &bh);
        if (in(x, y, bx, by - 4, bw, bh + 8)) {
            press(s_btn[i]);
            return true;
        }
    }
    return true;
}

static bool skey_button(int btn, bool long_press)
{
    (void)long_press;
    if (s_nbtn <= 0) return false;
    if (btn == 1) {                       /* the bottom one: the next button lit */
        s_sel = (s_sel + 1) % s_nbtn;
        shell_beep(2000, 10);
        draw_all();
        return true;
    }
    if (s_sel < 0) {
        s_sel = 0;
        draw_all();
        return true;
    }
    skl_status_t st;
    skl_status(&st);
    if (st.phase == SKL_NONE) press(s_sel == 0 ? B_GIVE : B_TAKE);
    else press(s_btn[s_sel]);
    return true;
}

/* Back one level, as its own back but for the last step: a give or a take running stops (the start
 * screen again); the start screen to the module it was opened from (MESH); opened from its tile,
 * the start screen is its top. */
static bool skey_back(void)
{
    skl_status_t st;
    skl_status(&st);
    if (st.phase != SKL_NONE) {
        skl_stop();
        s_sel = -1;
        draw_all();
        return true;
    }
    if (s_from >= 0 && s_from != APP_IDX_skey) {
        shell_launch(s_from);
        return true;
    }
    return false;
}

const App k_app_skey = { "SOUND KEY", skey_enter, skey_exit, skey_tick, skey_touch, skey_button, false, false, NULL, skey_back };
