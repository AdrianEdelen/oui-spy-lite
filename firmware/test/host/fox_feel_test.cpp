// fox_feel_test: FOXHUNTER's spin sweep in the hand and on the lights, and WARDRIVE's lights.
// The motor held (lib/recon_shell/src/hold_core.c): the hum from its floor (43 %, where the ERM turns)
// to the level's duty and never over 80 %, a kick from rest, a smooth slew, the pulses on the strongest
// spot at their rhythm (the hum stopping at once), counted with the motor off too, a lease that leaves
// it off when the caller goes quiet, a pattern taking the motor and the hold coming back after it.
// The level and the spot (lib/recon_shell/src/fox_feel_core.c): the sweep's bins where the Recon points,
// read between bins, from the floor to the peak, the nearest heard bin or the latest reading where it
// has not heard, FOXHUNTER's own scale before the sweep has a floor; the spot within 5 deg once the
// sweep has turned, held to 12. The looks (lib/recon_shell/src/feedback_core.c): cold to hot and dim to
// bright, never pink, the flashes in step with the motor's pulses through the C5's engine (fx_core.h),
// over by a detection's light and back after it, ended when the spot is left; WARDRIVE in the theme,
// its states each their own, a find's glint over the touches and under every detection.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "feedback_core.h"
#include "fox_feel_core.h"
#include "hold_core.h"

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

// haptic.cpp's levels (OFF LOW MED HIGH), of 255
static const uint8_t k_duty[4] = { 0, 140, 174, 204 };

// ui_theme.cpp's twelve themes: accent, title (as feedback_test)
static const fb_theme_t k_themes[] = {
    { { 46, 230, 214 }, { 232, 237, 243 } },  { { 255, 60, 240 }, { 60, 230, 255 } },
    { { 160, 110, 255 }, { 255, 140, 230 } }, { { 40, 140, 255 }, { 60, 230, 255 } },
    { { 0, 215, 235 }, { 255, 140, 230 } },   { { 110, 200, 255 }, { 215, 238, 255 } },
    { { 205, 90, 255 }, { 240, 236, 255 } },  { { 0, 175, 255 }, { 255, 150, 225 } },
    { { 90, 235, 255 }, { 210, 175, 255 } },  { { 90, 150, 255 }, { 232, 237, 243 } },
    { { 255, 90, 230 }, { 170, 190, 255 } },  { { 180, 100, 255 }, { 120, 255, 255 } },
};
static const int k_nthemes = (int)(sizeof k_themes / sizeof k_themes[0]);

static int mx(fx_rgb_t c) { return c.r > c.g ? (c.r > c.b ? c.r : c.b) : (c.g > c.b ? c.g : c.b); }
static int mn(fx_rgb_t c) { return c.r < c.g ? (c.r < c.b ? c.r : c.b) : (c.g < c.b ? c.g : c.b); }
static bool black(fx_rgb_t c) { return !c.r && !c.g && !c.b; }
static bool clean(fx_rgb_t c) { return black(c) || mn(c) * 3 <= mx(c); }

// a colour's hue, 0 .. 359 (as feedback_core.c reads one)
static int hue_of(fx_rgb_t c)
{
    float r = c.r / 255.0f, g = c.g / 255.0f, b = c.b / 255.0f;
    float hi = fmaxf(r, fmaxf(g, b)), lo = fminf(r, fminf(g, b)), d = hi - lo;
    if (d <= 0) return 0;
    float h;
    if (hi == r) h = 60.0f * fmodf((g - b) / d, 6.0f);
    else if (hi == g) h = 60.0f * ((b - r) / d + 2.0f);
    else h = 60.0f * ((r - g) / d + 4.0f);
    if (h < 0) h += 360.0f;
    return (int)lroundf(h) % 360;
}

static uint32_t s_rng = 12345;
static uint32_t rnd(uint32_t n)
{
    s_rng = s_rng * 1664525u + 1013904223u;
    return (s_rng >> 8) % n;
}

// ------------------------------------------------------------ the hum's duty
static void hum_duty()
{
    for (int lv = 1; lv < 4; ++lv) {
        uint8_t c = k_duty[lv];
        CHECKF(hold_hum_duty(0, c) == HOLD_FLOOR, "level %d: the weakest hum %d", lv, hold_hum_duty(0, c));
        CHECKF(hold_hum_duty(255, c) == c, "level %d: the strongest hum %d, not the level's %d", lv, hold_hum_duty(255, c), c);
        int last = -1;
        for (int s = 0; s <= 255; ++s) {
            int d = hold_hum_duty((uint8_t)s, c);
            CHECK(d >= last && d >= HOLD_FLOOR && d <= c);
            last = d;
        }
    }
    for (int s = 0; s <= 255; s += 51) CHECK(hold_hum_duty((uint8_t)s, 0) == 0);   // VIBRATE OFF: none
    CHECK(hold_hum_duty(255, 255) == HOLD_CAP && HOLD_CAP == 204);                  // 80 % at most
    CHECK(HOLD_FLOOR * 100 / 255 >= 33);                                            // where an ERM turns
}

