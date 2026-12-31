/**
 * app_flashlight.cpp - FLASHLIGHT: the back NeoPixel (LED2) as a flashlight, white or red, from the
 * least the LED shows to its most (torch_core.h: ten steps that look even, 1 to 255 of 255).
 *
 * The light is on while this screen is open. Opening it lights it, in the colour and at the level last
 * used (NVS recon-ui: fl_red, fl_lvl); leaving it, whichever way, puts it out (exit). On this screen
 * both NeoPixels' looks are dark and a touch lights nothing (feedback.cpp), so the one light is the one
 * asked for: red keeps eyes used to the dark. It shows at full scale whatever level SETTINGS > LED
 * gives the lights. The board's LED switch off (the top button twice, SETTINGS > LED OFF: rb_led.h)
 * puts it out with every other light, and LIGHT says MUTED until the switch comes back on, when it
 * lights again. The scanner and C5VRX show it (link_proto.h LINK_CMD_TORCH).
 *
 * One page of six buttons, laid out as a menu's (ui_menu.h: 3 x 2 of 100 x 61 above the bottom bar):
 *
 *     LIGHT ON/OFF     WHITE      RED
 *     DIMMER           LEVEL      BRIGHTER
 *
 * LEVEL is a ramp of ten bars, short to tall, lit up to the level, named MIN and MAX at the ends; a
 * tap on it takes the level under the finger (its left end MIN, its right end MAX). WHITE, RED,
 * DIMMER, BRIGHTER and LEVEL light it too if it was out. Two quick taps are two presses (DIMMER twice:
 * two steps), not the double tap to the main menu (shell_keypad). The hardware buttons work as in a
 * menu: USR2 highlights the next button, USR1 presses it (the first press shows where). The top button
 * held a second turns the screen off, as on the main menu, and the light stays on; held again, the
 * screen comes back (shell.cpp). A hold on the screen, a swipe down, or the bottom button twice goes
 * back out to the tiles and puts the light out.
 *
 * Console: torch [on|off|white|red|min|max|1-10]. `torch on` opens FLASHLIGHT, lit; `torch off` puts it
 * out (the screen stays); a colour or a level is kept, and shows at once while the screen is open.
 * Alone, it says what the light is and who shows it.
 */
#include <Preferences.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "apps.h"
#include "feedback.h"
#include "launcher.h"
#include "rb_led.h"     /* the LED switch: every light off, this one too */
#include "shell.h"
#include "torch_core.h"
#include "ui_kit.h"

#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console: the phone sees `torch` answer */

/* The grid, as a menu's of six (ui_menu.cpp) */
#define G_GAP 4
#define G_W   100
#define G_H   UI_TH                                       /* 61: down to the bottom bar */
#define G_X0  ((LCD_W - 3 * G_W - 2 * G_GAP) / 2)         /* 6 */
#define G_Y0  (UI_HDR_H + 3)

/* LEVEL's ramp: ten bars 7 px wide with 2 between, from 6 px tall to 33, standing 6 px over the
 * button's bottom */
#define R_BW    7
#define R_GAP   2
#define R_PITCH (R_BW + R_GAP)
#define R_W     (TORCH_LEVELS * R_BW + (TORCH_LEVELS - 1) * R_GAP)   /* 88 */
#define R_H0    6
#define R_DH    3
#define R_FOOT  6

enum { B_LIGHT, B_WHITE, B_RED, B_DIM, B_LEVEL, B_BRIGHT, B_COUNT };
/* USR2's round: LEVEL is left to the finger (DIMMER and BRIGHTER step it) */
static const int8_t k_round[] = { B_LIGHT, B_WHITE, B_RED, B_DIM, B_BRIGHT };
#define ROUND_N ((int)(sizeof k_round / sizeof k_round[0]))

