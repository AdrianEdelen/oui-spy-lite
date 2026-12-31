// test/host/back_walk: the bottom button twice (USR2 double) leaves every screen the Recon's modules reach,
// a level at a time, to the main menu (run_tests.sh's back_walk_test).
//
// The screens are the firmware's own, built as they are (build.sh); shell_back, what the double does, is
// cut from shell.cpp (nav_cut.sh). From every start (the launcher, each registered app, each BLUE mode
// stopped and running, each DASH view, and again in each world: world.cpp's data on the screens) the walk
// goes where a finger can: a tap on each text drawn and on a few places more, each button pressed once, a
// swipe left and right; every screen within MAX_DEPTH inputs, round by round, up to MAX_SCREENS a start. A
// screen is new when its pixels (those that hold still) are. On each new screen the bottom button twice
// must change the screen, again and again, until the main menu: a double that changes nothing, no main
// menu within MAX_BACK of them, or a crash fails. Each step runs in a child process, so the screen it came
// from is still there for the next.
//
// The pairing PIN's box (ui_pin_box) over each start's first screen: the double takes it away and nothing
// else, it stays away while its pairing goes on, the next double goes back a level, a new PIN shows. The
// floors (k_floor) are the fewest screens a start must reach, so a stand-in that stops feeding a screen,
// or a screen that can no longer be reached, is noticed rather than passed.
//
// The top button twice (USR1 double: every light off, and on again; shell_lights_twice, cut with
// shell_back) on each new screen before its doubles back, and on the pairing PIN's box: the board's LED
// switch (lib/oui_mesh/src/rb_led.cpp) flips at once and the C5 is told the level at once (0 off, the
// brightness on), nothing is drawn or pops up over the screen, the screen stays where it is with the lights
// held so while it runs, SETTINGS > LED says it where it is on the page, and twice the lights are as they
// were; then the bottom button's doubles go back to the main menu with them so, every level of the way.
// The walk is made with the lights off (the top button twice before any start), so every start, mode and
// screen is reached with them off and must keep them off: only SETTINGS > LED, a hand on the switch, turns
// them on on the way (fake_led.cpp). The switch kept across a restart: buzz_test and led_switch_test.
//
//   walk                    every start, WALK_JOBS at once (default: the CPUs)
//   walk <text>             the starts whose names hold it
//   walk --replay "<start>" "<input>"...   one path in this process, then the doubles, saying each screen
//   WALK_DEBUG=1            each input from a start's first screen and what it did, each screen's path;
//                           WALK_DEBUG=2 each screen's words too; WALK_BT=1 a backtrace on a crash
#include "shell.h"
#include "apps.h"
#include "launcher.h"
#include "ui_kit.h"
#include "ui_pages.h"
#include "ui_bar.h"
#include "mode_iface.h"
#include "texts.h"
#include "neo_led.h"
#include "rb_led.h"
#include "ui_menu.h"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>
#include <execinfo.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

extern uint32_t g_ms;
extern uint16_t g_shadow[LCD_W * LCD_H];
void walk_back(void);                 /* nav_cut: shell_back */
void walk_top_twice(void);            /* nav_cut: shell_lights_twice */
void walk_go_home(void);              /* nav_cut: shell_go_home */
const App *walk_active(void);         /* nav_cut: the app up, NULL the launcher */
int blue_mode_count(void);
const char *blue_mode_id(int i);
int world_count(void);              /* world.cpp */
const char *world_name(int i);
int world_app(int i);
void world_set(int i);
extern int g_walk_led_sent;           /* host_shell.cpp: the level the C5 was last told */
extern bool g_led_by_hand;            /* fake_led.cpp: SETTINGS > LED tapped on the way */
bool code_pad_active(void);           /* offensive.h: SETTINGS' CODE pad up (no menu) */

#define BODY_H UI_BAR_Y              /* the screen above the bottom bar (the bar is the shell's) */
#define BODY_PX (LCD_W * BODY_H)
#define MAX_DEPTH 6                  /* inputs from a start */
#define MAX_SCREENS 1000             /* screens a start walks (WALK_MAX another) */
static int s_max = MAX_SCREENS;
#define MAX_BACK 14                  /* doubles to the main menu */
#define SETTLE_MS 400
#define STILL_MS 160
#define MENU_MS 600                  /* a menu's values again (ui_menu_tick: every 500 ms), and a pass */

