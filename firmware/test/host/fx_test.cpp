// fx_test: the NeoPixels' looks and one-shots as the C5 plays them (lib/recon_shell/src/fx_core.h, the
// scanner's and, as an identical copy, C5VRX's). Checked: the wave against a raised cosine; scenes and
// events through the wire and back, a short or older payload refused, a longer one read, an unknown
// pattern dark, periods kept in range; every pattern at every level never over the level's peak on
// any channel, dark at OFF, repeating with its period, the breathing ones never dark at MED and HIGH;
// front and back their own; the random ones (sparkle, geiger) about once a period; a new scene fading
// in over FX_XFADE_MS from the old with no jump, the same scene again changing nothing; each event's
// shape and length, the sides it plays on, a lower priority dropped while one plays and an equal one
// taking over; the image's own status light for STATUS sides, a breath without one; a scene with
// fx_now.h's FX_SCENE_NOW byte read as the scene and shown at once, a fade under way cut off.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

#include "fx_core.h"
#include "fx_now.h"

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

static const fx_rgb_t PINK = { 255, 0, 141 }, CYAN = { 0, 255, 232 }, RED = { 255, 0, 24 }, BLUE = { 0, 70, 255 };
static const fx_rgb_t BLACK = { 0, 0, 0 }, GREEN = { 40, 255, 90 };

static bool same(fx_rgb_t a, fx_rgb_t b) { return a.r == b.r && a.g == b.g && a.b == b.b; }
static int maxc(fx_rgb_t c) { return c.r > c.g ? (c.r > c.b ? c.r : c.b) : (c.g > c.b ? c.g : c.b); }
static int diff(fx_rgb_t a, fx_rgb_t b) { return abs(a.r - b.r) + abs(a.g - b.g) + abs(a.b - b.b); }

static fx_scene_t scene(uint8_t pf, fx_rgb_t af, fx_rgb_t bf, uint16_t perf, uint8_t pb, fx_rgb_t ab, fx_rgb_t bb,
                        uint16_t perb)
{
    fx_scene_t s;
    s.s[FX_FRONT] = { pf, af, bf, perf, 0 };
    s.s[FX_BACK] = { pb, ab, bb, perb, 64 };
    return s;
}

static void wave()
{
    int worst = 0;
    for (int x = 0; x < 256; ++x) {
        double want = 255.0 * (1.0 - cos(2.0 * M_PI * x / 256.0)) / 2.0;
        int d = abs((int)fx_wave((uint8_t)x) - (int)lround(want));
        if (d > worst) worst = d;
    }
    CHECKF(worst <= 3, "the wave is %d off a raised cosine", worst);
    CHECK(fx_wave(0) == 0 && fx_wave(128) == 255);
    CHECK(fx_lerp8(10, 200, 0) == 10 && fx_lerp8(10, 200, 255) == 200 && fx_lerp8(200, 10, 255) == 10);
}

