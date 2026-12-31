/**
 * ui_pages.cpp - see ui_pages.h.
 */
#include "ui_pages.h"
#include "numpad_core.h"
#include "ui_bar.h"

#include <stdio.h>
#include <string.h>

/* ------------------------------------------------------------- confirm */
static const char *s_cf_what;
static uint32_t s_cf_at;
#define CONFIRM_MS 3000

bool ui_confirm(const char *what)
{
    if (s_cf_what == what && millis() - s_cf_at < CONFIRM_MS) {
        s_cf_what = NULL;
        return true;
    }
    s_cf_what = what;
    s_cf_at = millis();
    shell_beep(1400, 30);
    return false;
}

const char *ui_confirm_pending(void)
{
    if (s_cf_what && millis() - s_cf_at >= CONFIRM_MS) s_cf_what = NULL;
    return s_cf_what;
}

void ui_confirm_cancel(void) { s_cf_what = NULL; }

/* ---------------------------------------------------------------- pager */
#define VAL_LEN 40
static char s_val[UI_ROWS][VAL_LEN];      /* what each tile shows, to redraw only changes */
static int s_armed = -1;                  /* tile waiting for its confirming tap */

/* Value colours: on / up the accent (a live tile), off / none dim, failures red. */
static uint16_t value_color(const char *v, int *state)
{
    *state = UI_NORMAL;
    if (!strcmp(v, "ON") || !strcmp(v, "UP")) { *state = UI_LIVE; return C_ACCENT; }
    if (!strcmp(v, "OFF") || !strcmp(v, "NONE") || !strcmp(v, "-") || !strcmp(v, "NO KEY") || !strcmp(v, "MUTED"))
        return C_DIM;
    if (!strncmp(v, "FAILED", 6)) { *state = UI_ALERT; return C_RED; }
    return C_WHITE;
}

static void tile_render(ui_pager_t *p, int i)
{
    ui_canvas_t *c = ui_screen();
    const ui_page_t *pg = &p->pages[p->page];
    int x, y;
    ui_grid_rect(i, &x, &y);
    if (i >= pg->count) {
        uc_fill(c, x, y, UI_TW, UI_TH, C_BLACK);
        return;
    }
    const ui_row_t *r = &pg->rows[i];
    /* drawn as the menus' buttons (ui_button): a button framed in the accent, a read-out (no
     * action) dim, a switch that is on lit; labels in up to two lines, nothing at size 1 */
    uc_fill(c, x, y, UI_TW, UI_TH, C_BLACK);
    if (i == s_armed) {                               /* what the second tap does, in yellow */
        const char *what = ui_confirm_pending();
        ui_button(c, x, y, UI_TW, UI_TH, UI_ARMED, "TAP AGAIN", C_YELLOW, what ? what : r->label, C_YELLOW);
        return;
    }
    if (!r->value) {
        ui_button(c, x, y, UI_TW, UI_TH, r->action ? UI_NORMAL : UI_OFF, r->label, r->action ? C_TITLE : C_DIM, NULL, 0);
        return;
    }
    int state;
    uint16_t vc = value_color(s_val[i], &state);
    if (state == UI_NORMAL && !r->action) state = UI_OFF;
    ui_button(c, x, y, UI_TW, UI_TH, state, r->label, r->action ? C_TITLE : C_DIM, s_val[i], vc);
}

static void tile_push(int i)
{
    int x, y;
    ui_grid_rect(i, &x, &y);
    ui_push(x, y, UI_TW, UI_TH);
}

/* Read the values; true for each tile whose text changed. */
static bool value_read(ui_pager_t *p, int i)
{
    const ui_page_t *pg = &p->pages[p->page];
    char v[VAL_LEN] = "";
    if (i < pg->count && pg->rows[i].value) pg->rows[i].value(v, sizeof(v));
    if (!strcmp(v, s_val[i])) return false;
    strcpy(s_val[i], v);
    return true;
}