/* The fewest screens each start must reach (about half of what it reached when this was written). */
static const struct { const char *start; int screens; } k_floor[] = {
    { "launcher", 20 },
    { "app SETTINGS", 120 },
    { "app WARDRIVE", 80 },
    { "app WARDRIVE [fleet]", 280 },
    { "app SIGGEN", 500 },
    { "app SDR", 40 },
    { "app SDR [sdr watching]", 30 },
    { "app SDR [sdr pluto]", 40 },
    { "app SDR [sdr no pluto]", 40 },
    { "app TALK", 38 },
    { "app MESH", 17 },
    { "app MESH [fleet]", 35 },
    { "app LIVE", 10 },
    { "app LIVE [fleet]", 68 },
    { "app PCAP", 10 },
    { "app DASH [fleet]", 140 },
    { "app DASH [card not fat32]", 12 },            /* the MAP's FORMAT CARD among them */
    { "dash DEVICES [fleet]", 140 },
    { "blue detector", 12 },
    { "blue foxhunter [fleet]", 27 },
    { "blue skyspy on [fleet]", 70 },               /* the drone's map (skyspy_map.cpp) among them */
    { "app SENSORS [sensors thermal]", 290 },
    { "app SENSORS [sensors unitv2]", 12 },
    { "app SENSORS [sensors synth]", 30 },          /* the keys, the pads, the sound and its instruments */
    { "app SENSORS [sensors midi]", 33 },
    { "app SENSORS [sensors midi by hand]", 30 },
    { "app PRESENCE [presence three]", 12 },
    { "app PRESENCE [presence arrays]", 10 },
    { "app SOUND KEY [skey asking]", 7 },
    { "app FREEDRIVER [freedriver nets]", 340 },    /* its map (freedriver_map.cpp) among them */
    { "app FREEDRIVER [freedriver checking]", 60 },
    { "app FREEDRIVER [freedriver older c5]", 11 },
};

static void tick(int ms)
{
    for (int t = 0; t < ms; t += 20) {
        g_ms += 20;
        const App *a = walk_active();
        if (a) {
            if (a->tick) a->tick();
        } else {
            launcher_tick(g_ms);
        }
        ui_toast_tick(g_ms);
        ui_bar_tick(g_ms);
    }
}

/* ------------------------------------------------------------ what the screen is */
typedef struct {
    const App *app;
    bool home_main, kb;
    uint64_t sig;
} screen_t;

static uint16_t s_a[BODY_PX], s_b[BODY_PX];
static uint8_t s_still[BODY_PX];     /* 1: held still while it settled */

static uint64_t fnv(uint64_t h, uint64_t v)
{
    h ^= v;
    return h * 1099511628211ull;
}

/* Let it settle, find what moves, and hash what holds still (the bar, a toast and the PIN are overlays:
 * not in g_shadow). */
static screen_t settle(int ms)
{
    tick(ms);
    memcpy(s_a, g_shadow, sizeof s_a);
    tick(STILL_MS);
    memcpy(s_b, g_shadow, sizeof s_b);
    screen_t s;
    s.app = walk_active();
    s.home_main = !s.app && launcher_at_main();
    s.kb = ui_kb_active();
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, (uint64_t)(uintptr_t)s.app);
    h = fnv(h, s.home_main);
    h = fnv(h, s.kb);
    for (int i = 0; i < BODY_PX; ++i) {
        s_still[i] = s_a[i] == s_b[i];
        h = fnv(h, s_still[i] ? s_b[i] : 0x10000u);
    }
    s.sig = h;
    return s;
}

/* Changed: another app or place, or more than a few of the pixels that held still are not the same. */
static bool changed(const screen_t &was, const uint16_t *px_was, const uint8_t *still_was)
{
    if (walk_active() != was.app) return true;
    if ((!walk_active() && launcher_at_main()) != was.home_main) return true;
    if (ui_kb_active() != was.kb) return true;
    int n = 0;
    for (int i = 0; i < BODY_PX; ++i)
        if (still_was[i] && g_shadow[i] != px_was[i] && ++n > 8) return true;
    return false;
}