static void wire()
{
    fx_scene_t s = scene(FX_P_PULSE, PINK, CYAN, 1600, FX_P_BLEND, RED, BLUE, 5000);
    uint8_t p[64];
    int n = fx_scene_pack(&s, p);
    CHECK(n == FX_SCENE_LEN);
    fx_scene_t r;
    CHECK(fx_scene_unpack(p, n, &r) && fx_scene_eq(&r, &s));
    CHECK(!fx_scene_unpack(p, n - 1, &r));                      // short
    uint8_t q[64];
    memcpy(q, p, n);
    q[0] = 0;
    CHECK(!fx_scene_unpack(q, n, &r));                           // a version before the first
    q[0] = 2;
    q[n] = 0xee;
    CHECK(fx_scene_unpack(q, n + 1, &r) && fx_scene_eq(&r, &s));   // a later one, longer
    memcpy(q, p, n);
    q[1] = 200;                                                 // a pattern it does not know: dark
    q[8] = 0; q[9] = 0;                                         // a period of 0: the shortest
    CHECK(fx_scene_unpack(q, n, &r) && r.s[0].pat == FX_P_OFF && r.s[0].period == FX_PERIOD_MIN);
    q[8] = 0xff; q[9] = 0xff;
    CHECK(fx_scene_unpack(q, n, &r) && r.s[0].period == FX_PERIOD_MAX);

    fx_event_t e = { FX_E_ALT, FX_EF_BOTH, 220, 6, RED, BLUE, 180 };
    n = fx_event_pack(&e, p);
    CHECK(n == FX_EVENT_LEN);
    fx_event_t g;
    CHECK(fx_event_unpack(p, n, &g) && !memcmp(&g, &e, sizeof e));
    CHECK(!fx_event_unpack(p, n - 1, &g));
    memcpy(q, p, n);
    q[1] = FX_E_NONE;
    CHECK(!fx_event_unpack(q, n, &g));
    q[1] = FX_E_COUNT;
    CHECK(!fx_event_unpack(q, n, &g));
    memcpy(q, p, n);
    q[2] = 0;                                                   // no side: both
    q[4] = 0;                                                   // no count: one
    CHECK(fx_event_unpack(q, n, &g) && g.sides == FX_EF_BOTH && g.count == 1);
    q[4] = 200;
    CHECK(fx_event_unpack(q, n, &g) && g.count == FX_COUNT_MAX);
    fx_event_t longest = { FX_E_BLINK, FX_EF_BOTH, 1, FX_COUNT_MAX, RED, BLACK, FX_PERIOD_MAX };
    CHECK(fx_event_ms(&longest) == FX_EVENT_MAX_MS);
}