// ------------------------------------------------------------ the motor held
static uint8_t tick(hold_t *h, uint32_t now, bool yielded = false) { return hold_tick(h, now, yielded); }

static void hold_hum()
{
    hold_t h = {};
    uint32_t t = 5000;
    CHECK(tick(&h, t) == 0);                                    // not held: off
    // from rest: the kick, then the hum's duty at once
    hold_set(&h, t, 0, false, true, k_duty[2]);
    t += HOLD_TICK_MS;
    CHECKF(tick(&h, t) == FB_KICK_DUTY, "the kick from rest");
    t += HOLD_TICK_MS;
    CHECK(tick(&h, t) == HOLD_FLOOR);
    // off the spot: beats (never a hum all the time), their speed and strength by the signal
    // (the user, 2026-12-09: "we want speed/strength pulses not constant while hunting")
    for (int st = 0; st <= 255; st += 255) {
        hold_t g = {};
        uint32_t u = 1000;
        int beats = 0, onTicks = 0, run = 0, longest = 0;
        uint8_t want = hold_hum_duty((uint8_t)st, k_duty[2]);
        for (int i = 0; i < 500; ++i) {                     // 5 s
            if (i % 4 == 0) hold_set(&g, u, (uint8_t)st, false, true, k_duty[2]);
            u += HOLD_TICK_MS;
            uint8_t n = tick(&g, u);
            CHECKF(n == 0 || n == want || n == FB_KICK_DUTY, "strength %d: duty %d", st, n);
            if (n) {
                if (!run) beats++;
                run++;
                onTicks++;
            } else run = 0;
            longest = run > longest ? run : longest;
        }
        int expect = 5000 / (st ? HOLD_BEAT_FAST_MS : HOLD_BEAT_SLOW_MS);
        CHECKF(beats >= expect - 1 && beats <= expect + 1, "strength %d: %d beats in 5 s (%d)", st, beats, expect);
        CHECKF(longest * HOLD_TICK_MS <= HOLD_BEAT_ON_MS + HOLD_TICK_MS, "a beat %d ms", longest * HOLD_TICK_MS);
        CHECKF(onTicks * 2 < 500, "strength %d: on %d of 500 ticks (a hum, not beats)", st, onTicks);
    }
    // a strong hum from rest needs no kick: the duty at once
    hold_stop(&h);
    CHECK(tick(&h, t) == 0);
    hold_set(&h, t, 255, false, true, k_duty[3]);
    t += HOLD_TICK_MS;
    CHECK(tick(&h, t) == k_duty[3]);
    // the level's duty is the ceiling, whatever the strength, at every level; never over 80 %
    for (int lv = 0; lv < 4; ++lv) {
        hold_t g = {};
        uint32_t u = 100;
        int worst = 0;
        for (int i = 0; i < 400; ++i) {
            if (i % 4 == 0) hold_set(&g, u, (uint8_t)rnd(256), false, true, k_duty[lv]);
            u += HOLD_TICK_MS;
            int n = tick(&g, u);
            if (g.kick) continue;                               // the kick from rest, a tick long
            worst = n > worst ? n : worst;
        }
        CHECKF(worst <= k_duty[lv] && worst <= HOLD_CAP, "level %d: %d over its %d", lv, worst, k_duty[lv]);
        if (lv == 0) CHECK(worst == 0);
    }
    // a ceiling asked over the cap is held to it
    hold_t g = {};
    hold_set(&g, 0, 255, false, true, 255);
    CHECK(tick(&g, HOLD_TICK_MS) <= HOLD_CAP && g.ceiling == HOLD_CAP);
}