/* The words on the screen, the last drawn first, up to about max characters. */
static std::string texts_now(size_t max = 160)
{
    std::string o;
    std::vector<std::string> seen;
    for (int i = (int)g_texts.size() - 1; i >= 0 && o.size() < max; --i) {
        const WalkText &t = g_texts[i];
        if (t.y >= BODY_H) continue;
        bool dup = false;
        for (auto &s : seen) dup |= s == t.t;
        if (dup) continue;
        seen.push_back(t.t);
        o += (o.empty() ? "" : " | ") + t.t;
    }
    return o;
}

/* ------------------------------------------------------------ shared between a start's processes */
#define VIS_N (1u << 16)
typedef struct {
    uint64_t vis[VIS_N];
    uint8_t vdepth[VIS_N];           /* the fewest inputs it was reached in */
    uint8_t vround[VIS_N];           /* the round it was last walked on from in */
    int screens, fails, deepest, back_max;
} shared_t;
static shared_t *S;

typedef struct {
    int screens, back_max;
} totals_t;
static totals_t *T;                  /* all the starts' */

/* The screen's slot in the table, added if new (*first); -1 if the table is full. Its depth is the fewest
 * inputs it was reached in. */
static int slot(uint64_t sig, int depth, bool *first)
{
    if (!sig) sig = 1;
    *first = false;
    for (uint32_t i = (uint32_t)sig & (VIS_N - 1), n = 0; n < VIS_N; i = (i + 1) & (VIS_N - 1), ++n) {
        if (S->vis[i] == sig) {
            if (depth < S->vdepth[i]) S->vdepth[i] = (uint8_t)depth;
            return (int)i;
        }
        if (!S->vis[i]) {
            S->vis[i] = sig;
            S->vdepth[i] = (uint8_t)depth;
            *first = true;
            return (int)i;
        }
    }
    return -1;
}

static void say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void say(const char *fmt, ...)
{
    char b[4000];
    va_list a;
    va_start(a, fmt);
    int n = vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    if (n < 0) return;
    if (n > (int)sizeof b - 2) n = sizeof b - 2;
    b[n++] = '\n';
    (void)!write(1, b, (size_t)n);
}

static const char *place(void)
{
    const App *a = walk_active();
    if (a) return a->name;
    return launcher_at_main() ? "MAIN MENU" : "TILES";
}

/* The same module and place as was (the same app, the main menu or not, the keyboard up or not). */
static bool same_place(const screen_t &was)
{
    return walk_active() == was.app && (!walk_active() && launcher_at_main()) == was.home_main && ui_kb_active() == was.kb;
}

/* ------------------------------------------------------------ the top button twice */
/* On the screen up, the lights as the way here left them (lit): twice the top button twice. Each flips the
 * switch at once and tells the C5 the level at once, draws nothing and pops nothing up over the screen;
 * the first is held through the screen's ticks, which leave it where it was, and SETTINGS > LED, on the
 * page, says it within the menu's refresh ("OFF", "ON MED"): on the page when the menu, drawn afresh as
 * it is, draws it (the texts drawn since the screen came are not enough: SETTINGS opened at a submenu
 * from another module draws its first page, LED among it, on the way). In a child; false: failed
 * (said). */
static bool lights_twice(const char *path, bool lit)
{
    if (lit && !g_led_by_hand) {
        say("FAIL  %s: the lights are on, walked with them off (only the top button twice and SETTINGS > LED turn "
            "them on)", path);
        return false;
    }
    bool led_row = false;                        /* SETTINGS > LED on the page */
    if (walk_active() && !strcmp(walk_active()->name, "SETTINGS") && !ui_kb_active() && !code_pad_active()) {
        g_texts.clear();
        ui_menu_draw();                          /* the page as it is, every button */
        for (const WalkText &t : g_texts) led_row |= t.t == "LED";
    }
    screen_t was = settle(0);
    static uint16_t px[BODY_PX];
    const bool toast = ui_overlay_shown(UI_OV_TOAST);
    for (int i = 0; i < 2; ++i) {
        const bool want = i ? lit : !lit;
        const int level = want ? neo_led_brightness() : NEO_OFF;
        memcpy(px, g_shadow, sizeof px);
        g_walk_led_sent = -1;
        walk_top_twice();
        int moved = 0;
        for (int p = 0; p < BODY_PX; ++p) moved += g_shadow[p] != px[p];
        const char *bad = rb_led_on() != want                        ? "the switch did not flip"
                          : neo_led_level() != level                  ? "the lights' level did not follow it"
                          : g_walk_led_sent != level                  ? "the C5 was not told the level at once"
                          : !toast && ui_overlay_shown(UI_OV_TOAST)   ? "a toast popped up"
                          : moved > 8                                 ? "it drew over the screen"
                                                                      : NULL;
        if (!bad && !i) {
            g_texts.clear();
            tick(led_row ? MENU_MS : SETTLE_MS);
            bad = !same_place(was)        ? "the screen moved"
                  : rb_led_on() != want   ? "the screen turned the lights back"
                                          : NULL;
            const std::string says = want ? std::string("ON ") + neo_led_level_name(level) : std::string("OFF");
            bool said = false;
            for (const WalkText &t : g_texts) said |= t.t == says;
            if (!bad && led_row && !said) bad = "SETTINGS > LED did not say it";
        }
        if (bad) {
            say("FAIL  %s: the top button twice, the lights %s: %s (now %s, the level %d, told %d)", path,
                want ? "on" : "off", bad, place(), neo_led_level(), g_walk_led_sent);
            return false;
        }
    }
    return true;
}

