/**
 * app_offensive.cpp - OFFENSIVE, a page of tiles behind a code, and SETTINGS > CODE, the pad
 * that unlocks it.
 *
 * CODE shows three keys, A, B and C, and nothing else. Every press beeps. The presses are
 * taken in order (code_seq.h): the code's next key lights red for a moment as it is pressed;
 * any other lights nothing and the code starts again from its first key, so what lit red is
 * exactly what counts. Mortal Kombat's blood code (A B A C A B B, on the Mega Drive / Genesis)
 * unlocks OFFENSIVE, kept in NVS (recon-ui/offensive) so it survives a restart, and says so
 * with the owl over the keys. Entered again it locks it again, with a grey flash and a
 * short higher tone, and the tile goes. RESET ALL erases NVS, so it locks it too.
 *
 * Unlocked, MODULES ends with the OFFENSIVE tile (launcher.cpp): the skull under a mushroom
 * cloud alone, no title, red in every theme. It opens this page, where the offensive modules
 * will go as tiles: there are none yet. Everything on it is red, whatever the theme.
 */
#include <Preferences.h>

#include "apps.h"
#include "code_seq.h"
#include "offensive.h"
#include "shell.h"
#include "ui_kit.h"
#include "ui_bar.h"
#include "ms_time.h"
#include "icon_owl_pop.h"
#include "owl_say.h"
#include "piezo_voice.h"
#include "talk_core.h"

/* -------------------------------------------------------------- the lock */
static int8_t s_unlocked = -1;                /* -1: not read from NVS yet */

bool offensive_unlocked(void)
{
    if (s_unlocked < 0) {                     /* once: MODULES asks each time it counts its tiles */
        Preferences p;
        s_unlocked = 0;
        if (p.begin("recon-ui", true)) {
            s_unlocked = p.getBool("offensive", false) ? 1 : 0;
            p.end();
        }
    }
    return s_unlocked > 0;
}

static void set_unlocked(bool on)
{
    s_unlocked = on ? 1 : 0;
    Preferences p;
    if (p.begin("recon-ui", false)) {
        p.putBool("offensive", on);
        p.end();
    }
}

/* ------------------------------------------------------------------ CODE */
/* Three square keys in a row, as wide as the MODULES tiles and in their columns, in the
 * middle of the screen. Like the tiles they take the theme: its accent frames them, its
 * title colour letters them. A right press lights its key red (red all over, a white letter)
 * for LIT_MS, or until the next press. */
#define PAD_W    100
#define PAD_H    100
#define PAD_GAP  5
#define PAD_X0   ((LCD_W - 3 * PAD_W - 2 * PAD_GAP) / 2)     /* 5 */
#define PAD_Y0   ((UI_BODY_H - PAD_H) / 2)                   /* 23: in the middle above the bottom bar */
#define PAD_S    8                                           /* the letters' size */
#define FLASH_MS 180                                         /* the flash that says the code took */
#define LIT_MS   350                                         /* a right key's red */

static bool s_pad, s_padDirty;
static code_seq_t s_seq;
static uint32_t s_flashMs;                    /* when the flash went up, 0 none */
static int s_lit = -1;                        /* the key lit red, -1 none */
static uint32_t s_litMs;
static uint32_t s_owlMs;                      /* the owl's visit began, 0 none */

/* ------------------------------------------------------------- the owl */
#define OWL_UP_MS   140                       /* up from the corner */
#define OWL_STAY_MS 900                       /* there, saying its word */
#define OWL_DOWN_MS 160                       /* and away */
#define OWL_ALL_MS  (OWL_UP_MS + OWL_STAY_MS + OWL_DOWN_MS)

/* Its word on the beeper, as TALK's voices play (piezo_voice.h): frame by frame, now. */
static void owl_say(void)
{
#if PIEZO_VOICE
    static uint8_t data[TALK_FRAME_N / 2];
    talk_adpcm_t enc;
    talk_adpcm_init(&enc);
    const uint8_t over = piezo_voice_next(nullptr);
    const int frames = OWL_SAY_N / TALK_FRAME_N;
    for (int i = 0; i < frames; ++i) {
        talk_frame_t f = {};
        f.codec = TALK_CODEC_ADPCM;
        f.seq = (uint16_t)i;
        f.st = enc;
        talk_adpcm_encode(&enc, k_owl_say + i * TALK_FRAME_N, TALK_FRAME_N, data);
        f.data = data;
        f.ndata = TALK_FRAME_N / 2;
        if (i == frames - 1) f.flags = TALK_F_END;
        piezo_voice_frame(f, over);           /* (its data is copied) */
    }
    piezo_voice_end(over);
#endif
}