// The pulses: their runs of on and off ticks, at the rhythm, counted once each.
static void hold_pulses()
{
    for (int motor = 0; motor < 2; ++motor) {
        hold_t h = {};
        uint32_t t = 0xFFFFF000u;                               // across the clock's wrap too
        hold_set(&h, t, 128, false, true, k_duty[2]);
        bool beat = false;
        for (int i = 0; i < 20; ++i) {                          // beating
            t += HOLD_TICK_MS;
            beat |= tick(&h, t) > 0;
        }
        CHECK(beat);
        uint32_t p0 = h.pulses;
        hold_set(&h, t, 128, true, motor, k_duty[2]);           // on the spot
        uint32_t t0 = t;
        t += HOLD_TICK_MS;
        CHECKF(tick(&h, t) == 0, "the hum stops at once");
        int runOn = 0, runOff = 1, ons = 0;
        int shortestOn = 1000, longestOn = 0, shortestOff = 1000;
        uint32_t firstOn = 0;
        bool first = true;
        for (int i = 0; i < 400; ++i) {                         // 4 s
            if (i % 4 == 0) hold_set(&h, t, 128, true, motor, k_duty[2]);
            t += HOLD_TICK_MS;
            uint8_t d = tick(&h, t);
            bool on = motor ? d > 0 : false;
            if (motor) CHECK(d == 0 || d == k_duty[2] || d == FB_KICK_DUTY);
            if (!motor) CHECK(d == 0);
            if (on) {
                if (!runOn) {
                    ons++;
                    if (first) firstOn = t - t0;
                    if (!first && runOff < shortestOff) shortestOff = runOff;
                    first = false;
                }
                runOn++;
                runOff = 0;
            } else {
                if (runOn) {
                    shortestOn = runOn < shortestOn ? runOn : shortestOn;
                    longestOn = runOn > longestOn ? runOn : longestOn;
                }
                runOn = 0;
                runOff++;
            }
        }
        uint32_t counted = h.pulses - p0;
        // the rhythm: (4000 - 150 lead) / 360 = 10.7 pulses begun
        CHECKF(counted == 11, "motor %d: %u pulses counted", motor, (unsigned)counted);
        if (motor) {
            CHECKF(ons == (int)counted, "%d pulses felt, %u counted", ons, (unsigned)counted);
            CHECKF(firstOn >= HOLD_PULSE_LEAD_MS && firstOn <= HOLD_PULSE_LEAD_MS + HOLD_TICK_MS,
                   "the first pulse %u ms after the hum stopped", (unsigned)firstOn);
            CHECKF(shortestOn * HOLD_TICK_MS >= HOLD_PULSE_ON_MS - HOLD_TICK_MS &&
                       longestOn * HOLD_TICK_MS <= HOLD_PULSE_ON_MS + HOLD_TICK_MS,
                   "pulses of %d .. %d ms", shortestOn * HOLD_TICK_MS, longestOn * HOLD_TICK_MS);
            CHECKF(shortestOff * HOLD_TICK_MS >= HOLD_PULSE_MS - HOLD_PULSE_ON_MS - HOLD_TICK_MS,
                   "a rest of %d ms", shortestOff * HOLD_TICK_MS);
        }
        // off the spot: the beats again at once, never a spot pulse after
        hold_set(&h, t, 128, false, true, k_duty[2]);
        uint32_t p1 = h.pulses;
        bool back = false;
        for (int i = 0; i < 50; ++i) {
            if (i % 4 == 0) hold_set(&h, t, 128, false, true, k_duty[2]);
            t += HOLD_TICK_MS;
            uint8_t d = tick(&h, t);
            if (i < 6 && motor) back |= d > 0;
            CHECK(d == 0 || d == hold_hum_duty(128, k_duty[2]) || d == FB_KICK_DUTY);
        }
        CHECK(h.pulses == p1 && (back || !motor));
    }
    // a late timer (its ticks skipped now and then, 10 .. 50 ms apart): every pulse still counted once
    hold_t h = {};
    uint32_t t = 777;
    hold_set(&h, t, 0, true, true, k_duty[1]);
    uint32_t p0 = h.pulses, end = t + 150 + 360 * 20 - 1;
    uint32_t said = t;
    for (;;) {
        uint32_t nt = t + 10 + 10 * rnd(5);
        if (nt > end) break;
        t = nt;
        if (t - said >= 40) {
            hold_set(&h, t, 0, true, true, k_duty[1]);
            said = t;
        }
        tick(&h, t);
    }
    CHECKF(h.pulses - p0 == 20, "%u pulses with a late timer", (unsigned)(h.pulses - p0));
}

static void hold_lease_yield()
{
    // the lease: said once, off HOLD_LEASE_MS later; said every 40 ms, it stays
    hold_t h = {};
    uint32_t t = 1000;
    hold_set(&h, t, 200, false, true, k_duty[3]);
    uint32_t u = t;
    for (; u - t < HOLD_LEASE_MS - HOLD_TICK_MS;) {
        u += HOLD_TICK_MS;
        tick(&h, u);
        CHECK(h.on);                                        // held (its beats on and off)
    }
    u += HOLD_TICK_MS;
    CHECK(tick(&h, u) == 0 && !h.on);
    CHECK(tick(&h, u + HOLD_TICK_MS) == 0);
    // pulses too: a caller gone quiet on the spot leaves the motor off
    hold_set(&h, u, 0, true, true, k_duty[3]);
    uint32_t p = h.pulses;
    for (int i = 0; i < 100; ++i) {
        u += HOLD_TICK_MS;
        tick(&h, u);
    }
    CHECK(!h.on && h.duty == 0 && h.pulses - p <= 1);
    // a pattern takes the motor (a detection's buzz): nothing of the hold, then back from rest
    hold_set(&h, u, 100, false, true, k_duty[2]);
    for (int i = 0; i < 3; ++i) {                           // within the first beat
        u += HOLD_TICK_MS;
        tick(&h, u);
    }
    CHECK(h.duty == hold_hum_duty(100, k_duty[2]));
    for (int i = 0; i < 20; ++i) {
        if (i % 4 == 0) hold_set(&h, u, 100, false, true, k_duty[2]);
        u += HOLD_TICK_MS;
        CHECK(tick(&h, u, true) == 0);
    }
    hold_set(&h, u, 100, false, true, k_duty[2]);
    u += HOLD_TICK_MS;
    CHECKF(tick(&h, u) == FB_KICK_DUTY, "back after the pattern, from rest");
    u += HOLD_TICK_MS;
    CHECK(tick(&h, u) == hold_hum_duty(100, k_duty[2]));
    // stopped: off at once, and a new hold starts from rest
    hold_stop(&h);
    CHECK(tick(&h, u + HOLD_TICK_MS) == 0 && !h.on);
    // the motor off (VIBE off): the hum writes nothing
    hold_set(&h, u, 255, false, false, k_duty[3]);
    for (int i = 0; i < 20; ++i) CHECK(tick(&h, u += HOLD_TICK_MS) == 0);
}