/* ------------------------------------------------------------ the bottom button twice */
/* In a child: first the top button twice, twice (lights_twice); then doubles until the main menu, the
 * lights as they were the whole way; each must change the screen. Exits with how many it took, or 100 /
 * 101 (failed). */
static void back_child(const char *start, const char *path)
{
    std::string trail, words;
    const bool lit = rb_led_on();
    if (!lights_twice(path, lit)) _exit(100);
    for (int k = 0; k <= MAX_BACK; ++k) {
        if (rb_led_on() != lit) {
            say("FAIL  %s: the lights went %s on the way back (double %d%s)", path, lit ? "off" : "on", k,
                trail.c_str());
            _exit(100);
        }
        if (!walk_active() && launcher_at_main()) {
            const char *d = getenv("WALK_DEBUG");
            if (d) say("OK    %-22s %-60s %d%s", start, path, k, atoi(d) >= 2 ? (" [" + words + "]").c_str() : "");
            _exit(k);
        }
        screen_t was = settle(0);
        static uint16_t px[BODY_PX];
        static uint8_t still[BODY_PX];
        memcpy(px, g_shadow, sizeof px);
        memcpy(still, s_still, sizeof still);
        std::string on = texts_now();
        if (k == 0) words = texts_now(3000);
        g_texts.clear();
        walk_back();
        tick(SETTLE_MS);
        trail += std::string(" > ") + place();
        if (!changed(was, px, still)) {
            say("FAIL  %s: the bottom button twice changed nothing (double %d%s) on [%s]", path, k + 1, trail.c_str(),
                on.c_str());
            _exit(100);
        }
    }
    say("FAIL  %s: no main menu after %d doubles%s [%s]", path, MAX_BACK, trail.c_str(), texts_now().c_str());
    _exit(101);
}

static void check_back(const char *start, const char *path)
{
    fflush(stdout);
    pid_t p = fork();
    if (p == 0) back_child(start, path);
    int st = 0;
    waitpid(p, &st, 0);
    if (WIFSIGNALED(st)) {
        say("CRASH %s: signal %d on the way back", path, WTERMSIG(st));
        S->fails++;
    } else if (WEXITSTATUS(st) >= 100) {
        S->fails++;
    } else if (WEXITSTATUS(st) > S->back_max) {
        S->back_max = WEXITSTATUS(st);
    }
}

/* The pairing PIN's box over the screen (rb_ble.cpp calls ui_pin_box every tick while a phone pairs): the
 * double takes it away and does nothing else (the screen under it as it was the moment before, the same
 * module and place after); it stays away; the next double goes back a level; the next pairing's PIN shows.
 * Before that, the top button twice with the box up: the lights flip and the box stays, twice. At the end
 * the owner's own PIN asked for (UI_PIN_OWN): its box too shows, goes with the double and stays away. In a
 * child; exits 0, or 100 (failed). */