static bool s_loaded;
static bool s_open;                    /* the screen is up: the light may be on only then */
static bool s_on;
static bool s_red;
static int s_level = TORCH_LEVEL_DFLT;
static int s_sel = -1;                 /* the button the hardware buttons picked, -1 none */
static bool s_dark_hold;               /* the top button held: the screen off at s_dark_at if still held */
static uint32_t s_dark_at;
static uint32_t s_drawn[B_COUNT];      /* what each button shows (sig), to draw only a change */

/* ------------------------------------------------------------ the light */
static void load(void)
{
    if (s_loaded) return;
    s_loaded = true;
    Preferences p;
    if (p.begin("recon-ui", true)) {
        s_level = torch_level_ok(p.getUChar("fl_lvl", TORCH_LEVEL_DFLT));
        s_red = p.getBool("fl_red", false);
        p.end();
    }
}

/* Kept as it changes (a full NVS keeps it till a restart: nothing to nag about) */
static void keep(const char *key, int v)
{
    Preferences p;
    if (!p.begin("recon-ui", false)) return;
    if (!strcmp(key, "fl_red")) p.putBool(key, v != 0);
    else p.putUChar(key, (uint8_t)v);
    p.end();
}

/* The light as it is now, to the C5 (feedback.cpp tells it, and again every second while lit). */
static void apply(void)
{
    fx_rgb_t c = { 0, 0, 0 };
    if (s_open && s_on) c = torch_colour(s_level, s_red);
    feedback_torch(c.r, c.g, c.b);
}

static void set_level(int l)
{
    l = torch_level_ok(l);
    if (l != s_level) {
        s_level = l;
        keep("fl_lvl", l);
    }
    s_on = true;
}

static void set_red(bool red)
{
    if (red != s_red) {
        s_red = red;
        keep("fl_red", red);
    }
    s_on = true;
}

/* ------------------------------------------------------------ drawing */
static void slot_rect(int k, int *x, int *y)
{
    *x = G_X0 + (k % 3) * (G_W + G_GAP);
    *y = G_Y0 + (k / 3) * (G_H + G_GAP);
}

/* What button k shows, as a number: 0 never (not drawn yet). */
static uint32_t sig(int k)
{
    uint32_t v = k == s_sel ? 1u : 0u;
    switch (k) {
    case B_LIGHT: v |= (uint32_t)s_on << 1 | (uint32_t)!rb_led_on() << 2; break;
    case B_WHITE:
    case B_RED: v |= (uint32_t)s_red << 1; break;
    case B_DIM: v |= (uint32_t)(s_level <= 1) << 1; break;
    case B_BRIGHT: v |= (uint32_t)(s_level >= TORCH_LEVELS) << 1; break;
    case B_LEVEL: v |= (uint32_t)s_level << 1; break;
    }
    return (v << 1) | 1u;
}

/* LEVEL: its name (MIN and MAX at the ends), and the ramp lit up to the level */
static void level_draw(ui_canvas_t *c, int x, int y, int state)
{
    ui_button_block(c, x, y, G_W, G_H, state);
    char t[12];
    if (s_level <= 1) snprintf(t, sizeof t, "MIN");
    else if (s_level >= TORCH_LEVELS) snprintf(t, sizeof t, "MAX");
    else snprintf(t, sizeof t, "LEVEL %d", s_level);
    uc_text_c(c, x, G_W, y + 5, t, 2, C_TITLE);
    const int bx = x + (G_W - R_W) / 2, foot = y + G_H - R_FOOT;
    for (int i = 0; i < TORCH_LEVELS; ++i) {
        int h = R_H0 + i * R_DH;
        uc_fill(c, bx + i * R_PITCH, foot - h, R_BW, h, i < s_level ? C_ACCENT : C_DARK);
    }
}