// ------------------------------------------------------------ the level where the Recon points
static void bins_lobe(int8_t *s, int centre, int lo, int hi)
{
    for (int i = 0; i < FSW_BINS; ++i) {
        int d = abs(i - centre);
        if (d > FSW_BINS / 2) d = FSW_BINS - d;
        float a = d * FSW_BIN_DEG * (float)M_PI / 180.0f;
        float v = lo + (hi - lo) * fmaxf(0.0f, cosf(a));
        s[i] = (int8_t)lroundf(v);
    }
}

static void level()
{
    int8_t s[FSW_BINS];
    bins_lobe(s, 18, -80, -50);                                 // the target at 90 deg
    ff_in_t in = { s, 90.0f, true, -80, -50, 0, 0 };
    CHECK(ff_level(&in) == 255);                                // on the peak
    in.rel = 270.0f;
    CHECK(ff_level(&in) == 0);                                  // behind: the floor
    // turning from behind to the target: weak to strong, never a step back
    int last = -1;
    for (float r = 270.0f; r <= 450.0f; r += 1.0f) {
        in.rel = r;
        int l = ff_level(&in);
        CHECKF(l >= last, "at %.0f deg: %d after %d", r, l, last);
        last = l;
    }
    CHECK(last == 255);
    // read between the bins
    memset(s, -70, sizeof s);
    s[10] = -60;
    s[11] = -50;
    ff_in_t b = { s, 52.5f, true, -70, -50, 0, 0 };
    CHECKF(ff_level(&b) == 191, "half way: %d", ff_level(&b));  // -55: 15 of 20 dB
    b.rel = 50.0f;
    CHECK(ff_level(&b) == 128);                                 // -60 on its bin
    b.rel = 50.0f - 360.0f * 3;                                 // the same heading, turns back
    CHECK(ff_level(&b) == 128);
    // where the sweep has not heard: the nearest heard bin within three, else the latest reading
    int8_t u[FSW_BINS];
    memset(u, FSW_EMPTY, sizeof u);
    for (int i = 0; i <= 10; ++i) u[i] = (int8_t)(-80 + i * 3);   // -80 .. -50 over 0 .. 50 deg
    ff_in_t c = { u, 65.0f, true, -65, -50, 0, 0 };            // bin 13: bin 10 three away
    CHECK(ff_level(&c) == 255);
    c.rel = 57.5f;                                              // between 11 and 12, both unheard: 10 next to them
    CHECK(ff_level(&c) == 255);
    c.rel = 100.0f;                                             // bin 20: none near, no reading
    CHECK(ff_level(&c) == -1);
    c.rssi = -60;
    c.rssi_age = 500;
    CHECKF(ff_level(&c) == 85, "the latest reading on the sweep's scale: %d", ff_level(&c));    // 5 of 15 dB
    c.rssi_age = FF_LIVE_MS + 1;
    CHECK(ff_level(&c) == -1);                                  // too old
    c.rel = NAN;                                                // no heading: the latest reading only
    c.rssi_age = 0;
    CHECK(ff_level(&c) == 85);
    c.rssi = 0;
    CHECK(ff_level(&c) == -1);
    // before the sweep has a floor and a peak: FOXHUNTER's own scale, -95 .. -35
    ff_in_t d = { nullptr, 0.0f, false, 0, 0, -95, 0 };
    CHECK(ff_level(&d) == 0);
    d.rssi = -35;
    CHECK(ff_level(&d) == 255);
    d.rssi = -65;
    CHECK(ff_level(&d) == 128);
    d.rssi = -20;
    CHECK(ff_level(&d) == 255);
    d.rssi = -110;
    CHECK(ff_level(&d) == 0);
    d.smooth = s;                                               // bins but no fix: still the reading
    d.rssi = -65;
    CHECK(ff_level(&d) == 128);
    // a flat circle never reads strong everywhere: FF_SPAN_MIN_DB at least
    int8_t f[FSW_BINS];
    memset(f, -60, sizeof f);
    ff_in_t e = { f, 33.0f, true, -60, -60, 0, 0 };
    CHECK(ff_level(&e) == 0);
    f[6] = -57;
    e.rel = 30.0f;
    CHECK(ff_level(&e) == 128);                                 // 3 of 6 dB
}

