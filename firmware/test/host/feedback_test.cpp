// feedback_test: what the Recon's lights and motor do (lib/recon_shell/src/feedback_core.c). Checked,
// for every screen in each of the 12 themes: a look of known patterns and periods that survives the
// wire unchanged, every colour clean and bright (vivid: never a washed-out white or grey), front and
// back each their own (never a mirror; ESP-SDR's dark); FOXHUNTER clicking faster the closer it is.
// Touches: subtle (ticks of 34 ms at most, 70 ms in all; a push 22 ms at least; lights of half a second at most), in the
// look's colour (the theme's where the look is dark); the touches of a pass kept as the one that
// ranks highest. Detections: each kind its own light (shape and colours) and buzz, a notice's: whole
// pulses (100 to 300 ms, never ticks), felt apart, never an endless buzz; the dashboard's kinds mapped
// (police first, never the fox's own target); one at most every 3 s, a more severe kind breaking in
// after 1 s. AXEOFF: a soft violet while it scans, pink and blue only for a catch and while it is near.
// SDR's FPV scan finding a channel: the back light alone flashes red twice, each flash with
// one of two pulses, the front's signal light untouched. FREEDRIVER finding a network whose internet
// works: both lights flash green three times, one with each note of its tune and each pulse. Every
// notice's buzz (the detections, the FPV find, the sound key's end, FREEDRIVER's find) full on, 3.2 V at
// most, with no kick. The motor: a kick from rest at the
// start of every on-step, the level after it, the buzz's own length in all. The boot: both lights breathing,
// each its own colour in every theme, gliding from dark, through the breaths, into the home look.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

#include "det_kind.h"
#include "feedback_core.h"

static int fails = 0, checks = 0;
#define CHECK(c)                                                    \
    do {                                                            \
        checks++;                                                   \
        if (!(c)) {                                                 \
            fails++;                                                \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);      \
        }                                                           \
    } while (0)