static void button_draw(int k)
{
    ui_canvas_t *c = ui_screen();
    int x, y;
    slot_rect(k, &x, &y);
    uc_fill(c, x, y, G_W, G_H, C_BLACK);
    const bool sel = k == s_sel;
    switch (k) {
    case B_LIGHT: {                               /* a switch, as a menu's: lit while on (and the lights are) */
        const bool shows = s_on && rb_led_on();
        ui_button(c, x, y, G_W, G_H, sel ? UI_SEL : shows ? UI_LIVE : UI_NORMAL, "LIGHT", C_TITLE,
                  !s_on ? "OFF" : shows ? "ON" : "MUTED", shows ? C_ACCENT : C_DIM);
        break;
    }
    case B_WHITE:
    case B_RED: {                                 /* the colour picked: lit */
        bool lit = (k == B_RED) == s_red;
        ui_button(c, x, y, G_W, G_H, sel ? UI_SEL : lit ? UI_LIVE : UI_NORMAL, k == B_RED ? "RED" : "WHITE", C_TITLE,
                  NULL, 0);
        break;
    }
    case B_DIM:
    case B_BRIGHT: {                              /* at its end: nothing further that way, a read-out's look */
        bool end = k == B_DIM ? s_level <= 1 : s_level >= TORCH_LEVELS;
        ui_button(c, x, y, G_W, G_H, sel ? UI_SEL : end ? UI_OFF : UI_NORMAL, k == B_DIM ? "DIMMER" : "BRIGHTER",
                  end ? C_DIM : C_TITLE, NULL, 0);
        break;
    }
    case B_LEVEL:
        level_draw(c, x, y, sel ? UI_SEL : UI_NORMAL);
        break;
    }
}

static void draw_all(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    uc_text(c, UI_SAFE_X, 4, "FLASHLIGHT", 2, C_CYAN);   /* where a menu's name goes */
    for (int k = 0; k < B_COUNT; ++k) {
        button_draw(k);
        s_drawn[k] = sig(k);
    }
    ui_push_all();
}

/* Only the buttons whose look changed, each sent on its own. */
static void refresh(void)
{
    if (!s_open || !ui_screen()->px) return;
    for (int k = 0; k < B_COUNT; ++k) {
        uint32_t s = sig(k);
        if (s == s_drawn[k]) continue;
        s_drawn[k] = s;
        button_draw(k);
        int x, y;
        slot_rect(k, &x, &y);
        ui_push(x, y, G_W, G_H);
    }
}

/* ------------------------------------------------------------ input */
/* The nearest button: the gaps and the panel's curved edges take taps too (as a menu's). */
static int hit(int x, int y)
{
    int col = (x - G_X0 + G_GAP / 2) / (G_W + G_GAP);
    if (x < G_X0) col = 0;
    if (col > 2) col = 2;
    return (y < G_Y0 + G_H + G_GAP / 2 ? 0 : 3) + col;
}

/* LEVEL's ramp under a finger at x: the bar there (left of the ramp MIN, right of it MAX). */
static int level_at(int x)
{
    int bx = G_X0 + (B_LEVEL % 3) * (G_W + G_GAP) + (G_W - R_W) / 2;
    if (x < bx) return 1;
    return torch_level_ok(1 + (x - bx) / R_PITCH);
}

/* A button pressed: x where the finger was (LEVEL's bar), -1 from the hardware buttons. */
static void press(int k, int x)
{
    switch (k) {
    case B_LIGHT: s_on = !s_on; break;
    case B_WHITE: set_red(false); break;
    case B_RED: set_red(true); break;
    case B_DIM: set_level(s_level - 1); break;
    case B_BRIGHT: set_level(s_level + 1); break;
    case B_LEVEL: set_level(x >= 0 ? level_at(x) : s_level % TORCH_LEVELS + 1); break;
    }
    apply();
    refresh();
}

static bool fl_touch(touch_event_t ev, int x, int y)
{
    if (ev != TOUCH_TAP) return true;             /* one page: a swipe does nothing (a hold is the shell's: back) */
    if (y < G_Y0 - 2) return true;                /* the header: nothing at the top level, as a menu's */
    press(hit(x, y), x);
    return true;
}