static void spot()
{
    CHECK(!ff_spot(false, false, 360, 0.0f));                   // no bearing
    CHECK(!ff_spot(false, true, FF_SPOT_TURNED - 1, 0.0f));     // turned too little yet
    CHECK(ff_spot(false, true, FF_SPOT_TURNED, 0.0f));
    CHECK(ff_spot(false, true, 360, FF_SPOT_IN_DEG));
    CHECK(ff_spot(false, true, 360, -FF_SPOT_IN_DEG));
    CHECK(!ff_spot(false, true, 360, FF_SPOT_IN_DEG + 0.5f));
    CHECK(ff_spot(true, true, 360, FF_SPOT_OUT_DEG));           // held ...
    CHECK(ff_spot(true, true, 360, -11.0f));
    CHECK(!ff_spot(true, true, 360, FF_SPOT_OUT_DEG + 0.5f));   // ... until turned off it
    CHECK(!ff_spot(true, false, 360, 0.0f));
    CHECK(!ff_spot(true, true, 360, NAN));
    CHECK(!ff_spot(false, true, 360, NAN));
    // turning through it: on at 5, held to 12, then off; on again at 5 coming back
    bool was = false;
    int onAt = 999, offAt = 999;
    for (int a = -30; a <= 30; ++a) {
        bool n = ff_spot(was, true, 360, (float)a);
        if (n && !was) onAt = a;
        if (!n && was) offAt = a;
        was = n;
    }
    CHECK(onAt == -FF_SPOT_IN_DEG && offAt == FF_SPOT_OUT_DEG + 1);
    CHECK(FF_SPOT_IN_DEG == 5 && FF_SPOT_OUT_DEG == 12);       // fsw_tick's facing beep: the same
}

// ------------------------------------------------------------ the looks
static void heat()
{
    fx_rgb_t cold = fb_heat(0), hot = fb_heat(255);
    CHECKF(hue_of(cold) >= 190 && hue_of(cold) <= 205, "the floor's hue %d (sky blue)", hue_of(cold));
    CHECKF(hue_of(hot) <= 25, "the peak's hue %d (hot orange-red)", hue_of(hot));
    int lastHue = 999, lastBright = -1;
    for (int l = 0; l <= 255; ++l) {
        fx_rgb_t c = fb_heat(l);
        int h = hue_of(c);
        CHECKF(mx(c) == 255 && mn(c) == 0, "level %d: (%d %d %d) not vivid", l, c.r, c.g, c.b);
        CHECKF(h >= 10 && h <= 205, "level %d: hue %d, toward the detections' blues, purples and pinks", l, h);
        CHECK(h <= lastHue);                                    // cold to hot, one way
        lastHue = h;
        int br = fb_heat_bright(l);
        CHECK(br >= lastBright && br >= FB_HEAT_DIM && br <= 255);
        lastBright = br;
    }
    CHECK(fb_heat_bright(0) == FB_HEAT_DIM && fb_heat_bright(255) == 255);
    CHECK(fx_rgb_eq(fb_heat(-5), fb_heat(0)) && fx_rgb_eq(fb_heat(400), fb_heat(255)));
    // never near the pink of a detection, the purple or the blue of a body cam: 20 deg of hue apart
    fx_event_t l;
    fb_buzz_t z;
    for (int k = 0; k < FB_D_COUNT; ++k) {
        fb_det(k, &l, &z);
        fx_rgb_t cs[2] = { l.a, l.b };
        for (const fx_rgb_t &dc : cs) {
            if (black(dc)) continue;
            int dh = hue_of(dc), worst = 360;
            for (int lv = 0; lv <= 255; ++lv) {
                int d = abs(hue_of(fb_heat(lv)) - dh);
                if (d > 180) d = 360 - d;
                worst = d < worst ? d : worst;
            }
            CHECKF(worst >= 20, "%s: its colour (hue %d) %d deg from the sweep's", fb_det_name(k), dh, worst);
        }
    }
}