/* How far up it is now, 0 (out of sight) to its height. */
static int owl_rise(uint32_t t)
{
    if (t < OWL_UP_MS) return (int)(ICON_OWL_POP_H * t / OWL_UP_MS);
    if (t < OWL_UP_MS + OWL_STAY_MS) return ICON_OWL_POP_H;
    if (t < OWL_ALL_MS) return (int)(ICON_OWL_POP_H * (OWL_ALL_MS - t) / OWL_DOWN_MS);
    return 0;
}

static void pad_paint(ui_canvas_t *c);
/* Rebuild the keypad and composite the owl before pushing a single frame. */
static void owl_draw(int rise, bool word)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    pad_paint(c);
    auto un = [](uint16_t v) { return (uint16_t)(v >> 8 | v << 8); };
    const uint16_t f = un(C_WHITE);
    const int fr = f >> 11, fg = f >> 5 & 63, fb = f & 31;
    const int in = ICON_OWL_POP_W * rise / ICON_OWL_POP_H;    /* as far in from the side as it is up */
    const int x0 = LCD_W - in, y0 = UI_BODY_H - rise;
    for (int y = 0; y < rise; ++y) {
        const int py = y0 + y;
        if (py < 0 || py >= LCD_H) continue;
        for (int x = 0; x < ICON_OWL_POP_W; ++x) {
            if (x0 + x >= LCD_W) break;
            const int a = k_icon_owl_pop[y * ICON_OWL_POP_W + x];
            if (!a) continue;
            const uint16_t b = un(c->px[py * LCD_W + x0 + x]);
            const int br = b >> 11, bg = b >> 5 & 63, bb = b & 31;
            const int r = (br * (15 - a) + fr * a) / 15, g = (bg * (15 - a) + fg * a) / 15, bl = (bb * (15 - a) + fb * a) / 15;
            c->px[py * LCD_W + x0 + x] = un((uint16_t)(r << 11 | g << 5 | bl));
        }
    }
    if (word) uc_text_r(c, x0 - 8, UI_BODY_H - 20, "TOASTY!", 3, C_WHITE);
    ui_push_all();
}

static void key_draw(ui_canvas_t *c, int i, bool lit)
{
    int x = PAD_X0 + i * (PAD_W + PAD_GAP), r[4];
    uint16_t bg = lit ? C_RED : rgb(K_NAVY), edge = lit ? C_RED : C_CYAN;
    uc_fill(c, x, PAD_Y0, PAD_W, PAD_H, bg);
    uc_frame(c, x, PAD_Y0, PAD_W, PAD_H, 1, edge);
    ui_corner_radii(x, PAD_Y0, PAD_W, PAD_H, r);
    uc_round(c, x, PAD_Y0, PAD_W, PAD_H, r, 1, bg, edge, C_BLACK);
    char k[2] = { (char)('A' + i), 0 };
    uc_text_c(c, x, PAD_W, PAD_Y0 + (PAD_H - 5 * PAD_S) / 2, k, PAD_S, lit ? C_WHITE : C_TITLE);
}

/* One key, lit or not, on the screen now (the rest stays as it is). */
static void key_show(int i, bool lit)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px || s_flashMs) return;          /* the flash's redraw draws it */
    key_draw(c, i, lit);
    ui_push(PAD_X0 + i * (PAD_W + PAD_GAP), PAD_Y0, PAD_W, PAD_H);
}

static void pad_paint(ui_canvas_t *c)
{
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    for (int i = 0; i < 3; ++i) key_draw(c, i, i == s_lit);
}

void code_pad_draw(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    s_padDirty = false;
    pad_paint(c);
    ui_push_all();
}

void code_pad_open(void)
{
    s_pad = true;
    s_padDirty = true;                        /* drawn on the first tick: the menu draws itself after a row's action */
    s_flashMs = 0;
    s_owlMs = 0;
    s_lit = -1;
    code_seq_reset(&s_seq);                   /* each visit starts afresh */
    shell_keypad(true);                       /* B B pressed quickly is two presses, not the double tap home */
}