static void levels_and_patterns()
{
    const uint8_t pats[] = { FX_P_OFF, FX_P_SOLID, FX_P_BREATHE, FX_P_PULSE, FX_P_HEART, FX_P_BLEND, FX_P_FLAME,
                             FX_P_SPARKLE, FX_P_STROBE, FX_P_GEIGER, FX_P_STATUS };
    static_assert(sizeof(pats) == FX_P_COUNT, "every pattern");
    for (uint8_t pat : pats) {
        for (int lvl = 0; lvl < FX_LEVELS; ++lvl) {
            fx_t e;
            fx_init(&e, (uint8_t)lvl);
            fx_scene_t s = scene(pat, PINK, CYAN, 1200, pat, CYAN, PINK, 1700);
            fx_set_scene(&e, &s, 0);
            int over = 0, lit = 0, min_breath = 255;
            for (uint32_t t = FX_XFADE_MS; t < 20000; t += 7) {
                fx_rgb_t o[FX_SIDES];
                fx_render(&e, t, o);
                for (int k = 0; k < FX_SIDES; ++k) {
                    if (maxc(o[k]) > k_fx_peak[lvl]) over++;
                    if (maxc(o[k]) > 0) lit++;
                    if (maxc(o[k]) < min_breath) min_breath = maxc(o[k]);
                }
            }
            CHECKF(!over, "pattern %u level %d: %d renders over the peak", pat, lvl, over);
            if (lvl == 0 || pat == FX_P_OFF) CHECKF(!lit, "pattern %u level %d lit", pat, lvl);
            else CHECKF(lit, "pattern %u level %d never lit", pat, lvl);
            bool breathes = pat == FX_P_BREATHE || pat == FX_P_STATUS || pat == FX_P_SOLID || pat == FX_P_BLEND ||
                            pat == FX_P_HEART || pat == FX_P_FLAME;
            if (breathes && lvl >= 2) CHECKF(min_breath > 0, "pattern %u level %d goes dark", pat, lvl);
        }
    }
    // the same moment, the same light (repeatable), and the period repeats
    for (uint8_t pat : { FX_P_BREATHE, FX_P_PULSE, FX_P_HEART, FX_P_BLEND, FX_P_STROBE }) {
        fx_side_t d = { pat, PINK, CYAN, 1000, 0 };
        int bad = 0;
        for (uint32_t t = 0; t < 3000; t += 13)
            if (!same(fx_side_at(&d, t, 0, NULL), fx_side_at(&d, t + 1000, 0, NULL))) bad++;
        CHECKF(bad == 0, "pattern %u does not repeat with its period (%d)", pat, bad);
    }
    // a breath swells and falls: dim at its start, full half way
    fx_side_t br = { FX_P_BREATHE, PINK, PINK, 2000, 0 };
    CHECK(maxc(fx_side_at(&br, 0, 0, NULL)) < 40 && maxc(fx_side_at(&br, 1000, 0, NULL)) >= 250);
    // a blend is a at its start and b half way
    fx_side_t bl = { FX_P_BLEND, RED, BLUE, 2000, 0 };
    CHECK(same(fx_side_at(&bl, 0, 0, NULL), RED) && diff(fx_side_at(&bl, 1000, 0, NULL), BLUE) <= 3);
    // a strobe: 50 ms lit, dark the rest
    fx_side_t st = { FX_P_STROBE, RED, RED, 1000, 0 };
    CHECK(same(fx_side_at(&st, 10, 0, NULL), RED) && same(fx_side_at(&st, 400, 0, NULL), BLACK));
    // the random ones about once a period, and only ever a's (or b's glints)
    for (uint8_t pat : { FX_P_SPARKLE, FX_P_GEIGER }) {
        fx_side_t d = { pat, CYAN, PINK, 500, 0 };
        int flashes = 0;
        bool was = false;
        uint32_t span = 200000;
        for (uint32_t t = 0; t < span; t += 5) {
            fx_rgb_t c = fx_side_at(&d, t, 1, NULL);
            bool hi = maxc(c) >= 200;
            if (hi && !was) flashes++;
            was = hi;
        }
        int want = (int)(span / 500);
        CHECKF(flashes > want / 2 && flashes < want * 2, "pattern %u: %d flashes in %d periods", pat, flashes, want);
    }
    // front and back are their own
    fx_t e;
    fx_init(&e, 3);
    fx_scene_t s = scene(FX_P_PULSE, PINK, PINK, 1600, FX_P_BLEND, CYAN, BLUE, 5000);
    fx_set_scene(&e, &s, 0);
    int differ = 0;
    for (uint32_t t = 1000; t < 10000; t += 50) {
        fx_rgb_t o[2];
        fx_render(&e, t, o);
        if (!same(o[0], o[1])) differ++;
    }
    CHECK(differ > 150);
}

static void fades()
{
    fx_t e;
    fx_init(&e, 3);
    fx_scene_t a = scene(FX_P_SOLID, PINK, PINK, 1000, FX_P_SOLID, CYAN, CYAN, 1000);
    fx_scene_t b = scene(FX_P_SOLID, CYAN, CYAN, 1000, FX_P_SOLID, PINK, PINK, 1000);
    fx_set_scene(&e, &a, 100);
    fx_rgb_t o[2], last[2];
    fx_render(&e, 100 + FX_XFADE_MS, o);
    fx_set_scene(&e, &b, 1000);
    fx_render(&e, 1000, last);
    CHECK(same(last[0], o[0]) && same(last[1], o[1]));          // the old look at the change
    int jump = 0;
    for (uint32_t t = 1001; t <= 1000 + FX_XFADE_MS; ++t) {
        fx_render(&e, t, o);
        int d = diff(o[0], last[0]) + diff(o[1], last[1]);
        if (d > jump) jump = d;
        last[0] = o[0];
        last[1] = o[1];
    }
    CHECKF(jump <= 6, "a jump of %d in the fade", jump);
    fx_render(&e, 1000 + FX_XFADE_MS, o);
    fx_rgb_t want0 = { (uint8_t)((CYAN.r * 96 + 127) / 255), (uint8_t)((CYAN.g * 96 + 127) / 255),
                       (uint8_t)((CYAN.b * 96 + 127) / 255) };
    CHECK(same(o[0], want0));                                   // the new look after
    uint32_t at = e.cur_ms;
    fx_set_scene(&e, &b, 5000);                                 // the same again: no new fade
    CHECK(e.cur_ms == at);
}