static void hunt_looks()
{
    int lastFront = -1;
    for (int l = 0; l <= 255; l += 17) {
        fx_scene_t sc;
        fb_hunt_scene(l, false, &sc);
        const fx_side_t &f = sc.s[FX_FRONT], &b = sc.s[FX_BACK];
        CHECK(f.pat == FX_P_SOLID && b.pat == FX_P_BREATHE && b.period == FB_HUNT_BREATH_MS);
        CHECK(fx_rgb_eq(f.a, b.a) && clean(f.a) && !black(f.a));
        CHECK(mx(f.a) >= lastFront);                            // brighter the stronger
        lastFront = mx(f.a);
        uint8_t p[FX_SCENE_LEN];
        fx_scene_t back;
        CHECK(fx_scene_pack(&sc, p) == FX_SCENE_LEN && fx_scene_unpack(p, FX_SCENE_LEN, &back) && fx_scene_eq(&back, &sc));
        // the hunt's look is its own, never a screen's
        for (int s = 0; s < FB_S_COUNT; ++s) {
            fx_scene_t o;
            fb_scene(s, &k_themes[0], 128, &o);
            CHECK(!fx_scene_eq(&o, &sc));
        }
    }
    CHECK(lastFront == 255);
    fx_scene_t sp;
    fb_hunt_scene(128, true, &sp);
    CHECK(sp.s[FX_FRONT].pat == FX_P_SOLID && mx(sp.s[FX_FRONT].a) == FB_HUNT_EMBER && sp.s[FX_BACK].pat == FX_P_OFF);
    fb_hunt_scene(0, true, &sp);                                // the spot is the spot, whatever the level
    fx_scene_t sp2;
    fb_hunt_scene(255, true, &sp2);
    CHECK(fx_scene_eq(&sp, &sp2));
    fx_event_t e;
    fb_hunt_pulse(HOLD_PULSE_MS, &e);
    CHECK(e.shape == FX_E_BLINK && e.sides == FX_EF_BOTH && e.count == 1 && e.prio == FB_HUNT_PRIO);
    CHECK(e.period > HOLD_PULSE_MS && fx_event_ms(&e) <= 500 && fx_rgb_eq(e.a, fb_heat(255)));
    uint8_t p[FX_EVENT_LEN];
    fx_event_t back;
    CHECK(fx_event_pack(&e, p) == FX_EVENT_LEN && fx_event_unpack(p, FX_EVENT_LEN, &back) && !memcmp(&back, &e, sizeof e));
    fb_hunt_settle(&e);
    CHECK(e.prio == FB_HUNT_PRIO && e.period == FX_PERIOD_MIN && black(e.a));
    // over every touch's light, under every detection's
    fx_scene_t sc;
    fb_scene(FB_S_FOXHUNT, &k_themes[0], -1, &sc);
    for (int ev = 0; ev < FB_UI_COUNT; ++ev) {
        fx_event_t l;
        fb_buzz_t z;
        fb_ui(ev, &sc, k_themes[0].accent, &l, &z);
        CHECK(l.prio < FB_HUNT_PRIO);
    }
    for (int k = 0; k < FB_D_COUNT; ++k) {
        fx_event_t l;
        fb_buzz_t z;
        fb_det(k, &l, &z);
        CHECK(l.prio > FB_HUNT_PRIO);
    }
}

// The sweep through the C5's engine: the motor held on its timer, the shell loop at uneven passes
// (5 .. 40 ms) saying the hold and flashing the lights with each pulse it sees begun (feedback.cpp
// feel_flash), the C5 rendering. The flashes in step with the motor's pulses; a detection over them,
// and the flashes back after it; the spot left, no flash after.
static bool bright(const fx_rgb_t *out) { return out[FX_FRONT].r >= 60; }   // a flash, not the ember

