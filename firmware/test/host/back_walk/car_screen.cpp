// test/host/back_walk: CAR MODE and the app stick on the screen (run_tests.sh's car_screen_test): the switch in SETTINGS
// (app_settings.cpp), SETTINGS > CAR APP and what the Recon shows while it is a USB stick (app_stick_page.cpp), the
// firmware's own screens, built as the walk's are (build.sh). What is on the card comes from fake_car.cpp.
//
// Looked at: CAR MODE off at first, one tap on and one off, its words in its button; CAR APP's way in and back; the file
// by its version, its name or its size, and each reason there is none; START greyed without a file or while the card is in
// use or the firmware on trial, and one press with one; every state of the stick, its words whole and the bar as long as
// what has gone.
//
//   car_screen               the checks
//   car_screen shots <dir>   each state as a picture (PPM), for looking at
#include "shell.h"
#include "apps.h"
#include "launcher.h"
#include "ui_kit.h"
#include "ui_bar.h"
#include "ui_menu.h"
#include "app_stick.h"
#include "app_stick_core.h"
#include "car_mode.h"
#include "texts.h"
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

extern uint32_t g_ms;
extern uint16_t g_shadow[LCD_W * LCD_H], g_panel[LCD_W * LCD_H];
extern app_stick_card_t g_app;
extern int g_app_go, g_slot_asked;
extern const char *g_app_wait;
void walk_back(void);
void walk_go_home(void);
const App *walk_active(void);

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