void ui_pager_draw(ui_pager_t *p)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    const ui_page_t *pg = &p->pages[p->page];
    s_armed = -1;
    ui_confirm_cancel();
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    ui_header(c, p->app, pg->title, NULL, 0);
    ui_arrows(c, UI_GY0, UI_GBOT - UI_GY0, p->count > 1, p->count > 1);
    if (pg->custom) {
        pg->custom();
    } else {
        for (int i = 0; i < UI_ROWS; ++i) {
            s_val[i][0] = 0;
            value_read(p, i);
            tile_render(p, i);
        }
    }
    ui_bar_dots(p->count, p->page);                   /* the bottom bar's, before the write */
    ui_push_all();                                    /* one write: no clear, no flash */
}

void ui_pager_refresh(ui_pager_t *p)
{
    const ui_page_t *pg = &p->pages[p->page];
    if (pg->custom) {
        pg->custom();
        ui_push(0, UI_GY0, LCD_W, UI_GBOT - UI_GY0);
        return;
    }
    for (int i = 0; i < pg->count && i < UI_ROWS; ++i)
        if (value_read(p, i)) {
            tile_render(p, i);
            tile_push(i);
        }
}

static void disarm(ui_pager_t *p)
{
    if (s_armed < 0) return;
    int i = s_armed;
    s_armed = -1;
    tile_render(p, i);
    tile_push(i);
}

void ui_pager_tick(ui_pager_t *p)
{
    if (s_armed >= 0 && !ui_confirm_pending()) disarm(p);
    static uint32_t t;
    if (millis() - t < 1000) return;
    t = millis();
    ui_pager_refresh(p);
}

static void page_step(ui_pager_t *p, int dir)
{
    p->page = (p->page + dir + p->count) % p->count;
    shell_beep(1200, 15);
    ui_pager_draw(p);
}

bool ui_pager_touch(ui_pager_t *p, touch_event_t ev, int x, int y)
{
    if (ev == TOUCH_SWIPE_LEFT || ev == TOUCH_SWIPE_RIGHT) {
        page_step(p, ev == TOUCH_SWIPE_LEFT ? 1 : -1);
        return true;
    }
    if (ev != TOUCH_TAP) return ev == TOUCH_HOLD;
    int h = ui_grid_hit(x, y);
    if (h == UI_HIT_PREV || h == UI_HIT_NEXT) {
        if (p->count > 1) page_step(p, h == UI_HIT_NEXT ? 1 : -1);
        return true;
    }
    const ui_page_t *pg = &p->pages[p->page];
    if (pg->custom) return true;
    if (h < 0 || h >= pg->count || !pg->rows[h].action) {
        disarm(p);
        ui_confirm_cancel();
        return true;
    }
    if (s_armed >= 0 && s_armed != h) {
        disarm(p);
        ui_confirm_cancel();
    }
    pg->rows[h].action();
    if (ui_kb_active()) return true;                  /* the keyboard owns the screen now */
    if (p->pages[p->page].rows != pg->rows) return true;
    int was = s_armed;
    s_armed = ui_confirm_pending() ? h : -1;
    value_read(p, h);
    tile_render(p, h);
    tile_push(h);
    if (was >= 0 && was != h) { tile_render(p, was); tile_push(was); }
    return true;
}

bool ui_pager_button(ui_pager_t *p, int btn)
{
    if (btn != 0) return false;
    page_step(p, 1);
    return true;
}

/* ------------------------------------------------------------- keyboard */
/* Three layouts, SHIFT cycles them: lower case, UPPER CASE, symbols (what
 * Wi-Fi passwords use). Lower and upper case are drawn as they are; digits
 * and symbols in amber so a 0 and an O never mix up. */
#define KB_FIELD_H 28        /* the title line and the text line, both size 2 */
#define KB_KEY_W   32
#define KB_KEY_H   24
#define KB_TOP     KB_FIELD_H
#define KB_BOT     (KB_TOP + 4 * KB_KEY_H)        /* 124: the bottom row under it, to the bottom bar */
#define KB_BOT_Y   (KB_BOT + 1)
#define KB_BOT_H   (UI_BODY_H - KB_BOT_Y)          /* 22 */