static void events()
{
    fx_t e;
    fx_init(&e, 3);
    fx_scene_t s = scene(FX_P_SOLID, CYAN, CYAN, 1000, FX_P_SOLID, CYAN, CYAN, 1000);
    fx_set_scene(&e, &s, 0);
    fx_rgb_t base[2], o[2];
    fx_render(&e, 1000, base);

    // a glint on the front: brighter at once, the back untouched, gone after its period
    fx_event_t g = { FX_E_GLINT, FX_EF_FRONT, 10, 1, PINK, BLACK, 140 };
    CHECK(fx_fire(&e, &g, 1000));
    fx_render(&e, 1001, o);
    CHECK(o[0].r > base[0].r && same(o[1], base[1]));
    fx_render(&e, 1000 + 140, o);
    CHECK(same(o[0], base[0]) && !e.ev_on);

    // blinks: count flashes of a, dark between, the scene held off
    fx_event_t b = { FX_E_BLINK, FX_EF_BOTH, 200, 3, RED, BLACK, 260 };
    CHECK(fx_fire(&e, &b, 2000));
    int flashes = 0;
    bool was = false, dark_between = false;
    for (uint32_t t = 2000; t < 2000 + 3 * 260; ++t) {
        fx_render(&e, t, o);
        bool lit = maxc(o[0]) > 0;
        if (lit && !was) flashes++;
        if (!lit) dark_between = true;
        was = lit;
        CHECK(same(o[0], o[1]));
    }
    CHECK(flashes == 3 && dark_between);
    fx_render(&e, 2000 + 3 * 260, o);
    CHECK(same(o[0], base[0]));

    // police lights: a on the front and b on the back, then swapped
    fx_event_t alt = { FX_E_ALT, FX_EF_BOTH, 220, 6, RED, BLUE, 180 };
    CHECK(fx_fire(&e, &alt, 5000));
    fx_render(&e, 5010, o);
    fx_rgb_t r96 = { 96, 0, 9 }, b96 = { 0, 26, 96 };
    CHECK(same(o[0], r96) && same(o[1], b96));
    fx_render(&e, 5100, o);
    CHECK(same(o[0], b96) && same(o[1], r96));
    // a lower one is dropped while it plays, an equal one takes over
    fx_event_t tap = { FX_E_GLINT, FX_EF_FRONT, 10, 1, PINK, BLACK, 140 };
    CHECK(!fx_fire(&e, &tap, 5200));
    CHECK(e.ev.shape == FX_E_ALT);
    fx_event_t alt2 = alt;
    alt2.count = 2;
    CHECK(fx_fire(&e, &alt2, 5300) && e.ev.count == 2);
    // once over, anything plays
    CHECK(fx_fire(&e, &tap, 5300 + 2 * 180 + 1));

    // a sweep: the front first, then the back (reversed: the back first)
    for (bool rev : { false, true }) {
        fx_event_t sw = { FX_E_SWEEP, (uint8_t)(FX_EF_BOTH | (rev ? FX_EF_REVERSE : 0)), 14, 1, PINK, BLACK, 300 };
        uint32_t t0 = 8000 + (rev ? 1000 : 0);
        CHECK(fx_fire(&e, &sw, t0));
        uint32_t peak[2] = { 0, 0 };
        int best[2] = { -1, -1 };
        for (uint32_t t = t0; t < t0 + 300; ++t) {
            fx_render(&e, t, o);
            for (int k = 0; k < 2; ++k)
                if (o[k].r > best[k]) { best[k] = o[k].r; peak[k] = t; }
        }
        CHECK(rev ? peak[1] < peak[0] : peak[0] < peak[1]);
    }
    // a dip: dark half way, the scene again after
    fx_event_t dip = { FX_E_DIP, FX_EF_BOTH, 20, 1, BLACK, BLACK, 320 };
    CHECK(fx_fire(&e, &dip, 12000));
    fx_render(&e, 12160, o);
    CHECK(maxc(o[0]) <= 1 && maxc(o[1]) <= 1);
    fx_render(&e, 12320, o);
    CHECK(same(o[0], base[0]));
    // a swell: a at its height
    fx_event_t sw = { FX_E_SWELL, FX_EF_BOTH, 30, 1, PINK, BLACK, 400 };
    CHECK(fx_fire(&e, &sw, 13000));
    fx_render(&e, 13200, o);
    fx_rgb_t p96 = { 96, 0, 53 };
    CHECK(diff(o[0], p96) <= 2);
    // at OFF an event shows nothing either
    fx_set_level(&e, 0);
    CHECK(fx_fire(&e, &alt, 20000));
    fx_render(&e, 20010, o);
    CHECK(same(o[0], BLACK) && same(o[1], BLACK));
}