static void in_step()
{
    for (int motorOn = 0; motorOn < 2; ++motorOn) {
        hold_t h = {};
        fx_t e;
        fx_init(&e, 3);
        fx_scene_t sc;
        fb_hunt_scene(255, true, &sc);
        uint32_t t = 10000;
        fx_set_scene(&e, &sc, t);
        hold_set(&h, t, 255, true, motorOn, k_duty[2]);
        uint32_t seen = h.pulses, nextPass = t + 5, lastMotorOn = 0, pulseStart = 0;
        bool wasMotor = false, wasBright = false, flash = false;
        int pulses = 0, flashes = 0, worstLag = 0, gapMax = 0, darkRun = 0, shortestDark = 1000;
        uint32_t end = t + 3600;
        for (uint32_t now = t; now < end; ++now) {
            if (now % HOLD_TICK_MS == 0) {
                uint8_t d = hold_tick(&h, now, false);
                bool m = d > 0;
                if (m && !wasMotor) {
                    pulses++;
                    pulseStart = now;
                }
                if (m) lastMotorOn = now;
                wasMotor = m;
            }
            if (now == nextPass) {                              // a pass of the shell loop
                hold_set(&h, now, 255, true, motorOn, k_duty[2]);
                if (h.pulses != seen) {
                    fx_event_t ev;
                    fb_hunt_pulse(HOLD_PULSE_MS, &ev);
                    CHECK(fx_fire(&e, &ev, now));
                    flash = true;
                }
                seen = h.pulses;
                uint32_t gap = 5 + rnd(36);
                gapMax = (int)gap > gapMax ? (int)gap : gapMax;
                nextPass = now + gap;
            }
            if (now % 5 == 0) {                                 // the C5 (every 20 ms there; finer here to measure)
                fx_rgb_t out[FX_SIDES];
                fx_render(&e, now, out);
                bool b = bright(out);
                if (b && !wasBright) {
                    flashes++;
                    if (motorOn) {
                        int lag = (int)(now - pulseStart);
                        worstLag = lag > worstLag ? lag : worstLag;
                        CHECKF(now - lastMotorOn <= HOLD_PULSE_ON_MS, "a flash %u ms after the motor stopped",
                               (unsigned)(now - lastMotorOn));
                    }
                    if (flashes > 1 && darkRun < shortestDark) shortestDark = darkRun;
                    darkRun = 0;
                }
                if (!b) darkRun += 5;
                wasBright = b;
            }
        }
        CHECK(flash);
        int counted = (int)(h.pulses);
        CHECKF(flashes == counted, "motor %d: %d flashes for %d pulses", motorOn, flashes, counted);
        if (motorOn) {
            CHECKF(flashes == pulses, "%d flashes for %d pulses felt", flashes, pulses);
            CHECKF(worstLag <= gapMax + 5, "a flash %d ms after its pulse began (passes %d ms apart at most)", worstLag, gapMax);
        }
        CHECKF(shortestDark >= 100, "dark %d ms between flashes at the least", shortestDark);
    }

    // a detection over the flashes: refused while its light plays, back after it
    {
        hold_t h = {};
        fx_t e;
        fx_init(&e, 3);
        fx_scene_t sc;
        fb_hunt_scene(255, true, &sc);
        uint32_t t = 50000;
        fx_set_scene(&e, &sc, t);
        fx_event_t det, pl;
        fb_buzz_t z;
        fb_det(FB_D_POLICE, &det, &z);
        fb_hunt_pulse(HOLD_PULSE_MS, &pl);
        CHECK(fx_fire(&e, &pl, t));
        CHECK(fx_fire(&e, &det, t + 100));                      // the body cam over the hunt
        uint32_t detEnd = t + 100 + fx_event_ms(&det);
        int refused = 0, purple = 0;
        for (uint32_t now = t + 120; now < detEnd; now += 40) {
            if (!fx_fire(&e, &pl, now)) refused++;
            fx_rgb_t out[FX_SIDES];
            fx_render(&e, now, out);
            if (out[FX_FRONT].b > out[FX_FRONT].g && out[FX_BACK].b > out[FX_BACK].g && !black(out[FX_FRONT])) purple++;
        }
        int tries = (int)((detEnd - t - 120 + 39) / 40);
        CHECKF(refused == tries, "%d of %d flashes broke into the body cam's light", tries - refused, tries);
        CHECK(purple == tries);
        CHECK(fx_fire(&e, &pl, detEnd + 1));                    // the hunt back after it
        fx_rgb_t out[FX_SIDES];
        fx_render(&e, detEnd + 10, out);
        CHECK(bright(out));
        (void)h;
    }

    // the spot left: the flash still playing ended at once, the hum's look after it
    {
        fx_t e;
        fx_init(&e, 3);
        fx_scene_t sc;
        fb_hunt_scene(255, true, &sc);
        uint32_t t = 90000;
        fx_set_scene(&e, &sc, t);
        fx_event_t pl, st;
        fb_hunt_pulse(HOLD_PULSE_MS, &pl);
        fb_hunt_settle(&st);
        CHECK(fx_fire(&e, &pl, t + 400));
        fx_scene_t hum;
        fb_hunt_scene(100, false, &hum);
        fx_set_scene(&e, &hum, t + 420);
        CHECK(fx_fire(&e, &st, t + 420));
        bool darkAfter = false, steady = true;
        fx_rgb_t settled = { 0, 0, 0 };
        for (uint32_t now = t + 420 + FX_PERIOD_MIN; now < t + 1600; now += 10) {
            fx_rgb_t out[FX_SIDES];
            fx_render(&e, now, out);
            if (black(out[FX_FRONT])) darkAfter = true;          // a blink's dark half would be
            if (now == t + 420 + FX_XFADE_MS) settled = out[FX_FRONT];
            if (now > t + 420 + FX_XFADE_MS && !fx_rgb_eq(out[FX_FRONT], settled)) steady = false;   // a flash would not be
        }
        CHECK(!darkAfter && steady && !black(settled));
    }
}

