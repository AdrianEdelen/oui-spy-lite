// test/host/back_walk: FORMAT CARD on the screen (run_tests.sh's card_screen_test): its page (sd_fmt_page.cpp) in
// SETTINGS > MAPS and SETTINGS > LOGS > CARD, and the MAP's block when the card in the slot is not FAT32 (app_dash.cpp),
// on the firmware's own screens, built as the walk's are (build.sh). What the card is comes from fake_card.cpp.
//
// Looked at: the ways in and back; FORMAT greyed with no card, a card in use and while one runs, a tap there does
// nothing; the question with the card's size, one line to the console for two taps, none for one, for one too late or
// when another card is in by then; how far it is, how it ended; the MAP's button, what it says while one formats, what
// it says on a layer's map (which has taps of its own); and every word the page can show, for cards of every size:
// whole, inside its own button, in nobody's way.
//
//   card_screen               the checks
//   card_screen shots <dir>   each state as a picture (PPM), for looking at
#include "shell.h"
#include "apps.h"
#include "launcher.h"
#include "ui_kit.h"
#include "ui_bar.h"
#include "ui_menu.h"
#include "ui_pages.h"
#include "sd_fmt.h"
#include "freedriver_map.h"
#include "texts.h"
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

extern uint32_t g_ms;
extern uint16_t g_shadow[LCD_W * LCD_H], g_panel[LCD_W * LCD_H];
extern sdfmt_info_t g_card;
extern int g_card_asked;
extern bool b_on, b_tiles_none;
void card_set(bool in, int on, uint64_t bytes, bool mounted);
void d_freedriver(int n);
void e_drones(int n);
void walk_back(void);
void walk_go_home(void);
const App *walk_active(void);

static const uint64_t GB64 = 63864569856ull, GB128 = 127865454592ull, GB32 = 31914983424ull;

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
static void passes(int ms)
{
    for (int t = 0; t < ms; t += 10) pass();
}
/* Everything as it is now, drawn afresh: the words of nothing else are left. */
static void fresh(void)
{
    passes(600);
    g_texts.clear();
    if (walk_active() && !strcmp(walk_active()->name, "SETTINGS")) ui_menu_draw();
    else passes(1200);
}
static const WalkText *word(const char *w)
{
    for (int i = (int)g_texts.size() - 1; i >= 0; --i)
        if (g_texts[(size_t)i].t == w && g_texts[(size_t)i].y < UI_BAR_Y) return &g_texts[(size_t)i];
    return nullptr;
}
static bool says(const char *w) { return word(w) != nullptr; }
static bool tap_on(const char *w)
{
    const WalkText *t = word(w);
    if (!t) return false;
    const int x = t->x + t->w / 2, y = t->y + t->h / 2;
    g_texts.clear();
    pass(TOUCH_TAP, x, y);
    return true;
}

/* ------------------------------------------------------------ the page */
/* Button k's words, its label first, the lines parted by "|". Each whole, inside the button, at size 2 or more. */
static std::string button(int k, const char *state)
{
    int x, y, w, h;
    ui_menu_slot_rect(k, &x, &y, &w, &h);
    std::string o;
    for (const WalkText &t : g_texts) {
        if (t.y + t.h <= y || t.y >= y + h || t.x + t.w <= x || t.x >= x + w) continue;
        check(t.x >= x + 2 && t.x + t.w <= x + w - 2 && t.y >= y + 2 && t.y + t.h <= y + h - 1,
              "%s: \"%s\" leaves its button (%d,%d %dx%d in %d,%d %dx%d)", state, t.t.c_str(), t.x, t.y, t.w, t.h, x, y, w, h);
        check(t.s >= 2, "%s: \"%s\" is in the small letters", state, t.t.c_str());
        check(t.t.find("..") == std::string::npos, "%s: \"%s\" is cut short", state, t.t.c_str());
        o += (o.empty() ? "" : "|") + t.t;
    }
    return o;
}
static void apart(const char *state)
{
    std::vector<WalkText> w;
    for (const WalkText &t : g_texts)
        if (t.y < UI_BAR_Y) w.push_back(t);
    check(!w.empty(), "%s: no words", state);
    for (size_t i = 0; i < w.size(); i++) {
        check(w[i].x >= 0 && w[i].x + w[i].w <= LCD_W && w[i].y >= 0 && w[i].y + w[i].h <= UI_BAR_Y, "%s: \"%s\" runs off the screen",
              state, w[i].t.c_str());
        for (size_t j = i + 1; j < w.size(); j++)
            check(w[i].x + w[i].w <= w[j].x || w[j].x + w[j].w <= w[i].x || w[i].y + w[i].h <= w[j].y || w[j].y + w[j].h <= w[i].y,
                  "%s: \"%s\" lies over \"%s\"", state, w[i].t.c_str(), w[j].t.c_str());
    }
}
/* The page as it is now: its buttons' words, "/" between the buttons (joined lines: a word is never broken in two,
 * which a line's own words would show). */