static bool fl_button(int btn, bool long_press)
{
    if (long_press) {                             /* own_button_holds: at BTN_HOLD_MS */
        if (btn == 1) {                           /* the bottom one: the screen off at a second, as the main menu's (fl_tick) */
            s_dark_hold = true;
            s_dark_at = millis() + (BTN_SCREEN_MS - BTN_HOLD_MS);
        }
        return true;
    }
    if (btn == 1) {                               /* USR2: the next button */
        int i = -1;
        for (int j = 0; j < ROUND_N; ++j)
            if (k_round[j] == s_sel) i = j;
        s_sel = k_round[(i + 1) % ROUND_N];
        refresh();
        return true;
    }
    if (s_sel < 0) {                              /* the first press shows where the buttons are */
        s_sel = k_round[0];
        refresh();
        return true;
    }
    press(s_sel, -1);
    return true;
}

/* The bottom button held a second: the screen off, the light on (the beep as the main menu's); let go
 * sooner, nothing. Held again with the screen off, the shell turns it on (HOLD_SCREEN). */
static void fl_tick(void)
{
    refresh();                                    /* LIGHT as the LED switch has it (the top button twice) */
    if (!s_dark_hold) return;
    if (!shell_button_held(1)) {
        s_dark_hold = false;
    } else if ((int32_t)(millis() - s_dark_at) >= 0) {
        s_dark_hold = false;
        shell_screen_set(false);
        shell_beep(700, 40);
    }
}

/* Opened: lit at once. Drawn again (a theme, the PIN box gone, `torch on` while up): as it is. */
static void fl_enter(void)
{
    load();
    if (!s_open) {
        s_open = true;
        s_on = true;
        s_sel = -1;
    }
    shell_keypad(true);                           /* two quick taps: two presses, not the way out */
    draw_all();
    apply();
}

static void fl_exit(void)
{
    s_open = false;
    s_on = false;
    s_sel = -1;
    s_dark_hold = false;
    apply();                                      /* out: the back is its look's again */
}

const App k_app_flashlight = { "FLASHLIGHT", fl_enter, fl_exit, fl_tick, fl_touch, fl_button, false, true, NULL, NULL };

/* ------------------------------------------------------------ console */
bool torch_console(const String &verb, const String &rest)
{
    if (verb != "torch") return false;
    load();
    String r = rest;
    r.trim();
    r.toLowerCase();
    if (r.length()) {
        bool num = r.length() <= 2 && isdigit((unsigned char)r[0]) && (r.length() == 1 || isdigit((unsigned char)r[1]));
        int n = num ? r.toInt() : 0;
        if (r == "on") {
            if (shell_active_app() != APP_IDX_flashlight) shell_launch(APP_IDX_flashlight);   /* lit as it opens */
            else s_on = true;
        } else if (r == "off") {
            s_on = false;
        } else if (r == "white" || r == "red") {
            set_red(r == "red");
        } else if (r == "min" || r == "max" || (num && n >= 1 && n <= TORCH_LEVELS)) {
            set_level(r == "min" ? 1 : r == "max" ? TORCH_LEVELS : n);
        } else {
            Serial.println("ERR usage: torch [on|off|white|red|min|max|1-10]");
            return true;
        }
        apply();
        refresh();
    }
    const bool lit = s_open && s_on;
    const bool muted = lit && !rb_led_on();
    const char *by = muted ? NULL : feedback_torch_by();
    Serial.printf("OK torch %s, %s, level %d of %d (%u of 255)%s%s\n", lit ? "on" : "off", s_red ? "red" : "white",
                  s_level, TORCH_LEVELS, (unsigned)torch_value(s_level),
                  !s_open ? " (FLASHLIGHT closed)" : !lit ? "" : muted ? ", dark: every light is off (led on)"
                  : by ? ", shown by " : ", no C5 to show it yet",
                  lit && by ? by : "");
    return true;
}
