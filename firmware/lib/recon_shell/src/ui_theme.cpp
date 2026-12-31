/**
 * ui_theme.cpp - the screen's colour themes (ui_kit.h): twelve, of two colours.
 *
 * The accent (C_CYAN, C_ACCENT) draws the lines: tile frames, icons, the
 * highlight, a menu row's ">", an app's name in its header. The
 * title colour (C_TITLE) draws the names: tile titles, a header's page, menu
 * labels, and the frame of the tile the buttons have picked. The page dots in
 * the bottom bar take the brighter of the two (C_BRIGHT). Every app draws
 * in these two, white for data and the soft grey for what is secondary; a
 * picture of strength (a waterfall) in the theme's heat scale (ui_heat).
 * What keeps its colour in every theme keeps a meaning: red alert, yellow
 * armed or held; and WARDRIVE's Wi-Fi security column, the battery's charge
 * (green, amber, red), the drone ticker's hot pink and SENSORS' readings.
 * So neither colour of any theme is red, amber, yellow or green, and no
 * accent comes near white or the soft grey of values: a lit line and a dim
 * one stay apart.
 *
 * Picked in SETTINGS > DISPLAY > THEME, the bottom button held on the main menu, or with
 * `theme [1-12 | name]` (USB or
 * the phone's Bluetooth console), kept in NVS (recon-ui/theme), applied at
 * boot before anything is drawn.
 */
#include "ui_bar.h"
#include "ui_kit.h"
#include "ui_pages.h"

#include <Preferences.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console: the phone sees every change */

typedef struct { const char *name; rgb_t accent, title; } theme_t;

/* Flat and bright: on the tiles' panel every title reads at 9:1 or more and
 * every accent at 5.5:1 or more. Amber and ember moods are left out on
 * purpose: amber is the armed colour and ember is next to the alert red. Pink
 * is a title colour only, never the accent: as a frame it came too close to
 * the alert red. */
static constexpr theme_t k_themes[UI_THEMES] = {
    { "RECON", { 46, 230, 214 }, { 232, 237, 243 } },   /* the phone app's: cyan lines, white names */
    { "NEON", { 255, 60, 240 }, { 60, 230, 255 } },     /* night city: magenta tubes, cyan signs */
    { "SYNTH", { 160, 110, 255 }, { 255, 140, 230 } },  /* synthwave: a violet grid, a pink sky */
    { "GRID", { 40, 140, 255 }, { 60, 230, 255 } },     /* electric blue lines, cyan type */
    { "MIAMI", { 0, 215, 235 }, { 255, 140, 230 } },    /* turquoise water, flamingo pink */
    { "ICE", { 110, 200, 255 }, { 215, 238, 255 } },    /* pale glacier blue, frost white */
    { "PLASMA", { 205, 90, 255 }, { 240, 236, 255 } },  /* a purple arc, white-hot names */
    { "ABYSS", { 0, 175, 255 }, { 255, 150, 225 } },    /* deep water blue, a pink glow in it */
    { "AURORA", { 90, 235, 255 }, { 210, 175, 255 } },  /* polar aqua, lavender sky */
    { "COBALT", { 90, 150, 255 }, { 232, 237, 243 } },  /* cobalt lines, white names */
    { "OUTRUN", { 255, 90, 230 }, { 170, 190, 255 } },  /* a magenta road, a periwinkle dusk */
    { "BLACKLIGHT", { 180, 100, 255 }, { 120, 255, 255 } },   /* UV purple, what glows under it */
};

/* rgb565_swapped at compile time: theme 1 is in place before any code runs. */
static constexpr uint16_t px(rgb_t c)
{
    return (uint16_t)((((c.g & 0x1c) << 3 | c.b >> 3) << 8) | (c.r & 0xf8) | c.g >> 5);
}
uint16_t ui_accent_px = px(k_themes[0].accent), ui_title_px = px(k_themes[0].title);
/* The brighter of a theme's two colours to the eye (the weights of red, green and blue in a screen's
 * light, on the values squared): its names' in most, its lines' in MIAMI and AURORA. */
static constexpr uint32_t light(rgb_t c) { return 2126u * c.r * c.r + 7152u * c.g * c.g + 722u * c.b * c.b; }
static constexpr rgb_t brighter(rgb_t a, rgb_t t) { return light(a) > light(t) ? a : t; }
uint16_t ui_bright_px = px(brighter(k_themes[0].accent, k_themes[0].title));
/* a live block's background (ui_kit.h): the panel's navy with a fifth of the accent in it */
static constexpr rgb_t live_bg(rgb_t a) { return { (uint8_t)(6 + (a.r - 6) / 5), (uint8_t)(10 + (a.g - 10) / 5), (uint8_t)(22 + (a.b - 22) / 5) }; }
uint16_t ui_live_px = px(live_bg(k_themes[0].accent));

static int s_theme;
static bool s_redrawing;

static void apply(int i)
{
    s_theme = i;
    ui_accent_px = rgb(k_themes[i].accent);
    ui_title_px = rgb(k_themes[i].title);
    ui_bright_px = rgb(brighter(k_themes[i].accent, k_themes[i].title));
    ui_live_px = rgb(live_bg(k_themes[i].accent));
}

int ui_theme(void) { return s_theme; }
rgb_t ui_theme_accent_rgb(void) { return k_themes[s_theme].accent; }
rgb_t ui_theme_title_rgb(void) { return k_themes[s_theme].title; }
const char *ui_theme_name(int i) { return i >= 0 && i < UI_THEMES ? k_themes[i].name : ""; }
bool ui_theme_redrawing(void) { return s_redrawing; }

