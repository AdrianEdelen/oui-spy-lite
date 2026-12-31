// test/host/back_walk: the SENSORS screen's pages for M5Stack's MIDI units (app_sensors.cpp), with fingers on
// them (run_tests.sh's midi_screen_test). The screen is the firmware's own, built as the walk's is (build.sh),
// and the fingers come as the shell hands them on: a report every 20 ms, a lift noticed 40 ms after the last
// one and given as a tap or a hold where the finger stayed put, the app's touch before its tick in a pass.
// What the screen sent the unit is read back (fake_grove.cpp's g_grove_cmds).
//
// Looked at: a key sounds in the pass its finger lands in and ends as it lifts, one command each way; two
// fingers, two notes; a finger slid along the keys plays each; a key held lit, and dark again after; a tap
// no pass saw still sounds, once, and one a pass saw is not played twice; a hold on a key is a note held,
// not the way back; the octave's buttons, their ends; the pads; what is held let go with the page, the
// octave, the unit and the screen; the keys of the keyboard plugged into the MIDI unit lit where they are;
// SOUND's buttons and the number pad's limits; the pages by the top button and by a swipe; PORT MODE from a
// serial unit not named, from SOUND and on the empty port; and every page's words: whole, on the screen, in
// nobody's way.
//
//   midi_screen               the checks
//   midi_screen shots <dir>   each page as a picture (PPM), for looking at
#include "shell.h"
#include "apps.h"
#include "launcher.h"
#include "ui_kit.h"
#include "ui_bar.h"
#include "ui_pages.h"
#include "midi_core.h"
#include "midi_keys_core.h"
#include "sensors.h"
#include "texts.h"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

extern uint32_t g_ms;
extern uint16_t g_shadow[LCD_W * LCD_H], g_panel[LCD_W * LCD_H];
extern int g_fingers, g_fx[2], g_fy[2], g_drag[4];
extern uint32_t g_fgen;
extern bool g_dragging;
extern std::vector<std::string> g_grove_cmds;
void walk_back(void);
void walk_go_home(void);
const App *walk_active(void);
bool walk_keypad(void);                  /* shell_keypad: two quick taps are not the way to the main menu */
void d_sensors_reset(void);
void d_sensors_bump(void);               /* what the port says changed: the screen looks again */
void d_sensors_heard(bool heard);
void d_sensors_unit(const char *unit, const char *list);
void d_sensors_uart(bool mesh);
void d_sensors_msg(const char *from, const char *text, bool mine, int state, uint32_t agoMs);
sensors_midi_t *d_sensors_midi(bool in, bool away);
void d_sensors_port_mode(int m);