// ------------------------------------------------------------ WARDRIVE
static void wardrive()
{
    for (int t = 0; t < k_nthemes; ++t) {
        const fb_theme_t *th = &k_themes[t];
        fx_scene_t st[3];
        for (int w = FB_WD_OFF; w <= FB_WD_ON; ++w) {
            fb_wardrive_scene(th, w, &st[w]);
            for (int k = 0; k < FX_SIDES; ++k) {
                const fx_side_t &d = st[w].s[k];
                CHECK(d.pat < FX_P_COUNT && d.period >= FX_PERIOD_MIN && d.period <= FX_PERIOD_MAX);
                CHECKF(clean(d.a) && clean(d.b), "theme %d state %d side %d: a washed-out colour", t, w, k);
                if (d.pat != FX_P_OFF) CHECKF(mx(d.a) == 255, "theme %d state %d side %d: dim", t, w, k);
            }
            CHECK(st[w].s[FX_FRONT].pat != FX_P_OFF);           // never dark while on its screen
            uint8_t p[FX_SCENE_LEN];
            fx_scene_t back;
            CHECK(fx_scene_pack(&st[w], p) == FX_SCENE_LEN && fx_scene_unpack(p, FX_SCENE_LEN, &back) &&
                  fx_scene_eq(&back, &st[w]));
        }
        CHECK(!fx_scene_eq(&st[0], &st[1]) && !fx_scene_eq(&st[1], &st[2]) && !fx_scene_eq(&st[0], &st[2]));
        CHECK(st[FB_WD_OFF].s[FX_BACK].pat == FX_P_OFF);        // the switch off: resting
        CHECK(st[FB_WD_NOFIX].s[FX_BACK].period < st[FB_WD_ON].s[FX_BACK].period);   // no fix: quicker
        // in the theme: the front the theme's accent, made vivid
        CHECK(fx_rgb_eq(st[FB_WD_ON].s[FX_FRONT].a, fb_vivid(th->accent, fx_rgb_t{ 0, 255, 232 })));
        // the screen's look is the scanning one
        fx_scene_t scr;
        fb_scene(FB_S_WARDRIVE, th, -1, &scr);
        CHECK(fx_scene_eq(&scr, &st[FB_WD_ON]));
        // a find: a glint of the theme's second colour on the front, short
        fx_event_t f;
        fb_wardrive_find(th, &f);
        CHECK(f.shape == FX_E_GLINT && f.sides == FX_EF_FRONT && f.prio == FB_FIND_PRIO && fx_event_ms(&f) <= 500);
        CHECK(clean(f.a) && mx(f.a) == 255 && fx_rgb_eq(f.a, st[FB_WD_ON].s[FX_BACK].a));
    }
    // the themes show
    fx_scene_t a, b;
    fb_wardrive_scene(&k_themes[1], FB_WD_ON, &a);
    fb_wardrive_scene(&k_themes[3], FB_WD_ON, &b);
    CHECK(!fx_scene_eq(&a, &b));
    // a find's glint: over a tap's, a press's, a swipe's, a close's; under a module opening's, the
    // hunt's and every detection's (the pink flash and the body cam's purple and blue as they were)
    fx_scene_t sc;
    fb_scene(FB_S_WARDRIVE, &k_themes[0], -1, &sc);
    for (int ev = 0; ev < FB_UI_COUNT; ++ev) {
        fx_event_t l;
        fb_buzz_t z;
        fb_ui(ev, &sc, k_themes[0].accent, &l, &z);
        if (ev == FB_UI_OPEN) CHECK(l.prio > FB_FIND_PRIO);
        else CHECK(l.prio < FB_FIND_PRIO);
    }
    CHECK(FB_FIND_PRIO < FB_HUNT_PRIO);
    fx_event_t find;
    fb_wardrive_find(&k_themes[0], &find);
    for (int k = 0; k < FB_D_COUNT; ++k) {
        fx_event_t l;
        fb_buzz_t z;
        fb_det(k, &l, &z);
        CHECK(l.prio > FB_FIND_PRIO);
        fx_t e;
        fx_init(&e, 2);
        fx_set_scene(&e, &sc, 1);
        CHECK(fx_fire(&e, &l, 100));
        CHECK(!fx_fire(&e, &find, 150));                        // a find never cuts a detection short
        if (k == FB_D_POLICE) CHECK(l.shape == FX_E_ALT && l.a.b == 255 && l.b.b == 255 && l.a.r > l.b.r);
        else CHECK(l.a.r == 255 && l.a.g == 0 && l.a.b == 140);   // pink
        CHECK(z.n >= 1);                                        // and its buzz
    }
}

int main()
{
    hum_duty();
    hold_hum();
    hold_pulses();
    hold_lease_yield();
    level();
    spot();
    heat();
    hunt_looks();
    in_step();
    wardrive();
    printf("%d checks, %d failed (the hold's hum, pulses, lease and yield; the level and the spot; the hunt's "
           "looks in step with the motor; WARDRIVE in %d themes)\n",
           checks, fails, k_nthemes);
    return fails ? 1 : 0;
}