static void pin_child(const char *start)
{
    bool at_main = !walk_active() && launcher_at_main();
    screen_t was = settle(0);
    static uint16_t px[BODY_PX], before[BODY_PX];
    static uint8_t still[BODY_PX];
    memcpy(px, g_shadow, sizeof px);
    memcpy(still, s_still, sizeof still);
    ui_pin_box(123456, 59);
    tick(100);
    if (!ui_overlay_shown(UI_OV_PIN)) {
        say("FAIL  %s: the pairing PIN's box did not show", start);
        _exit(100);
    }
    const bool lit = rb_led_on();
    for (int i = 0; i < 2; ++i) {
        const bool want = i ? lit : !lit;
        walk_top_twice();
        const char *bad = rb_led_on() != want               ? "the switch did not flip"
                          : !ui_overlay_shown(UI_OV_PIN)    ? "the box went"
                          : !same_place(was)                ? "the screen under it moved"
                                                            : NULL;
        if (bad) {
            say("FAIL  %s: the top button twice with the pairing PIN's box up, the lights %s: %s (now %s)", start,
                want ? "on" : "off", bad, place());
            _exit(100);
        }
    }
    memcpy(before, g_shadow, sizeof before);
    walk_back();
    int moved = 0;
    for (int i = 0; i < BODY_PX; ++i) moved += g_shadow[i] != before[i];
    if (moved > 8 || !same_place(was)) {
        say("FAIL  %s: the bottom button twice on the pairing PIN's box also moved the screen under it (now %s)", start,
            place());
        _exit(100);
    }
    for (int t = 0; t < SETTLE_MS; t += 20) {
        ui_pin_box(123456, 58);
        tick(20);
    }
    if (ui_overlay_shown(UI_OV_PIN)) {
        say("FAIL  %s: the bottom button twice left the pairing PIN's box up", start);
        _exit(100);
    }
    if (!same_place(was)) {
        say("FAIL  %s: the bottom button twice on the pairing PIN's box also left the screen under it (now %s)", start,
            place());
        _exit(100);
    }
    if (!at_main) {
        walk_back();
        tick(SETTLE_MS);
        if (!changed(was, px, still)) {
            say("FAIL  %s: after the pairing PIN's box went, the bottom button twice changed nothing", start);
            _exit(100);
        }
    }
    ui_pin_box_hide();
    ui_pin_box(654321, 59);
    if (!ui_overlay_shown(UI_OV_PIN)) {
        say("FAIL  %s: the next pairing's PIN did not show after one was taken away", start);
        _exit(100);
    }
    ui_pin_box_hide();
    ui_pin_box(UI_PIN_OWN, 59);
    const bool own_up = ui_overlay_shown(UI_OV_PIN);
    walk_back();
    ui_pin_box(UI_PIN_OWN, 58);
    const bool own_back = ui_overlay_shown(UI_OV_PIN);
    ui_pin_box_hide();
    ui_pin_box(UI_PIN_OWN, 59);
    if (!own_up || own_back || !ui_overlay_shown(UI_OV_PIN)) {
        say("FAIL  %s: the owner's own PIN asked for: its box %s", start,
            !own_up ? "did not show" : own_back ? "came back after the bottom button twice" : "did not show at the next pairing");
        _exit(100);
    }
    _exit(0);
}

static void check_pin(const char *start)
{
    fflush(stdout);
    pid_t p = fork();
    if (p == 0) pin_child(start);
    int st = 0;
    waitpid(p, &st, 0);
    if (WIFSIGNALED(st)) say("CRASH %s: signal %d with the pairing PIN's box up", start, WTERMSIG(st));
    if (WIFSIGNALED(st) || WEXITSTATUS(st)) S->fails++;
}

/* ------------------------------------------------------------ where a finger goes */
enum { IN_TAP, IN_TOP, IN_BOTTOM, IN_LEFT, IN_RIGHT };
typedef struct {
    int kind, x, y;
    std::string label;
} input_t;