static const char *s_dir;
static void shot(const char *name)
{
    if (!s_dir) return;
    FILE *f = fopen((std::string(s_dir) + "/" + name + ".ppm").c_str(), "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", LCD_W, LCD_H);
    for (int i = 0; i < LCD_W * LCD_H; i++) {
        const uint16_t v = (uint16_t)(g_panel[i] >> 8 | g_panel[i] << 8);
        const uint8_t rgb[3] = { (uint8_t)((v >> 11) * 255 / 31), (uint8_t)((v >> 5 & 63) * 255 / 63), (uint8_t)((v & 31) * 255 / 31) };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

/* ------------------------------------------------------------ the shell's passes, a finger */
static void pass(touch_event_t te = TOUCH_NONE, int x = 0, int y = 0)
{
    g_ms += 10;
    const App *a = walk_active();
    if (a && te != TOUCH_NONE && a->touch) a->touch(te, x, y);
    if (walk_active() && walk_active()->tick) walk_active()->tick();
    ui_toast_tick(g_ms);
    ui_bar_tick(g_ms);
}
static void fresh(void)
{
    for (int t = 0; t < 600; t += 10) pass();
    g_texts.clear();
    ui_menu_draw();
}
static const WalkText *word(const char *w)
{
    for (const WalkText &t : g_texts)
        if (t.t == w && t.y < UI_BAR_Y) return &t;
    return nullptr;
}
static bool tap_on(const char *w)
{
    const WalkText *t = word(w);
    if (!t) return false;
    pass(TOUCH_TAP, t->x + t->w / 2, t->y + t->h / 2);
    return true;
}

/* Every word drawn: on the screen down to `bottom`, readable, whole, in no other one's way. */
static void clear_words(const char *state, int bottom)
{
    check(!g_texts.empty(), "%s: no words", state);
    for (size_t i = 0; i < g_texts.size(); i++) {
        const WalkText &a = g_texts[i];
        if (a.y >= bottom) continue;
        check(a.x >= 0 && a.x + a.w <= LCD_W && a.y >= 0 && a.y + a.h <= bottom, "%s: \"%s\" runs off the screen", state, a.t.c_str());
        check(a.s >= 2 && a.t.find("..") == std::string::npos, "%s: \"%s\" is too small or cut short", state, a.t.c_str());
        for (size_t j = i + 1; j < g_texts.size(); j++) {
            const WalkText &b = g_texts[j];
            check(b.y >= bottom || a.x + a.w <= b.x || b.x + b.w <= a.x || a.y + a.h <= b.y || b.y + b.h <= a.y,
                  "%s: \"%s\" lies over \"%s\"", state, a.t.c_str(), b.t.c_str());
        }
    }
}

/* -------------------------------------------------- CAR MODE, SETTINGS > CAR APP */
/* The button whose words are or start with w ("LABEL", "LABEL|VALUE", a label of two lines as one), as its rectangle. */
static const int *on_key(const char *w)
{
    static int r[4];
    for (int k = 0; k < ui_menu_per(); k++) {
        ui_menu_slot_rect(k, &r[0], &r[1], &r[2], &r[3]);
        std::string all[2];
        for (const WalkText &t : g_texts) {
            if (t.x < r[0] || t.x >= r[0] + r[2] || t.y < r[1] || t.y >= r[1] + r[3]) continue;
            all[0] += (all[0].empty() ? "" : " ") + t.t;
            all[1] += (all[1].empty() ? "" : "|") + t.t;
        }
        const size_t bar = std::string(w).find('|');
        const std::string label = std::string(w).substr(0, bar), value = bar == std::string::npos ? "" : std::string(w).substr(bar + 1);
        if (all[0] == label || all[0] == label + " " + value || (value.empty() && all[0].rfind(label + " ", 0) == 0)) return r;
    }
    return nullptr;
}
static bool tap_key(const char *w)
{
    const int *r = on_key(w);
    if (!r) return false;
    pass(TOUCH_TAP, r[0] + r[2] / 2, r[1] + r[3] / 2);
    return true;
}
static void PAGE(const char *state, const char *want)
{
    fresh();
    clear_words(state, UI_BAR_Y);
    std::string o;
    for (int k = 0; k < ui_menu_per(); k++) {
        int x, y, w, h;
        ui_menu_slot_rect(k, &x, &y, &w, &h);
        std::string b;
        for (const WalkText &t : g_texts) {
            if (t.y + t.h <= y || t.y >= y + h || t.x + t.w <= x || t.x >= x + w) continue;
            check(t.x >= x + 2 && t.x + t.w <= x + w - 2 && t.y >= y + 2 && t.y + t.h <= y + h - 1, "%s: \"%s\" leaves its button",
                  state, t.t.c_str());
            b += (b.empty() ? "" : "|") + t.t;
        }
        if (!b.empty()) o += (o.empty() ? "" : " / ") + b;
    }
    check(o == want, "%s: the page says \"%s\", not \"%s\"", state, o.c_str(), want);
}
static void FRAME(const char *state, int k, uint16_t want)
{
    int x, y, w, h;
    ui_menu_slot_rect(k, &x, &y, &w, &h);
    check(g_shadow[(y + h / 2) * LCD_W + x] == want, "%s: button %d has another frame", state, k);
}

static void page_checks(void)
{
    launcher_main();
    walk_go_home();
    shell_launch(APP_IDX_settings);
    fresh();
    const auto find = [](const char *w) {
        for (int i = 0; i < 6 && !on_key(w); i++) {
            pass(TOUCH_SWIPE_LEFT, 160, 80);
            fresh();
        }
        return on_key(w);
    };
    check(!car_mode(), "off out of the box");
    check(find("CAR MODE") != nullptr, "SETTINGS has CAR MODE");
    check(on_key("CAR MODE|OFF") != nullptr, "... and says it is off");
    clear_words("SETTINGS", UI_BAR_Y);
    shot("settings");
    check(tap_key("CAR MODE"), "CAR MODE");
    fresh();
    check(car_mode() && on_key("CAR MODE|ON"), "one tap: on");
    clear_words("SETTINGS, on", UI_BAR_Y);
    shot("settings_on");
    tap_key("CAR MODE");
    fresh();
    check(!car_mode() && on_key("CAR MODE|OFF"), "another: off");
    check(!g_slot_asked, "the slot is left alone while the page is closed");
    check(find("CAR APP") != nullptr && tap_key("CAR APP"), "SETTINGS has CAR APP");

    PAGE("an app file", "APP FILE|0.2.335 / USB STICK|START");
    g_slot_asked = 0;
    for (int i = 0; i < 100; i++) pass();
    check(g_slot_asked > 0, "a card put in while the page is open is looked for");
    shot("page");
    FRAME("an app file", 1, C_ACCENT);
    g_app_go = 0;
    fresh();
    tap_on("USB STICK");
    check(g_app_go == 1, "START: once, not %d times", g_app_go);

    g_app = { AS_PLUG, "AnotherNameForIt.apk", 112694121u };
    PAGE("a long name", "APP FILE|113 MB / USB STICK|START");
    g_app = { AS_PLUG, "recon.apk", 39415385u };
    PAGE("a short one", "APP FILE|recon / USB STICK|START");

    static const struct { const char *w, *lines; } k_wait[] = {
        { "CAPTURE RUNNING", "CAPTURE|RUNNING" }, { "FILES IN USE", "FILES IN|USE" }, { "MAPS DOWNLOADING", "MAPS|DOWNLOADING" },
        { "FORMATTING", "FORMATTING" }, { "IN A MINUTE", "IN A MINUTE" },
    };
    for (auto &k : k_wait) {
        const char *const w = k.w;
        g_app_wait = w;
        PAGE(w, (std::string("APP FILE|recon / USB STICK|") + k.lines).c_str());
        if (w == std::string("MAPS DOWNLOADING")) shot("page_wait");
        g_app_go = 0;
        tap_on("USB STICK");
        check(!g_app_go, "%s: START does nothing", w);
    }
    g_app_wait = "";

    static const struct { int is; const char *say; } k_why[] = {
        { AS_LOOK, "-" }, { AS_NOCARD, "NO CARD" }, { AS_NOFAT, "NOT FAT32" }, { AS_NOAPP, "NONE" }, { AS_CARDBAD, "NO READ" },
    };
    for (auto &w : k_why) {
        g_app = { w.is, "", 0 };
        PAGE(w.say, (std::string("APP FILE|") + w.say + " / USB STICK|-").c_str());
        if (w.is == AS_NOAPP) shot("page_none");
        g_app_go = 0;
        tap_on("USB STICK");
        check(!g_app_go, "%s: START does nothing", w.say);
    }
    walk_back();
    fresh();
    check(on_key("CAR APP") && !word("USB STICK"), "the bottom button twice goes back to SETTINGS");
}

/* ------------------------------------------------------------ while it is a stick */
/* The bar's end, from the panel: its colour up to pct of the way. */
static int bar_pct(void)
{
    const int x0 = UI_SAFE_X, w = LCD_W - 2 * UI_SAFE_X, y = 118;
    int n = 0;
    while (n < w && g_panel[y * LCD_W + x0 + n] == C_ACCENT) n++;
    return (n * 100 + w / 2) / w;
}
static void stick_checks(void)
{
    ui_bar_show(false);                    /* (that start has none) */
    static const struct { int st; unsigned pct; const char *name; } k[] = {
        { AS_LOOK, 0, "look" },       { AS_NOCARD, 0, "nocard" },     { AS_NOFAT, 0, "nofat" }, { AS_NOAPP, 0, "noapp" }, { AS_TORN, 0, "torn" },
        { AS_PIECES, 0, "pieces" },   { AS_CARDBAD, 0, "cardbad" },   { AS_NOUSB, 0, "nousb" }, { AS_PLUG, 0, "plug" },   { AS_OPEN, 1, "open" },
        { AS_COPY, 37, "copy" },      { AS_HALT, 37, "halt" },        { AS_DONE, 100, "done" },
    };
    for (auto &s : k) {
        g_texts.clear();
        app_stick_draw(s.st, s.pct, s.st == AS_LOOK || (s.st < AS_PLUG && s.st != AS_CARDBAD) ? 0 : 39415385u);
        shot((std::string("stick_") + s.name).c_str());
        clear_words(s.name, LCD_H);
        std::string say;
        int big = 9;
        for (const WalkText &t : g_texts)
            if (t.y >= 26 && t.y + t.h <= 112) {
                say += (say.empty() ? "" : " ") + t.t;
                if (t.s < big) big = t.s;
            }
        check(say == as_say(s.st), "%s: it says \"%s\"", s.name, say.c_str());
        check(big >= 3, "%s: in letters of %d", s.name, big);
        check((word("ANY BUTTON: BACK") != nullptr) == (s.st != AS_LOOK), "%s: the way out", s.name);
    }
    app_stick_draw(AS_COPY, 10, 39415385u);
    g_texts.clear();
    for (unsigned p : { 11u, 37u, 50u, 99u, 100u }) {
        app_stick_draw(AS_COPY, p, 39415385u);
        check(bar_pct() == (int)p, "the bar at %u %% ends at %d", p, bar_pct());
    }
    check(g_texts.empty(), "a moving bar draws no words again");
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc > 2 && !strcmp(argv[1], "shots")) s_dir = argv[2];
    ui_bar_init();
    page_checks();
    stick_checks();
    printf("%d checks, %d failed\n", s_pass + s_fail, s_fail);
    return s_fail != 0;
}