bool code_pad_active(void) { return s_pad; }

void code_pad_close(void)
{
    if (!s_pad) return;
    s_pad = false;
    s_flashMs = 0;
    s_owlMs = 0;
    s_lit = -1;
    shell_keypad(false);
}

static void flash(uint16_t col)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    uc_fill(c, 0, 0, LCD_W, UI_BODY_H, col);          /* the screen above the bottom bar */
    ui_push_all();
    s_flashMs = ms_stamp(millis());
}

/* Forgiving, as on the home screen: anywhere counts, a tap goes to the key in its column. */
static int key_at(int x)
{
    int k = (x - PAD_X0 + PAD_GAP / 2) / (PAD_W + PAD_GAP);
    return k < 0 ? 0 : k > 2 ? 2 : k;
}

static void press(int k)
{
    code_seq_res_t r = code_seq_press(&s_seq, (char)('A' + k), CODE_BLOOD);
    if (r == CODE_SEQ_DONE) {
        s_lit = -1;
        bool on = !offensive_unlocked();
        set_unlocked(on);
        if (on) {                             /* unlocked: the owl comes up to say so */
            s_owlMs = ms_stamp(millis());
            owl_draw(0, false);
            owl_say();
        } else {
            flash(C_DARK);                    /* locked again: grey, a short higher tone */
            shell_beep(1200, 90);
        }
        return;
    }
    shell_beep(2400, 20);                     /* every press: a beep */
    if (s_lit >= 0 && (s_lit != k || r != CODE_SEQ_RIGHT)) key_show(s_lit, false);
    s_lit = -1;
    if (r == CODE_SEQ_RIGHT) {                /* the code's next key: red; a wrong one lights nothing */
        key_show(k, true);
        s_lit = k;
        s_litMs = millis();
    }
}

bool code_pad_touch(touch_event_t ev, int x, int y)
{
    (void)y;
    if (!s_pad) return false;
    if (s_owlMs) return true;                 /* the owl's moment: no presses */
    if (ev == TOUCH_TAP) press(key_at(x));
    return true;
}

void code_pad_tick(void)
{
    if (!s_pad) return;
    if (s_owlMs) {
        const uint32_t t = millis() - s_owlMs;
        if (t >= OWL_ALL_MS) {
            s_owlMs = 0;
            s_padDirty = true;
        } else {
            static int last = -1;
            const int rise = owl_rise(t);
            const bool word = t >= OWL_UP_MS && t < OWL_UP_MS + OWL_STAY_MS;
            if (rise != last || t < 40) owl_draw(rise, word);
            last = rise;
            return;
        }
    }
    if (s_flashMs && millis() - s_flashMs >= FLASH_MS) {
        s_flashMs = 0;
        s_padDirty = true;
    }
    if (s_lit >= 0 && millis() - s_litMs >= LIT_MS) {   /* a right key's red, for a moment */
        int k = s_lit;
        s_lit = -1;
        key_show(k, false);
    }
    if (s_padDirty) code_pad_draw();
}

/* ------------------------------------------------------------- OFFENSIVE */
static void off_draw(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    uc_text(c, UI_SAFE_X, 4, "OFFENSIVE", 2, C_RED);     /* where ui_header puts an app's name, red */
    /* where the modules' tiles go (ui_kit.h's 3 x 2 grid), saying there are none yet */
    const int x = UI_GX0, y = UI_GY0, w = LCD_W - 2 * UI_GX0, h = UI_GBOT - UI_GY0;
    int r[4];
    uc_fill(c, x, y, w, h, UI_NAVY);
    uc_frame(c, x, y, w, h, 1, C_RED);
    ui_corner_radii(x, y, w, h, r);
    uc_round(c, x, y, w, h, r, 1, UI_NAVY, C_RED, C_BLACK);
    uc_text_c(c, x, w, y + (h - 15) / 2, "NO MODULES YET", 3, C_RED);
    ui_push_all();
}

static void off_enter(void) { off_draw(); }

const App k_app_offensive = { "OFFENSIVE", off_enter, NULL, NULL, NULL, NULL };