static std::vector<input_t> inputs(void)
{
    std::vector<input_t> v;
    v.push_back({ IN_BOTTOM, 0, 0, "USR2" });
    v.push_back({ IN_TOP, 0, 0, "USR1" });
    v.push_back({ IN_LEFT, 0, 0, "swipe left" });
    v.push_back({ IN_RIGHT, 0, 0, "swipe right" });
    std::vector<int> cells;
    auto add_tap = [&](int x, int y, const std::string &label) {
        if (x < 0 || x >= LCD_W || y < 0 || y >= BODY_H) return;
        int c = (y / 12) * 64 + x / 12;
        for (int d : cells)
            if (d == c) return;
        cells.push_back(c);
        v.push_back({ IN_TAP, x, y, label });
    };
    for (int i = (int)g_texts.size() - 1; i >= 0 && v.size() < 48; --i) {
        const WalkText &t = g_texts[i];
        if (t.y + t.h > BODY_H) continue;
        add_tap(t.x + t.w / 2, t.y + t.h / 2, "tap '" + t.t + "'");
    }
    static const int gx[] = { 40, 160, 280 }, gy[] = { 30, 80, 125 };
    for (int y : gy)
        for (int x : gx) add_tap(x, y, "tap " + std::to_string(x) + "," + std::to_string(y));
    add_tap(12, 8, "tap the header");
    add_tap(308, 8, "tap top right");
    return v;
}

/* As the shell's loop hands it on: a press or a touch to the app up, else the launcher. */
static void apply(const input_t &in)
{
    const App *a = walk_active();
    touch_event_t te = in.kind == IN_TAP     ? TOUCH_TAP
                       : in.kind == IN_LEFT  ? TOUCH_SWIPE_LEFT
                       : in.kind == IN_RIGHT ? TOUCH_SWIPE_RIGHT
                                             : TOUCH_NONE;
    int x = in.kind == IN_TAP ? in.x : 160, y = in.kind == IN_TAP ? in.y : 80;
    if (a) {
        if (in.kind == IN_TOP || in.kind == IN_BOTTOM) {
            if (a->button) a->button(in.kind == IN_TOP ? 0 : 1, false);
        } else if (a->touch) {
            a->touch(te, x, y);
        }
    } else {
        launcher_input(te, x, y, in.kind == IN_TOP ? BTN_SHORT : BTN_NONE, in.kind == IN_BOTTOM ? BTN_SHORT : BTN_NONE);
    }
}

/* ------------------------------------------------------------ the walk */
static const char *s_start;
static const App *s_home_app;        /* the start's app (NULL: the launcher) */

/* Round by round, each one input deeper than the one before (round 1: the start's screen and those one input
 * from it), so every screen within n inputs is reached before any further: a start with more screens than
 * the walk takes (s_max) is cut off at its furthest, not at random. A screen is walked on from once a round,
 * by the fewest inputs it takes. */
static void explore(int depth, int round, const std::string &path, const screen_t &here)
{
    bool first;
    int i = slot(here.sig, depth, &first);
    if (i < 0) return;
    if (first) {
        if (S->screens >= s_max) return;
        S->screens++;
        if (depth > S->deepest) S->deepest = depth;
        check_back(s_start, path.c_str());
    }
    if (depth > S->vdepth[i] || S->vround[i] == round) return;
    S->vround[i] = (uint8_t)round;
    if (depth >= round || here.kb) return;           /* the keyboard: its keys type, nothing deeper */
    if (walk_active() != s_home_app) return;         /* another module (or out): its own start walks it */
    static uint16_t px[BODY_PX];
    static uint8_t still[BODY_PX];
    memcpy(px, g_shadow, sizeof px);
    memcpy(still, s_still, sizeof still);
    std::vector<input_t> ins = inputs();
    for (auto &in : ins) {
        if (S->screens >= s_max) break;
        fflush(stdout);
        pid_t p = fork();
        if (p == 0) {
            g_texts.clear();
            apply(in);
            screen_t now = settle(SETTLE_MS);
            bool ch = changed(here, px, still);
            if (getenv("WALK_DEBUG") && depth == 0 && round == 1) say("  try %-30s at %d,%d -> %s (%s)", in.label.c_str(), in.x, in.y, ch ? "changed" : "same", place());
            if (ch) explore(depth + 1, round, path + " > " + in.label, now);
            _exit(0);
        }
        int st = 0;
        waitpid(p, &st, 0);
        if (WIFSIGNALED(st)) {
            say("CRASH %s > %s: signal %d", path.c_str(), in.label.c_str(), WTERMSIG(st));
            S->fails++;
        }
    }
}

/* ------------------------------------------------------------ the starts */
typedef struct {
    std::string name;
    int kind, idx;                   /* 0 launcher, 1 app, 2 BLUE mode, 3 BLUE mode running, 4 DASH view */
    int world;                       /* world_set's, -1 none */
} start_t;