static void status()
{
    fx_t e;
    fx_init(&e, 2);
    fx_scene_t s = scene(FX_P_STATUS, PINK, PINK, 2000, FX_P_BREATHE, CYAN, CYAN, 2000);
    fx_default_scene(&e, &s);
    CHECK(!e.have);
    fx_rgb_t o[2], want = { 0, 10, 38 };
    // no status of its own: a breath of a
    fx_render(&e, 1000, o);
    CHECK(maxc(o[0]) >= 36 && o[0].r > o[0].b);
    fx_rgb_t blue = { 0, 64, 255 }, none = { 0, 0, 0 };
    fx_set_status(&e, blue, none);
    fx_render(&e, 1000, o);
    CHECK(same(o[0], want));
    // the back keeps its own pattern
    fx_scene_t both = scene(FX_P_STATUS, PINK, PINK, 2000, FX_P_STATUS, PINK, PINK, 2000);
    fx_default_scene(&e, &both);
    fx_render(&e, 1000, o);
    CHECK(same(o[0], want) && same(o[1], BLACK));
}

// A screen's own colour streaming in (feedback_colour, SENSORS' thermal camera: the colour of its hottest pixel),
// a new one taken every FB_COLOUR_STEP_MS (feedback.h, 400 ms), the link late by up to `jitter` ms on each: the
// worst change between two renders a millisecond apart, at HIGH. A new scene fades from the last scene, not from
// what shows half way through a fade, so a new one before the fade is over steps; 400 ms apart, each fade (300)
// is over first, and the lights glide.
static int glide_worst(uint32_t step, uint32_t jitter)
{
    fx_t e;
    fx_init(&e, 3);
    auto solid = [](fx_rgb_t c) {
        fx_scene_t s;
        for (auto &d : s.s) {
            d.pat = FX_P_SOLID;
            d.a = d.b = c;
            d.period = 1000;
            d.phase = 0;
        }
        return s;
    };
    const uint32_t t0 = 1000, ramp = 1000, end = t0 + 3 * ramp;    // blue to pink in a second (a hand into view), back
    fx_scene_t s = solid(BLUE);
    fx_set_scene(&e, &s, t0 - 500);
    fx_rgb_t was[FX_SIDES];
    fx_render(&e, t0, was);
    int worst = 0;
    uint32_t n = 1, at = t0 + step + (jitter ? fx_hash(1) % (jitter + 1) : 0);
    for (uint32_t t = t0 + 1; t < end; t++) {
        if (t == at) {
            uint32_t sent = t0 + n * step, u = sent - t0;
            uint8_t k = (uint8_t)(u < ramp ? u * 255 / ramp : u < 2 * ramp ? 255 : u < 3 * ramp ? (3 * ramp - u) * 255 / ramp : 0);
            s = solid(fx_mix(BLUE, PINK, k));
            fx_set_scene(&e, &s, t);
            n++;
            at = t0 + n * step + (jitter ? fx_hash(n) % (jitter + 1) : 0);
        }
        fx_rgb_t o[FX_SIDES];
        fx_render(&e, t, o);
        for (int i = 0; i < FX_SIDES; i++) {
            int d = abs(o[i].r - was[i].r);
            if (abs(o[i].g - was[i].g) > d) d = abs(o[i].g - was[i].g);
            if (abs(o[i].b - was[i].b) > d) d = abs(o[i].b - was[i].b);
            if (d > worst) worst = d;
            was[i] = o[i];
        }
    }
    return worst;
}