#define CHECKF(c, ...)                                              \
    do {                                                            \
        checks++;                                                   \
        if (!(c)) {                                                 \
            fails++;                                                \
            printf("FAIL %s:%d %s: ", __FILE__, __LINE__, #c);      \
            printf(__VA_ARGS__);                                    \
            printf("\n");                                           \
        }                                                           \
    } while (0)

// ui_theme.cpp's twelve themes: accent, title
static const fb_theme_t k_themes[] = {
    { { 46, 230, 214 }, { 232, 237, 243 } },  { { 255, 60, 240 }, { 60, 230, 255 } },
    { { 160, 110, 255 }, { 255, 140, 230 } }, { { 40, 140, 255 }, { 60, 230, 255 } },
    { { 0, 215, 235 }, { 255, 140, 230 } },   { { 110, 200, 255 }, { 215, 238, 255 } },
    { { 205, 90, 255 }, { 240, 236, 255 } },  { { 0, 175, 255 }, { 255, 150, 225 } },
    { { 90, 235, 255 }, { 210, 175, 255 } },  { { 90, 150, 255 }, { 232, 237, 243 } },
    { { 255, 90, 230 }, { 170, 190, 255 } },  { { 180, 100, 255 }, { 120, 255, 255 } },
};

static int mx(fx_rgb_t c) { return c.r > c.g ? (c.r > c.b ? c.r : c.b) : (c.g > c.b ? c.g : c.b); }
static int mn(fx_rgb_t c) { return c.r < c.g ? (c.r < c.b ? c.r : c.b) : (c.g < c.b ? c.g : c.b); }
static bool black(fx_rgb_t c) { return !c.r && !c.g && !c.b; }
// clean: its weakest channel at most a third of its strongest (no white or grey in it)
static bool clean(fx_rgb_t c) { return black(c) || mn(c) * 3 <= mx(c); }
static bool same_side(const fx_side_t &a, const fx_side_t &b)
{
    return a.pat == b.pat && fx_rgb_eq(a.a, b.a) && fx_rgb_eq(a.b, b.b) && a.period == b.period && a.phase == b.phase;
}

static void vivid()
{
    fx_rgb_t white = { 232, 237, 243 }, blue = { 77, 163, 255 }, grey = { 100, 100, 110 };
    fx_rgb_t v = fb_vivid(white, blue);
    CHECK(mx(v) == 255 && mn(v) == 0);                          // the fallback, vivid
    v = fb_vivid(grey, grey);                                   // both grey: the RECON cyan
    CHECK(mx(v) == 255 && mn(v) == 0);
    fx_rgb_t pastel = { 167, 139, 250 };
    v = fb_vivid(pastel, blue);
    CHECK(mx(v) == 255 && mn(v) == 0 && v.b == 255 && v.r > v.g);   // still violet, now vivid
}

static void looks()
{
    int t = 0;
    for (const fb_theme_t &th : k_themes) {
        for (int s = 0; s < FB_S_COUNT; ++s) {
            fx_scene_t sc;
            fb_scene(s, &th, -1, &sc);
            for (int k = 0; k < FX_SIDES; ++k) {
                const fx_side_t &d = sc.s[k];
                CHECKF(d.pat < FX_P_COUNT, "theme %d %s side %d pattern %u", t, fb_screen_name(s), k, d.pat);
                CHECK(d.period >= FX_PERIOD_MIN && d.period <= FX_PERIOD_MAX);
                CHECKF(clean(d.a) && clean(d.b), "theme %d %s side %d: a washed-out colour", t, fb_screen_name(s), k);
                if (s == FB_S_AXEOFF)                               // the one soft glow (axeoff())
                    CHECK(mx(d.a) == FB_GLOW && mx(d.b) == FB_GLOW_LOW);
                else if (d.pat != FX_P_OFF)
                    CHECKF(mx(d.a) == 255, "theme %d %s side %d: a dim colour (%d %d %d)", t, fb_screen_name(s), k,
                           d.a.r, d.a.g, d.a.b);
                if (d.pat == FX_P_BLEND || d.pat == FX_P_SPARKLE || d.pat == FX_P_FLAME)
                    CHECKF(!fx_rgb_eq(d.a, d.b), "theme %d %s side %d: a two-colour pattern of one", t,
                           fb_screen_name(s), k);
            }
            if (s == FB_S_DARK) {
                CHECK(sc.s[0].pat == FX_P_OFF && sc.s[1].pat == FX_P_OFF);
            } else {
                CHECKF(!same_side(sc.s[0], sc.s[1]), "theme %d %s: front and back the same", t, fb_screen_name(s));
                CHECK(sc.s[0].pat != FX_P_OFF && sc.s[1].pat != FX_P_OFF);
            }
            // through the wire unchanged
            uint8_t p[FX_SCENE_LEN];
            fx_scene_t back;
            CHECK(fx_scene_pack(&sc, p) == FX_SCENE_LEN && fx_scene_unpack(p, FX_SCENE_LEN, &back) &&
                  fx_scene_eq(&back, &sc));
        }
        t++;
    }
    // the modes each their own look (front side), apart from the menus'
    fx_scene_t a, b;
    for (int s = FB_S_LIVE; s < FB_S_COUNT; ++s)
        for (int u = s + 1; u < FB_S_COUNT; ++u) {
            fb_scene(s, &k_themes[0], -1, &a);
            fb_scene(u, &k_themes[0], -1, &b);
            CHECKF(!fx_scene_eq(&a, &b), "%s and %s look the same", fb_screen_name(s), fb_screen_name(u));
        }
    // FPV and SDR: the front is the receiver's own status light (C5VRX's, the Recon's ESP-SDR's), the
    // back a look of its own; SDR's in the theme's two colours
    fb_scene(FB_S_FPV, &k_themes[0], -1, &a);
    CHECK(a.s[FX_FRONT].pat == FX_P_STATUS);
    for (const fb_theme_t &th : k_themes) {
        fb_scene(FB_S_SDR, &th, -1, &a);
        fx_rgb_t acc = fb_vivid(th.accent, { 46, 230, 214 });
        CHECK(a.s[FX_FRONT].pat == FX_P_STATUS && fx_rgb_eq(a.s[FX_FRONT].a, acc));
        CHECK(a.s[FX_BACK].pat == FX_P_SPARKLE && fx_rgb_eq(a.s[FX_BACK].a, acc) && !fx_rgb_eq(a.s[FX_BACK].b, acc));
    }
    // the screen off: dark, and no screen's look is
    fb_scene(FB_S_DARK, &k_themes[0], -1, &a);
    CHECK(a.s[FX_FRONT].pat == FX_P_OFF && a.s[FX_BACK].pat == FX_P_OFF && !strcmp(fb_screen_name(FB_S_DARK), "dark"));
    // the theme shows at home
    fb_scene(FB_S_HOME, &k_themes[1], -1, &a);
    fb_scene(FB_S_HOME, &k_themes[3], -1, &b);
    CHECK(!fx_scene_eq(&a, &b));
    // FOXHUNTER: faster the closer
    int last = 100000;
    for (int h = 0; h <= 255; h += 15) {
        uint16_t p = fb_hunt_period(h);
        CHECK(p < last && p >= FX_PERIOD_MIN);
        last = p;
        fb_scene(FB_S_FOXHUNT, &k_themes[0], h, &a);
        CHECK(a.s[FX_FRONT].pat == FX_P_GEIGER && a.s[FX_FRONT].period == p);
    }
    CHECK(fb_hunt_period(-1) > fb_hunt_period(0));
    // the modes by id
    CHECK(fb_mode_screen("detector") == FB_S_DETECTOR && fb_mode_screen("foxhunter") == FB_S_FOXHUNT &&
          fb_mode_screen("skyspy") == FB_S_SKYSPY && fb_mode_screen("axeoff") == FB_S_AXEOFF &&
          fb_mode_screen("flock-wifi") == FB_S_FLOCK && fb_mode_screen("blesniff") == FB_S_BLUE &&
          fb_mode_screen("pcap") == FB_S_CAPTURE && fb_mode_screen("mesh") == FB_S_MESH &&
          fb_mode_screen(nullptr) == FB_S_BLUE);
}

static int on_ms(const fb_buzz_t &z, int *longest)
{
    int on = 0;
    *longest = 0;
    for (int i = 0; i < z.n; i += 2) {
        on += z.ms[i];
        if (z.ms[i] > *longest) *longest = z.ms[i];
    }
    return on;
}

static void touches()
{
    fx_rgb_t accent = { 0, 255, 232 };
    for (int s = 0; s < FB_S_COUNT; ++s) {
        fx_scene_t sc;
        fb_scene(s, &k_themes[0], -1, &sc);
        for (int ev = 0; ev < FB_UI_COUNT; ++ev) {
            fx_event_t l;
            fb_buzz_t z;
            fb_ui(ev, &sc, accent, &l, &z);
            CHECK(l.shape > FX_E_NONE && l.shape < FX_E_COUNT);
            CHECKF(fx_event_ms(&l) <= 500, "%s: %u ms of light", fb_ui_name(ev), (unsigned)fx_event_ms(&l));
            CHECK(clean(l.a) && clean(l.b));
            if (l.shape != FX_E_DIP) CHECKF(!black(l.a), "%s on %s: a dark light", fb_ui_name(ev), fb_screen_name(s));
            int longest, on = on_ms(z, &longest);
            CHECK(z.n >= 1 && z.n <= FB_BUZZ_MAX && z.n % 2 == 1);
            CHECKF(longest <= 34 && on <= 70, "%s: %d ms on, %d at once", fb_ui_name(ev), on, longest);
            // a push (a tap, a button, opening, closing) is felt: 22 ms at least (the user: stronger)
            if (ev != FB_UI_SWIPE_L && ev != FB_UI_SWIPE_R)
                CHECKF(z.ms[0] >= 22, "%s: a push of %d ms", fb_ui_name(ev), (int)z.ms[0]);
            CHECK(l.prio < 100);                                // never over a detection's
            // the wire
            uint8_t p[FX_EVENT_LEN];
            fx_event_t back;
            CHECK(fx_event_pack(&l, p) == FX_EVENT_LEN && fx_event_unpack(p, FX_EVENT_LEN, &back) &&
                  !memcmp(&back, &l, sizeof l));
        }
        // a tap glints in the look's colour
        fx_event_t l;
        fb_buzz_t z;
        fb_ui(FB_UI_TAP, &sc, accent, &l, &z);
        if (s != FB_S_DARK) {
            fx_rgb_t c = sc.s[FX_FRONT].a;
            CHECK((l.a.r > 0) == (c.r > 0) && (l.a.g > 0) == (c.g > 0) && (l.a.b > 0) == (c.b > 0));
        } else {
            CHECK(l.a.g > 0 && l.a.b > 0);                      // the theme's accent where the look is dark
        }
    }
    // swipes run opposite ways
    fx_event_t l, r;
    fb_buzz_t z;
    fb_ui(FB_UI_SWIPE_L, nullptr, { 0, 255, 232 }, &l, &z);
    fb_ui(FB_UI_SWIPE_R, nullptr, { 0, 255, 232 }, &r, &z);
    CHECK(l.shape == FX_E_SWEEP && r.shape == FX_E_SWEEP && !(l.sides & FX_EF_REVERSE) && (r.sides & FX_EF_REVERSE));
    // one pass, one touch: the one that ranks highest, in any order
    fb_pending_t p = { -1 };
    fb_pending_add(&p, FB_UI_TAP);
    fb_pending_add(&p, FB_UI_OPEN);
    fb_pending_add(&p, FB_UI_TAP);
    CHECK(p.ev == FB_UI_OPEN);
    p.ev = -1;
    fb_pending_add(&p, FB_UI_CLOSE);
    fb_pending_add(&p, FB_UI_SWIPE_L);
    CHECK(p.ev == FB_UI_CLOSE);
    fb_pending_add(&p, 99);
    CHECK(p.ev == FB_UI_CLOSE);
}

static void detections()
{
    fx_event_t l[FB_D_COUNT];
    fb_buzz_t z[FB_D_COUNT];
    for (int k = 0; k < FB_D_COUNT; ++k) {
        fb_det(k, &l[k], &z[k]);
        CHECK(l[k].shape > FX_E_NONE && l[k].shape < FX_E_COUNT && (l[k].sides & FX_EF_BOTH) == FX_EF_BOTH);
        CHECKF(fx_event_ms(&l[k]) >= 400 && fx_event_ms(&l[k]) <= 1500, "%s: %u ms", fb_det_name(k),
               (unsigned)fx_event_ms(&l[k]));
        CHECK(clean(l[k].a) && clean(l[k].b) && mx(l[k].a) == 255);
        CHECK(l[k].prio >= 100);                                // over every touch
        int longest, on = on_ms(z[k], &longest);
        CHECK(z[k].n >= 1 && z[k].n <= FB_BUZZ_MAX && z[k].n % 2 == 1);
        CHECKF(on <= FB_ALERT_ON_MAX_MS && longest <= FB_ALERT_MAX_MS, "%s: %d ms of buzz", fb_det_name(k), on);
        int total = 0;
        for (int i = 0; i < z[k].n; ++i) total += z[k].ms[i];
        CHECKF(total <= 800, "%s: %d ms in all", fb_det_name(k), total);
    }
    // each its own rhythm (shape, count, period) and buzz
    for (int a = 0; a < FB_D_COUNT; ++a)
        for (int b = a + 1; b < FB_D_COUNT; ++b) {
            bool light_same = l[a].shape == l[b].shape && l[a].count == l[b].count && l[a].period == l[b].period;
            bool buzz_same = z[a].n == z[b].n && !memcmp(z[a].ms, z[b].ms, sizeof z[a].ms);
            CHECKF(!light_same && !buzz_same, "%s and %s alike", fb_det_name(a), fb_det_name(b));
        }
    // every detection flashes pink (red full, no green, blue under the red), dark between
    for (int k = 0; k < FB_D_COUNT; ++k) {
        if (k == FB_D_POLICE) continue;
        CHECKF(l[k].a.r == 255 && l[k].a.g == 0 && l[k].a.b >= 80 && l[k].a.b < 255 && black(l[k].b), "%s not pink",
               fb_det_name(k));
        CHECK(l[k].shape == FX_E_BLINK || l[k].shape == FX_E_ALT);   // a flash, not a swell
    }
    // the police body cam: purple and blue swapping (the purple's red under its blue, the blue with no red)
    CHECK(l[FB_D_POLICE].shape == FX_E_ALT && l[FB_D_POLICE].a.b == 255 && l[FB_D_POLICE].a.r >= 120 &&
          l[FB_D_POLICE].a.r < 255 && l[FB_D_POLICE].a.g == 0 && l[FB_D_POLICE].b.b == 255 && l[FB_D_POLICE].b.r == 0);
    CHECK(!fx_rgb_eq(l[FB_D_POLICE].a, l[FB_D_DRONE].a) && !fx_rgb_eq(l[FB_D_POLICE].b, l[FB_D_DRONE].b));
    // the dashboard's kinds
    CHECK(fb_det_kind(0) == FB_D_OTHER);
    CHECK(fb_det_kind(DK_AXON) == FB_D_POLICE && fb_det_kind(DK_AXON | DK_TRACKER) == FB_D_POLICE);
    CHECK(fb_det_kind(DK_BODYCAM) == FB_D_POLICE && fb_det_kind(DK_BODYCAM | DK_MESHT) == FB_D_POLICE &&
          fb_det_kind(DK_FOX | DK_BODYCAM) == -1);
    CHECK(fb_det_kind(DK_FLOCK) == FB_D_ALPR && fb_det_kind(DK_TRACKER) == FB_D_TRACKER &&
          fb_det_kind(DK_MESHT) == FB_D_MESHT);
    CHECK(fb_det_kind(DK_FOX) == -1 && fb_det_kind(DK_FOX | DK_AXON) == -1);
    // severity: police first, Meshtastic last
    CHECK(fb_det_severity(FB_D_POLICE) > fb_det_severity(FB_D_DRONE) &&
          fb_det_severity(FB_D_DRONE) > fb_det_severity(FB_D_TRACKER) &&
          fb_det_severity(FB_D_OTHER) > fb_det_severity(FB_D_MESHT));
    // the gate
    uint32_t last = 0;
    int sev = 0;
    CHECK(fb_det_gate(10000, &last, &sev, FB_D_OTHER));
    CHECK(!fb_det_gate(11000, &last, &sev, FB_D_OTHER));      // the same kind, 1 s on
    CHECK(!fb_det_gate(12999, &last, &sev, FB_D_MESHT));      // a milder one, under 3 s
    CHECK(fb_det_gate(13000, &last, &sev, FB_D_MESHT));       // 3 s on: anything
    CHECK(!fb_det_gate(13500, &last, &sev, FB_D_POLICE));     // more severe, but under 1 s
    CHECK(fb_det_gate(14000, &last, &sev, FB_D_POLICE));      // more severe, 1 s on
    CHECK(!fb_det_gate(15500, &last, &sev, FB_D_DRONE));      // milder than the police cam, 1.5 s on
    // a flood of detections: one every 3 s at most
    last = 0;
    sev = 0;
    int played = 0;
    for (uint32_t t = 100000; t < 160000; t += 50)
        if (fb_det_gate(t, &last, &sev, FB_D_OTHER)) played++;
    CHECKF(played == 20, "%d in a minute", played);
    // names for `led test`
    CHECK(fb_test_find("tap") == FB_UI_TAP && fb_test_find("open") == FB_UI_OPEN && fb_test_find("swipe") == FB_UI_SWIPE_L);
    CHECK(fb_test_find("police") == FB_UI_COUNT + FB_D_POLICE && fb_test_find("axon") == FB_UI_COUNT + FB_D_POLICE);
    CHECK(fb_test_find("drone") == FB_UI_COUNT + FB_D_DRONE && fb_test_find("flock") == FB_UI_COUNT + FB_D_ALPR);
    CHECK(fb_test_find("meshtastic") == FB_UI_COUNT + FB_D_MESHT && fb_test_find("nope") == -1);
}

// AXEOFF: scanning, a soft violet glow, never the pink or the blue of a catch, never dark, at every
// level, as the C5 draws it; a body cam caught: pink and blue swapping, far brighter, in both lights;
// while it is near, the lights fading between the two, opposite each other; every other kind's light
// and every other screen's as they are.
static void axeoff()
{
    const fx_rgb_t pink = { 255, 0, 140 }, blue = { 0, 70, 255 };
    fx_scene_t scan, near, sc;
    fb_axeoff_scene(false, &scan);
    fb_axeoff_scene(true, &near);
    fb_scene(FB_S_AXEOFF, &k_themes[0], -1, &sc);
    CHECK(fx_scene_eq(&sc, &scan) && !fx_scene_eq(&scan, &near));
    fx_event_t l, was;
    fb_buzz_t z, zwas;
    fb_det_on(FB_S_AXEOFF, FB_D_POLICE, &l, &z);
    fb_det(FB_D_POLICE, &was, &zwas);
    CHECK(fx_rgb_eq(l.a, pink) && fx_rgb_eq(l.b, blue) && l.shape == FX_E_ALT && !memcmp(&z, &zwas, sizeof z));
    CHECK(l.prio == was.prio && l.count == was.count && l.period == was.period);
    for (int s = -1; s < FB_S_COUNT; ++s)
        for (int k = 0; k < FB_D_COUNT; ++k) {
            if (s == FB_S_AXEOFF && k == FB_D_POLICE) continue;
            fb_det_on(s, k, &l, &z);
            fb_det(k, &was, &zwas);
            CHECKF(!memcmp(&l, &was, sizeof l) && !memcmp(&z, &zwas, sizeof z), "%s on screen %d", fb_det_name(k), s);
        }
    fb_det_on(FB_S_AXEOFF, FB_D_POLICE, &l, &z);
    for (int level = 1; level < FX_LEVELS; ++level) {
        const int peak = k_fx_peak[level];
        fx_t e;
        fx_init(&e, (uint8_t)level);
        fx_set_scene(&e, &scan, 0);
        int lo[FX_SIDES] = { 255, 255 }, hi[FX_SIDES] = { 0, 0 };
        for (uint32_t now = 1000; now < 11000; now += 10) {
            fx_rgb_t o[FX_SIDES];
            fx_render(&e, now, o);
            for (int i = 0; i < FX_SIDES; ++i) {
                CHECKF(o[i].r && !o[i].g && o[i].b, "level %d, %u ms, side %d: %d %d %d", level, now, i, o[i].r, o[i].g, o[i].b);
                // between the blue's hue (224) and the pink's (327), 30 degrees and more from each
                CHECKF(fb_hue_gap(o[i], pink) >= 30 && fb_hue_gap(o[i], blue) >= 30, "level %d, %u ms, side %d: %d from pink, %d from blue",
                       level, now, i, fb_hue_gap(o[i], pink), fb_hue_gap(o[i], blue));
                if (o[i].b < lo[i]) lo[i] = o[i].b;
                if (o[i].b > hi[i]) hi[i] = o[i].b;
            }
        }
        for (int i = 0; i < FX_SIDES; ++i)
            CHECKF(hi[i] <= peak / 2 + 1 && lo[i] * 5 >= peak && hi[i] > lo[i], "level %d side %d: %d to %d of %d", level, i, lo[i], hi[i], peak);
        // a catch over it: each light pink, then blue, full on, never both the same
        const uint32_t t0 = 20000;
        CHECK(fx_fire(&e, &l, t0));
        int pinks[FX_SIDES] = { 0, 0 }, blues[FX_SIDES] = { 0, 0 };
        for (uint32_t now = t0; now < t0 + fx_event_ms(&l); now += 10) {
            fx_rgb_t o[FX_SIDES];
            fx_render(&e, now, o);
            for (int i = 0; i < FX_SIDES; ++i) {
                CHECKF(mx(o[i]) == peak, "level %d, %u ms into the flash, side %d: %d of %d", level, now - t0, i, mx(o[i]), peak);
                if (o[i].r > o[i].b) pinks[i]++; else blues[i]++;
            }
            CHECK((o[0].r > o[0].b) != (o[1].r > o[1].b));
        }
        CHECK(pinks[0] >= 30 && pinks[1] >= 30 && blues[0] >= 30 && blues[1] >= 30);
        // near: each side all the way to pink and all the way to blue, the other at the far end
        fx_set_scene(&e, &near, 30000);
        int topink[FX_SIDES] = { 360, 360 }, toblue[FX_SIDES] = { 360, 360 };
        for (uint32_t now = 31000; now < 35000; now += 10) {
            fx_rgb_t o[FX_SIDES];
            fx_render(&e, now, o);
            for (int i = 0; i < FX_SIDES; ++i) {
                int p = fb_hue_gap(o[i], pink), b = fb_hue_gap(o[i], blue);
                if (p < topink[i]) topink[i] = p;
                if (b < toblue[i]) toblue[i] = b;
                CHECKF(mx(o[i]) * 10 >= peak * 6, "level %d, near, side %d: %d of %d", level, i, mx(o[i]), peak);
            }
        }
        for (int i = 0; i < FX_SIDES; ++i) CHECKF(topink[i] <= 6 && toblue[i] <= 6, "level %d side %d: %d, %d", level, i, topink[i], toblue[i]);
    }
}

// SDR's FPV scan finding a channel (sdr_fpv_finds): the back light alone, red, two flashes, each in
// step with one of two fast pulses; above every touch, as a drone; its own light and buzz, apart
// from every detection's; `led test fpv`. Drawn as the patched ESP-SDR draws it (fx_render every
// 10 ms over the SDR look, its signal light green): the back red, dark, red, dark, then the look
// again; the front the signal light all along, as if nothing had come.
static void fpv_find()
{
    fx_event_t l;
    fb_buzz_t z;
    fb_fpv_find(&l, &z);
    CHECK(l.shape == FX_E_BLINK && l.sides == FX_EF_BACK && l.count == 2);
    CHECK(l.a.r == 255 && l.a.g == 0 && l.a.b * 4 < 255 && black(l.b));         // red, dark between
    fx_event_t dl;
    fb_buzz_t dz;
    fb_det(FB_D_DRONE, &dl, &dz);
    CHECK(l.prio >= 100 && l.prio == dl.prio);                                   // over every touch, a drone's rank
    CHECK(z.n == 3 && z.ms[0] > 0 && z.ms[2] > 0);                               // two pulses
    CHECKF(z.ms[0] <= 120 && z.ms[2] <= 120 && z.ms[1] >= 60 && z.ms[1] <= 150, // quick, each felt apart
           "%u/%u/%u ms", z.ms[0], z.ms[1], z.ms[2]);
    CHECK(z.ms[0] + z.ms[1] + z.ms[2] <= 400);
    CHECK(l.period == z.ms[0] + z.ms[1]);                                        // a flash with each pulse
    const int flash = l.period * 45 / 100;                                       // FX_E_BLINK's lit part
    CHECKF(abs(flash - z.ms[0]) <= 10 && abs(flash - z.ms[2]) <= 10, "flash %d ms, pulses %u and %u", flash, z.ms[0],
           z.ms[2]);
    CHECK(fx_event_ms(&l) == 2u * l.period && fx_event_ms(&l) <= 500);
    for (int k = 0; k < FB_D_COUNT; ++k) {                                       // its own
        fb_det(k, &dl, &dz);
        CHECKF(!(dz.n == z.n && !memcmp(dz.ms, z.ms, sizeof z.ms)), "the buzz of a %s", fb_det_name(k));
        CHECKF(dl.sides != l.sides || !fx_rgb_eq(dl.a, l.a), "the light of a %s", fb_det_name(k));
    }
    uint8_t w[FX_EVENT_LEN];
    fx_event_t back;
    CHECK(fx_event_pack(&l, w) == FX_EVENT_LEN && fx_event_unpack(w, FX_EVENT_LEN, &back) &&
          back.shape == l.shape && back.sides == l.sides && back.count == l.count && back.period == l.period &&
          fx_rgb_eq(back.a, l.a));                                               // survives the wire (FX E)
    CHECK(fb_test_find("fpv") == FB_T_FPV && FB_T_FPV == FB_UI_COUNT + FB_D_COUNT);

    for (const fb_theme_t &th : k_themes) {
        fx_scene_t sc;
        fb_scene(FB_S_SDR, &th, -1, &sc);
        fx_t e, plain;                                                           // with the find, and without
        fx_init(&e, 3);
        fx_init(&plain, 3);
        fx_set_scene(&e, &sc, 0);
        fx_set_scene(&plain, &sc, 0);
        const fx_rgb_t green = { 0, 255, 0 };
        fx_set_status(&e, green, green);
        fx_set_status(&plain, green, green);
        const uint32_t t0 = 5000;
        CHECK(fx_fire(&e, &l, t0));
        const int peak = k_fx_peak[3];
        int reds = 0, darks = 0;
        bool front_same = true, was_red = false;
        for (uint32_t now = t0; now < t0 + fx_event_ms(&l) + 200; now += 10) {
            fx_rgb_t o[FX_SIDES], p[FX_SIDES];
            fx_render(&e, now, o);
            fx_render(&plain, now, p);
            front_same = front_same && fx_rgb_eq(o[FX_FRONT], p[FX_FRONT]);
            const uint32_t te = now - t0;
            if (te < fx_event_ms(&l)) {
                const bool lit = te % l.period < l.period * 45u / 100u;
                if (lit) CHECKF(o[FX_BACK].r == peak && o[FX_BACK].g == 0 && o[FX_BACK].b * 4 < peak, "%u ms: not red", te);
                else CHECKF(black(o[FX_BACK]), "%u ms: not dark", te);
                if (lit && !was_red) reds++;
                if (!lit && was_red) darks++;
                was_red = lit;
            } else {
                CHECKF(fx_rgb_eq(o[FX_BACK], p[FX_BACK]), "%u ms: the look not back", te);   // the look again
            }
        }
        CHECK(front_same);                                                       // the signal light untouched
        CHECKF(reds == 2 && darks == 2, "%d red flashes, %d dark gaps", reds, darks);
    }
}

// The sound key's end (skey_link.cpp feedback_key, with shell_chime_key's four rising notes a note
// every 140 ms): a key given or taken, both lights green, four flashes, a tap with each of the first
// three and a longer buzz with the last (held) note; a session that failed, both red, two slow
// flashes, one long buzz. Over every touch; each its own, apart from every detection's and the FPV
// find's; it survives the wire; `led test key` and `led test keyfail`.
static void key_end()
{
    fx_event_t ok, bad;
    fb_buzz_t zo, zb;
    fb_key_end(1, &ok, &zo);
    fb_key_end(0, &bad, &zb);
    CHECK(ok.shape == FX_E_BLINK && ok.sides == FX_EF_BOTH && ok.count == 4 && black(ok.b));
    CHECKF(ok.a.g == 255 && ok.a.r < 64 && ok.a.b < 128, "green %u,%u,%u", ok.a.r, ok.a.g, ok.a.b);
    CHECK(bad.shape == FX_E_BLINK && bad.sides == FX_EF_BOTH && bad.count == 2 && black(bad.b));
    CHECKF(bad.a.r == 255 && bad.a.g < 64 && bad.a.b < 64, "red %u,%u,%u", bad.a.r, bad.a.g, bad.a.b);
    CHECK(ok.period == 160);                                                      // the tune's note step (shell_chime_key)
    CHECK(zo.n == 7);
    for (int i = 0; i + 1 < zo.n; i += 2)
        CHECKF(zo.ms[i] + zo.ms[i + 1] == ok.period && zo.ms[i] == 100 && zo.ms[i + 1] == 60,
               "pulse %d: %u + %u ms", i / 2, zo.ms[i], zo.ms[i + 1]);                // on with each note (100), off between (60)
    CHECK(zo.ms[6] == 260);                                                        // the held last note's, as long
    int total = 0;
    for (int i = 0; i < zo.n; ++i) total += zo.ms[i];
    CHECK(total <= 800 && fx_event_ms(&ok) == 4u * ok.period);
    CHECK(zb.n == 1 && zb.ms[0] >= 200 && zb.ms[0] <= 400 && fx_event_ms(&bad) <= 700);
    fx_event_t tl;
    fb_buzz_t tz;
    for (int k = 0; k < FB_UI_COUNT; ++k) {                                        // over every touch
        fb_ui(k, nullptr, { 0, 255, 232 }, &tl, &tz);
        CHECKF(ok.prio > tl.prio && bad.prio > tl.prio, "under the %d touch", k);
    }
    for (int k = 0; k < FB_D_COUNT; ++k) {                                         // its own
        fb_det(k, &tl, &tz);
        CHECKF(tl.sides != ok.sides || !fx_rgb_eq(tl.a, ok.a) || tl.count != ok.count, "the light of a %s", fb_det_name(k));
        CHECKF(tl.sides != bad.sides || !fx_rgb_eq(tl.a, bad.a) || tl.count != bad.count, "the light of a %s", fb_det_name(k));
        CHECKF(!(tz.n == zo.n && !memcmp(tz.ms, zo.ms, sizeof zo.ms)), "the buzz of a %s", fb_det_name(k));
    }
    fb_fpv_find(&tl, &tz);
    CHECK(tl.sides != bad.sides);                                                  // not the FPV find's red
    uint8_t w[FX_EVENT_LEN];
    fx_event_t back;
    for (const fx_event_t *e : { &ok, &bad })
        CHECK(fx_event_pack(e, w) == FX_EVENT_LEN && fx_event_unpack(w, FX_EVENT_LEN, &back) && back.shape == e->shape &&
              back.sides == e->sides && back.count == e->count && back.period == e->period && fx_rgb_eq(back.a, e->a));
    CHECK(fb_test_find("key") == FB_T_KEY && fb_test_find("keyfail") == FB_T_KEYFAIL && FB_T_KEY == FB_T_FPV + 1);
}

// FREEDRIVER's find: green on both sides, three flashes, each beginning with a pulse of the motor (and a
// note: shell.cpp shell_chime_net, the same steps); over every touch; not taken for the sound key's end nor
// any detection, by its light and by its buzz.
static void net_find()
{
    fx_event_t l, k, t;
    fb_buzz_t z, kz, tz;
    fb_net_find(&l, &z);
    CHECK(l.shape == FX_E_BLINK && l.sides == FX_EF_BOTH && l.count == 3 && l.a.g > l.a.r && l.a.g > l.a.b);
    CHECK(z.n == 2 * l.count - 1);
    for (int i = 0; i + 2 < z.n; i += 2) CHECKF(z.ms[i] + z.ms[i + 1] == l.period, "pulse %d", i / 2);
    fb_key_end(1, &k, &kz);
    CHECK(l.count != k.count || l.period != k.period);
    CHECK(z.n != kz.n || memcmp(z.ms, kz.ms, sizeof z.ms));
    for (int i = 0; i < FB_UI_COUNT; ++i) {
        fb_ui(i, nullptr, { 0, 255, 232 }, &t, &tz);
        CHECKF(l.prio > t.prio, "under the %d touch", i);
    }
    for (int i = 0; i < FB_D_COUNT; ++i) {
        fb_det(i, &t, &tz);
        CHECKF(t.sides != l.sides || !fx_rgb_eq(t.a, l.a) || t.count != l.count, "the light of a %s", fb_det_name(i));
        CHECKF(tz.n != z.n || memcmp(tz.ms, z.ms, sizeof z.ms), "the buzz of a %s", fb_det_name(i));
    }
    uint8_t w[FX_EVENT_LEN];
    fx_event_t back;
    CHECK(fx_event_pack(&l, w) == FX_EVENT_LEN && fx_event_unpack(w, FX_EVENT_LEN, &back) && back.shape == l.shape &&
          back.sides == l.sides && back.count == l.count && back.period == l.period && fx_rgb_eq(back.a, l.a));
    CHECK(fb_test_find("net") == FB_T_NET && FB_T_LAST == FB_T_NET && fb_test_find("nets") < 0);
}

// The motor's steps for every touch and detection at every level: the same time in all, a kick
// from rest at the start of each on-step (never over the 80 % cap), then the level; off-steps off.
static void motor()
{
    static const uint8_t k_duty[] = { 0, 140, 174, 204 };     // haptic.cpp: OFF LOW MED HIGH
    for (int src = 0; src <= FB_T_LAST; ++src) {
        fx_event_t l;
        fb_buzz_t z;
        if (src < FB_UI_COUNT) fb_ui(src, nullptr, { 0, 255, 232 }, &l, &z);
        else if (src == FB_T_FPV) fb_fpv_find(&l, &z);
        else if (src == FB_T_KEY || src == FB_T_KEYFAIL) fb_key_end(src == FB_T_KEY, &l, &z);
        else if (src == FB_T_NET) fb_net_find(&l, &z);
        else fb_det(src - FB_UI_COUNT, &l, &z);
        int total = 0;
        for (int i = 0; i < z.n; ++i) total += z.ms[i];
        for (uint8_t duty : k_duty) {
            uint16_t ms[FB_STEPS_MAX];
            uint8_t du[FB_STEPS_MAX];
            int n = fb_motor_steps(z.ms, z.n, duty, ms, du);
            if (!duty) {
                CHECK(n == 0);
                continue;
            }
            CHECK(n >= z.n && n <= FB_STEPS_MAX);
            int sum = 0;
            bool on_start = true;
            for (int k = 0; k < n; ++k) {
                sum += ms[k];
                CHECK(du[k] <= 204);
                bool on = du[k] != 0;
                if (on && on_start) CHECKF(du[k] >= FB_KICK_DUTY, "no kick at step %d of %d", k, n);
                if (on && !on_start) CHECK(du[k] == duty && ms[k] > 0);
                on_start = !on;
            }
            CHECKF(sum == total, "%d ms for %d", sum, total);
        }
    }
    uint16_t one[] = { 5 }, ms[FB_STEPS_MAX];
    uint8_t du[FB_STEPS_MAX];
    CHECK(fb_motor_steps(one, 1, 140, ms, du) == 1 && ms[0] == 5 && du[0] == FB_KICK_DUTY);   // all kick
    uint16_t two[] = { 30, 20, 30 };
    CHECK(fb_motor_steps(two, 3, 204, ms, du) == 3 && du[0] == 204 && du[1] == 0 && du[2] == 204);   // HIGH: no kick
    CHECK(fb_motor_steps(two, 3, 140, ms, du) == 5 && ms[0] == FB_KICK_MS && ms[1] == 30 - FB_KICK_MS && du[1] == 140);
}

// A notice's buzz (haptic_alert: a detection, SDR's FPV find, the sound key's end, FREEDRIVER's find): full on, every
// on-step a whole pulse of FB_ALERT_MIN_MS to FB_ALERT_MAX_MS, every gap long enough for the motor to
// stop (60 ms), on FB_ALERT_ON_MAX_MS at most in all. FB_ALERT_DUTY is over VIBRATE's HIGH and 3.2 V
// at most of the display's 3.3 (the LD-SM-430's operating range ends there): played at it, no kick,
// the steps as they are.
static void alerts()
{
    CHECKF(FB_ALERT_DUTY > 204 && FB_ALERT_DUTY * 33 <= 32 * 255, "%d of 255: %.3f V", FB_ALERT_DUTY,
           FB_ALERT_DUTY * 3.3 / 255);
    CHECK(FB_ALERT_DUTY >= FB_KICK_DUTY);
    CHECK(FB_ALERT_MIN_MS >= 100 && FB_ALERT_MIN_MS < FB_ALERT_MAX_MS && FB_ALERT_MAX_MS <= 300 &&
          FB_ALERT_ON_MAX_MS <= 600);
    for (int src = FB_UI_COUNT; src <= FB_T_LAST; ++src) {
        fx_event_t l;
        fb_buzz_t z;
        const char *name = src == FB_T_FPV ? "fpv" : src == FB_T_KEY ? "key" : src == FB_T_KEYFAIL ? "keyfail"
                           : src == FB_T_NET ? "net" : fb_det_name(src - FB_UI_COUNT);
        if (src == FB_T_FPV) fb_fpv_find(&l, &z);
        else if (src == FB_T_KEY || src == FB_T_KEYFAIL) fb_key_end(src == FB_T_KEY, &l, &z);
        else if (src == FB_T_NET) fb_net_find(&l, &z);
        else fb_det(src - FB_UI_COUNT, &l, &z);
        CHECK(z.n >= 1 && z.n % 2 == 1);
        int on = 0;
        for (int i = 0; i < z.n; ++i) {
            if (i % 2) {
                CHECKF(z.ms[i] >= 60, "%s: gap %d of %u ms", name, i / 2, z.ms[i]);
            } else {
                CHECKF(z.ms[i] >= FB_ALERT_MIN_MS && z.ms[i] <= FB_ALERT_MAX_MS, "%s: pulse %d of %u ms", name, i / 2,
                       z.ms[i]);
                on += z.ms[i];
            }
        }
        CHECKF(on <= FB_ALERT_ON_MAX_MS, "%s: on %d ms", name, on);
        uint16_t ms[FB_STEPS_MAX];
        uint8_t du[FB_STEPS_MAX];
        int n = fb_motor_steps(z.ms, z.n, FB_ALERT_DUTY, ms, du);
        CHECKF(n == z.n, "%s: %d steps for %d", name, n, z.n);
        for (int k = 0; k < n && k < z.n; ++k)
            CHECKF(ms[k] == z.ms[k] && du[k] == (k % 2 ? 0 : FB_ALERT_DUTY), "%s: step %d %u ms at %u", name, k, ms[k],
                   du[k]);
    }
}

// The boot: both lights breathing together, slowly, each its own colour in every theme (the hues
// FB_BOOT_GAP apart at least), clean, surviving the wire; drawn as the C5 draws it (fx_render every
// 20 ms at HIGH) it only ever glides: no step between two draws a flash could be, from dark at
// power-on, through the breaths, into the home look after.
static int step_max(const fx_rgb_t a[FX_SIDES], const fx_rgb_t b[FX_SIDES])
{
    int m = 0;
    for (int s = 0; s < FX_SIDES; ++s)
        for (int d : { abs(a[s].r - b[s].r), abs(a[s].g - b[s].g), abs(a[s].b - b[s].b) }) m = d > m ? d : m;
    return m;
}

static void boot()
{
    fx_rgb_t red = { 255, 0, 0 }, cyan = { 0, 255, 255 };
    CHECK(fb_hue_gap(red, cyan) == 180 && fb_hue_gap(cyan, red) == 180 && fb_hue_gap(red, red) == 0);
    for (int t = -1; t < (int)(sizeof k_themes / sizeof k_themes[0]); ++t) {
        const fb_theme_t *th = t < 0 ? nullptr : &k_themes[t];
        fx_scene_t sc;
        fb_boot_scene(th, &sc);
        const fx_side_t &f = sc.s[FX_FRONT], &b = sc.s[FX_BACK];
        CHECKF(f.pat == FX_P_BREATHE && b.pat == FX_P_BREATHE, "theme %d", t);
        CHECKF(f.period == FB_BOOT_BREATH_MS && b.period == FB_BOOT_BREATH_MS && f.phase == b.phase, "theme %d: together", t);
        CHECKF(mx(f.a) == 255 && mn(f.a) == 0 && mx(b.a) == 255 && mn(b.a) == 0, "theme %d: vivid", t);
        CHECKF(fb_hue_gap(f.a, b.a) >= FB_BOOT_GAP, "theme %d: front %d,%d,%d back %d,%d,%d only %d degrees apart", t,
               f.a.r, f.a.g, f.a.b, b.a.r, b.a.g, b.a.b, fb_hue_gap(f.a, b.a));
        if (th) CHECKF(fx_rgb_eq(f.a, fb_vivid(th->accent, th->accent)), "theme %d: the front is the accent", t);
        uint8_t w[FX_SCENE_LEN];
        fx_scene_t back;
        CHECK(fx_scene_pack(&sc, w) == FX_SCENE_LEN && fx_scene_unpack(w, FX_SCENE_LEN, &back) && fx_scene_eq(&sc, &back));

        // as the C5 draws it: from dark (its start), the boot look arriving 700 ms in, two breaths
        fx_t e;
        fx_init(&e, 3);
        fx_rgb_t prev[FX_SIDES] = {}, out[FX_SIDES];
        int worst = 0, lo = 255, hi = 0;
        for (uint32_t now = 20; now <= 700u + 2u * FB_BOOT_BREATH_MS; now += 20) {
            if (now == 700) fx_set_scene(&e, &sc, now);
            fx_render(&e, now, out);
            int d = step_max(prev, out);
            worst = d > worst ? d : worst;
            if (now > 700 + FX_XFADE_MS) {
                int v = mx(out[FX_FRONT]);
                lo = v < lo ? v : lo;
                hi = v > hi ? v : hi;
            }
            memcpy(prev, out, sizeof prev);
        }
        CHECKF(worst <= 8, "theme %d: a step of %d between two draws (a flash)", t, worst);
        CHECKF(hi >= k_fx_peak[3] * 9 / 10 && lo <= k_fx_peak[3] / 6 && lo > 0, "theme %d: breathes %d .. %d, never dark", t, lo, hi);
        // and on into the home look, faded
        fx_scene_t home;
        fb_scene(FB_S_HOME, th, -1, &home);
        uint32_t at = 700u + 2u * FB_BOOT_BREATH_MS + 20u;
        fx_set_scene(&e, &home, at);
        worst = 0;
        for (uint32_t now = at; now <= at + 2000u; now += 20) {
            fx_render(&e, now, out);
            int d = step_max(prev, out);
            worst = d > worst ? d : worst;
            memcpy(prev, out, sizeof prev);
        }
        CHECKF(worst <= 12, "theme %d: a step of %d into the home look", t, worst);
    }
}

int main()
{
    vivid();
    looks();
    touches();
    detections();
    axeoff();
    fpv_find();
    key_end();
    net_find();
    motor();
    alerts();
    boot();
    printf("%d checks, %d failed (%d looks in 12 themes, %d touches, %d detections, SDR's FPV find, FREEDRIVER's, the motor at 4 levels and full on, the boot breath)\n", checks,
           fails, FB_S_COUNT, FB_UI_COUNT, FB_D_COUNT);
    return fails ? 1 : 0;
}