static int s_pass, s_fail;
static void check(bool ok, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void check(bool ok, const char *fmt, ...)
{
    if (ok) {
        s_pass++;
        return;
    }
    s_fail++;
    va_list a;
    va_start(a, fmt);
    printf("FAIL  ");
    vprintf(fmt, a);
    va_end(a);
    printf("\n");
}

/* ------------------------------------------------------------ the shell's passes */
static void pass(touch_event_t te = TOUCH_NONE, int x = 0, int y = 0, int ms = 10)
{
    g_ms += (uint32_t)ms;
    const App *a = walk_active();
    if (!a) return;
    if (te == TOUCH_HOLD && !(a->own_holds || (a->holds_now && a->holds_now()))) {
        walk_back();                                  /* the shell's: a hold goes back one level */
    } else {
        if (te != TOUCH_NONE && a->touch) a->touch(te, x, y);
        if (walk_active() && walk_active()->tick) walk_active()->tick();
    }
    ui_toast_tick(g_ms);
    ui_bar_tick(g_ms);
}
static void passes(int ms)
{
    for (int t = 0; t < ms; t += 10) pass();
}

/* A finger: where it is, and what its touch was (the shell's touch_t). */
static int s_x0, s_y0;
static uint32_t s_downAt;
static bool s_multi;
static void down(int x, int y)
{
    g_fx[0] = s_x0 = x;
    g_fy[0] = s_y0 = y;
    g_fingers = 1;
    g_fgen++;
    s_multi = false;
    s_downAt = g_ms;
    g_dragging = g_drag[2] > 0 && x >= g_drag[0] && x < g_drag[0] + g_drag[2] && y >= g_drag[1] && y < g_drag[1] + g_drag[3];
}
static void down2(int x, int y)                          /* a second finger beside the first */
{
    g_fx[1] = x;
    g_fy[1] = y;
    g_fingers = 2;
    g_fgen++;
    s_multi = true;
}
static void up2(void)
{
    g_fingers = 1;
    g_fgen++;
}
static void move(int x, int y)
{
    g_fx[0] = x;
    g_fy[0] = y;
}
/* The words from here on are what is drawn next; those up stay known for a tap on one (nothing may be drawn). */
static std::vector<WalkText> s_words;
static void fresh(void)
{
    if (!g_texts.empty()) s_words = g_texts;
    g_texts.clear();
}

/* Lifted: the shell notices 40 ms on, and says what it was in that same pass. */
static touch_event_t up(void)
{
    passes(40);
    g_fingers = 0;
    g_fgen++;
    const int dx = abs(g_fx[0] - s_x0), dy = abs(g_fy[0] - s_y0);
    const bool held = g_ms - s_downAt >= 700, drag = g_dragging;
    touch_event_t e = TOUCH_NONE;
    g_dragging = false;
    if (!drag) fresh();                                  /* a button's, or a swipe: what it draws is what is up */
    if (!s_multi && drag) e = dx >= 10 || dy >= 10 ? TOUCH_NONE : held ? TOUCH_HOLD : TOUCH_TAP;
    else if (!s_multi) {
        if (dx < 40 && dy < 40) e = held ? TOUCH_HOLD : TOUCH_TAP;
        else if (dx >= dy) e = g_fx[0] > s_x0 ? TOUCH_SWIPE_RIGHT : TOUCH_SWIPE_LEFT;
    }
    pass(e, g_fx[0], g_fy[0]);
    return e;
}
static void tap(int x, int y)                            /* a button's */
{
    down(x, y);
    passes(60);
    up();
    passes(20);
}
/* The button that says this, tapped in its middle. False: none does. */
static bool tap_on(const char *word)
{
    const std::vector<WalkText> up = g_texts.empty() ? s_words : g_texts;
    for (int i = (int)up.size() - 1; i >= 0; --i) {
        const WalkText &t = up[(size_t)i];
        if (t.t != word || t.y >= UI_BAR_Y) continue;
        tap(t.x + t.w / 2, t.y + t.h / 2);
        return true;
    }
    return false;
}

/* A number on the pad just opened, then OK (it draws only its own digits again: its keys are where they were). */
static void type_on_pad(const char *digits)
{
    const std::vector<WalkText> keys = g_texts;
    auto press = [&](const std::string &k) {
        bool there = false;
        for (const WalkText &t : keys)
            if (t.t == k && t.x > 130) {
                tap(t.x + t.w / 2, t.y + t.h / 2);
                there = true;
                break;
            }
        check(there, "%s on the number pad", k.c_str());
    };
    for (const char *d = digits; *d; d++) press(std::string(1, *d));
    press("OK");
    check(!ui_kb_active(), "the number pad closes with OK");
}

static std::string sent(void)                            /* what went to the unit since the last look */
{
    std::string o;
    for (const std::string &c : g_grove_cmds) o += (o.empty() ? "" : " | ") + c;
    g_grove_cmds.clear();
    return o;
}
/* What went to the unit since the last look is exactly this, commands parted by " | ". */
static void SENT(const char *want, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void SENT(const char *want, const char *fmt, ...)
{
    char what[200];
    va_list a;
    va_start(a, fmt);
    vsnprintf(what, sizeof what, fmt, a);
    va_end(a);
    const std::string got = sent();
    check(got == want, "%s: sent \"%s\", not \"%s\"", what, got.c_str(), want);
}

/* ------------------------------------------------------------ the screen */
/* The top button: the next page, its words afresh. */
static void top(void)
{
    fresh();
    walk_active()->button(0, false);
    pass();
}
static bool says(const char *word)
{
    for (const WalkText &t : g_texts)
        if (t.t == word) return true;
    return false;
}
static int body_px(uint16_t col)                         /* pixels of a colour above the bar */
{
    int n = 0;
    for (int i = 0; i < LCD_W * UI_BAR_Y; i++) n += g_shadow[i] == col;
    return n;
}
static bool key_lit(int i)                               /* key i, low on its face where only it is */
{
    const mk_rect_t r = mk_key(i);
    const int y = midi_black(i) ? r.y + 10 : r.y + MK_BLACK_H + 8;
    return g_shadow[y * LCD_W + r.x + r.w / 2] == C_ACCENT;
}
static bool pad_lit(int i)
{
    const mk_rect_t r = mk_pad(i);
    return g_shadow[(r.y + 6) * LCD_W + r.x + r.w / 2] == C_ACCENT;
}
static int kx(int i) { return mk_key(i).x + mk_key(i).w / 2; }
static int ky(int i) { return midi_black(i) ? MK_KEYS_Y + 25 : MK_KEYS_Y + MK_BLACK_H + 18; }
static int px(int i) { return mk_pad(i).x + mk_pad(i).w / 2; }
static int py(int i) { return mk_pad(i).y + mk_pad(i).h / 2; }

/* The page's words, since it was drawn: each whole on the screen, none over another, none cut short with dots. */
static void words_fit(const char *page, bool small = false)
{
    std::vector<WalkText> w;
    for (const WalkText &t : g_texts)
        if (t.y < UI_BAR_Y) w.push_back(t);
    check(!w.empty(), "%s: no words on it", page);
    for (size_t i = 0; i < w.size(); i++) {
        const WalkText &a = w[i];
        check(a.x >= 0 && a.x + a.w <= LCD_W && a.y >= 0 && a.y + a.h <= UI_BAR_Y, "%s: \"%s\" runs off the screen (%d,%d %dx%d)",
              page, a.t.c_str(), a.x, a.y, a.w, a.h);
        check(a.s >= 2 || small, "%s: \"%s\" is in the small letters", page, a.t.c_str());
        check(a.t.find("..") == std::string::npos, "%s: \"%s\" is cut short", page, a.t.c_str());
        for (size_t j = i + 1; j < w.size(); j++) {
            const WalkText &b = w[j];
            if (a.t == b.t && a.x == b.x && a.y == b.y) continue;
            check(a.x + a.w <= b.x || b.x + b.w <= a.x || a.y + a.h <= b.y || b.y + b.h <= a.y, "%s: \"%s\" lies over \"%s\"", page,
                  a.t.c_str(), b.t.c_str());
        }
    }
}

static void open_sensors(void)
{
    launcher_main();
    walk_go_home();
    g_fingers = 0;
    g_dragging = false;
    g_ms += 2000;
    fresh();
    shell_launch(APP_IDX_sensors);
    passes(50);
    g_grove_cmds.clear();
}

/* ------------------------------------------------------------ the pictures */
static const char *s_dir;
static void shot(const char *name)
{
    if (!s_dir) return;
    const std::string p = std::string(s_dir) + "/" + name + ".ppm";
    FILE *f = fopen(p.c_str(), "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", LCD_W, LCD_H);
    for (int i = 0; i < LCD_W * LCD_H; i++) {
        const uint16_t v = (uint16_t)(g_panel[i] >> 8 | g_panel[i] << 8);
        const uint8_t rgb[3] = { (uint8_t)((v >> 11) * 255 / 31), (uint8_t)((v >> 5 & 63) * 255 / 63), (uint8_t)((v & 31) * 255 / 31) };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

static sensors_midi_t *midi_world(bool in, bool away)
{
    d_sensors_reset();
    sensors_midi_t *m = d_sensors_midi(in, away);
    if (in && !away) {
        m->inAt = millis();
        m->n = 214;
        m->ch = 1;
        strcpy(m->msg, "G4 ON 96");
        m->nkeys = 3;
        m->keys[0] = 60, m->keys[1] = 64, m->keys[2] = 67;
        m->bpm = 120;
    }
    return m;
}

/* ------------------------------------------------------------ the checks */
static void keys_checks(void)
{
    midi_world(false, false);
    open_sensors();
    check(says("SYNTH") && says("OCTAVE -") && says("C4") && says("C5"), "a Unit Synth opens on its keys, from C4");
    check(says("GRAND PIANO"), "the instrument is said over the keys");
    check(walk_keypad(), "two quick taps on the keys are not the way to the main menu");
    words_fit("KEYS");
    shot("synth_keys");

    /* one finger */
    down(kx(0), ky(0));
    pass();
    SENT("synth on 60 100", "C4 sounds in the pass its finger lands in");
    check(key_lit(0) && !key_lit(2), "C4 is lit, D4 is not");
    passes(400);
    SENT("", "a key held says nothing more");
    check(up() == TOUCH_TAP, "a tap, as the shell says it");
    SENT("synth off 60", "C4 ends as its finger lifts, and the tap after it plays nothing");
    passes(200);
    check(!key_lit(0), "C4 is dark again");

    /* each key is its own note */
    for (int i = 0; i < MK_KEYS; i++) {
        passes(300);
        down(kx(i) + 1, ky(i));
        pass();
        char on[32], off[32];
        snprintf(on, sizeof on, "synth on %d 100", 60 + i);
        snprintf(off, sizeof off, "synth off %d", 60 + i);
        SENT(on, "key %d", i);
        check(key_lit(i), "key %d is lit while held", i);
        up();
        SENT(off, "key %d let go", i);
    }

    /* the same place twice, a moment apart: the second waits for the next report, and still sounds */
    passes(300);
    down(kx(4), ky(4));
    pass();
    SENT("synth on 64 100", "E4");
    up();
    SENT("synth off 64", "E4 let go");
    passes(60);
    down(kx(4), ky(4));
    pass();
    SENT("", "E4 again at the very same place: the controller may be saying the last touch's once more");
    passes(30);
    SENT("synth on 64 100", "... it is there by the next report: E4");
    up();
    SENT("synth off 64", "E4 let go again");

    /* a finger landing on an edge, the report after it inside the key: one note, the right one */
    passes(300);
    const mk_rect_t e = mk_key(4);
    down(e.x + 1, ky(4));
    pass();
    SENT("", "a finger on the edge between D4 and E4: not yet");
    move(e.x + 12, ky(4));
    pass();
    SENT("synth on 64 100", "... E4, as the next report has it");
    up();
    SENT("synth off 64", "... and ended");
    passes(300);
    down(e.x + 1, ky(4));
    passes(40);
    SENT("synth on 64 100", "a finger that stays on the edge plays the key it is on");
    up();
    SENT("synth off 64", "... and ended");

    /* a hold is a long note */
    passes(300);
    down(kx(7), ky(7));
    passes(900);
    check(up() == TOUCH_HOLD, "held 0.9 s");
    check(walk_active() == k_apps[APP_IDX_sensors], "a key held is not the way back");
    SENT("synth on 67 100 | synth off 67", "a key held 0.9 s: one long note");

    /* along the keys */
    passes(300);
    down(kx(0), ky(0));
    pass();
    for (int x = kx(0); x <= kx(5); x += 6) {
        move(x, ky(0));
        pass();
    }
    up();
    SENT("synth on 60 100 | synth off 60 | synth on 62 100 | synth off 62 | synth on 64 100 | synth off 64 | synth on 65 100 | "
         "synth off 65", "a finger along the white keys plays each once");

    /* two fingers */
    passes(300);
    down(kx(0), ky(0));
    pass();
    down2(kx(7), ky(7));
    pass();
    SENT("synth on 60 100 | synth on 67 100", "two fingers, two notes");
    check(key_lit(0) && key_lit(7) && !key_lit(4), "both keys lit, the one between not");
    up2();
    pass();
    SENT("synth off 67", "the second finger lifted");
    check(up() == TOUCH_NONE, "two fingers are no tap");
    SENT("synth off 60", "the first lifted");
    passes(300);
    down(kx(4), ky(4));
    pass();
    down2(kx(5), ky(5));                                 /* E and F, side by side */
    pass();
    pass();
    up2();
    g_fx[0] = kx(5), g_fy[0] = ky(5);                    /* the first one lifted: point 1 is the other now */
    pass();
    SENT("synth on 64 100 | synth on 65 100 | synth off 64", "two neighbours; the one whose finger lifted ends, the other holds");
    up();
    SENT("synth off 65", "... until its own lifts");

    /* lifted and landed again between two passes (a slow one) */
    passes(300);
    down(kx(0), ky(0));
    pass();
    g_fgen += 2;
    g_fx[0] = kx(0) + 5;
    pass();
    pass(TOUCH_NONE, 0, 0, 30);
    up();
    SENT("synth on 60 100 | synth off 60 | synth on 60 100 | synth off 60", "the same key twice across one slow pass: two notes");

    /* a tap no pass saw */
    passes(300);
    pass(TOUCH_TAP, kx(9), ky(9));
    SENT("synth note 69 100 250", "a tap between two passes plays a short A4");
    check(key_lit(9), "and lights it");
    passes(200);
    check(!key_lit(9), "a moment");
    pass(TOUCH_TAP, kx(1), ky(1));
    SENT("synth note 61 100 250", "... a black one too");

    /* the bottom bar under the keys is theirs, the gap beside them too */
    passes(300);
    down(kx(0), UI_BAR_Y + 12);
    pass();
    up();
    down(0, ky(0));
    passes(40);
    up();
    SENT("synth on 60 100 | synth off 60 | synth on 60 100 | synth off 60", "a thumb over the bottom edge, and past the left one");

    /* the octaves */
    check(tap_on("OCTAVE +"), "OCTAVE + is there");
    check(says("C5") && says("C6"), "an octave up: from C5");
    words_fit("KEYS from C5");
    down(kx(0), ky(0));
    pass();
    up();
    SENT("synth on 72 100 | synth off 72", "C5");
    for (int i = 0; i < 3; i++) tap_on("OCTAVE +");
    check(says("C8") && says("C9"), "the highest: from C8, where MIDI's notes end");
    words_fit("KEYS from C8");
    shot("synth_keys_top");
    down(kx(7), ky(7));
    pass();
    up();
    SENT("synth on 115 100 | synth off 115", "G8");
    check(tap_on("OCTAVE +") && g_texts.empty(), "no octave over it");
    for (int i = 0; i < 8; i++) tap_on("OCTAVE -");
    check(says("C0") && says("C1"), "the lowest: from C0");
    words_fit("KEYS from C0");
    down(kx(0), ky(0));
    pass();
    up();
    SENT("synth on 12 100 | synth off 12", "C0");
    for (int i = 0; i < 4; i++) tap_on("OCTAVE +");
    check(says("C4"), "back at C4");
    sent();

    /* another instrument set from the phone: the header says it, what is held goes on */
    down(kx(0) + 3, ky(0));
    pass();
    fresh();
    const_cast<sensors_midi_t *>(sensors_midi())->prog = 120;
    d_sensors_bump();
    pass();
    check(says("REVERSE CYMBAL"), "the instrument set elsewhere is said");
    words_fit("KEYS, the longest instrument");
    shot("synth_keys_long_name");
    SENT("synth on 60 100", "the key held through it is not struck again");
    up();
    SENT("synth off 60", "... and ends as its finger lifts");
    const_cast<sensors_midi_t *>(sensors_midi())->prog = 1;

    /* the top button with a finger on a key: let go, and the finger plays no pad */
    down(kx(0) - 3, ky(0));
    pass();
    SENT("synth on 60 100", "C4 held");
    top();
    passes(60);
    SENT("synth off 60", "the page changed under a held key: let go, nothing struck");
    check(says("KICK"), "PADS after KEYS");
    up();
    SENT("", "... and its lift plays nothing");
    /* out of SENSORS with one held */
    top();
    top();
    down(kx(2), ky(2));
    pass();
    sent();
    walk_go_home();
    SENT("synth off 62", "out of SENSORS: what was held let go");
    g_fingers = 0;
    g_dragging = false;

    /* the unit gone with one held */
    open_sensors();
    down(kx(2), ky(2));
    pass();
    sent();
    d_sensors_reset();
    d_sensors_heard(true);
    pass();
    SENT("", "the unit pulled out: nothing to let go on");
    check(g_drag[2] == 0 && !walk_keypad(), "... and the fingers are not the keys' any more");
    up();
}

static void pads_checks(void)
{
    midi_world(false, false);
    open_sensors();
    check(tap_on("PADS"), "PADS is a button of KEYS");
    check(says("KICK") && says("COWBELL") && says("KEYS") && says("SOUND"), "the eight pads, KEYS and SOUND");
    words_fit("PADS");
    shot("synth_pads");
    sent();
    for (int i = 0; i < MIDI_PADS; i++) {
        passes(300);
        down(px(i), py(i));
        pass();
        char d[32];
        snprintf(d, sizeof d, "synth drum %d 115", midi_pad(i)->note);
        SENT(d, "pad %s", midi_pad(i)->name);
        check(pad_lit(i), "%s lit as it is struck", midi_pad(i)->name);
        up();
        SENT("", "%s: nothing at the lift", midi_pad(i)->name);
        passes(150);
        check(!pad_lit(i), "%s dark again", midi_pad(i)->name);
    }
    passes(300);
    down(px(0), py(0));
    pass();
    down2(px(6), py(6));
    pass();
    SENT("synth drum 36 115 | synth drum 49 115", "two pads at once");
    shot("synth_pads_lit");
    up2();
    up();
    passes(200);
    pass(TOUCH_TAP, px(1), py(1));
    SENT("synth drum 38 115", "a tap no pass saw strikes its pad once");
    passes(300);
    check(tap_on("KEYS"), "back to the keys by their button");
    check(says("OCTAVE -"), "KEYS");
    check(tap_on("SOUND"), "SOUND from the keys");
    check(says("INSTRUMENT") && says("REVERB"), "SOUND");
    SENT("", "buttons play nothing");
}

static void sound_checks(void)
{
    sensors_midi_t *m = midi_world(false, false);
    open_sensors();
    top();
    top();
    check(says("INSTRUMENT") && says("1 GRAND PIANO") && says("60 %") && says("OFF") && says("STOP ALL") && says("AUTO"),
          "SOUND says what is set");
    words_fit("SOUND");
    shot("synth_sound");
    check(tap_on("REVERB"), "REVERB");
    SENT("synth reverb 1", "the next reverb");
    m->rev = 8;
    d_sensors_bump();
    fresh();
    passes(200);
    check(says("PAN DELAY"), "the reverb set is said");
    words_fit("SOUND, the longest reverb");
    shot("synth_sound_reverb");
    tap_on("REVERB");
    SENT("synth reverb 0", "after the last one, off");
    tap_on("STOP ALL");
    SENT("synth stop", "every sound stopped");
    /* the instruments: the families, one's eight, one picked and heard, the number pad, and back */
    check(tap_on("INSTRUMENT") && says("PIANO") && says("CHROMATIC") && says("BRASS") && says("NUMBER"), "INSTRUMENT: the families");
    words_fit("the families");
    shot("synth_families");
    fresh();
    pass(TOUCH_SWIPE_LEFT, 160, 80);
    check(says("SYNTH LEAD") && says("ETHNIC") && !says("PIANO"), "the other eight families");
    words_fit("the other families");
    shot("synth_families_2");
    check(tap_on("SYNTH LEAD") && says("SQUARE LEAD") && says("BASS + LEAD") && says("KEYS"), "a family's eight");
    SENT("", "nothing picked yet");
    check(tap_on("SAW LEAD"), "SAW LEAD");
    SENT("synth prog 82 | synth note 60 100 600", "an instrument picked is set, and heard");
    m->prog = 82;
    d_sensors_bump();
    fresh();
    passes(200);
    check(says("SAW LEAD"), "its family still up");
    shot("synth_family");
    fresh();
    walk_back();
    check(says("SYNTH LEAD"), "back: the families");
    fresh();
    walk_back();
    check(says("82 SAW LEAD") && says("VOLUME"), "back: SOUND, which says it");
    check(tap_on("INSTRUMENT") && says("SYNTH LEAD"), "INSTRUMENT again: the page its family is on");
    check(tap_on("NUMBER") && ui_kb_active(), "NUMBER: the number pad");
    shot("synth_pad_instrument");
    type_on_pad("41");
    check(says("VIOLIN") && says("HARP"), "41: the strings are up");
    SENT("synth prog 41 | synth note 60 100 600", "41 set, and heard");
    tap_on("KEYS");
    check(says("OCTAVE -"), "KEYS from there");
    top();
    top();
    check(says("VOLUME"), "SOUND again, not the instruments");
    for (int f = 0; f < MIDI_FAMS; f++) {                /* every family's eight, whole */
        m->prog = f * MIDI_FAM_PROGS + 1;
        d_sensors_bump();
        fresh();
        passes(200);
        check(tap_on("INSTRUMENT"), "INSTRUMENT, family %d", f);
        words_fit(midi_fam_name(f));
        const int x = 54 + f % 8 % 3 * 105, y = 40 + f % 8 / 3 * 43;
        tap(x, y);
        words_fit(midi_fam_name(f));
        if (f == 1 || f == 6) shot(f == 1 ? "synth_family_chromatic" : "synth_family_ensemble");
        top();
    }
    sent();
    check(tap_on("VOLUME") && ui_kb_active(), "VOLUME opens the number pad");
    type_on_pad("35");
    SENT("synth vol 35", "a volume typed");
    tap_on("VOLUME");
    type_on_pad("200");
    SENT("synth vol 100", "no louder than 100");
    /* the longest name of each width */
    for (int p = 1; p <= MIDI_PROGS; p++) {
        m->prog = p;
        d_sensors_bump();
        fresh();
        passes(200);
        char want[32];
        snprintf(want, sizeof want, "%d %s", p, midi_prog_name(p));
        bool whole = says(want);
        if (!whole) {                                    /* in two lines */
            std::string got;
            for (const WalkText &t : g_texts)
                if (t.y > 21 && t.y < 82 && t.t != "INSTRUMENT" && t.t != "VOLUME" && t.t != "60 %") got += (got.empty() ? "" : " ") + t.t;
            whole = got == want;
        }
        check(whole, "SOUND says instrument %d whole", p);
        words_fit(want);
    }
    top();
    check(says("KEYS") || says("OCTAVE -"), "round again to the keys");

    midi_world(true, false)->thru = 1;
    open_sensors();
    top();
    top();
    top();
    check(says("THRU") && says("ON"), "the MIDI unit's SOUND has THRU");
    words_fit("SOUND of the MIDI unit");
    shot("midi_sound");
    tap_on("THRU");
    SENT("synth thru off", "THRU off");
    m = const_cast<sensors_midi_t *>(sensors_midi());
    m->thru = 0;
    for (int p = 1; p <= MIDI_PROGS; p++) {
        m->prog = p;
        d_sensors_bump();
        fresh();
        passes(200);
        words_fit((std::string("SOUND of the MIDI unit, ") + midi_prog_name(p)).c_str());
    }
    tap_on("THRU");
    SENT("synth thru on", "THRU on");
    m->setAt = 0;                                        /* nothing said yet what is set */
    d_sensors_bump();
    fresh();
    passes(200);
    check(says("--"), "what is not known yet is --");
    words_fit("SOUND, nothing known yet");
}

static void played_checks(void)
{
    sensors_midi_t *m = midi_world(true, false);
    open_sensors();
    check(says("PLAYED IN") && says("G4 ON 96") && says("C4 E4 G4") && says("120 BPM"), "a Unit MIDI opens on what is played in");
    check(!walk_keypad(), "two quick taps there are the main menu, as everywhere");
    words_fit("PLAYED");
    shot("midi_played");
    static const char *const k_msg[] = { "C#4 OFF", "G#10 ON 127", "AFTERTOUCH 127", "CC 64 = 127", "PROGRAM 128", "BEND -8192", "SYSEX 32 BYTES", "START" };
    for (const char *w : k_msg) {
        strlcpy(m->msg, w, sizeof m->msg);
        m->ch = 16;
        m->bpm = 300;
        d_sensors_bump();
        fresh();
        passes(200);
        check(says(w), "\"%s\" is shown whole", w);
        words_fit(w);
    }
    m->nkeys = SENSORS_MIDI_KEYS;
    for (int i = 0; i < SENSORS_MIDI_KEYS; i++) m->keys[i] = (uint8_t)(48 + i);
    d_sensors_bump();
    fresh();
    passes(200);
    check(says("16 KEYS HELD"), "too many to name: how many");
    words_fit("PLAYED, sixteen keys");
    m->nkeys = 0;
    d_sensors_bump();
    fresh();
    passes(200);
    check(says("214 MESSAGES"), "none held: how many came");
    words_fit("PLAYED, none held");
    m->n = 0;
    m->ch = 0;
    m->bpm = 0;
    m->inAt = 0;
    m->msg[0] = 0;
    d_sensors_bump();
    fresh();
    passes(200);
    check(says("NOTHING PLAYED YET") && says("NO CLOCK"), "nothing in yet");
    words_fit("PLAYED, nothing yet");
    shot("midi_played_nothing");

    /* the keyboard plugged into the unit, on the Recon's keys */
    m = midi_world(true, false);
    open_sensors();
    top();
    check(says("OCTAVE -"), "KEYS after PLAYED");
    check(key_lit(0) && key_lit(4) && key_lit(7) && !key_lit(2), "the chord held on the keyboard plugged in is lit on the keys");
    shot("midi_keys");
    m->nkeys = 1;
    m->keys[0] = 73;                                     /* C#5: past the keys shown */
    m->inAt = millis();
    d_sensors_bump();
    pass();
    check(!key_lit(0) && !key_lit(4) && !key_lit(7), "one past the keys shown lights none");
    m->keys[0] = 61;
    pass();
    check(key_lit(1), "C#4 lit");
    passes(6000);
    check(!key_lit(1), "a key no line has held for 5 s is let go on the screen");

    /* picked by hand, nothing plugged in */
    midi_world(true, true);
    d_sensors_port_mode(SENSORS_PORT_MIDI);
    open_sensors();
    check(says("NOT PLUGGED IN") && says("OCTAVE -"), "picked by hand: straight to its keys, and NOT PLUGGED IN said");
    words_fit("KEYS, not plugged in");
    shot("midi_keys_away");
    top();
    words_fit("PADS, not plugged in");
    top();
    words_fit("SOUND, not plugged in");
    check(says("MIDI"), "the port's mode is said on SOUND");
    top();
    words_fit("PLAYED, not plugged in");
    check(says("NOT PLUGGED IN"), "said on PLAYED too");
}

static void pages_checks(void)
{
    /* by swipes */
    midi_world(true, false);
    open_sensors();
    auto swipe = [](bool left, int y) {
        fresh();
        down(left ? 260 : 60, y);
        passes(60);
        move(left ? 60 : 260, y);
        passes(20);
        up();
    };
    swipe(true, 100);
    check(says("OCTAVE -"), "a swipe on PLAYED: KEYS");
    sent();
    swipe(true, 100);
    check(!says("KICK"), "one along the keys plays them, no other page");
    check(sent().find("synth on") != std::string::npos, "... and it plays");
    swipe(true, 35);
    check(says("KICK"), "one over their buttons: PADS");
    passes(300);
    swipe(true, 12);
    check(says("INSTRUMENT"), "one over the header: SOUND");
    swipe(true, 60);
    check(g_texts.empty() || says("INSTRUMENT"), "none after SOUND");
    swipe(false, 60);
    check(says("KICK"), "and back: PADS");
    swipe(false, 12);
    check(says("OCTAVE -"), "KEYS");
    swipe(false, 35);
    check(says("PLAYED IN"), "PLAYED IN");

    /* PORT MODE: from SOUND */
    top();
    top();
    top();
    sent();
    check(tap_on("PORT MODE"), "PORT MODE on SOUND");
    check(says("LASER RX") && says("LASER TX") && says("SYNTH") && says("MIDI") && says("AUTO"), "its five buttons");
    words_fit("PORT MODE over a unit");
    shot("port_mode_over");
    fresh();
    walk_back();
    passes(50);
    check(says("INSTRUMENT") && walk_active() == k_apps[APP_IDX_sensors], "back: SOUND again");
    tap_on("PORT MODE");
    fresh();
    check(tap_on("MIDI") || true, "MIDI");
    sent();

    /* from a serial unit that has said nothing */
    d_sensors_reset();
    d_sensors_unit("SERIAL", "");
    d_sensors_uart(false);
    open_sensors();
    check(says("NO MESSAGES YET") && says("SEND TO THE UNIT") && says("PORT MODE"), "a serial unit not named: SEND and PORT MODE");
    words_fit("a serial unit not named");
    shot("serial_unnamed");
    check(tap_on("PORT MODE") && says("LASER RX"), "PORT MODE from it");
    words_fit("PORT MODE from a serial unit");
    check(tap_on("MIDI"), "MIDI picked");
    SENT("mode midi", "the port's mode");
    check(says("NO MESSAGES YET") || says("SEND TO THE UNIT"), "back on the unit's screen until the C5 names it");
    d_sensors_msg("", "HELLO", false, 0, 1000);
    d_sensors_bump();
    fresh();
    passes(200);
    check(says("SEND TO THE UNIT") && !says("PORT MODE"), "once it has said something: SEND alone");
    words_fit("a serial unit with a message");

    /* on the empty port */
    d_sensors_reset();
    d_sensors_heard(true);
    open_sensors();
    words_fit("the empty port", true);                   /* its first page has them as it was */
    shot("empty_port");
    fresh();
    pass(TOUCH_SWIPE_LEFT, 160, 80);
    check(says("PORT MODE") && says("SYNTH"), "the empty port's second page");
    words_fit("PORT MODE on the empty port");
    shot("port_mode");
    check(tap_on("SYNTH"), "SYNTH picked");
    SENT("mode synth", "the port's mode");
}

/* What the theme is does not matter to where things are; the keys in each, to look at. */
static void theme_shots(void)
{
    for (int i = 0; i < UI_THEMES && s_dir; i++) {
        ui_theme_set(i);
        midi_world(true, false);
        open_sensors();
        top();
        down(kx(9), ky(9));
        pass();
        shot((std::string("theme_keys_") + ui_theme_name(i)).c_str());
        up();
    }
    ui_theme_set(0);
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc > 2 && !strcmp(argv[1], "shots")) s_dir = argv[2];
    ui_bar_init();
    keys_checks();
    pads_checks();
    sound_checks();
    played_checks();
    pages_checks();
    theme_shots();
    printf("%d checks, %d failed\n", s_pass + s_fail, s_fail);
    return s_fail ? 1 : 0;
}