/* Between two bright colours, each step as bright as they are (a plain blend can go grey half
 * way; FOXHUNTER's map, fox_map.cpp, steps its colours the same way). */
static rgb_t bright_mix(rgb_t a, rgb_t b, float f)
{
    rgb_t m = rgb_mix(a, b, f);
    float va = fmaxf(a.r, fmaxf(a.g, a.b)), vb = fmaxf(b.r, fmaxf(b.g, b.b));
    float have = fmaxf(m.r, fmaxf(m.g, m.b)), k = have > 0 ? (va + (vb - va) * f) / have : 1.0f;
    rgb_t o = { (uint8_t)fminf(255.0f, m.r * k), (uint8_t)fminf(255.0f, m.g * k), (uint8_t)fminf(255.0f, m.b * k) };
    return o;
}

const uint16_t *ui_heat(void)
{
    static uint16_t *pal;                  /* PSRAM: looked up a pixel at a time, as the pictures are */
    static int made = -1;
    if (!pal && !(pal = shell_px_alloc(256))) return NULL;
    if (made == s_theme) return pal;
    made = s_theme;
    const rgb_t bg = { 7, 9, 12 }, white = { 255, 255, 255 };   /* C_BLACK, and white */
    const rgb_t a = k_themes[s_theme].accent, t = k_themes[s_theme].title;
    const struct { int at; rgb_t c; } k[] = {
        { 0, bg }, { 40, rgb_mix(bg, a, 0.15f) }, { 90, rgb_mix(bg, a, 0.5f) }, { 140, a }, { 200, t }, { 255, white },
    };
    for (int i = 0, j = 0; i < 256; ++i) {
        while (j < 4 && i > k[j + 1].at) j++;
        float f = (float)(i - k[j].at) / (float)(k[j + 1].at - k[j].at);
        pal[i] = rgb(j == 3 ? bright_mix(k[j].c, k[j + 1].c, f) : rgb_mix(k[j].c, k[j + 1].c, f));
    }
    return pal;
}

void ui_theme_load(void)
{
    Preferences p;
    int i = 0;
    if (p.begin("recon-ui", true)) {
        i = p.getUChar("theme", 0);
        p.end();
    }
    apply(i < UI_THEMES ? i : 0);
}

bool ui_theme_set(int i)
{
    if (i < 0 || i >= UI_THEMES) return false;
    if (i == s_theme) return true;
    apply(i);
    Preferences p;
    if (p.begin("recon-ui", false)) {
        p.putUChar("theme", (uint8_t)i);
        p.end();
    }
    return true;
}

/* The screen as it is, in the new colours: home, or the open app drawn again
 * (shell_redraw). SETTINGS, MESH and BLUE stay where they are (they check
 * ui_theme_redrawing); the others come back on their first view. Under the
 * keyboard only the keyboard is drawn: the app draws itself when it closes. */
static void redraw(void)
{
    ui_bar_redraw();                       /* the bottom bar, on every screen, keyboard or not */
    if (ui_kb_active()) {
        ui_kb_redraw();
        return;
    }
    s_redrawing = true;
    shell_redraw();
    s_redrawing = false;
}

static void names(char *o, size_t n)
{
    o[0] = 0;
    for (int i = 0; i < UI_THEMES; ++i) {
        char t[16];
        snprintf(t, sizeof t, "%s%d %s", i ? " " : "", i + 1, k_themes[i].name);
        strlcat(o, t, n);
    }
}

/* The theme in use, said on the console (USB and the phone's Bluetooth): OK theme <n> <NAME>
 * accent #RRGGBB title #RRGGBB (1 RECON 2 NEON ...). A linked phone's app wears what it says. */
static void say(void)
{
    char list[160];
    names(list, sizeof list);
    const theme_t &t = k_themes[s_theme];
    Serial.printf("OK theme %d %s accent #%02X%02X%02X title #%02X%02X%02X (%s)\n", s_theme + 1, t.name, t.accent.r,
                  t.accent.g, t.accent.b, t.title.r, t.title.g, t.title.b, list);
}

/* The next theme, round (the main menu's bottom button held): kept, drawn in, and said, so a
 * linked phone follows it as it would the console's `theme`. */
int ui_theme_next(void)
{
    ui_theme_set((s_theme + 1) % UI_THEMES);
    redraw();
    say();
    return s_theme;
}

/* theme [1-12 | name]: OK theme <n> <NAME> accent #RRGGBB title #RRGGBB (1 RECON 2 NEON ...) */
bool ui_theme_console(const String &verb, const String &rest)
{
    if (verb != "theme") return false;
    String r = rest;
    r.trim();
    if (r.length()) {
        int i = -1;
        if (isdigit((unsigned char)r[0])) i = r.toInt() - 1;
        for (int k = 0; k < UI_THEMES && i < 0; ++k)
            if (r.equalsIgnoreCase(k_themes[k].name)) i = k;
        if (i < 0 || i >= UI_THEMES) {
            char list[160];
            names(list, sizeof list);
            Serial.printf("ERR usage: theme [1-%d | name] (%s)\n", UI_THEMES, list);
            return true;
        }
        if (i != s_theme) {
            ui_theme_set(i);
            redraw();
        }
    }
    say();
    return true;
}