static const char *const k_rows[4] = { "1234567890", "qwertyuiop", "asdfghjkl-", "zxcvbnm_.@" };
static const char *const k_sym[4] = { "!@#$%^&*()", "~`+=[]{}|\\", ":;'\"<>,.?/", "-_ 0123456" };
static const struct { const char *label; int w; } k_bottom[] = {
    { "SHIFT", 54 }, { "SPACE", 62 }, { "DEL", 50 }, { "CANCEL", 76 }, { "OK", 78 },
};

#include "grove_keys.h"
static GroveKeys groveKeys;
#ifdef BOARD_OUISPY_RECON
#include "cpz_link.h"
static cpzlink::Receiver radioKeys{};
static bool cpzField;
static bool cpzActive() {
    return cpzField && radioKeys.live(millis()) && !groveKeys.connected(millis());
}
static void cpzClose() { radioKeys.disarm(); cpzField=false; }
#else
static void cpzClose() {}
#endif
static bool s_kb;
static bool s_pad;                  /* the number pad in its place (below) */
static int s_shift;                 /* 0 lower, 1 upper, 2 symbols */
static char s_text[208];            /* the longest a keyboard takes: a message for the Grove port's serial unit, 200 */
static int s_max;
static const char *s_title;
static ui_kb_done_t s_done;

static uint16_t char_color(char c)
{
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) return C_WHITE;
    return C_ACCENT;                       /* digits and symbols apart from letters: a 0 never reads as an O */
}