static void open_start(const start_t &st)
{
    world_set(st.world);
    launcher_main();
    walk_go_home();
    tick(2000);
    g_texts.clear();
    if (st.kind == 1) shell_launch(st.idx);
    else if (st.kind == 2) blue_open(st.idx);
    else if (st.kind == 3) {
        ModeManager::activate(st.idx);
        blue_open(st.idx);
    } else if (st.kind == 4) dash_open(st.idx);
}

static double now_s(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static int run_start(const start_t &st)
{
    double t0 = now_s();
    S = (shared_t *)mmap(NULL, sizeof(shared_t), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
    if (S == MAP_FAILED) return 1;
    memset(S, 0, sizeof *S);
    s_start = st.name.c_str();
    open_start(st);
    s_home_app = walk_active();
    screen_t s = settle(SETTLE_MS);
    check_pin(s_start);
    for (int round = 1; round <= MAX_DEPTH && S->screens < s_max; ++round) explore(0, round, st.name, s);
    for (auto &f : k_floor)
        if (st.name == f.start && S->screens < f.screens) {
            say("FAIL  %s: %d screens reached, fewer than %d: a screen the walk reached is out of reach (a stand-in "
                "in test/host/back_walk may need data, or a screen no longer opens)", s_start, S->screens, f.screens);
            S->fails++;
        }
    __atomic_add_fetch(&T->screens, S->screens, __ATOMIC_SEQ_CST);
    int m = __atomic_load_n(&T->back_max, __ATOMIC_SEQ_CST);
    while (S->back_max > m && !__atomic_compare_exchange_n(&T->back_max, &m, S->back_max, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {}
    say("START %-36s %4d screens, deepest %d inputs, %d doubles at most to the main menu, %.1f s%s", s_start,
        S->screens, S->deepest, S->back_max, now_s() - t0, S->fails ? ", FAILED" : "");
    return S->fails ? 1 : 0;
}

/* walk --replay "<start>" "<input>"...: one path in this process (for a debugger), then the doubles. */
static int replay(int argc, char **argv, const std::vector<start_t> &starts)
{
    S = (shared_t *)calloc(1, sizeof(shared_t));
    for (auto &st : starts) {
        if (st.name != argv[2]) continue;
        s_start = st.name.c_str();
        open_start(st);
        settle(SETTLE_MS);
        for (int i = 3; i < argc; ++i) {
            bool done = false;
            for (auto &in : inputs())
                if (in.label == argv[i]) {
                    say("replay: %s", argv[i]);
                    g_texts.clear();
                    apply(in);
                    settle(SETTLE_MS);
                    done = true;
                    break;
                }
            if (!done) {
                say("replay: no input '%s' here [%s]", argv[i], texts_now().c_str());
                return 2;
            }
        }
        say("replay: on %s [%s]", place(), texts_now().c_str());
        for (int k = 0; k < MAX_BACK && (walk_active() || !launcher_at_main()); ++k) {
            g_texts.clear();
            walk_back();
            tick(SETTLE_MS);
            say("replay: double %d: %s [%s]", k + 1, place(), texts_now().c_str());
        }
        return 0;
    }
    say("replay: no start '%s'", argv[2]);
    return 2;
}

static void on_fault(int sig)
{
    void *bt[24];
    int n = backtrace(bt, 24);
    char b[64];
    int k = snprintf(b, sizeof b, "FAULT signal %d at:\n", sig);
    (void)!write(2, b, (size_t)k);
    backtrace_symbols_fd(bt, n, 2);
    signal(sig, SIG_DFL);
    raise(sig);
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    if (getenv("WALK_BT")) {
        signal(SIGSEGV, on_fault);
        signal(SIGBUS, on_fault);
        signal(SIGILL, on_fault);
        signal(SIGTRAP, on_fault);
        signal(SIGABRT, on_fault);
    }
    ui_bar_init();
    if (getenv("WALK_MAX")) s_max = atoi(getenv("WALK_MAX"));

    /* the lights off before any start, by the top button twice */
    neo_led_init();
    walk_top_twice();
    if (rb_led_on() || neo_led_level() != NEO_OFF || g_walk_led_sent != NEO_OFF) {
        say("FAIL  the top button twice did not turn the lights off before the walk (the level %d, told %d)",
            neo_led_level(), g_walk_led_sent);
        return 1;
    }

    /* Every registered app and BLUE mode is the firmware's own here: one an autostub stood in for (its
     * file not built) has no name. */
    int bad = 0;
    for (int i = 0; i < APP_COUNT; ++i)
        if (!k_apps[i] || !k_apps[i]->name || !k_apps[i]->name[0] || !k_apps[i]->enter) {
            say("FAIL  app %d of APP_LIST is not built here (test/host/back_walk/build.sh builds each screen file "
                "of lib/recon_shell/src that includes the UI kit)", i);
            bad++;
        }
    if (blue_mode_count() <= 0) {
        say("FAIL  the BLUE modes are not built here (app_blue.cpp's blue_mode_count)");
        bad++;
    }
    if (bad) return 1;

    std::vector<start_t> starts;
    starts.push_back({ "launcher", 0, 0, -1 });
    for (int i = 0; i < APP_COUNT; ++i) starts.push_back({ std::string("app ") + k_apps[i]->name, 1, i, -1 });
    for (int i = 0; i < blue_mode_count(); ++i) {
        starts.push_back({ std::string("blue ") + blue_mode_id(i), 2, i, -1 });
        starts.push_back({ std::string("blue ") + blue_mode_id(i) + " on", 3, i, -1 });
    }
    static const char *k_views[] = { "OVERVIEW", "ALERTS", "DEVICES", "FLEET", "DRONES", "MAP" };
    for (int v = DV_OVERVIEW; v <= DV_MAP; ++v) starts.push_back({ std::string("dash ") + k_views[v], 4, v, -1 });
    size_t base = starts.size();
    for (int w = 0; w < world_count(); ++w) {
        if (world_app(w) < 0) {
            for (size_t i = 0; i < base; ++i) {
                start_t s = starts[i];
                s.name += std::string(" [") + world_name(w) + "]";
                s.world = w;
                starts.push_back(s);
            }
        } else if (world_app(w) < APP_COUNT) {
            starts.push_back({ std::string("app ") + k_apps[world_app(w)]->name + " [" + world_name(w) + "]", 1, world_app(w), w });
        }
    }
    if (argc > 2 && !strcmp(argv[1], "--replay")) return replay(argc, argv, starts);

    for (auto &f : k_floor) {
        bool found = false;
        for (auto &st : starts) found |= st.name == f.start;
        if (!found) {
            say("FAIL  no start named '%s' (k_floor): its app, mode, view or world was renamed or is gone", f.start);
            return 1;
        }
    }
    T = (totals_t *)mmap(NULL, sizeof(totals_t), PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANON, -1, 0);
    if (T == MAP_FAILED) return 1;
    memset(T, 0, sizeof *T);
    /* the worlds' starts first: they have the most screens, and the walk is as long as its longest start */
    std::vector<start_t> order(starts.begin() + (long)base, starts.end());
    order.insert(order.end(), starts.begin(), starts.begin() + (long)base);
    starts.swap(order);
    const char *only = argc > 1 ? argv[1] : NULL;
    long cpus = sysconf(_SC_NPROCESSORS_ONLN);
    int jobs = getenv("WALK_JOBS") ? atoi(getenv("WALK_JOBS")) : (int)(cpus > 0 ? cpus : 4);
    if (jobs < 1) jobs = 1;
    int running = 0, failed = 0, n = 0;
    for (size_t i = 0; i < starts.size() || running;) {
        if (i < starts.size() && running < jobs) {
            const start_t &st = starts[i++];
            if (only && st.name.find(only) == std::string::npos) continue;
            n++;
            pid_t p = fork();
            if (p == 0) _exit(run_start(st));
            running++;
            continue;
        }
        int ws = 0;
        if (wait(&ws) > 0) {
            running--;
            if (!WIFEXITED(ws) || WEXITSTATUS(ws)) failed++;
        }
    }
    if (!n) {
        say("FAIL  no start named with '%s'", only ? only : "");
        return 1;
    }
    if (failed) say("%d of %d starts failed (%d screens walked)", failed, n, T->screens);
    else
        say("%d starts, %d screens, walked with the lights off: the top button twice turns them on and off on each, "
            "the bottom button twice backs out of each, a level at a time, %d at most to the main menu", n, T->screens,
            T->back_max);
    return failed ? 1 : 0;
}