static std::string page(const char *state)
{
    fresh();
    apart(state);
    std::string o;
    for (int k = 0; k < ui_menu_per(); k++) {
        const std::string b = button(k, state);
        if (!b.empty()) o += (o.empty() ? "" : " / ") + b;
    }
    return o;
}
static void PAGE(const char *state, const char *want)
{
    const std::string got = page(state);
    check(got == want, "%s: the page says \"%s\", not \"%s\"", state, got.c_str(), want);
}
/* FORMAT's frame: the accent it can be tapped, dark greyed, yellow asked or under way. */
static void FRAME(const char *state, uint16_t want)
{
    int x, y, w, h;
    ui_menu_slot_rect(2, &x, &y, &w, &h);
    const uint16_t got = g_shadow[(y + h / 2) * LCD_W + x];
    check(got == want, "%s: FORMAT's frame is %s", state, got == C_ACCENT ? "lit" : got == C_DARK ? "greyed" : got == C_YELLOW ? "yellow" : "another colour");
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

/* A menu's button, on whichever of its pages it is. */
static bool go(const char *w)
{
    fresh();
    for (int i = 0; i < 6 && !says(w); i++) {
        pass(TOUCH_SWIPE_LEFT, 160, 80);
        fresh();
    }
    return tap_on(w);
}

static void home(void)
{
    launcher_main();
    walk_go_home();
    passes(2000);
    g_texts.clear();
}
static void to_page(void)                                /* SETTINGS > MAPS > FORMAT CARD */
{
    home();
    shell_launch(APP_IDX_settings);
    check(go("MAPS"), "SETTINGS has MAPS");
    check(go("FORMAT CARD"), "MAPS has FORMAT CARD");
}

/* ------------------------------------------------------------ the checks */
static void ways_checks(void)
{
    card_set(true, SF_ON_EXFAT, GB64, false);
    home();
    shell_launch(APP_IDX_settings);
    go("MAPS");
    fresh();
    apart("MAPS");
    shot("maps");
    check(go("FORMAT CARD"), "MAPS > FORMAT CARD");
    PAGE("from MAPS", "CARD|64 GB / ON IT|EXFAT / FORMAT");
    walk_back();
    fresh();
    check(says("LAYER") && says("FORMAT CARD"), "the bottom button twice goes back to MAPS");

    home();
    shell_launch(APP_IDX_settings);
    check(go("LOGS"), "SETTINGS > LOGS");
    check(go("CARD"), "LOGS > CARD");
    for (int i = 0; i < 2; i++) {
        fresh();
        apart("LOGS > CARD");
        shot(i ? "logs_card_2" : "logs_card");
        if (!i) pass(TOUCH_SWIPE_LEFT, 160, 80);
    }
    check(go("FORMAT"), "LOGS > CARD > FORMAT CARD");     /* (a button of a page of eight is narrow: its label is in two lines) */
    PAGE("from LOGS", "CARD|64 GB / ON IT|EXFAT / FORMAT");
    walk_back();
    fresh();
    check(says("FORMAT") && says("CARD") && !says("EXFAT"), "the bottom button twice goes back to the log's CARD");
}

static void ask_checks(void)
{
    card_set(true, SF_ON_EXFAT, GB64, false);
    to_page();
    g_card_asked = 0;
    PAGE("a new 64 GB card", "CARD|64 GB / ON IT|EXFAT / FORMAT");
    shot("exfat");
    FRAME("a new card", C_ACCENT);
    check(tap_on("FORMAT"), "a tap on FORMAT");
    PAGE("one tap", "CARD|64 GB / ON IT|EXFAT / TAP AGAIN|ERASES ALL|64 GB");
    shot("asks");
    FRAME("one tap", C_YELLOW);
    check(!g_card_asked, "one tap erases nothing");
    passes(3000);
    PAGE("three seconds on", "CARD|64 GB / ON IT|EXFAT / FORMAT");
    check(tap_on("FORMAT"), "a tap much later");
    PAGE("asked afresh", "CARD|64 GB / ON IT|EXFAT / TAP AGAIN|ERASES ALL|64 GB");
    check(!g_card_asked, "two taps with more than 3 s between erase nothing");

    card_set(true, SF_ON_FAT32, GB128, true);            /* another card, while the question is up */
    const WalkText *t = word("TAP AGAIN");
    check(t != nullptr, "the question is up");
    if (t) pass(TOUCH_TAP, t->x + 5, t->y + 5);
    check(!g_card_asked, "a yes for another card than the one asked about erases nothing");
    PAGE("another card", "CARD|128 GB / ON IT|1 GB USED / TAP AGAIN|ERASES ALL|128 GB");
    check(tap_on("TAP AGAIN"), "yes to that one");
    check(g_card_asked == 1, "two taps: one line to the console, not %d", g_card_asked);
    PAGE("it runs", "CARD|128 GB / ON IT|- / FORMATTING|37% / TIME LEFT|13 S");
    shot("running");
    FRAME("it runs", C_YELLOW);
    tap_on("FORMATTING");
    passes(50);
    tap_on("FORMATTING");
    check(g_card_asked == 1, "nothing more to tap while it runs");

    card_set(true, SF_ON_FAT32, GB64, true);             /* a capture begun since the page was last drawn */
    to_page();
    g_card_asked = 0;
    page("before the capture");
    g_card.busy = "CAPTURE RUNNING";
    check(tap_on("FORMAT"), "FORMAT as it was drawn");
    PAGE("a capture begun since", "CARD|64 GB / ON IT|1 GB USED / FORMAT|CAPTURE|RUNNING");
    g_card.busy = "";
    page("the capture over");
    tap_on("FORMAT");
    page("the question");
    g_card.busy = "CAPTURE RUNNING";
    tap_on("TAP AGAIN");
    check(!g_card_asked, "a capture begun since the question: nothing is erased");

    /* a button's frame is picked with the bottom button, pressed with the top one */
    card_set(true, SF_ON_FAT32, GB64, true);
    g_card.used = 0;
    to_page();
    g_card_asked = 0;
    PAGE("an empty FAT32 card", "CARD|64 GB / ON IT|NOTHING / FORMAT");
    shot("empty_fat32");
    for (int i = 0; i < 3; i++) walk_active()->button(1, false);
    walk_active()->button(0, false);
    check(!g_card_asked, "the top button asks first");
    PAGE("asked by the buttons", "CARD|64 GB / ON IT|NOTHING / TAP AGAIN|ERASES ALL|64 GB");
    walk_active()->button(0, false);
    check(g_card_asked == 1, "and the second press does it");
}

static void state_checks(void)
{
    card_set(false, 0, 0, false);
    to_page();
    g_card_asked = 0;
    PAGE("no card", "CARD|NONE / ON IT|- / FORMAT");
    shot("no_card");
    FRAME("no card", C_DARK);
    tap_on("FORMAT");
    passes(50);
    tap_on("FORMAT");
    check(!g_card_asked && !says("TAP AGAIN"), "no card: FORMAT does nothing");
    g_card.known = false;
    PAGE("not looked at yet", "CARD|- / ON IT|- / FORMAT");

    /* why not now, each whole */
    static const char *const busy[] = { "CAPTURE RUNNING", "FILES IN USE", "MAPS DOWNLOADING" };
    static const char *const lines[] = { "CAPTURE|RUNNING", "FILES IN|USE", "MAPS|DOWNLOADING" };
    for (int i = 0; i < 3; i++) {
        card_set(true, SF_ON_FAT32, GB64, true);
        g_card.busy = busy[i];
        PAGE(busy[i], (std::string("CARD|64 GB / ON IT|1 GB USED / FORMAT|") + lines[i]).c_str());
        if (!i) shot("capture_running");
        FRAME(busy[i], C_DARK);
        tap_on("FORMAT");
        tap_on("FORMAT");
        check(!g_card_asked, "%s: FORMAT does nothing", busy[i]);
    }

    /* what is on it, and how the last one ended: each word whole */
    for (int on = 0; on <= SF_ON_OTHER; on++) {
        card_set(true, on, GB32, false);
        const std::string p = page(sf_on_word(on));
        std::string flat = p;
        for (char &c : flat) c = c == '|' ? ' ' : c;
        check(flat == std::string("CARD 32 GB / ON IT ") + sf_on_word(on) + " / FORMAT", "what is on it: \"%s\"", p.c_str());
        if (on == SF_ON_OTHER) shot("on_other");
    }
    for (int e = 0; e < SF_E_N; e++) {
        card_set(e != SF_E_NONE && e != SF_E_PULLED, SF_ON_FAT32, GB64, e == SF_E_OK);
        g_card.used = 0;
        g_card.last = e;
        const std::string p = page(sf_why(e));
        std::string flat = p.substr(p.rfind(" / ") + 3);
        for (char &c : flat) c = c == '|' ? ' ' : c;
        const std::string want = e == SF_E_OK ? "LAST FORMAT DONE" : std::string("LAST FORMAT FAILED: ") + sf_why(e);
        check(flat == want, "how it ended: \"%s\", not \"%s\"", flat.c_str(), want.c_str());
        char nm[32];
        snprintf(nm, sizeof nm, "ended_%d", e);
        shot(nm);
    }

    /* every size there is, in its button and in the question; every time left */
    static const uint64_t sizes[] = { 67108864ull, 128000000ull, 1000000000ull, 1977614336ull, 4000000000ull, 7948206080ull, 15931539456ull,
                                      GB32, GB64, GB128, 255869321216ull, 512110190592ull, 1024209543168ull, 2000398934016ull, 2199023255040ull };
    for (const uint64_t b : sizes) {
        char sz[16], s[40];
        sf_size_text(sz, sizeof sz, b);
        snprintf(s, sizeof s, "a card of %s", sz);
        card_set(true, SF_ON_EXFAT, b, false);
        PAGE(s, (std::string("CARD|") + sz + " / ON IT|EXFAT / FORMAT").c_str());
        tap_on("FORMAT");
        PAGE(s, (std::string("CARD|") + sz + " / ON IT|EXFAT / TAP AGAIN|ERASES ALL|" + sz).c_str());
        ui_confirm_cancel();
        card_set(true, SF_ON_FAT32, b, true);
        g_card.used = b - 32768;
        page(s);
    }
    for (const uint32_t left : { 0u, 1u, 59u, 60u, 125u, 599u, 600u, 3599u, 3600u, 36000u }) {
        card_set(true, SF_ON_FAT32, GB64, false);
        g_card.running = true;
        g_card.pct = left ? 99 : 0;
        g_card.left_s = left;
        char s[32];
        snprintf(s, sizeof s, "%u s left", (unsigned)left);
        page(s);
        if (!left) shot("started");
    }
}

static std::string map_words(void)                       /* the words of the block in the middle of the map */
{
    fresh();
    std::string o;
    for (const char *w : { "NO MAP TILES", "ADD AN SD CARD OF MAPS", "THE APP MAKES ONE", "CARD NOT FAT32", "FORMAT CARD", "FORMAT IT IN",
                           "SETTINGS > MAPS", "FORMATTING THE CARD", "37%", "OR SET WIFI IN THE APP" })
        if (says(w)) o += (o.empty() ? "" : "|") + std::string(w);
    return o;
}
static void MAP(const char *state, const char *want)
{
    const std::string got = map_words();
    check(got == want, "%s: the MAP says \"%s\", not \"%s\"", state, got.c_str(), want);
}

static void map_checks(void)
{
    b_on = b_tiles_none = true;
    card_set(true, SF_ON_EXFAT, GB64, false);
    home();
    dash_open(DV_MAP);
    MAP("a card that is not FAT32", "CARD NOT FAT32|FORMAT CARD");
    shot("map_not_fat32");
    check(tap_on("FORMAT CARD"), "the MAP's button");
    check(walk_active() && !strcmp(walk_active()->name, "SETTINGS"), "it opens SETTINGS");
    PAGE("from the MAP", "CARD|64 GB / ON IT|EXFAT / FORMAT");
    shot("from_map");
    tap_on("FORMAT");
    fresh();
    tap_on("TAP AGAIN");
    check(g_card.running, "FORMAT from there");
    walk_back();
    MAP("back on the MAP while it formats", "FORMATTING THE CARD|37%");
    shot("map_formatting");
    check(tap_on("37%"), "the block is the way to the page");
    PAGE("the page again", "CARD|64 GB / ON IT|- / FORMATTING|37% / TIME LEFT|13 S");
    walk_back();
    fresh();
    check(walk_active() && strcmp(walk_active()->name, "SETTINGS") != 0, "and back to the MAP");
    card_set(true, SF_ON_FAT32, GB64, true);
    MAP("formatted: no maps on it yet", "NO MAP TILES|ADD AN SD CARD OF MAPS|THE APP MAKES ONE");
    shot("map_no_tiles");
    card_set(false, 0, 0, false);
    MAP("no card", "NO MAP TILES|ADD AN SD CARD OF MAPS|THE APP MAKES ONE");
    const WalkText *t = word("NO MAP TILES");
    if (t) pass(TOUCH_TAP, t->x + 20, t->y + 5);
    check(walk_active() && strcmp(walk_active()->name, "SETTINGS") != 0, "no button there without a card");
    b_tiles_none = false;
    MAP("with maps", "");

    /* a layer's map: taps are the layer's, so it says where */
    b_tiles_none = true;
    d_freedriver(3);
    card_set(true, SF_ON_EXFAT, GB64, false);
    home();
    shell_launch(APP_IDX_freedriver);
    passes(100);                                         /* (a list that does not change is not drawn again) */
    check(tap_on("MAP"), "FREEDRIVER's MAP");
    MAP("FREEDRIVER's map", "CARD NOT FAT32|FORMAT IT IN|SETTINGS > MAPS");
    shot("layer_not_fat32");
    g_card.running = true;
    g_card.pct = 37;
    g_card.left_s = 13;
    MAP("FREEDRIVER's map while it formats", "FORMATTING THE CARD|37%");
    shot("layer_formatting");
    b_on = b_tiles_none = false;
}

/* The page in each theme, to look at. */
static void theme_shots(void)
{
    for (int i = 0; i < UI_THEMES && s_dir; i++) {
        ui_theme_set(i);
        card_set(true, SF_ON_EXFAT, GB64, false);
        to_page();
        fresh();
        tap_on("FORMAT");
        fresh();
        shot((std::string("theme_") + ui_theme_name(i)).c_str());
    }
    ui_theme_set(0);
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc > 2 && !strcmp(argv[1], "shots")) s_dir = argv[2];
    ui_bar_init();
    ways_checks();
    ask_checks();
    state_checks();
    map_checks();
    theme_shots();
    printf("%d checks, %d failed\n", s_pass + s_fail, s_fail);
    return s_fail ? 1 : 0;
}