static char key_at(int r, int k)
{
    if (s_shift == 2) return k_sym[r][k];
    char ch = k_rows[r][k];
    if (s_shift == 1 && ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
    return ch;
}

static void kb_draw_field(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    ui_block(c, 0, 0, LCD_W, KB_FIELD_H - 1, UI_SEL);
    uc_fill(c, 0, KB_FIELD_H - 1, LCD_W, 1, C_BLACK);
    /* the title in what the count at its widest leaves (titles are written to fit that) */
    char cnt[12];
    snprintf(cnt, sizeof(cnt), "%d/%d", s_max, s_max);
    bool cp = groveKeys.connected(millis());
    if (cp) snprintf(cnt,sizeof cnt,"%s",groveKeys.armed ? "CPZ ON" : "TAP CPZ");
#ifdef BOARD_OUISPY_RECON
    if (cpzActive()) {
        cp=true;
        snprintf(cnt,sizeof cnt,"%s",radioKeys.grant ? "CPZ ON" : "TAP CPZ");
    }
#endif
    uc_text_w(c, UI_SAFE_X, 3, s_title, 2, C_DIM, LCD_W - 2 * UI_SAFE_X - shell_text_w(cnt, 2) - 8);
    int n = (int)strlen(s_text), first = n > 36 ? n - 36 : 0;
    char one[2] = { 0, 0 };
    int x = 8;
    for (int i = first; i < n; ++i) {               /* rows 14..23: a row clear of the title and of the frame (25) */
        one[0] = s_text[i];
        uc_text(c, x, 14, one, 2, char_color(s_text[i]));
        x += 8;
    }
    uc_fill(c, x, 14, 2, 10, C_ACCENT);              /* cursor */
    if (!cp) snprintf(cnt, sizeof(cnt), "%d/%d", n, s_max);
    uc_text_r(c, LCD_W - UI_SAFE_X, 3, cnt, 2, C_DIM);
    ui_push(0, 0, LCD_W, KB_FIELD_H);
}

static void kb_draw_keys(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    uc_fill(c, 0, KB_TOP, LCD_W, UI_BODY_H - KB_TOP, C_BLACK);
    for (int r = 0; r < 4; ++r)
        for (int k = 0; k < 10; ++k) {
            char ch = key_at(r, k);
            int x = k * KB_KEY_W, y = KB_TOP + r * KB_KEY_H;
            ui_block(c, x + 1, y + 1, KB_KEY_W - 2, KB_KEY_H - 2, UI_NORMAL);
            char one[2] = { ch, 0 };
            uc_text_c(c, x, KB_KEY_W, y + (KB_KEY_H - 15) / 2, one, 3, char_color(ch));
        }
    int x = 0;
    for (size_t i = 0; i < sizeof(k_bottom) / sizeof(k_bottom[0]); ++i) {
        int st = (i == 0 && s_shift) ? UI_SEL : i == 4 ? UI_LIVE : UI_NORMAL;
        int w = k_bottom[i].w;
        ui_block(c, x + 1, KB_BOT_Y, w - 2, KB_BOT_H, st);
        const char *lb = i == 0 ? (s_shift == 0 ? "abc" : s_shift == 1 ? "ABC" : "#+=") : k_bottom[i].label;
        uc_text_c(c, x, w, KB_BOT_Y + (KB_BOT_H - 10) / 2, lb, 2, st == UI_NORMAL ? C_WHITE : ui_ink(st));
        x += w;
    }
    ui_push(0, KB_TOP, LCD_W, UI_BODY_H - KB_TOP);
}

// Called on the shell UI task. Only a locally enabled text field accepts edits.
void ui_grove_key(const char *line, int len) {
    uint32_t now = millis();
    bool was = groveKeys.connected(now);
    int key = groveKeys.read(line,len,now);
    if (!s_kb || s_pad || key < 0) return;
    if (!was) kb_draw_field();
    if (!key) return;
    int n = strlen(s_text);
    if (key == 8) {
        if (n) s_text[n-1] = 0;
    } else if (n < s_max) {
        s_text[n] = char(key);
        s_text[n+1] = 0;
    }
    kb_draw_field();
}

#ifdef BOARD_OUISPY_RECON
// Called from the same UI loop as the keyboard. No enter, macros, button
// emulation or input to a PIN, fleet key or background application.
bool cpzUiReceive(const uint8_t *id,const cpzlink::Frame &f,cpzlink::Frame &reply) {
    bool was=cpzActive();
    const bool visible=s_kb && !s_pad && shell_screen_on() && !ui_overlay_shown(UI_OV_PIN);
    if (!visible || !cpzField || groveKeys.connected(millis())) radioKeys.disarm();
    auto apply=[&](uint8_t ch) {
        if (!visible || !cpzActive()) return false;
        int n=strlen(s_text);
        if (ch==8) {
            if (n) s_text[n-1]=0;
        } else {
            if (n>=s_max) return false;
            s_text[n]=char(ch);
            s_text[n+1]=0;
        }
        kb_draw_field();
        return true;
    };
    if (!radioKeys.accept(id,f,millis(),apply)) return false;
    extern uint32_t cardputerHeartbeat(const uint8_t*,bool);
    uint32_t rx=cardputerHeartbeat(id,f.op==cpzlink::Ping);
    if (f.op==cpzlink::Ping) reply.grant=rx;
    if (visible && was!=cpzActive()) kb_draw_field();
    if (f.op!=cpzlink::Ping) {
        reply.value=radioKeys.result;
        reply.grant=radioKeys.grant;
    }
    return true;
}
void cpzUiTick() {
    if (!radioKeys.session) return;
    bool visible=s_kb && !s_pad && shell_screen_on() && !ui_overlay_shown(UI_OV_PIN);
    if (!visible || groveKeys.connected(millis())) radioKeys.disarm();
    if (!radioKeys.live(millis())) {
        radioKeys.reset();
        if (visible) kb_draw_field();
    }
}
#endif

void ui_kb_open(const char *title, const char *initial, int maxlen, ui_kb_done_t done)
{
    cpzClose();
#ifdef BOARD_OUISPY_RECON
    cpzField=title && !strstr(title,"KEY") && !strstr(title,"PASSWORD") &&
             !strstr(title,"PIN") && !strstr(title,"SECRET");
#endif
    groveKeys.armed = false;
    s_kb = true;
    s_pad = false;
    s_shift = 0;
    s_title = title;
    s_done = done;
    s_max = maxlen < (int)sizeof(s_text) - 1 ? maxlen : (int)sizeof(s_text) - 1;
    snprintf(s_text, (size_t)s_max + 1, "%s", initial ? initial : "");
    ui_bar_dots(0, 0);                              /* no pages here: not the screen's under it */
    kb_draw_field();
    kb_draw_keys();
}

/* ------------------------------------------------------------- number pad */
/* numpad_core.h: where the keys are and what they do. The keys are the menus' buttons (the theme's
 * accent frames), the digits large and white, DEL in the title colour, OK lit. On the left the title
 * (dim, as the keyboard's) and the number as large as its longest fits there: picked on the live
 * tint while it is the one it opened with, then white with the cursor after it. */
#define NP_NUM_SMAX 6                       /* the number's largest size: 4 digits 90 px wide */
#define NP_TITLE_H  28                      /* two lines of size 2 */

static np_t s_np;

static void np_paint_left(ui_canvas_t *c)
{
    uc_fill(c, 0, 0, NP_X, NP_LAST_Y, C_BLACK);
    ui_text_box(c, UI_SAFE_X, 4, NP_X - UI_SAFE_X - 6, NP_TITLE_H, s_title, 2, C_DIM);
    char widest[NP_MAX + 1];
    memset(widest, '8', (size_t)s_np.max);
    widest[s_np.max] = 0;
    const int cur = 3;                              /* the cursor's width; its gap from the last digit a size */
    int s = ui_fit(widest, NP_X - 16 - NP_NUM_SMAX - cur, NP_NUM_SMAX), gap = s, h = 5 * s;
    int top = 4 + NP_TITLE_H + 2, y = top + (NP_LAST_Y - 4 - top - h) / 2;
    int w = shell_text_w(s_np.text, s);
    if (s_np.fresh) {                               /* picked: a digit typed takes its place */
        int x = (NP_X - w) / 2, r[4] = { UI_RADIUS, UI_RADIUS, UI_RADIUS, UI_RADIUS };
        uc_fill(c, x - 5, y - 5, w + 10, h + 10, ui_live_px);
        uc_round(c, x - 5, y - 5, w + 10, h + 10, r, 1, ui_live_px, ui_live_px, C_BLACK);
        uc_text(c, x, y, s_np.text, s, C_WHITE);
        return;
    }
    int x = (NP_X - (w ? w + gap : 0) - cur) / 2;
    if (w) uc_text(c, x, y, s_np.text, s, C_WHITE);
    uc_fill(c, x + (w ? w + gap : 0), y, cur, h, C_ACCENT);
}

static void np_paint_keys(ui_canvas_t *c)
{
    uc_fill(c, NP_X, 0, LCD_W - NP_X, UI_BODY_H, C_BLACK);
    uc_fill(c, 0, NP_LAST_Y, NP_X, UI_BODY_H - NP_LAST_Y, C_BLACK);
    for (int k = 0; k <= NP_K_OK; ++k) {
        int x, y;
        if (!np_key_rect(k, &x, &y)) continue;
        bool ok = k == NP_K_OK, digit = k <= 9;
        ui_button_block(c, x + 1, y + 1, NP_KEY_W - 2, NP_KEY_H - 2, ok ? UI_LIVE : UI_NORMAL);
        char d[2] = { (char)('0' + k), 0 };
        int s = digit ? 4 : 3;
        uc_text_c(c, x, NP_KEY_W, y + (NP_KEY_H - 5 * s) / 2, digit ? d : ok ? "OK" : "DEL", s,
                  digit ? C_WHITE : ok ? ui_ink(UI_LIVE) : C_TITLE);
    }
    int x, y, w, h;
    np_cancel_rect(&x, &y, &w, &h);
    ui_button(c, x + 2, y + 1, w - 4, h - 2, UI_NORMAL, "CANCEL", C_TITLE, NULL, 0);
}

static void np_draw_all(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    ui_bar_dots(0, 0);                              /* no pages here: not the screen's under it */
    np_paint_left(c);
    np_paint_keys(c);
    ui_push(0, 0, LCD_W, UI_BODY_H);
}

void ui_numpad_open(const char *title, const char *initial, int maxdigits, ui_kb_done_t done)
{
    cpzClose();
    s_kb = false;
    s_pad = true;
    s_title = title;
    s_done = done;
    np_open(&s_np, initial, maxdigits);
    np_draw_all();
}

static void np_close(bool ok)
{
    s_pad = false;
    char t[sizeof s_np.text];                       /* (done may open the pad again, which takes s_np) */
    memcpy(t, s_np.text, sizeof t);
    if (s_done) s_done(t, ok);
}

static bool np_touch(touch_event_t ev, int x, int y)
{
    if (ev != TOUCH_TAP) return true;               /* swallow swipes: no accidental home */
    switch (np_press(&s_np, np_key_at(x, y))) {
    case NP_R_TYPED: {
        shell_beep(2400, 8);
        ui_canvas_t *c = ui_screen();
        if (!c->px) break;
        np_paint_left(c);
        ui_push(0, 0, NP_X, NP_LAST_Y);
        break;
    }
    case NP_R_OK: np_close(true); break;
    case NP_R_CANCEL: np_close(false); break;
    default: break;                                 /* full, or between the keys: nothing */
    }
    return true;
}

static bool s_card;
static const char *s_cardOk;
static void card_draw(void);

bool ui_kb_active(void) { return s_kb || s_card || s_pad; }
void ui_kb_redraw(void)
{
    if (s_card) {
        card_draw();
        return;
    }
    if (s_pad) {
        np_draw_all();
        return;
    }
    if (!s_kb) return;
    ui_bar_dots(0, 0);
    kb_draw_field();
    kb_draw_keys();
}
void ui_kb_abort(void) { cpzClose(); s_kb = s_card = s_pad = false; }

static void kb_close(bool ok)
{
    cpzClose();
    s_kb = false;
    if (s_done) s_done(s_text, ok);
}

static bool card_touch(touch_event_t ev, int x, int y);

bool ui_kb_touch(touch_event_t ev, int x, int y)
{
    if (s_card) return card_touch(ev, x, y);
    if (s_pad) return np_touch(ev, x, y);
    if (!s_kb) return false;
    if (ev != TOUCH_TAP) return true;          /* swallow swipes: no accidental home */
    int n = (int)strlen(s_text);
#ifdef BOARD_OUISPY_RECON
    if (y < KB_TOP && x>=LCD_W-90 && cpzActive()) {
        radioKeys.grant=radioKeys.grant ? 0 : (esp_random() | 1u);
        kb_draw_field();
        return true;
    }
#endif
    if (y < KB_TOP && x >= LCD_W-90 && groveKeys.connected(millis())) {
        groveKeys.armed = !groveKeys.armed;
        kb_draw_field();
        return true;
    }
    if (y >= KB_TOP && y < KB_BOT) {
        int r = (y - KB_TOP) / KB_KEY_H, c = x / KB_KEY_W;
        if (c < 0 || c > 9 || n >= s_max) return true;
        char ch = key_at(r, c);
        s_text[n] = ch;
        s_text[n + 1] = 0;
        shell_beep(2400, 8);
        kb_draw_field();
        return true;
    }
    if (y >= KB_BOT) {
        int at = 0;
        for (size_t i = 0; i < sizeof(k_bottom) / sizeof(k_bottom[0]); ++i) {
            if (x >= at && x < at + k_bottom[i].w) {
                switch (i) {
                    case 0: s_shift = (s_shift + 1) % 3; kb_draw_keys(); break;
                    case 1: if (n < s_max) { s_text[n] = ' '; s_text[n + 1] = 0; kb_draw_field(); } break;
                    case 2: if (n) { s_text[n - 1] = 0; kb_draw_field(); } break;
                    case 3: kb_close(false); break;
                    case 4: kb_close(true); break;
                }
                return true;
            }
            at += k_bottom[i].w;
        }
    }
    return true;
}

/* ------------------------------------------------------------- a key to read */
/* The keyboard's place, the whole screen: a title, the key large in lines of three of its groups
 * (each line ends in its '-': typed as it reads), digits in the accent as on the keyboard (a 0 and
 * an O never mix up), CANCEL and the action under it. */
#define CARD_BTN_H 28
#define CARD_BTN_Y (UI_BODY_H - CARD_BTN_H - 1)    /* 118: CANCEL and the action, above the bottom bar */
#define CARD_GROUPS 3

static void card_draw(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    int tw = LCD_W - 2 * UI_SAFE_X;
    uc_text_c(c, 0, LCD_W, 4, s_title, ui_fit(s_title, tw, 2), C_DIM);
    char lines[8][24];
    int nl = 0, g = 0, o = 0;
    for (const char *p = s_text; *p && nl < 8; ++p) {
        if (o < (int)sizeof lines[0] - 1) lines[nl][o++] = *p;
        if (*p == '-' && ++g == CARD_GROUPS) {
            lines[nl++][o] = 0;
            g = o = 0;
        }
    }
    if (o && nl < 8) lines[nl++][o] = 0;
    int size = 4, top = 18, room = CARD_BTN_Y - 4 - top;      /* four lines of size 4: 96 */
    for (int i = 0; i < nl; ++i) {
        int f = ui_fit(lines[i], tw, 4);
        if (f < size) size = f;
    }
    while (size > 2 && nl * (5 * size + 4) > room) --size;   /* a longer key: smaller, never under the buttons */
    int lh = 5 * size + 4;
    int y = top + (room - nl * lh) / 2;
    for (int i = 0; i < nl; ++i, y += lh) {
        int x = (LCD_W - shell_text_w(lines[i], size)) / 2;
        char one[2] = { 0, 0 };
        for (const char *p = lines[i]; *p; ++p) {
            one[0] = *p;
            uc_text(c, x, y, one, size, *p == '-' ? C_DIM : char_color(*p));
            x += 4 * size;
        }
    }
    int by = CARD_BTN_Y, half = LCD_W / 2;
    ui_button(c, 2, by, half - 4, CARD_BTN_H, UI_NORMAL, "CANCEL", C_TITLE, NULL, 0);
    ui_button(c, half + 2, by, half - 4, CARD_BTN_H, UI_LIVE, s_cardOk, ui_ink(UI_LIVE), NULL, 0);
    ui_push_all();
}

void ui_key_card(const char *title, const char *key, const char *okLabel, ui_kb_done_t done)
{
    cpzClose();
    s_kb = s_pad = false;
    s_card = true;
    s_title = title;
    s_cardOk = okLabel;
    s_done = done;
    snprintf(s_text, sizeof s_text, "%s", key ? key : "");
    card_draw();
}

static void card_close(bool ok)
{
    s_card = false;
    char key[sizeof s_text];             /* (done may open the keyboard, which takes s_text) */
    memcpy(key, s_text, sizeof key);
    memset(s_text, 0, sizeof s_text);    /* (a key: not left in RAM longer than it is needed) */
    if (s_done) s_done(key, ok);
    memset(key, 0, sizeof key);
}

static bool card_touch(touch_event_t ev, int x, int y)
{
    if (ev != TOUCH_TAP || y < CARD_BTN_Y) return true;   /* swallow the rest: no accidental home */
    card_close(x >= LCD_W / 2);
    return true;
}

void ui_kb_cancel(void)
{
    if (s_card) card_close(false);
    else if (s_pad) np_close(false);
    else if (s_kb) kb_close(false);
}