static void colour_glide()
{
    int glide = glide_worst(400, 80), steps = glide_worst(100, 0);
    CHECKF(glide <= 1, "400 ms apart, up to 80 ms late: at most a level a millisecond, %d", glide);
    CHECKF(steps >= 4, "100 ms apart: a step of %d levels where a fade is cut short", steps);
}

/* A colour said with every picture (SENSORS' crosshair, 30 a second): the scene with its FX_SCENE_NOW byte
 * after it read as the scene, the byte told; shown at once, from the first millisecond, a fade under way cut
 * off; a scene without it after that fading in from it as before. */
static void colour_now()
{
    fx_scene_t a = scene(FX_P_SOLID, PINK, PINK, 1000, FX_P_SOLID, PINK, PINK, 1000);
    fx_scene_t b = scene(FX_P_SOLID, CYAN, CYAN, 1000, FX_P_SOLID, CYAN, CYAN, 1000);
    uint8_t p[FX_SCENE_LEN + 1];
    int n = fx_scene_pack(&b, p);
    p[n++] = FX_SCENE_NOW;
    fx_scene_t r;
    CHECK(fx_scene_unpack(p, n, &r) && fx_scene_eq(&r, &b));   // an image before it: the scene, as ever
    CHECK(fx_scene_now(p, n) && !fx_scene_now(p, n - 1));      // the byte told; none without it
    p[n - 1] = 0;
    CHECK(!fx_scene_now(p, n));
    fx_t e;
    fx_init(&e, 3);
    fx_set_scene(&e, &a, 100);
    fx_set_scene(&e, &b, 1000);                                 // fading from pink to cyan ...
    fx_rgb_t o[2], want[2], fading[2];
    fx_render(&e, 1050, fading);
    fx_scene_t c = scene(FX_P_SOLID, GREEN, GREEN, 1000, FX_P_SOLID, GREEN, GREEN, 1000);
    fx_show_scene(&e, &c, 1100);                                // ... a colour said at once
    fx_t g;
    fx_init(&g, 3);
    fx_default_scene(&g, &c);
    fx_render(&g, 5000, want);                                  // green, steady, at the level
    bool now = true;
    for (uint32_t t = 1100; t <= 1100 + FX_XFADE_MS; t += 10) {
        fx_render(&e, t, o);
        now = now && same(o[0], want[0]) && same(o[1], want[1]);
    }
    CHECK(now && !same(fading[0], want[0]));                    // green from its first millisecond, no fade
    fx_set_scene(&e, &a, 2000);                                 // the theme's look after it: fades in, from green
    fx_render(&e, 2000, o);
    CHECK(same(o[0], want[0]));
    fx_render(&e, 2000 + FX_XFADE_MS / 2, o);
    CHECK(!same(o[0], want[0]));
}

int main()
{
    wave();
    wire();
    levels_and_patterns();
    fades();
    events();
    status();
    colour_glide();
    colour_now();
    printf("%d checks, %d failed (11 patterns at 4 levels, 6 events, the wire, fades, a colour at once)\n", checks, fails);
    return fails ? 1 : 0;
}
