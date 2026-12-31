// batt_test: the Recon's battery as the display shows it (lib/recon_shell/src/batt_core.c), against
// a simulated board: a LiPo whose reading is its open-circuit voltage less the load's drop (a share
// of it on a sagging port), plus the charger's lift while a charger is in, with noise, the odd dip
// of a radio burst and loads not told of (a radio's swing, the LEDs); the S3's own passes every
// 125 ms (GPIO10: a few mV under the C5's pad on the battery; the motor's marked loaded) and its
// reading made of them every 2 s, the C5's BAT line every 2 s (16 quick samples, its host flag) and
// at once as its host comes or goes ("chg"), and the display's own USB host looked at each pass.
//
// Plugged and pulled, each way timed (the worst of each kind printed at the end): a computer on
// either USB-C, a wall charger, a weak port (its 16-25 mV alone) and a sagging one (a third of the
// load left on the cell), a charge-only cable, a nearly full cell, a full one relaxing then pulled,
// the C5's port (an image that says its host at once, and an old one every 2 s), put back within
// 1-4 s, plugged while the C5 switches images, across a restart of the display; loads told of
// (25-90 mV, the motor buzzing) and not (a radio's swing, the LEDs for minutes, an hour of them)
// never a charger on the battery nor a pull on USB; SW1 off with USB in "no cell" within 8 s and
// back to charging when on; `bat log` saying why each change came.
//
// Checked: a full cell on its battery reads as the battery; a USB host on either chip shows at once
// and its going within seconds; a wall charger shows within 10 s of going in and goes within 10 s of
// coming out, at any charge; pulled at full (a small drop) it goes within minutes, never hours; a
// load falling on the battery is no charger (told: never; not told: gone within minutes), nor is
// a load not told of going back to where it was, nor the creep back after a heavy load, told or
// not; a charger plugged in while such a load runs is one, and a charger put back within seconds of
// being pulled is one again, mid-charge or at the top; a cell
// right off the charger at boot is no charger for long; an hour on the battery with noise, dips,
// bursts, a failed read and load changes never shows USB or no cell; no cell (SW1 off: the chargers
// hunting, fast or slow) is "no cell" on USB; a unit that has not seen its cell learns it when SW1
// goes on, on a host; the hand-built units (no cell, a steady 4012 mV on a host) stay "no cell";
// charging: the charge only rises, is near the cell's own when the lift was not seen, stops at 99 %
// until full, 100 % full, also on a reading a little low; on the battery it falls, and comes back
// after a heavy load's sag; a charger in since the start is found by the rise, fast or slow, one at
// the cell's top by the first minutes; the C5's host survives one "no host" line; a computer asleep
// still charges; ESP-SDR (held, no C5 lines) keeps the meter going on the S3's reading; with no S3
// reading, a floating one, or the display's switch off, the C5's is used; stale after 30 s unless
// held, counted from the hold's end; a unit left running for 50 days after its last load change
// still finds a charger by its step and by its rise (its waits never read as ahead again). SW1
// switched on with a charger in, or off and on again, charges on, never the battery (each source's
// own scale); a restart with the C5's line first stays on USB; a cold start on a wall charger shows
// the cell's own once its rise finds it. A reflash on the Mac's display port near the top, nothing
// kept and its host seen seconds late, and the display's USB data dropping a moment mid-charge,
// keep the charger's lift out of the cell's charge.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

#include "batt_core.h"

static int fails = 0, checks = 0;
static int g_level_worst, g_full_after, g_charge_worst;
static int g_on_s, g_off_s, g_trend_s, g_slow_s, g_full_off_ms, g_sag_back_s;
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

static uint32_t hash32(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

// The board: the cell (open-circuit mV), what the load takes off, what a charger adds; the S3's passes
// of it every 125 ms (the display's own host looked at as often) and the C5's BAT line every 2 s (and
// at once when its host comes or goes, as the scanner and C5VRX send it).
struct Board {
    batt_t b;
    uint32_t t = 5000;
    double ocv = 3900;          // mV
    double load = 15;           // mV the load takes off the reading on the battery
    double lift = 0;            // mV a charger adds (0: none in, unless power)
    bool power = false;         // USB power in with no lift (a charger that has finished)
    double usb_share = 0;       // the share of the load still on the cell on USB (a weak port sagging)
    double creep = 0;           // mV the cell is still under its rest after a heavy load (creeping back)
    double creep_tc = 180;      // s
    double motor = 0;           // mV the motor takes off while it runs (on the battery)
    bool motor_on = false;      // its passes are marked loaded
    double wobble = 0;          // mV an untold load swings by (the C5's radio work), every wobble_s
    int wobble_s = 3;
    bool host_s3 = false, host_c5 = false;
    bool cell = true;           // SW1 on with a cell
    bool steady_nocell = false; // a hand-built unit: no cell, the chargers' steady 4012 mV
    bool slow_hunt = false;     // SW1 off, the chargers' output steady within each 2 s, jumping between
    int noise = 4;              // +- mV (the C5's; a pass of the S3's half of it)
    int dip_every = 0;          // a radio burst's dip in every n-th C5 reading (0 none)
    int dip_mv = 40;
    int pass_dip_every = 0;     // ... over a whole pass of the S3's, every n-th pass, on the battery
    int burst_every = 0;        // a burst's wide spread in every n-th period, on both (0 none)
    int zero_every = 0;         // a C5 reading with a failed sample averaged in as 0 (an old scanner)
    bool hold = false;
    bool s3 = true, c5 = true;  // each sends
    bool passes = true;         // the S3's passes (false: one reading every 2 s, as before them)
    double s3_gap = -8;         // the S3's node under the C5's pad (the wiring between, on the battery)
    double s3_gain = 1.0;
    double c5_gain = 1.0;       // the C5's ADC and divider (EC2BD0's reads 30 mV low at 4.2 V, its S3's 100)
    uint8_t mask = 0;           // the loads the S3 tells of (batt_loads, every pass)
    bool s3_float = false;      // a display with no divider: the pin floats
    bool display_off = false;   // the display's own switch off: the S3's pad has only its charger
    bool c5_says_host = true;   // the C5 image says its host
    bool c5_chg = true;         // ... and sends a line at once when it comes or goes
    int c5_zero = 0;            // the next C5 lines saying no host though one is on
    int pass_range = -1;        // >= 0: every pass's own range this much and up to 27 more (a noisy board: 136-163)
    int pass_sigma = 0;         // > 0: each pass scattered about this much (a noisy board), not noise / 2
    int spike_every = 0;        // a lone noisy pass (its samples off) every n-th, by this much, up and down in turn
    int spike_mv = 0;
    bool c5_soft = false;       // an old C5 image: its divider's switch soft-starting, its readings low and over 2 V wide
    double jolt = 0;            // added to the next S3 pass only (a jump)
    int c5_said = -2;           // the host the C5 said last (-2 none yet)
    uint32_t n = 0, np = 0, period = 0;
    int sub = 0;                // 125 ms steps into the 2 s period
    Board(int mode = BATT_AUTO, bool learned = true) { batt_init(&b, mode, learned); }

    bool on_usb() const { return lift > 0 || power || host_s3 || host_c5; }
    double cell_mv() const
    {
        double l = load + (motor_on ? motor : 0) + (wobble && (t / 1000u / (uint32_t)wobble_s) % 2u ? wobble : 0);
        return ocv - (on_usb() ? l * usb_share : l) + lift - creep;
    }
    bool hunting_now() const { return !cell && !steady_nocell; }

    int c5_reading(int *spread)
    {
        n++;
        if (hunting_now() && !slow_hunt) {                  // the chargers hunting
            *spread = 150 + (int)(hash32(n * 7u) % 300u);
            return 3800 + (int)(hash32(n * 13u) % 500u);
        }
        if (hunting_now()) {                                // slow: steady inside a reading, jumping between
            *spread = 10;
            return 3850 + (int)(hash32(n * 17u) % 400u);
        }
        if (!cell) {
            *spread = 6;
            return 4012 + (int)(hash32(n) % 5u) - 2;
        }
        int nz = noise ? (int)(hash32(n * 2654435761u) % (uint32_t)(2 * noise + 1)) - noise : 0;
        double v = cell_mv() * c5_gain + nz;
        *spread = 8 + (int)(hash32(n * 3u) % 10u);
        if (c5_soft) {
            v -= 100 + (int)(hash32(n * 29u) % 1900u);
            *spread = 2000 + (int)(hash32(n * 31u) % 500u);
            return (int)lround(v);
        }
        if (dip_every && n % (uint32_t)dip_every == 0) {
            v -= dip_mv;
            *spread += dip_mv;
        }
        if (burst_every && n % (uint32_t)burst_every == 0) *spread += 160;
        if (zero_every && n % (uint32_t)zero_every == 0) {   // one of 16 samples read 0
            v = v * 15 / 16;
            *spread = (int)v;
        }
        return (int)lround(v);
    }

    // a reading of 2 s, as the S3 sent before its passes (long_uptime's weeks go faster on it)
    int s3_reading(int *spread)
    {
        uint32_t k = n * 31u + 7u;
        if (s3_float) {
            *spread = 6;
            return 3500 + (int)(hash32(k) % 60u);
        }
        if (display_off && on_usb()) {
            *spread = 200 + (int)(hash32(k) % 200u);
            return 3900 + (int)(hash32(k * 3u) % 400u);
        }
        if (hunting_now() && !slow_hunt) {
            *spread = 180 + (int)(hash32(k) % 300u);
            return 3800 + (int)(hash32(k * 5u) % 500u);
        }
        if (hunting_now()) {
            *spread = 8;
            return 3850 + (int)(hash32(k * 19u) % 400u);
        }
        if (!cell) {
            *spread = 4;
            return 4004 + (int)(hash32(k) % 3u) - 1;
        }
        int q = noise / 3 + 1;
        int nz = (int)(hash32(k * 2654435761u) % (uint32_t)(2 * q + 1)) - q;
        *spread = 4 + (int)(hash32(k * 3u) % 6u);
        if (burst_every && n % (uint32_t)burst_every == 0) *spread += 160;
        return (int)lround((cell_mv() + s3_gap) * s3_gain + nz);
    }

    // a pass of the S3's: the trimmed mean of its conversions and their trimmed range
    int s3_pass(int *range)
    {
        np++;
        uint32_t k = np * 2654435761u;
        if (s3_float) {                                     // a floating pin: steady, nowhere near the cell
            *range = 6;
            return 3500 + (int)(hash32(k) % 60u);
        }
        if (display_off && on_usb()) {                      // its own charger, no cell behind it
            *range = 200 + (int)(hash32(k * 3u) % 200u);
            return 3900 + (int)(hash32(k * 5u) % 400u);
        }
        if (hunting_now() && !slow_hunt) {
            *range = 180 + (int)(hash32(k * 7u) % 300u);
            return 3800 + (int)(hash32(k * 11u) % 500u);
        }
        if (hunting_now()) {                                // steady through each 2 s, jumping between
            *range = 8;
            return 3850 + (int)(hash32(period * 19u + 7u) % 400u);
        }
        if (!cell) {
            *range = 4;
            return 4004 + (int)(hash32(k) % 3u) - 1;
        }
        int q = noise / 2 + 1;
        int nz = (int)(hash32(k * 3u) % (uint32_t)(2 * q + 1)) - q;
        if (pass_sigma > 0) {                               // three uniforms: about pass_sigma
            uint32_t w = (uint32_t)(2 * pass_sigma + 1);
            nz = (int)(hash32(k * 3u) % w) + (int)(hash32(k * 7u + 1u) % w) + (int)(hash32(k * 11u + 2u) % w) - 3 * pass_sigma;
        }
        *range = pass_range >= 0 ? pass_range + (int)(hash32(k * 13u) % 28u) : 4 + (int)(hash32(k * 5u) % 8u);
        double v = (cell_mv() + s3_gap) * s3_gain + nz + jolt;
        jolt = 0;
        if (spike_every && np % (uint32_t)spike_every == 0) v += (np / (uint32_t)spike_every & 1u ? 1 : -1) * spike_mv;
        if (pass_dip_every && !on_usb() && np % (uint32_t)pass_dip_every == 0) v -= dip_mv;
        if (burst_every && period % (uint32_t)burst_every == 0 && sub == 3) *range += 160;
        return (int)lround(v);
    }

    void c5_line(bool chg)
    {
        int sp;
        int mv = c5_reading(&sp);
        int h = !c5_says_host ? -1 : host_c5 ? 1 : 0;
        if (!chg && c5_zero > 0 && host_c5) {
            h = 0;
            c5_zero--;
        }
        batt_reading(&b, t, mv, sp, h, chg);
        c5_said = h;
    }

    // 125 ms: the display's host, a pass, the C5's line at once if its host came or went, its
    // periodic line at the end of each 2 s
    void step(bool send = true)
    {
        t += 125;
        batt_loads(&b, t, mask);
        batt_tick(&b, t, host_s3, hold);
        if (send && c5 && c5_chg && c5_says_host && c5_said > -2 && (host_c5 ? 1 : 0) != c5_said) c5_line(true);
        if (send && s3) {
            if (passes) {
                int r;
                int mv = s3_pass(&r);
                batt_pass_s3(&b, t, mv, r, motor_on);
            } else if (sub == 7) {
                int sp;
                int mv = s3_reading(&sp);
                batt_reading_s3(&b, t, mv, sp);
            }
        }
        if (++sub == 16) {
            sub = 0;
            period++;
            if (send && c5) c5_line(false);
            if (creep > 0) creep *= exp(-2.0 / creep_tc);
        }
    }
    void tick(int k)
    {
        for (int i = 0; i < k; ++i) {
            t += 250;
            batt_tick(&b, t, host_s3, hold);
        }
    }
    // n periods of 2 s
    void run(int readings, bool send = true)
    {
        for (int r = 0; r < readings * 16; ++r) step(send);
    }
    // seconds until cond holds (2 s a step), -1 if not within max_s
    template <typename F> int until(F cond, int max_s)
    {
        for (int s = 0; s <= max_s; s += 2) {
            if (cond()) return s;
            run(1);
        }
        return -1;
    }
    // ms until cond holds (125 ms a step), -1 if not within max_ms
    template <typename F> int until_ms(F cond, int max_ms)
    {
        for (int ms = 0; ms <= max_ms; ms += 125) {
            if (cond()) return ms;
            step();
        }
        return -1;
    }
    // the cell running down on the battery, mV a minute
    void drain(int readings, double per_min)
    {
        for (int i = 0; i < readings; ++i) {
            ocv -= per_min / 30.0;
            run(1);
        }
    }
};

static void boot_on_battery()
{
    // a full cell on its battery, the unit's cell learned: the battery, not USB
    Board a(BATT_AUTO, true);
    a.ocv = 4150;
    a.run(2);
    CHECK(a.b.state == BATT_DISCHARGING);
    CHECK(!a.b.ext);
    CHECK(a.b.src == BATT_SRC_S3);
    CHECKF(a.b.pct >= 88 && a.b.pct <= 100, "pct %d", a.b.pct);

    // the same on a unit that has not seen its cell yet: learned within 12 s (no USB host)
    Board u(BATT_AUTO, false);
    u.ocv = 4150;
    int s = u.until([&] { return u.b.state == BATT_DISCHARGING; }, 30);
    CHECKF(s >= 10 && s <= 12, "learned after %d s", s);
    CHECK(u.b.learned && u.b.learned_now);
    CHECK(!u.b.ext);

    // half full: a cell at once (under 3950 mV), learned
    Board h(BATT_AUTO, false);
    h.ocv = 3780;
    h.run(1);
    CHECK(h.b.state == BATT_DISCHARGING && h.b.learned);
    CHECKF(abs(h.b.pct - batt_lipo_pct(3780)) <= 4, "pct %d, the cell's %d", h.b.pct, batt_lipo_pct(3780));

    // right off the charger (4.2 V, a light load): the battery within minutes, not hours
    Board f;
    f.ocv = 4200;
    f.load = 8;
    int last_plugged = -1;
    for (int i = 0; i < 900; ++i) {                          // 30 minutes, falling 1.5 mV a minute
        f.ocv -= 0.05;
        f.run(1);
        if (f.b.ext) last_plugged = i * 2;
    }
    CHECKF(last_plugged <= 420 + (int)(BATT_WAIT_MS / 1000), "a cell right off the charger shown on USB until %d s", last_plugged);   // a start's wait
    CHECK(f.b.state == BATT_DISCHARGING);
}

static void host_plug(bool on_c5)
{
    for (int ocv : { 3700, 3900, 4100 }) {
        Board a;
        a.ocv = ocv;
        a.run(20);
        CHECK(a.b.state == BATT_DISCHARGING);
        int before = a.b.pct;
        // the host in: USB at once, the charger lifts the reading
        if (on_c5) a.host_c5 = true;
        else a.host_s3 = true;
        a.lift = 80;
        if (on_c5) a.run(1);                                // the C5 says it in its next line
        else a.tick(1);
        CHECK(a.b.ext && a.b.state == BATT_CHARGING);
        CHECK(a.b.ext_why == (on_c5 ? BATT_EXT_HOST_C5 : BATT_EXT_HOST_S3));
        a.run(10);
        CHECKF(abs(a.b.pct - before) <= 3, "ocv %d: %d %% before, %d %% charging", ocv, before, a.b.pct);
        // out: the battery within seconds (the reading drops by the lift)
        a.host_s3 = a.host_c5 = false;
        a.lift = 0;
        int s = a.until([&] { return !a.b.ext; }, 30);
        CHECKF(s >= 0 && s <= (on_c5 ? 8 : 6), "ocv %d: on the battery %d s after the host went", ocv, s);
        CHECK(a.b.state == BATT_DISCHARGING);
        a.run(10);
        CHECK(!a.b.ext);
    }
}

static void wall_charger()
{
    // every charge, lifts from a near-full cell's small one to a flat cell's big one
    for (int ocv = 3550; ocv <= 4150; ocv += 50) {
        for (int lift : { 45, 70, 130 }) {
            if (ocv > 4050 && lift > 70) continue;          // a nearly full cell takes little current
            Board a;
            a.ocv = ocv;
            a.dip_every = 9;
            a.run(15);
            CHECK(!a.b.ext);
            a.lift = lift;
            int s = a.until([&] { return a.b.ext; }, 30);
            CHECKF(s >= 0 && s <= 10, "ocv %d lift %d: on USB after %d s", ocv, lift, s);
            if (s > g_on_s) g_on_s = s;
            CHECK(a.b.ext_why == BATT_EXT_FAST);
            a.run(30);
            CHECK(a.b.ext && a.b.state == BATT_CHARGING);
            a.lift = 0;
            s = a.until([&] { return !a.b.ext; }, 30);
            CHECKF(s >= 0 && s <= 10, "ocv %d lift %d: back on the battery after %d s", ocv, lift, s);
            if (s > g_off_s) g_off_s = s;
        }
    }
}

static void wall_charger_pulled_at_full()
{
    // a wall charger at the top: only the load's share drops when it goes (a Recon's: 20-45 mV).
    // 16 mV or more: within a second or two; less (no step judged under BATT_WEAK_MV): the cell's
    // fall from its highest says it within the hour (its fall at the top is no sign: a charger that
    // has finished lets the cell relax there for many minutes)
    for (double drop : { 30.0, 22.0, 16.0, 6.0 }) {
        Board a;
        a.ocv = 4120;
        a.lift = 60;
        a.run(30);
        int s = a.until([&] { return a.b.ext; }, 600);
        if (s < 0) {                                         // a charger in since the start: give it the step
            a.lift = 0;
            a.run(10);
            a.lift = 60;
            a.run(10);
        }
        for (int i = 0; i < 1500 && a.ocv < 4195; ++i) {     // charged to the top
            a.ocv += 0.15;
            a.lift = a.ocv + a.lift > 4200 ? 4200 - a.ocv : a.lift;
            a.run(1);
        }
        a.lift = drop / 2;
        a.load = drop / 2;
        a.run(60);
        CHECK(a.b.ext);
        a.lift = 0;
        int out = a.until_ms([&] { return !a.b.ext; }, 3000);
        if (out < 0) {
            for (int i = 0; i < 1800 && out < 0; ++i) {      // an hour on the battery, 1.5 mV a minute
                a.ocv -= 0.05;
                a.run(1);
                if (!a.b.ext) out = 3000 + i * 2000;
            }
        }
        CHECKF(out >= 0 && out <= (drop >= 16 ? 2000 : 3600000), "pulled at full, a %.0f mV drop: battery after %d ms", drop, out);
        if (drop >= 16 && out > g_full_off_ms) g_full_off_ms = out;
    }
}

static void load_falls_on_battery()
{
    // the end of a long transmit, FPV closed, a C5 image changed: the reading rises 40-60 mV
    for (int up : { 40, 60 }) {
        // told (batt_quiet, or the hold of an image switch): never a charger
        Board a;
        a.ocv = 3850;
        a.load = 15 + up;
        a.run(60);
        batt_quiet(&a.b, a.t);
        a.load = 15;
        int ext = 0;
        for (int i = 0; i < 300; ++i) {
            a.ocv -= 0.05;
            a.run(1);
            if (a.b.ext) ext++;
        }
        CHECKF(ext == 0, "a load told of, %d mV: on USB %d readings", up, ext);
        // through a hold (an image switch)
        Board h;
        h.ocv = 3850;
        h.load = 15 + up;
        h.run(60);
        h.hold = true;
        h.c5 = false;
        h.run(2);
        h.load = 15;
        h.run(1);
        h.hold = false;
        h.c5 = true;
        ext = 0;
        for (int i = 0; i < 300; ++i) {
            h.ocv -= 0.05;
            h.run(1);
            if (h.b.ext) ext++;
        }
        CHECKF(ext == 0, "a load through an image switch, %d mV: on USB %d readings", up, ext);
        // not told, on since before the meter started (nothing to say its going is no charger's):
        // taken for a charger, gone within minutes (the cell falling)
        Board u;
        u.ocv = 3850;
        u.load = 15 + up;
        u.run(60);
        u.load = 15;
        int last = -1;
        for (int i = 0; i < 900; ++i) {                      // 30 minutes, 1.5 mV a minute
            u.ocv -= 0.05;
            u.run(1);
            if (u.b.ext) last = i * 2;
        }
        CHECKF(last <= 600, "a load not told of, %d mV: on USB until %d s", up, last);
        CHECK(u.b.state == BATT_DISCHARGING);
    }
}

static void an_hour_on_battery()
{
    Board a;
    a.ocv = 4120;
    a.noise = 5;
    a.dip_every = 7;
    a.dip_mv = 45;
    a.burst_every = 41;
    a.zero_every = 97;
    int ext_seen = 0, nocell = 0, rises = 0, rise_pts = 0, last = 101;
    for (int i = 0; i < 1800; ++i) {                        // an hour, the cell running down
        a.ocv -= 0.25;
        if (i == 300) a.load = 35;                           // FPV on: more load
        if (i == 600) a.load = 10;                           // and off (the reading rises 25 mV)
        if (i == 900) a.load = 40;
        if (i == 1200) a.load = 12;
        a.run(1);
        if (a.b.ext) ext_seen++;
        if (a.b.state == BATT_NO_CELL) nocell++;
        if (a.b.pct > last) {
            rises++;
            rise_pts += a.b.pct - last;
        }
        last = a.b.pct;
    }
    CHECKF(ext_seen == 0, "on USB for %d readings of an hour on the battery", ext_seen);
    CHECKF(nocell == 0, "no cell for %d readings of an hour on the battery", nocell);
    CHECKF(rise_pts <= 4, "the charge rose %d points (%d times) on the battery", rise_pts, rises);
    CHECK(a.b.state == BATT_DISCHARGING);
}

static void sag_comes_back()
{
    // a long FPV stretch pulls the reading down; after it the charge comes back within minutes
    Board a;
    a.ocv = 3900;
    a.load = 12;
    a.run(30);
    int before = a.b.pct;
    a.load = 50;
    a.run(300);                                              // 10 minutes of FPV (the cell's own fall left out)
    int during = a.b.pct;
    CHECKF(during <= before - 4, "%d %% before, %d %% under the load", before, during);
    a.load = 12;
    int s = a.until([&] { return a.b.pct >= before - 1; }, 400);
    CHECKF(s >= 120 && s <= 240, "the sag's points back after %d s (%d %% before, %d %% under the load)", s, before, during);
    g_sag_back_s = s;
    CHECK(!a.b.ext);
}

static void charger_replugged()
{
    // a wall charger pulled and put back after a few seconds, mid-charge or at the top: charging again
    for (double ocv : { 3750.0, 3950.0, 4110.0 }) {
        for (int out : { 4, 10, 30, 120 }) {
            Board a;
            a.ocv = ocv;
            a.run(15);
            a.lift = 70;
            int s = a.until([&] { return a.b.ext; }, 30);
            CHECKF(s >= 0, "ocv %.0f: the charger not found", ocv);
            a.run(30);
            a.lift = 0;
            a.run(out / 2);
            a.lift = 70;
            s = a.until([&] { return a.b.ext && a.b.state == BATT_CHARGING; }, 60);
            CHECKF(s >= 0 && s <= 10, "ocv %.0f, out %d s: charging %d s after it went back in", ocv, out, s);
        }
    }
}

static void load_then_charger()
{
    // a load not told of, then a charger plugged in while it runs: the step goes past where the
    // reading was before the load, a charger
    for (double lift : { 40.0, 90.0 }) {
        Board a;
        a.ocv = 3900;
        a.load = 12;
        a.run(30);
        a.load = 50;
        a.run(60);
        CHECK(!a.b.ext);
        a.lift = lift;
        int s = a.until([&] { return a.b.ext; }, 30);
        CHECKF(s >= 0 && s <= 10, "a %.0f mV charger during a load: on USB after %d s", lift, s);
    }
}

static void creep_after_load()
{
    // a heavy load for 10 minutes, then the cell's reading creeps back up for minutes (a share of
    // the load's drop, over minutes) as the cell runs down: never a charger, told or not, the step
    // back over BATT_STEP_MV or under it
    for (bool told : { true, false }) {
        for (double drop : { 13.0, 25.0, 40.0, 60.0 }) {
            for (double share : { 0.0, 0.2, 0.4, 0.6 }) {
                for (double tc : { 60.0, 180.0, 300.0 }) {
                    for (double fall : { 0.3, 0.75 }) {     // mV a minute
                        Board a;
                        a.ocv = 3900;
                        a.load = 12;
                        a.run(30);
                        if (told) batt_quiet(&a.b, a.t);
                        a.load = 12 + drop;
                        for (int i = 0; i < 300; ++i) {
                            a.ocv -= fall / 30;
                            a.run(1);
                        }
                        if (told) batt_quiet(&a.b, a.t);
                        a.load = 12;
                        a.creep = drop * share;
                        a.creep_tc = tc;
                        int ext = 0;
                        for (int i = 0; i < 600; ++i) {      // 20 minutes after
                            a.ocv -= fall / 30;
                            a.run(1);
                            if (a.b.ext) ext++;
                        }
                        CHECKF(ext == 0 && a.b.state == BATT_DISCHARGING,
                               "%s load of %.0f mV, %.0f %% creeping back over %.0f s, the cell falling %.2f mV a minute: on USB %d readings",
                               told ? "a told" : "an untold", drop, share * 100, tc, fall, ext);
                    }
                }
            }
        }
    }
}

static void long_uptime()
{
    // a unit left running for weeks after its last load change: the meter's waits (no step, the
    // minutes settling) must not read as ahead again when the clock comes round (24.8 days its signed
    // half, 49.7 its wrap): a charger plugged in then is still found by its step, and a weak one (its
    // lift under a jolt) by its rise. The S3's reading only (the C5 on ESP-SDR, or an image with no
    // BAT line: no change of source to start the waits again), and no load for a charger to take over.
    Board a;
    a.ocv = 3900;
    a.noise = 2;
    a.load = 0;
    a.c5 = false;
    a.run(10);
    batt_quiet(&a.b, a.t);
    a.run(10);
    int on = 0;
    for (int days : { 25, 25 }) {
        on += days;
        for (uint32_t i = 0; i < (uint32_t)days * 43200u; ++i) {   // a reading every 2 s
            a.t += 2000;
            batt_tick(&a.b, a.t, false, false);
            int sp;
            int mv = a.s3_reading(&sp);
            batt_reading_s3(&a.b, a.t, mv, sp);
        }
        CHECKF(a.b.state == BATT_DISCHARGING && !a.b.ext, "%d days on: %s", on, batt_state_name(a.b.state));
        // a charger plugged in: its step; SW1 off and on again while it is in (the chargers hunting
        // start the history again), then pulled: its going by the step, not left charging
        Board s = a;
        s.lift = 50;
        int t = s.until([&] { return s.b.ext; }, 30);
        CHECKF(t >= 0 && t <= 10, "%d days on: a charger found by its step after %d s", on, t);
        s.cell = false;
        s.run(10);
        s.cell = true;
        t = s.until([&] { return s.b.state == BATT_CHARGING; }, 60);
        CHECKF(t >= 0, "%d days on: charging again after SW1 went on", on);
        s.run(15);
        s.lift = 0;
        t = s.until([&] { return !s.b.ext; }, 120);
        CHECKF(t >= 0 && t <= 10, "%d days on: pulled after SW1 went off and on: on the battery after %d s", on, t);
        // a weak charger (solar: its lift under a jolt), rising 6 mV a minute: its rise
        Board r = a;
        r.lift = 10;
        t = -1;
        for (int i = 0; i < 450 && t < 0; ++i) {                    // 15 minutes
            r.ocv += 0.2;
            r.run(1);
            if (r.b.ext) t = i * 2;
        }
        CHECKF(t >= 0 && t <= 600, "%d days on: a weak charger found by its rise after %d s", on, t);
    }
}

static void no_cell()
{
    // SW1 off with USB in, on a unit that knows its cell: no cell, on USB
    Board a;
    a.run(10);
    a.cell = false;
    a.lift = 60;
    a.host_s3 = true;
    a.run(4);
    CHECK(a.b.state == BATT_NO_CELL && a.b.ext && a.b.pct < 0);
    CHECK(a.b.learned);
    a.run(30);
    CHECK(a.b.state == BATT_NO_CELL);
    // SW1 on again, the charger still in: charging
    a.cell = true;
    int s = a.until([&] { return a.b.state == BATT_CHARGING; }, 30);
    CHECKF(s >= 0 && s <= 14, "charging %d s after SW1 went on", s);
    CHECK(a.b.pct >= 0);

    // the same with a wall charger (no host): the charger kept
    Board w;
    w.run(10);
    w.cell = false;
    w.lift = 60;
    w.run(20);
    CHECK(w.b.state == BATT_NO_CELL);
    w.cell = true;
    s = w.until([&] { return w.b.state == BATT_CHARGING; }, 30);
    CHECKF(s >= 0 && s <= 14, "a wall charger: charging %d s after SW1 went on", s);

    // slow hunting (steady inside each reading, jumping between): no cell, never a made-up charge
    Board j(BATT_FITTED, false);
    j.run(10);
    j.cell = false;
    j.slow_hunt = true;
    j.host_s3 = true;
    j.run(10);
    int charged = 0;
    for (int i = 0; i < 300; ++i) {
        j.run(1);
        if (j.b.state != BATT_NO_CELL) charged++;
    }
    CHECKF(charged == 0, "slow hunting shown as a cell %d readings of 300", charged);

    // the hand-built units: no cell, a steady 4012 mV on a USB host: no cell, never a charge
    Board h(BATT_AUTO, false);
    h.cell = false;
    h.steady_nocell = true;
    h.host_s3 = true;
    h.run(900);
    CHECK(h.b.state == BATT_NO_CELL && h.b.ext && !h.b.learned);
    // and with `bat none`, wherever it is plugged
    Board n(BATT_NONE, false);
    n.cell = false;
    n.steady_nocell = true;
    n.run(60);
    CHECK(n.b.state == BATT_NO_CELL && !n.b.learned);
    // `bat fitted`: the steady reading is a cell
    Board f(BATT_FITTED, false);
    f.ocv = 4050;
    f.host_s3 = true;
    f.lift = 40;
    f.run(3);
    CHECK(f.b.state == BATT_CHARGING);
    // `bat auto` forgets a learned cell
    batt_set_mode(&a.b, BATT_AUTO);
    CHECK(!a.b.learned);
}

static void learns_its_cell_on_usb()
{
    // the owner's unit: never seen its cell, on a computer, SW1 off (the chargers hunting), then on
    // with the cell charged by the carrier's charger meanwhile (4.0 V and more)
    Board a(BATT_AUTO, false);
    a.cell = false;
    a.host_s3 = true;
    a.host_c5 = true;
    a.run(30);
    CHECK(a.b.state == BATT_NO_CELL && !a.b.learned);
    a.cell = true;
    a.ocv = 4060;
    a.lift = 50;
    int s = a.until([&] { return a.b.state == BATT_CHARGING; }, 60);
    CHECKF(s >= 0 && s <= 20, "its cell learned and charging %d s after SW1 went on", s);
    CHECK(a.b.learned && a.b.learned_now);
    CHECKF(a.b.pct >= 75 && a.b.pct <= 92, "pct %d", a.b.pct);

    // a cell charging on a host from the start (never hunted): learned by its rise
    Board c(BATT_AUTO, false);
    c.ocv = 3990;
    c.lift = 90;
    c.host_s3 = true;
    int found = -1;
    for (int i = 0; i < 900 && found < 0; ++i) {
        c.ocv += 0.08;                                       // 2.4 mV a minute
        c.run(1);
        if (c.b.state == BATT_CHARGING) found = i * 2;
    }
    CHECKF(found >= 0 && found <= 720, "a charging cell learned on a host after %d s", found);
}

static void charging_to_full(double gain)
{
    // gain: the reading's error (a little low: full by the reading stopping at the top)
    Board a;
    a.s3_gain = gain;
    a.ocv = 3650;
    a.run(10);
    a.host_s3 = true;
    a.lift = 110;
    int last = -1, falls = 0, over99 = 0, mins = 0;
    bool full = false;
    while (mins < 300 && !full) {                            // CC to 4.2 V, then CV
        for (int k = 0; k < 30; ++k) {
            double term = a.ocv + a.lift;
            if (term >= 4200) a.lift = 4200 - a.ocv;         // CV: the charger holds 4.2 V, the current falls
            a.ocv += a.ocv < 4190 ? 0.12 : 0.01;
            if (a.ocv > 4200) a.ocv = 4200;
            a.run(1);
            if (a.b.pct < last) falls++;
            if (a.b.state == BATT_CHARGING && a.b.pct > 99) over99++;
            last = a.b.pct;
            if (a.b.state == BATT_FULL) full = true;
        }
        mins++;
    }
    CHECKF(full, "gain %.3f: not full after %d minutes", gain, mins);
    CHECK(falls == 0);
    CHECK(over99 == 0);
    a.run(40);
    CHECKF(a.b.pct == 100 && a.b.state == BATT_FULL, "gain %.3f: %d %% %s", gain, a.b.pct, batt_state_name(a.b.state));
}

static void charging_pct_unseen_lift()
{
    // the S3 starting on a host while charging: the lift never seen; the charge near the cell's own
    for (int ocv : { 3700, 3800, 3900 }) {
        for (int lift : { 60, 100, 130 }) {
            Board a;
            a.ocv = ocv;
            a.lift = lift;
            a.host_s3 = true;
            a.run(10);
            int truth = batt_lipo_pct(ocv);
            CHECKF(a.b.state == BATT_CHARGING && abs(a.b.pct - truth) <= 12, "ocv %d lift %d: %d %% shown, %d %% true", ocv,
                   lift, a.b.pct, truth);
        }
    }
}

static void charger_since_start()
{
    // a wall charger in before the start, the cell in its CC phase: the rising trend finds it
    for (double per_min : { 6.0, 3.0, 1.5 }) {
        Board a;
        a.ocv = 3800;
        a.lift = 90;
        int s = -1;
        for (int i = 0; i < 900 && s < 0; ++i) {             // 30 minutes at most
            a.ocv += per_min / 30.0;
            a.run(1);
            if (a.b.ext) s = i * 2;
        }
        int lim = per_min >= 6 ? 330 : 780;
        CHECKF(s >= 0 && s <= lim, "%.1f mV a minute: found after %d s", per_min, s);
        CHECK(a.b.ext_why == BATT_EXT_TREND);
        if (per_min >= 6) g_trend_s = s;
        else if (s > g_slow_s) g_slow_s = s;
    }
    // one at the cell's top: the first minutes
    Board c;
    c.ocv = 4185;
    c.lift = 15;
    int s = c.until([&] { return c.b.ext; }, 400);
    CHECKF(s >= 0 && s <= 200, "at the top: found after %d s", s);
    CHECK(c.b.ext_why == BATT_EXT_CV);
}

static void c5_host_and_sleep()
{
    // a computer on the C5's USB-C; the C5 restarts (an image switch) and its first line says no host
    Board a;
    a.run(10);
    a.host_c5 = true;
    a.lift = 70;
    a.run(10);
    CHECK(a.b.ext_why == BATT_EXT_HOST_C5);
    a.c5_zero = 1;
    int lost = 0;
    for (int i = 0; i < 10; ++i) {
        a.run(1);
        if (!a.b.ext || a.b.ext_why != BATT_EXT_HOST_C5) lost++;
    }
    CHECKF(lost == 0, "one no-host line lost the C5's host for %d readings", lost);
    // an image that never says (old): no host from it
    Board o;
    o.c5_says_host = false;
    o.host_c5 = true;
    o.run(10);
    CHECK(!o.b.host_c5);

    // the computer asleep: its frames stop, its power stays: the battery at once (a pull is what that
    // most often is), back on USB within about 2 s as no drop comes, at the % it showed; then still
    // charging, never the battery
    Board s;
    s.run(10);
    s.host_s3 = true;
    s.lift = 80;
    s.run(20);
    int p0 = s.b.pct;
    s.host_s3 = false;                                       // asleep: no frames, the lift stays
    s.step();
    CHECK(!s.b.ext && s.b.state == BATT_DISCHARGING && s.b.pct == p0);
    int pct_off = 0;
    int back = s.until_ms([&] { pct_off += abs(s.b.pct - p0) > 2; return s.b.ext; }, 5000);
    CHECKF(back >= 0 && back <= 2250 && pct_off == 0, "a computer asleep: back on USB after %d ms, the %% off %d passes", back, pct_off);
    CHECK(s.b.ext_why == BATT_EXT_ASLEEP && s.b.state == BATT_CHARGING);
    for (int i = 0; i < 160; ++i) {
        s.step();
        if (abs(s.b.pct - p0) > 2) pct_off++;
    }
    CHECKF(pct_off == 0, "a computer asleep: the %% off %d passes", pct_off);
    int on_batt = 0;
    for (int i = 0; i < 300; ++i) {
        s.ocv += 0.08;
        s.run(1);
        if (!s.b.ext) on_batt++;
    }
    CHECKF(on_batt == 0, "a computer asleep: the battery %d readings of 300", on_batt);
    CHECK(s.b.ext_why == BATT_EXT_ASLEEP);
    // then pulled: the battery within seconds
    s.lift = 0;
    int t = s.until([&] { return !s.b.ext; }, 60);
    CHECKF(t >= 0 && t <= 10, "pulled after sleeping: the battery after %d s", t);
}

static void sources()
{
    // ESP-SDR has the C5 (held, no C5 lines): the S3's reading keeps the meter going
    Board a;
    a.ocv = 3900;
    a.run(10);
    a.hold = true;
    a.c5 = false;
    a.drain(300, 2.0);                                       // 10 minutes, 20 mV
    CHECK(a.b.state == BATT_DISCHARGING && a.b.src == BATT_SRC_S3);
    int truth = batt_lipo_pct((int)a.ocv);                   // the cell's own: its resting voltage
    CHECKF(abs(a.b.pct - truth) <= 3, "after 10 minutes of SDR: %d %% shown, %d %% true", a.b.pct, truth);
    a.host_s3 = true;                                        // plugged in during the SDR
    a.lift = 80;
    a.run(2);
    CHECK(a.b.state == BATT_CHARGING);
    a.host_s3 = false;
    a.lift = 0;
    int s = a.until([&] { return !a.b.ext; }, 30);
    CHECKF(s >= 0 && s <= 6, "pulled during the SDR: the battery after %d s", s);
    a.hold = false;
    a.c5 = true;
    a.run(20);
    CHECK(a.b.state == BATT_DISCHARGING);

    // a start, a good C5 line (a new image) before the S3's first reading, its passes coming: the
    // S3's from its first, never the C5's and then the S3's (a step in the charge shown)
    for (int late : { 4, 8, 12 }) {
        Board g;
        g.ocv = 3900;
        g.s3 = false;
        for (int i = 0; i < late; ++i) g.step();
        g.s3 = true;
        int c5n = 0;
        for (int i = 0; i < 160; ++i) {
            g.step();
            if (g.b.src == BATT_SRC_C5) c5n++;
        }
        CHECKF(c5n == 0 && g.b.src == BATT_SRC_S3 && g.b.state == BATT_DISCHARGING, "a good c5 line first (%d passes late): the c5's %d passes",
               late, c5n);
    }

    // an old C5 image with no battery line: the S3's alone
    Board o;
    o.c5 = false;
    o.ocv = 3800;
    o.run(5);
    CHECK(o.b.state == BATT_DISCHARGING && o.b.src == BATT_SRC_S3);

    // no S3 reading (a display with no divider sends none): the C5's
    Board n;
    n.s3 = false;
    n.ocv = 3800;
    n.run(5);
    CHECK(n.b.state == BATT_DISCHARGING && n.b.src == BATT_SRC_C5);

    // a floating S3 pin: disagrees, the C5's within seconds, and the charge right
    Board f;
    f.s3_float = true;
    f.ocv = 3950;
    int t = f.until([&] { return f.b.src == BATT_SRC_C5; }, 30);
    CHECKF(t >= 0 && t <= 8, "a floating S3 pin: the C5's after %d s", t);
    CHECK(f.b.s3_off);
    f.run(30);
    truth = batt_lipo_pct((int)f.ocv);
    CHECKF(f.b.src == BATT_SRC_C5 && abs(f.b.pct - truth) <= 3, "%d %% shown, %d %% true", f.b.pct, truth);

    // the display's own switch off, on its USB-C: the S3's pad hunts, the C5 reads the cell
    Board d;
    d.ocv = 3900;
    d.run(10);
    d.display_off = true;
    d.host_s3 = true;
    d.lift = 60;
    d.run(10);
    CHECK(d.b.src == BATT_SRC_C5);
    CHECKF(d.b.state == BATT_CHARGING, "the display's switch off: %s", batt_state_name(d.b.state));
}

static void stale_and_held()
{
    // the C5's reading alone (no S3 reading): it goes stale with nothing heard
    Board a;
    a.s3 = false;
    a.run(5);
    CHECK(a.b.state == BATT_DISCHARGING);
    a.run(14, false);                                         // 28 s with nothing
    CHECK(a.b.state == BATT_DISCHARGING);
    a.run(2, false);                                          // past 30 s
    CHECK(a.b.state == BATT_UNKNOWN && a.b.pct < 0);
    CHECK(a.b.learned);                                       // what it knows of the unit stays
    a.run(2);
    CHECK(a.b.state == BATT_DISCHARGING);
    // held (ESP-SDR has the link): the last reading stays
    a.hold = true;
    a.run(300, false);
    CHECK(a.b.state == BATT_DISCHARGING && a.b.pct >= 0);
    // ...and the display's own host still shows
    a.host_s3 = true;
    a.run(1, false);
    CHECK(a.b.ext && a.b.state == BATT_CHARGING);
    a.host_s3 = false;
    a.run(1, false);
    // no reading to say it dropped: the host's going waits, then a charger it may be
    // the hold over: 30 s from its end, not from the last reading
    a.hold = false;
    a.run(10, false);
    CHECK(a.b.state != BATT_UNKNOWN);
    a.run(6, false);
    CHECK(a.b.state == BATT_UNKNOWN);
    // not known at all yet, a host: USB, nothing else
    batt_t b;
    batt_init(&b, BATT_AUTO, false);
    batt_tick(&b, 100, true, false);
    CHECK(b.state == BATT_UNKNOWN && b.ext && b.pct < 0);
}

static void curve()
{
    CHECK(batt_lipo_pct(4250) == 100 && batt_lipo_pct(4200) == 100 && batt_lipo_pct(3300) == 0 && batt_lipo_pct(3000) == 0);
    // a LiPo's resting voltage: 100 % a cell relaxed after a full charge (4.17 V), half at 3.835 V
    CHECK(batt_lipo_pct(4170) == 100 && batt_lipo_pct(4110) == 90 && batt_lipo_pct(3835) == 50 && batt_lipo_pct(3350) == 0);
    int last = -1;
    for (int mv = 3200; mv <= 4250; ++mv) {
        int p = batt_lipo_pct(mv);
        CHECK(p >= last && p >= 0 && p <= 100);
        last = p;
    }
    CHECK(batt_lipo_pct(3800) == 40 && batt_lipo_pct(3690) == 10);
    CHECK(!strcmp(batt_state_name(BATT_NO_CELL), "no cell") && !strcmp(batt_mode_name(BATT_FITTED), "fitted"));
    CHECK(!strcmp(batt_src_name(BATT_SRC_S3), "s3") && !strcmp(batt_src_name(BATT_SRC_C5), "c5"));
}


// ------------------------------------------------------------------ plugged and pulled, to the pass
// The worst seen of each kind, ms from the plug or the pull to the corner saying it.
enum { K_COMPUTER, K_WALL, K_WEAK, K_CABLE, K_TOP, K_FULL, K_C5, K_C5_WALL, K_C5_OLD, K_REPLUG, K_HOLD, K_RESTART, K_N };
static const char *const k_name[K_N] = { "a computer", "a wall charger", "a weak port", "a charge-only cable",
                                         "a nearly full cell", "full, then pulled", "a computer, the c5's port",
                                         "a charger, the c5's port", "the c5's port, an old image", "put back",
                                         "during a c5 switch", "a restart" };
static int g_in[K_N], g_out[K_N];
static bool g_in_seen[K_N];
// in_ms < 0: not timed (the kind starts on USB)
static void took(int k, int in_ms, int out_ms)
{
    if (in_ms >= 0) g_in_seen[k] = true;
    if (in_ms > g_in[k]) g_in[k] = in_ms;
    if (out_ms > g_out[k]) g_out[k] = out_ms;
}

// Changes of ext over n steps of 125 ms.
static int flips(Board &a, int n)
{
    int f = 0;
    bool was = a.b.ext;
    for (int i = 0; i < n; ++i) {
        a.step();
        if (a.b.ext != was) {
            f++;
            was = a.b.ext;
        }
    }
    return f;
}

static void trace_computer()
{
    // a computer on the display's USB-C: its power at once (the chargers start), its frames half a
    // second later (enumerated); pulled, both go at once: the battery as its frames stop
    for (int ocv : { 3600, 3800, 4000, 4150 }) {
        for (int lift : { 45, 90 }) {
            Board a;
            a.ocv = ocv;
            a.dip_every = 9;
            a.pass_dip_every = 23;
            a.run(15);
            CHECK(!a.b.ext);
            a.lift = ocv + lift > 4200 ? 4200 - ocv : lift;
            uint32_t t0 = a.t;
            auto frames = [&] { a.host_s3 = a.t - t0 >= 500; };
            int in = a.until_ms([&] { frames(); return a.b.ext; }, 3000);
            CHECKF(in >= 0 && in <= 500, "ocv %d lift %d: a computer shown after %d ms", ocv, lift, in);
            for (int i = 0; i < 8; ++i) {
                frames();
                a.step();
            }
            a.run(20);
            CHECK(a.b.ext && a.b.ext_why == BATT_EXT_HOST_S3 && a.b.state == BATT_CHARGING);
            a.host_s3 = false;
            a.lift = 0;
            int out = a.until_ms([&] { return !a.b.ext; }, 3000);
            CHECKF(out >= 0 && out <= 125, "ocv %d lift %d: a computer pulled, the battery after %d ms", ocv, lift, out);
            CHECKF(flips(a, 160) == 0 && a.b.state == BATT_DISCHARGING, "ocv %d lift %d: after the pull %s", ocv, lift,
                   batt_state_name(a.b.state));
            took(K_COMPUTER, in, out);
        }
    }
}

static void trace_wall(int kind, std::initializer_list<int> lifts)
{
    // a wall charger, or a computer through a charge-only cable (power, no frames): within a second
    // either way, at any charge, staying put between; a radio's untold swing on the battery
    for (int ocv = 3550; ocv <= 4150; ocv += 100) {
        for (int lift : lifts) {
            if (ocv + lift > 4200) continue;
            Board a;
            a.ocv = ocv;
            a.dip_every = 9;
            a.pass_dip_every = 23;
            a.wobble = 6;
            a.run(15);
            CHECK(!a.b.ext);
            a.lift = lift;
            int in = a.until_ms([&] { return a.b.ext; }, 5000);
            CHECKF(in >= 0 && in <= 1000, "%s, ocv %d lift %d: shown after %d ms", k_name[kind], ocv, lift, in);
            CHECK(a.b.ext_why == BATT_EXT_FAST && !a.b.host_s3 && !a.b.host_c5);
            CHECKF(flips(a, 480) == 0 && a.b.state == BATT_CHARGING, "%s, ocv %d lift %d: not steady on it", k_name[kind], ocv, lift);
            a.lift = 0;
            int out = a.until_ms([&] { return !a.b.ext; }, 5000);
            CHECKF(out >= 0 && out <= 1000, "%s, ocv %d lift %d: pulled, the battery after %d ms", k_name[kind], ocv, lift, out);
            CHECKF(flips(a, 480) == 0 && a.b.state == BATT_DISCHARGING, "%s, ocv %d lift %d: not steady after", k_name[kind], ocv, lift);
            took(kind, in, out);
        }
    }
}

static void trace_weak_port()
{
    // a weak port: its voltage sags under the load, so the charger takes little and the load stays
    // on the cell: the step is the charger's alone, 16-25 mV: within 2 s either way (12-15 mV: most
    // times, the noise taking a few mV off now and then)
    for (int ocv : { 3650, 3850, 4050 }) {
        for (double lift : { 16.0, 20.0, 25.0 }) {
            Board a;
            a.ocv = ocv;
            a.usb_share = 1.0;
            a.run(15);
            a.lift = lift;
            int in = a.until_ms([&] { return a.b.ext; }, 6000);
            CHECKF(in >= 0 && in <= 2000, "a weak port, ocv %d lift %.0f: shown after %d ms", ocv, lift, in);
            CHECKF(flips(a, 480) == 0, "a weak port, ocv %d lift %.0f: not steady on it", ocv, lift);
            a.lift = 0;
            int out = a.until_ms([&] { return !a.b.ext; }, 6000);
            CHECKF(out >= 0 && out <= 2000, "a weak port, ocv %d lift %.0f: pulled, the battery after %d ms", ocv, lift, out);
            CHECKF(flips(a, 480) == 0, "a weak port, ocv %d lift %.0f: not steady after", ocv, lift);
            took(K_WEAK, in, out);
        }
    }
    // 8 mV, under the smallest step judged: no step seen, and never in and out
    Board w;
    w.ocv = 3900;
    w.usb_share = 1.0;
    w.run(15);
    w.lift = 8;
    int f = flips(w, 4800);                                  // 10 minutes on it
    w.lift = 0;
    f += flips(w, 4800);                                     // and off
    CHECKF(f <= 1, "an 8 mV port: in and out %d times", f);
    // a sagging port carrying most of the load: a radio's untold swing (25 mV on the battery, its
    // share on the cell here) is no pull
    Board s;
    s.ocv = 3900;
    s.load = 15;
    s.run(15);
    s.lift = 20;
    s.usb_share = 0.3;
    int in = s.until_ms([&] { return s.b.ext; }, 3000);
    CHECKF(in >= 0 && in <= 2000, "a sagging port: shown after %d ms", in);
    s.wobble = 25;
    s.wobble_s = 3;
    f = flips(s, 4800);
    CHECKF(f == 0, "a sagging port, a radio's swing: in and out %d times in 10 minutes", f);
    s.lift = 0;
    int out = s.until_ms([&] { return !s.b.ext; }, 3000);
    CHECKF(out >= 0 && out <= 2000, "a sagging port pulled: the battery after %d ms", out);
}

static void trace_nearly_full()
{
    // a nearly full cell: the charger holds 4.2 V (its lift is what is left to it) and the load
    // moves to USB (8 mV with the screen off, 20 mV on)
    for (int ocv : { 4150, 4170, 4185 }) {
        for (double load : { 8.0, 20.0 }) {
            Board a;
            a.ocv = ocv;
            a.load = load;
            a.run(15);
            a.lift = 4200 - ocv;
            int in = a.until_ms([&] { return a.b.ext; }, 5000);
            int lim = a.lift + load >= 30 ? 1000 : 2000;
            CHECKF(in >= 0 && in <= lim, "nearly full, ocv %d load %.0f: shown after %d ms", ocv, load, in);
            CHECKF(flips(a, 480) == 0, "nearly full, ocv %d load %.0f: not steady on it", ocv, load);
            a.lift = 0;
            int out = a.until_ms([&] { return !a.b.ext; }, 5000);
            CHECKF(out >= 0 && out <= lim, "nearly full, ocv %d load %.0f: pulled, the battery after %d ms", ocv, load, out);
            took(K_TOP, in, out);
        }
    }
}

static void trace_full_relaxing()
{
    // charged to full on a wall charger, then the charge ends: no current, the cell relaxes (20-45 mV
    // over many minutes), the load stays on USB: on USB for an hour, never the battery; then pulled
    // (the load's 16-30 mV back on the cell): the battery within 1.5 s
    for (double relax : { 20.0, 45.0 }) {
        for (double load : { 16.0, 30.0 }) {
            Board a;
            a.ocv = 4120;
            a.load = load;
            a.run(15);
            a.lift = 60;
            int in = a.until_ms([&] { return a.b.ext; }, 3000);
            CHECKF(in >= 0 && in <= 1000, "full: the charger shown after %d ms", in);
            for (int i = 0; i < 1500 && a.ocv < 4199; ++i) {
                a.ocv += 0.15;
                a.lift = a.ocv + a.lift > 4200 ? 4200 - a.ocv : a.lift;
                a.run(1);
            }
            a.lift = 0;
            a.power = true;
            double top = a.ocv;
            int off = 0;
            for (int i = 0; i < 1800; ++i) {                 // an hour after the charge ended
                a.ocv = top - relax * (1.0 - exp(-i * 2.0 / 900.0));
                a.run(1);
                if (!a.b.ext) off++;
            }
            CHECKF(off == 0, "relaxing %.0f mV after the charge: the battery %d readings of an hour", relax, off);
            CHECKF(a.b.state == BATT_FULL, "relaxing %.0f mV after the charge: %s", relax, batt_state_name(a.b.state));
            a.power = false;
            int out = a.until_ms([&] { return !a.b.ext; }, 5000);
            CHECKF(out >= 0 && out <= 1500, "full, relaxed %.0f mV, load %.0f: pulled, the battery after %d ms", relax, load, out);
            took(K_FULL, -1, out);
        }
    }
}

static void trace_told_loads()
{
    // FPV, SDR, a transmitter, the backlight: told as they start and stop (batt_quiet, at once or a
    // pass late), on the battery never a charger, on USB never a pull (a good charger carries them;
    // a sagging port leaves a share on the cell)
    for (double load : { 25.0, 50.0, 90.0 }) {
        for (int late : { 0, 1 }) {
            for (double share : { -1.0, 0.0, 0.3 }) {        // -1: on the battery
                Board a;
                a.ocv = 3900;
                a.load = 12;
                a.run(15);
                if (share >= 0) {
                    a.lift = 70;
                    a.usb_share = share;
                    a.until_ms([&] { return a.b.ext; }, 3000);
                    a.run(5);
                }
                bool want = share >= 0;
                int wrong = 0;
                for (int k = 0; k < 12; ++k) {
                    a.load = k % 2 ? 12 : 12 + load;
                    for (int i = 0; i < late; ++i) a.step();
                    batt_quiet(&a.b, a.t);
                    for (int i = 0; i < (3 + k % 4) * 16; ++i) {
                        a.step();
                        if (a.b.ext != want) wrong++;
                    }
                }
                CHECKF(wrong == 0, "a told load of %.0f mV, %d pass late, %s: wrong %d passes", load, late,
                       share < 0 ? "on the battery" : share > 0 ? "a sagging port" : "on USB", wrong);
            }
        }
    }
    // the motor (its passes marked loaded), buzzing often, on the battery and on USB
    for (bool usb : { false, true }) {
        Board m;
        m.ocv = 3900;
        m.motor = 70;
        m.run(15);
        if (usb) {
            m.lift = 60;
            m.until_ms([&] { return m.b.ext; }, 3000);
            m.run(5);
        }
        int wrong = 0;
        for (int k = 0; k < 300; ++k) {
            m.motor_on = true;
            for (int i = 0; i < 1 + k % 4; ++i) {
                m.step();
                if (m.b.ext != usb) wrong++;
            }
            m.motor_on = false;
            for (int i = 0; i < 4 + (int)(hash32(k) % 24u); ++i) {
                m.step();
                if (m.b.ext != usb) wrong++;
            }
        }
        CHECKF(wrong == 0, "the motor buzzing %s: wrong %d passes", usb ? "on USB" : "on the battery", wrong);
    }
}

static void trace_untold()
{
    // an hour of what is not told: a radio's swing every 3 s, the LEDs' steps every few minutes,
    // bursts and dips (twice what a Recon's untold loads take, more on the battery); on the battery
    // never a charger, on a sagging port (a third of the load left on the cell) never a pull
    for (bool usb : { false, true }) {
        Board a;
        a.ocv = 4000;
        a.noise = 5;
        a.load = 15;
        a.wobble = usb ? 12 : 20;
        a.wobble_s = 3;
        a.dip_every = 7;
        a.dip_mv = 45;
        a.pass_dip_every = 17;
        a.burst_every = 41;
        a.run(15);
        if (usb) {
            a.lift = 60;
            a.until_ms([&] { return a.b.ext; }, 3000);
            a.usb_share = 0.3;
            a.run(5);
        }
        int wrong = 0;
        for (int i = 0; i < 1800; ++i) {
            a.ocv += usb ? 0.03 : -0.05;
            int m = i % 90;                                   // 3 minutes: the LEDs more for 0.5-2 minutes
            a.load = m < 15 + (int)(hash32(i / 90) % 45u) ? (usb ? 30 : 40) : 15;
            a.run(1);
            if (a.b.ext != usb) wrong++;
        }
        CHECKF(wrong == 0, "an hour of untold loads %s: wrong %d readings", usb ? "on a sagging port" : "on the battery", wrong);
    }
}

static void trace_switch_off()
{
    // SW1 off with USB in (a charger, a computer): "no cell" within 8 s, never the battery between;
    // on again: charging, never the battery between
    for (bool host : { false, true }) {
        Board a;
        a.ocv = 3900;
        a.run(15);
        a.lift = 70;
        a.host_s3 = host;
        a.until_ms([&] { return a.b.ext; }, 3000);
        a.run(20);
        a.cell = false;
        int batt = 0;
        int s = a.until_ms([&] { batt += a.b.state == BATT_DISCHARGING; return a.b.state == BATT_NO_CELL; }, 20000);
        CHECKF(s >= 0 && s <= 8000 && batt == 0, "SW1 off, %s: no cell after %d ms, the battery %d passes", host ? "a computer" : "a charger", s, batt);
        int wrong = 0;
        for (int i = 0; i < 480; ++i) {
            a.step();
            if (a.b.state != BATT_NO_CELL || !a.b.ext) wrong++;
        }
        CHECKF(wrong == 0, "SW1 off, %s: not no cell %d passes", host ? "a computer" : "a charger", wrong);
        a.cell = true;
        batt = 0;
        s = a.until_ms([&] { batt += a.b.state == BATT_DISCHARGING; return a.b.state == BATT_CHARGING; }, 30000);
        CHECKF(s >= 0 && s <= 14000 && batt == 0, "SW1 on, %s: charging after %d ms, the battery %d passes", host ? "a computer" : "a charger", s, batt);
    }
}

static void trace_replug()
{
    // pulled and put back after 1-4 s, twice: each within a second or so
    for (int gone : { 1000, 2000, 4000 }) {
        Board a;
        a.ocv = 3850;
        a.run(15);
        for (int k = 0; k < 2; ++k) {
            a.lift = 70;
            int in = a.until_ms([&] { return a.b.ext; }, 5000);
            CHECKF(in >= 0 && in <= (k ? 1500 : 1000), "put back after %d ms: shown after %d ms", gone, in);
            a.run(5);
            a.lift = 0;
            uint32_t t0 = a.t;
            int out = a.until_ms([&] { return !a.b.ext; }, 5000);
            CHECKF(out >= 0 && out <= 1000, "pulled (%d): the battery after %d ms", k, out);
            while (a.t - t0 < (uint32_t)gone) a.step();
            if (k) took(K_REPLUG, in, out);
        }
    }
}

static void trace_c5_port()
{
    // a computer on the C5's USB-C: the scanner and C5VRX say it at once both ways; an image that
    // says it only every 2 s: the S3's passes see its charge, its going after two lines
    for (bool chg : { true, false }) {
        for (int ocv : { 3700, 4000 }) {
            Board a;
            a.ocv = ocv;
            a.c5_chg = chg;
            a.run(15);
            a.host_c5 = true;
            a.lift = 70;
            int in = a.until_ms([&] { return a.b.ext; }, 5000);
            CHECKF(in >= 0 && in <= (chg ? 250 : 1000), "the c5's port%s, ocv %d: shown after %d ms", chg ? "" : " (old image)", ocv, in);
            a.run(10);
            CHECK(a.b.ext_why == BATT_EXT_HOST_C5);
            a.host_c5 = false;
            a.lift = 0;
            int out = a.until_ms([&] { return !a.b.ext; }, 8000);
            CHECKF(out >= 0 && out <= (chg ? 1000 : 4500), "the c5's port%s, ocv %d: pulled, the battery after %d ms",
                   chg ? "" : " (old image)", ocv, out);
            CHECKF(flips(a, 320) == 0, "the c5's port%s, ocv %d: not steady after", chg ? "" : " (old image)", ocv);
            took(chg ? K_C5 : K_C5_OLD, in, out);
        }
    }
}

static void trace_lone_noisy()
{
    // a charging board whose passes are noisy (each one's own range 136-163 mV, as two Recons on the
    // Mac showed: "spread 163"; the passes scattered about 16 mV), with a lone pass every 6 s
    // 100-150 mV off (a noisy sample set), and an old C5 image's readings (low, over 2 V wide):
    // never "no cell", never off USB; then on the battery, never "no cell" and never USB
    for (int host : { 0, 1, 2 }) {                           // a wall charger, a computer on the display's port, on the C5's
        for (int spike : { 100, 150 }) {
            Board a;
            a.ocv = 3950;
            a.pass_range = 136;
            a.pass_sigma = 16;
            a.spike_every = 47;
            a.spike_mv = spike;
            a.c5_soft = true;
            a.dip_every = 9;
            a.run(15);
            CHECK(a.b.state == BATT_DISCHARGING && a.b.src == BATT_SRC_S3);
            a.lift = 80;
            if (host == 1) a.host_s3 = true;
            if (host == 2) a.host_c5 = true;
            int in = a.until_ms([&] { return a.b.ext; }, 3000);
            CHECKF(in >= 0 && in <= 500, "noisy, host %d spike %d: shown after %d ms", host, spike, in);
            int nocell = 0, wrong = 0, wide = 0;
            uint32_t s3n = a.b.s3.n;
            for (int i = 0; i < 30 * 480; ++i) {             // half an hour charging, every pass
                if (i % 480 == 0) a.ocv += 1.0;
                a.step();
                if (a.b.state == BATT_NO_CELL) nocell++;
                else if (!a.b.ext || a.b.state != BATT_CHARGING) wrong++;
                if (a.b.s3.n != s3n) {
                    s3n = a.b.s3.n;
                    if (a.b.s3.spread >= BATT_HUNT_MV) wide++;
                }
            }
            CHECKF(nocell == 0 && wrong == 0, "noisy, host %d spike %d: no cell %d passes, not charging %d", host, spike, nocell, wrong);
            nocell = wrong = 0;
            CHECKF(wide <= 9, "noisy, host %d spike %d: %d of 900 readings as wide as hunting", host, spike, wide);
            a.lift = 0;
            a.host_s3 = a.host_c5 = false;
            int out = a.until_ms([&] { return !a.b.ext; }, 3000);
            CHECKF(out >= 0 && out <= (host ? 125 : 500), "noisy, host %d spike %d: pulled, the battery after %d ms", host, spike, out);
            for (int i = 0; i < 10 * 480; ++i) {             // ten minutes on the battery
                a.step();
                if (a.b.state == BATT_NO_CELL) nocell++;
                else if (a.b.ext || a.b.state != BATT_DISCHARGING) wrong++;
            }
            CHECKF(nocell == 0 && wrong == 0, "noisy, host %d spike %d, on the battery: no cell %d passes, not the battery %d", host,
                   spike, nocell, wrong);
        }
    }
    // a lone reading 163 mV wide straight from the S3 (as an S3 with no passes sends it), on a
    // computer: dropped, never "no cell"
    Board r;
    r.passes = false;
    r.ocv = 4000;
    r.run(15);
    r.lift = 80;
    r.host_s3 = true;
    r.run(10);
    CHECK(r.b.state == BATT_CHARGING);
    int lost = 0;
    for (int i = 0; i < 20; ++i) {
        r.run(4);
        batt_reading_s3(&r.b, r.t, 4081, 163);
        for (int k = 0; k < 16; ++k) {
            r.step();
            if (r.b.state != BATT_CHARGING || !r.b.ext) lost++;
        }
    }
    CHECKF(lost == 0, "a lone wide reading: not charging %d passes", lost);
}

static void trace_lower_port()
{
    // the C5's USB-C: the carrier's charger (U2) charges from it with SW1 on or off and the C5 runs
    // from it, but the S3 stays on the cell (its share of the load, about two thirds, stays there).
    // A wall charger shows only in the reading; a computer in the C5's line too, at once (the
    // scanner, C5VRX), its frames half a second after its power
    for (int ocv : { 3600, 3850, 4050 }) {
        for (int lift : { 45, 70, 100, 130 }) {
            if (ocv + lift > 4200) continue;
            for (int host : { 0, 1 }) {
                Board a;
                a.ocv = ocv;
                a.usb_share = 0.65;
                a.load = 30;
                a.dip_every = 9;
                a.pass_dip_every = 23;
                a.run(15);
                CHECK(!a.b.ext);
                a.lift = lift;
                uint32_t t0 = a.t;
                auto frames = [&] {
                    if (host) a.host_c5 = a.t - t0 >= 500;
                };
                int in = a.until_ms([&] { frames(); return a.b.ext; }, 3000);
                CHECKF(in >= 0 && in <= (lift >= 60 ? 375 : 500), "the c5's port, %s, ocv %d lift %d: shown after %d ms",
                       host ? "a computer" : "a charger", ocv, lift, in);
                for (int i = 0; i < 8; ++i) {
                    frames();
                    a.step();
                }
                CHECKF(flips(a, 480) == 0 && a.b.state == BATT_CHARGING, "the c5's port, %s, ocv %d lift %d: not steady on it",
                       host ? "a computer" : "a charger", ocv, lift);
                CHECK(a.b.ext_why == (host ? BATT_EXT_HOST_C5 : BATT_EXT_FAST));
                a.lift = 0;
                a.host_c5 = false;
                int out = a.until_ms([&] { return !a.b.ext; }, 3000);
                CHECKF(out >= 0 && out <= (host ? 125 : 500), "the c5's port, %s, ocv %d lift %d: pulled, the battery after %d ms",
                       host ? "a computer" : "a charger", ocv, lift, out);
                CHECKF(flips(a, 480) == 0 && a.b.state == BATT_DISCHARGING, "the c5's port, %s, ocv %d lift %d: not steady after",
                       host ? "a computer" : "a charger", ocv, lift);
                took(host ? K_C5 : K_C5_WALL, in, out);
            }
        }
    }
}

static void trace_noise_run()
{
    // a run of passes off the same way and back (a noisy board's passes low a second, a burst's dips
    // one after another), charging (taken for a pull) or on the battery (for a plug): if judged, taken
    // back as the level comes back, within 2 s of the run's end; never left wrong
    for (bool usb : { true, false }) {
        for (int off : { 35, 50, 80 }) {
            for (int len : { 4, 6, 8, 10, 12 }) {
                Board a;
                a.ocv = 3950;
                a.run(15);
                if (usb) {
                    a.lift = 80;
                    a.until_ms([&] { return a.b.ext; }, 3000);
                    a.run(30);
                    CHECK(a.b.state == BATT_CHARGING);
                }
                int p = a.b.pct, wrong = 0, last = -1;
                for (int i = 0; i < len + 480; ++i) {
                    if (i < len) a.jolt = usb ? -off : off;
                    a.step();
                    if (a.b.ext != usb) {
                        wrong++;
                        last = i;
                    }
                }
                CHECKF(last < len + 16 && a.b.ext == usb && (usb ? a.b.state == BATT_CHARGING : a.b.state == BATT_DISCHARGING),
                       "a run of %d passes %s %d mV: the other way %d passes, the last %d passes after it", len,
                       usb ? "down" : "up", off, wrong, last - len);
                CHECKF(a.b.pct >= p - 1 && a.b.pct <= p + 1, "a run of %d passes %s %d mV: %d %% then %d %%", len,
                       usb ? "down" : "up", off, p, a.b.pct);
            }
        }
    }
}

static void trace_pull_then_hunt()
{
    // SW1 off on a charger, the level falling over 4 passes as a pull's would before the chargers
    // hunt: the battery 10 passes at most (here 2; 4-9 as the hunting passes fall), at the charge it
    // showed (never 0 %), then USB with no cell; and a real pull, then a burst's dips (2 passes 80 mV
    // down and back, twice) and a lone noisy pass 120 mV up within 2 s: the battery, never USB again
    {
        Board a;
        a.ocv = 3900;
        a.run(15);
        a.lift = 70;
        a.until_ms([&] { return a.b.ext; }, 3000);
        a.run(20);
        int p = a.b.pct, batt = 0, off = 0;
        auto look = [&] {
            if (a.b.state == BATT_DISCHARGING) {
                batt++;
                if (a.b.pct < p - 1 || a.b.pct > p + 1) off++;
            }
        };
        for (int l : { 52, 34, 16, 0 }) {
            a.lift = l;
            a.step();
            look();
        }
        a.lift = 70;                                         // the charger never went
        a.cell = false;
        int s = a.until_ms([&] { look(); return a.b.state == BATT_NO_CELL; }, 20000);
        CHECKF(s >= 0 && s <= 8000 && batt <= 10 && off == 0, "SW1 off as the level fell: no cell after %d ms, the battery %d passes (%d off the charge)",
               s, batt, off);
        int wrong = 0;
        for (int i = 0; i < 480; ++i) {
            a.step();
            if (a.b.state != BATT_NO_CELL || !a.b.ext) wrong++;
        }
        CHECKF(wrong == 0, "SW1 off as the level fell: not no cell %d passes after", wrong);
    }
    {
        Board a;
        a.ocv = 3900;
        a.run(15);
        a.lift = 70;
        a.until_ms([&] { return a.b.ext; }, 3000);
        a.run(20);
        a.lift = 0;
        int out = a.until_ms([&] { return !a.b.ext; }, 3000);
        int usb = 0;
        for (int i = 0; i < 24 + 480; ++i) {
            if (i == 2 || i == 3 || i == 9 || i == 10) a.jolt = -80;
            if (i == 6) a.jolt = 120;
            a.step();
            if (a.b.ext) usb++;
        }
        CHECKF(out >= 0 && out <= 500 && usb == 0 && a.b.state == BATT_DISCHARGING,
               "pulled, a burst's dips and a noisy pass after: the battery after %d ms, then USB %d passes", out, usb);
    }
}

static void trace_unplug_steps()
{
    // the user's "empty for seconds": charging on a computer (either port), pulled, the reading
    // dropping 45-130 mV in steps (the first at once, the rest over up to 3 s) with jumps (a pass
    // 60-100 mV off now and then), on a noisy board, with and without an old C5 image: the battery
    // the moment its frames stop, at the % it showed; no frame "no cell" or 0 %, none more than 2 %
    // off, none back on USB
    int cases = 0;
    for (int host : { 1, 2 }) {
        for (int lift : { 45, 70, 100, 130 }) {
            for (int nsteps : { 1, 2, 3, 4 }) {
                for (int span : { 500, 1500, 3000 }) {
                    for (bool old_c5 : { false, true }) {
                        if (nsteps == 1 && span > 500) continue;
                        Board a;
                        a.ocv = 3800;
                        a.c5_soft = old_c5;
                        a.dip_every = 9;
                        a.pass_range = 136;
                        a.run(15);
                        a.lift = lift;
                        if (host == 1) a.host_s3 = true;
                        else a.host_c5 = true;
                        a.run(60);                                  // two minutes charging
                        CHECK(a.b.state == BATT_CHARGING);
                        int p = a.b.pct;
                        a.host_s3 = a.host_c5 = false;              // pulled: its frames stop at once
                        int bad = 0, usb = 0, lo = 999, hi = -1;
                        for (int i = 0; i < 480; ++i) {             // the minute after
                            int ms = i * 125;
                            int k = nsteps == 1 ? 1 : 1 + ms * (nsteps - 1) / span;
                            if (k > nsteps) k = nsteps;
                            a.lift = lift * (double)(nsteps - k) / nsteps;
                            if (ms < span + 500 && i % 5 == 2) a.jolt = (i & 8 ? 1 : -1) * (60 + 8 * (i % 6));
                            a.step();
                            if (a.b.state == BATT_NO_CELL || a.b.pct <= 0) bad++;
                            if (a.b.ext) usb++;
                            if (a.b.pct < lo) lo = a.b.pct;
                            if (a.b.pct > hi) hi = a.b.pct;
                        }
                        CHECKF(bad == 0 && usb == 0 && lo >= p - 2 && hi <= p + 2,
                               "pulled from %s, lift %d in %d steps over %d ms%s: no cell or 0 %% %d passes, USB %d, %d %% then %d-%d %%",
                               host == 1 ? "the display's port" : "the c5's port", lift, nsteps, span, old_c5 ? ", an old c5" : "",
                               bad, usb, p, lo, hi);
                        cases++;
                    }
                }
            }
        }
    }
    CHECK(cases == 160);
}

static void trace_holds()
{
    // the C5 switching images (held): it stops (its load gone, the reading up 15-25 mV) for 0.5-3 s,
    // starts again drawing a little more or less, and says so: never a charger
    for (double c5 : { 15.0, 25.0 }) {
        for (int gap : { 500, 1500, 3000 }) {
            for (double after : { -8.0, 0.0, 8.0 }) {
                Board a;
                a.ocv = 3900;
                a.load = 12 + c5;
                a.run(15);
                int ext = 0;
                a.hold = true;
                a.c5 = false;
                for (int i = 0; i < 2; ++i) a.step();
                a.load = 12;
                for (int i = 0; i < gap / 125; ++i) {
                    a.step();
                    ext += a.b.ext;
                }
                a.load = 12 + c5 + after;
                for (int i = 0; i < 16; ++i) {
                    a.step();
                    ext += a.b.ext;
                }
                a.hold = false;
                a.c5 = true;
                for (int i = 0; i < 480; ++i) {
                    a.step();
                    ext += a.b.ext;
                }
                CHECKF(ext == 0, "a c5 switch (its %.0f mV gone %d ms, %+.0f after): on USB %d passes", c5, gap, after, ext);
            }
        }
    }
    // a long hold (an ESP-SDR that sends no lines, a C5 update): a charger plugged in the middle is
    // shown within 6 s, pulled within a second
    Board a;
    a.ocv = 3800;
    a.run(15);
    a.hold = true;
    a.c5 = false;
    a.run(10);
    a.lift = 70;
    int in = a.until_ms([&] { return a.b.ext; }, 10000);
    CHECKF(in >= 0 && in <= 6000, "a charger during a long hold: shown after %d ms", in);
    a.run(10);
    a.lift = 0;
    int out = a.until_ms([&] { return !a.b.ext; }, 5000);
    CHECKF(out >= 0 && out <= 1000, "a charger during a long hold: pulled, the battery after %d ms", out);
    took(K_HOLD, in, out);
}

static void trace_restart()
{
    // the display restarting (an update, a crash) on a wall charger: charging again (full if it
    // was) at its first reading; pulled while it restarted: the battery; nothing kept: as a start
    for (bool full : { false, true }) {
        for (bool pulled : { false, true }) {
            Board a;
            a.ocv = full ? 4120 : 3800;
            a.load = 20;
            a.run(15);
            a.lift = 60;
            a.until_ms([&] { return a.b.ext; }, 3000);
            if (full) {
                for (int i = 0; i < 1500 && a.ocv < 4199; ++i) {
                    a.ocv += 0.15;
                    a.lift = a.ocv + a.lift > 4200 ? 4200 - a.ocv : a.lift;
                    a.run(1);
                }
                a.lift = 0;
                a.power = true;
                a.run(700);
            } else {
                a.run(30);
            }
            batt_state_t was = a.b.state;
            CHECK(was == (full ? BATT_FULL : BATT_CHARGING));
            batt_keep_t k;
            batt_keep(&a.b, a.t, &k);
            CHECK(k.why == BATT_EXT_FAST && k.full == (full ? 1 : 0));
            batt_init(&a.b, BATT_AUTO, true);
            batt_resume(&a.b, &k);
            a.c5_said = -2;
            if (pulled) a.lift = 0, a.power = false;
            a.t += 3000;                                     // its boot
            int s = a.until_ms([&] { return a.b.state != BATT_UNKNOWN; }, 3000);
            CHECKF(s >= 0 && s <= 750, "a restart: known after %d ms", s);
            if (pulled) {
                CHECKF(a.b.state == BATT_DISCHARGING, "pulled while it restarted: %s", batt_state_name(a.b.state));
            } else {
                CHECKF(a.b.state == was && a.b.ext_why == BATT_EXT_RESUMED, "a restart, %s: %s", full ? "full" : "charging",
                       batt_state_name(a.b.state));
                int f = flips(a, 960);
                CHECKF(f == 0 && a.b.state == was, "a restart, %s: %d changes, %s", full ? "full" : "charging", f, batt_state_name(a.b.state));
                a.lift = 0;
                a.power = false;
                int out = a.until_ms([&] { return !a.b.ext; }, 5000);
                CHECKF(out >= 0 && out <= 1500, "a restart, %s, then pulled: the battery after %d ms", full ? "full" : "charging", out);
                took(K_RESTART, s, out);
            }
        }
    }
    // on the battery: nothing kept
    Board b;
    b.run(15);
    batt_keep_t k;
    batt_keep(&b.b, b.t, &k);
    CHECK(k.why == BATT_EXT_NONE);
    batt_init(&b.b, BATT_AUTO, true);
    batt_resume(&b.b, &k);
    b.run(5);
    CHECK(b.b.state == BATT_DISCHARGING);
}

// The charge shown across a plug or a pull (the cell's own charge does not change here): within
// 2 % the minute after each, never the dip of a lift taken off a reading that has none yet (the
// passes judge before the readings have it) or the jump of one that still has it.
static int g_pct_worst;
static int pct_case(const char *what, int ocv, double lift, int host, bool chg, double usb_share, double load)
{
    Board a;
    a.ocv = ocv;
    a.load = load;
    a.usb_share = usb_share;
    a.c5_chg = chg;
    a.dip_every = 9;
    a.pass_dip_every = 23;
    a.run(15);
    int p[2] = { a.b.pct, 0 }, lo[2] = { 999, 999 }, hi[2] = { -1, -1 };
    bool ext[2] = { false, false };
    for (int k = 0; k < 2; ++k) {
        if (k) p[1] = a.b.pct;
        a.lift = k ? 0 : lift;
        if (host == 2) a.host_c5 = !k;
        if (k) a.host_s3 = false;
        uint32_t t0 = a.t;
        for (int i = 0; i < 480; ++i) {                      // the minute after
            if (host == 1 && !k) a.host_s3 = a.t - t0 >= 500;   // its frames half a second after its power
            a.step();
            if (a.b.pct < lo[k]) lo[k] = a.b.pct;
            if (a.b.pct > hi[k]) hi[k] = a.b.pct;
        }
        ext[k] = a.b.ext;
    }
    CHECKF(ext[0] && !ext[1], "%s, ocv %d lift %.0f: on USB %d, then %d", what, ocv, lift, ext[0], ext[1]);
    int worst = 0;
    for (int k = 0; k < 2; ++k) {
        int d = p[k] - lo[k] > hi[k] - p[k] ? p[k] - lo[k] : hi[k] - p[k];
        if (d > worst) worst = d;
        CHECKF(lo[k] >= p[k] - 2 && hi[k] <= p[k] + 2, "%s, ocv %d lift %.0f: %s at %d %%, %d-%d %% the minute after",
               what, ocv, lift, k ? "pulled" : "plugged", p[k], lo[k], hi[k]);
    }
    if (worst > g_pct_worst) g_pct_worst = worst;
    return worst;
}

static void trace_pct_steady()
{
    for (int ocv : { 3600, 3750, 3900, 4050 }) {
        for (double lift : { 45.0, 90.0 }) pct_case("a computer", ocv, lift, 1, true, 0, 15);
        for (double lift : { 45.0, 70.0, 130.0 }) pct_case("a wall charger", ocv, lift, 0, true, 0, 15);
        pct_case("a charge-only cable", ocv, 50, 0, true, 0, 15);
        for (double lift : { 16.0, 20.0, 25.0 }) pct_case("a weak port", ocv, lift, 0, true, 1.0, 15);
        for (bool chg : { true, false }) pct_case(chg ? "the c5's port" : "the c5's port, an old image", ocv, 70, 2, chg, 0, 15);
    }
    for (int ocv : { 4150, 4170, 4185 })
        for (double load : { 8.0, 20.0 }) pct_case("a nearly full cell", ocv, 4200 - ocv, 0, true, 0, load);
}

static void bat_log()
{
    // what `bat log` shows: each change once, with the step that said it and how long it took
    Board a;
    a.ocv = 3850;
    a.run(15);
    int n0 = batt_log_n(&a.b);
    CHECK(n0 >= 1 && batt_log_get(&a.b, n0 - 1)->state == BATT_DISCHARGING);
    a.lift = 70;
    a.until_ms([&] { return a.b.ext; }, 3000);
    a.run(10);
    a.lift = 0;
    a.until_ms([&] { return !a.b.ext; }, 3000);
    a.run(5);
    int n = batt_log_n(&a.b);
    CHECKF(n == n0 + 2, "%d changes logged for a plug and a pull", n - n0);
    const batt_ev_t *in = batt_log_get(&a.b, n - 2), *out = batt_log_get(&a.b, n - 1);
    CHECK(in && in->state == BATT_CHARGING && in->why == BATT_EXT_FAST && in->hosts == 0);
    CHECKF(in && in->step >= 50 && in->step <= 90 && in->took > 0 && in->took <= 1000, "in: %+d mV in %u ms", in ? in->step : 0,
           in ? in->took : 0);
    CHECK(out && out->state == BATT_DISCHARGING && out->why == BATT_EXT_NONE);
    CHECKF(out && out->step <= -50 && out->step >= -90 && out->took > 0 && out->took <= 1000, "out: %+d mV in %u ms",
           out ? out->step : 0, out ? out->took : 0);
    CHECK(in && out && out->ms > in->ms);
    // a computer: its host in the log
    a.host_s3 = true;
    a.tick(1);
    n = batt_log_n(&a.b);
    CHECK(batt_log_get(&a.b, n - 1)->hosts == 1 && batt_log_get(&a.b, n - 1)->why == BATT_EXT_HOST_S3);
    // kept to the last BATT_LOG_N, oldest first
    for (int i = 0; i < 20; ++i) {
        a.host_s3 = !a.host_s3;
        a.tick(4);
    }
    CHECK(batt_log_n(&a.b) == BATT_LOG_N);
    bool order = true;
    for (int i = 1; i < BATT_LOG_N; ++i)
        if (batt_log_get(&a.b, i)->ms < batt_log_get(&a.b, i - 1)->ms) order = false;
    CHECK(order && !batt_log_get(&a.b, BATT_LOG_N));
}


// ------------------------------------------------------------------ the level shown
// The cell's own charge: its resting voltage on the curve.
// The LiPo curve's points (batt_lipo_pct's).
static const double k_lipo[][2] = { { 4170, 100 }, { 4110, 90 }, { 4030, 80 }, { 3955, 70 }, { 3880, 60 }, { 3835, 50 },
                                    { 3800, 40 },  { 3770, 30 }, { 3735, 20 }, { 3690, 10 }, { 3620, 5 },  { 3350, 0 } };

// The cell's resting voltage at a charge, and 6 mV a % over 100 (a cell just off its charger, relaxing).
static double ocv_of(double pct)
{
    if (pct >= 100) return 4170 + (pct - 100) * 6;
    for (size_t i = 1; i < sizeof(k_lipo) / sizeof(k_lipo[0]); ++i)
        if (pct >= k_lipo[i][1])
            return k_lipo[i][0] + (pct - k_lipo[i][1]) * (k_lipo[i - 1][0] - k_lipo[i][0]) / (k_lipo[i - 1][1] - k_lipo[i][1]);
    return k_lipo[11][0];
}

// ... and back, over 100 as ocv_of goes there.
static double pct_of(double ocv)
{
    if (ocv >= 4170) return 100 + (ocv - 4170) / 6;
    for (size_t i = 1; i < sizeof(k_lipo) / sizeof(k_lipo[0]); ++i)
        if (ocv >= k_lipo[i][0])
            return k_lipo[i][1] + (ocv - k_lipo[i][0]) * (k_lipo[i - 1][1] - k_lipo[i][1]) / (k_lipo[i - 1][0] - k_lipo[i][0]);
    return 0;
}

// The cell's own charge, as the charge shown is: rounded, 100 at most.
static int cell_pct(const Board &a)
{
    double p = pct_of(a.ocv);
    return p >= 100 ? 100 : (int)lround(p);
}

// The chargers, 2 s of them: CC (the lift held, the cell rising per_min mV a minute) to their 4.2 V at
// the terminal, then CV (held there, the current and so the lift tapering, tau 15 minutes) until the
// current is 7.5 % of CC's: done (USB power still in, no lift).
struct Cccv {
    double cc_lift, per_min;
    bool cv = false, done = false;
    void step(Board &a)
    {
        if (done) return;
        if (!cv) {
            a.lift = cc_lift;
            a.ocv += per_min / 30.0;
            if (a.ocv + cc_lift >= 4200) {
                cv = true;
                a.lift = 4200 - a.ocv;
            }
            return;
        }
        a.lift *= exp(-2.0 / 900.0);
        a.ocv = 4200 - a.lift;
        if (a.lift < 0.075 * cc_lift) {
            done = true;
            a.lift = 0;
            a.power = true;
        }
    }
};

static void plug(Board &a, int port, bool in)
{
    if (port == 0) a.host_s3 = in;
    else {
        a.host_c5 = in;
        a.usb_share = in ? 0.6 : 0;                          // the C5's port: the S3 stays on the cell
    }
    if (!in) {
        a.lift = 0;
        a.power = false;
    }
}

static void hub_board(const char *name, double gain, int pass_range, int pass_sigma, int port, int late)
{
    // a Recon on the hub's Mac for days, the cell resting full (the chargers long finished: no
    // current, 4.178 V; on the C5's port the S3 runs from it, 0.5 mV a minute), its S3 reading `gain`
    // low, an old C5 image (its readings 2.2-2.7 V wide and low), the C5's first line before the
    // S3's first reading (`late` passes late): never "no cell", never the C5's reading; charging
    // from the S3's first; full within 35 minutes and 100 %, never falling on the way, holding there;
    // the top taken from it (a cell resting full). Pulled: 100 %, then the cell's own as it runs
    // down, never up; put back half way: steady the minute after, then up with the charge, never a
    // jump, and full again, its top now seen at the chargers'.
    Board a;
    a.s3_gain = gain;
    a.load = 30;                                             // a Recon's (a full cell pulled drops 20-45 mV)
    a.c5_soft = true;
    a.pass_range = pass_range;
    a.pass_sigma = pass_sigma;
    plug(a, port, true);
    a.ocv = 4178;
    a.power = true;
    a.s3 = false;
    for (int i = 0; i < late; ++i) a.step();
    a.s3 = true;
    int nocell = 0, c5 = 0, first = -1, falls = 0, last = -1, full_at = -1, i = 0;
    for (; i < 45 * 480; ++i) {                              // 45 minutes, every pass
        if (port && i % 16 == 0) a.ocv -= 0.5 / 30.0;
        a.step();
        if (a.b.state == BATT_NO_CELL) nocell++;
        if (a.b.src == BATT_SRC_C5) c5++;
        if (first < 0 && a.b.state == BATT_CHARGING) first = i;
        if (a.b.pct >= 0) {
            if (last >= 0 && a.b.pct < last) falls++;
            last = a.b.pct;
        }
        if (full_at < 0 && a.b.state == BATT_FULL) full_at = i;
    }
    CHECKF(nocell == 0 && c5 == 0, "%s: no cell %d passes, the c5's reading %d", name, nocell, c5);
    CHECKF(first >= 0 && first <= 24, "%s: charging %d passes after the s3's first", name, first);
    CHECKF(full_at >= 0 && full_at <= 35 * 480, "%s: full after %d s", name, full_at / 8);
    CHECKF(falls == 0, "%s: the charge fell %d times on USB", name, falls);
    CHECKF(a.b.state == BATT_FULL && a.b.pct == 100, "%s: %s %d %%", name, batt_state_name(a.b.state), a.b.pct);
    int top = (int)lround((4200 - 8 - (port ? 18 : 0)) * gain);   // the C5's port: the S3's 30 mV load, 0.6 of it on the cell
    CHECKF(abs(a.b.top3 - top) <= 12 && a.b.top_now && !(a.b.top_sure & 1), "%s: the top taken %d (%s), it reads %d there", name,
           a.b.top3, a.b.top_sure & 1 ? "seen" : "from rest", top);
    a.b.top_now = false;

    // pulled
    plug(a, port, false);
    int lo = 100, rises = 0, worst = 0;
    last = 100;
    for (i = 0; i < 30; ++i) {                               // the minute after
        a.run(1);
        if (a.b.pct < lo) lo = a.b.pct;
    }
    CHECKF(!a.b.ext && a.b.state == BATT_DISCHARGING && lo >= 98, "%s, pulled: %s, %d %% at least", name,
           batt_state_name(a.b.state), lo);
    last = a.b.pct;
    double p = pct_of(a.ocv);
    while (p > 53) {                                         // down to half, 0.4 % a minute (480 mA)
        p -= 0.4 / 30.0;
        a.ocv = ocv_of(p);
        a.run(1);
        int d = abs(a.b.pct - cell_pct(a));
        if (d > worst) worst = d;
        if (a.b.pct > last) rises++;
        last = a.b.pct;
    }
    // the C5's port: the S3's own loads stay on the cell there, so the level it learns there is low
    // by their share (0.6 of them here, 18 mV: a guess, not measured), about 5-6 % high in the middle
    int ok_pct = port ? 6 : 5;
    CHECKF(worst <= ok_pct && rises == 0, "%s, on the battery: %d %% off the cell's at worst, up %d times", name, worst, rises);
    printf("  %s: on the battery %d %% off the cell's at worst\n", name, worst);
    if (worst > g_level_worst) g_level_worst = worst;

    // put back half way
    int p0 = a.b.pct;
    plug(a, port, true);
    Cccv c{ 90, 2.5 };
    lo = 100;
    int hi = 0;
    for (i = 0; i < 30; ++i) {                               // the minute after
        c.step(a);
        a.run(1);
        if (a.b.pct < lo) lo = a.b.pct;
        if (a.b.pct > hi) hi = a.b.pct;
    }
    CHECKF(a.b.state == BATT_CHARGING && lo >= p0 - 2 && hi <= p0 + 2, "%s, put back at %d %%: %d-%d %% the minute after", name, p0,
           lo, hi);
    falls = 0;
    int jumps = 0, cv_at = -1, m = 0;
    full_at = -1;
    worst = 0;
    last = a.b.pct;
    for (m = 0; m < 300 && full_at < 0; ++m) {
        for (int k = 0; k < 30; ++k) {
            c.step(a);
            a.run(1);
            if (a.b.pct < last) falls++;
            if (a.b.pct > last + 1) jumps++;
            if (!c.cv) {
                int d = abs(a.b.pct - cell_pct(a));
                if (d > worst) worst = d;
            }
            last = a.b.pct;
        }
        if (cv_at < 0 && c.cv) cv_at = m;
        if (a.b.state == BATT_FULL) full_at = m;
    }
    CHECKF(falls == 0 && jumps == 0, "%s, charging: fell %d times, jumped %d", name, falls, jumps);
    CHECKF(worst <= ok_pct, "%s, charging: %d %% off the cell's at worst", name, worst);
    if (worst > g_charge_worst) g_charge_worst = worst;
    CHECKF(cv_at >= 0 && full_at >= 0 && full_at - cv_at <= 35, "%s, charging: at the top at %d minutes, full at %d", name, cv_at,
           full_at);
    if (full_at - cv_at > g_full_after) g_full_after = full_at - cv_at;
    CHECKF(a.b.pct == 100, "%s: full at %d %%", name, a.b.pct);
    CHECKF((a.b.top_sure & 1) && abs(a.b.top3 - top) <= 6, "%s: the top now %d (%s), it reads %d there", name, a.b.top3,
           a.b.top_sure & 1 ? "seen" : "from rest", top);
}

static void charge_on_either_port()
{
    // a charge from low, the top known, on either USB-C (the C5's: the S3 and its loads still on the
    // cell): the charge within 5 % of the cell's own all through CC, steady the minute after the
    // plug, never falling, never a jump
    for (int port : { 0, 1 })
    for (double gain : { 1.0, 0.975 })
    for (int from : { 3700, 3850 }) {
        Board a;
        a.s3_gain = gain;
        a.load = 30;
        batt_set_top(&a.b, (int)lround(4192 * gain), 0, 1);
        a.ocv = from;
        a.run(30);
        int p0 = a.b.pct;
        plug(a, port, true);
        Cccv c{ 90, 3.0 };
        int worst = 0, falls = 0, jumps = 0, last = a.b.pct, lo = 100, hi = 0;
        for (int i = 0; !c.cv && i < 300 * 30; ++i) {
            c.step(a);
            a.run(1);
            if (i < 30) {
                lo = std::min(lo, a.b.pct);
                hi = std::max(hi, a.b.pct);
            }
            if (a.b.pct < last) falls++;
            if (a.b.pct > last + 1) jumps++;
            last = a.b.pct;
            worst = std::max(worst, abs(a.b.pct - cell_pct(a)));
        }
        CHECKF(lo >= p0 - 2 && hi <= p0 + 2, "port %d, gain %.3f, from %d: %d %%, then %d-%d %% the minute after", port, gain, from, p0, lo, hi);
        CHECKF(worst <= 5 && falls == 0 && jumps == 0, "port %d, gain %.3f, from %d: %d %% off the cell's at worst, fell %d, jumped %d",
               port, gain, from, worst, falls, jumps);
        if (worst > g_charge_worst) g_charge_worst = worst;
    }
}

static void weak_port_no_top()
{
    // a weak port near the top, the charge going in too slowly for the top's rule to see (0.3 and
    // 0.45 mV a minute, a cell 90 % full): it may say full, but that level is never taken for the
    // chargers' 4.2 V (it is not); the top a real full gives later is
    for (double rate : { 0.3, 0.45 }) {
        Board a;
        a.load = 30;
        a.ocv = 4060;
        a.run(10);
        plug(a, 0, true);
        a.lift = 12;
        for (int m = 0; m < 90; ++m)
            for (int k = 0; k < 30; ++k) {
                a.ocv += rate / 30.0;
                a.run(1);
            }
        CHECKF(a.b.top3 == 0 && !a.b.top_now, "%.2f mV a minute: the top taken %d at %.0f mV (%s)", rate, a.b.top3, a.ocv,
               batt_state_name(a.b.state));
    }
}

static void full_through_loads()
{
    // charged on the C5's port (the S3 on the cell: its loads step the reading at the top, 12 mV
    // here), a load coming or going every 10 minutes and told of (the screen, the phone): full within
    // 35 minutes of the top all the same, never before it, the charge never falling. One every 3
    // minutes (busy) for its first 2 hours: too little between them to tell the top from a slow
    // charge, so full once they stop, within 35 minutes
    for (int every : { 10, 3 })
    for (double gain : { 1.0, 0.975 }) {
        Board a;
        a.s3_gain = gain;
        a.ocv = 3900;
        a.run(10);
        plug(a, 1, true);
        Cccv c{ 90, 3.0 };
        int cv_at = -1, full_at = -1, early = 0, falls = 0, last = a.b.pct;
        for (int m = 0; m < 300 && full_at < 0; ++m) {
            if (m % every == 0 && (every >= 10 || m < 120)) {
                a.load = (m / every) % 2 ? 35 : 15;
                batt_quiet(&a.b, a.t);
            }
            for (int k = 0; k < 30; ++k) {
                c.step(a);
                a.run(1);
                if (a.b.pct < last) falls++;
                last = a.b.pct;
                if (!c.cv && a.b.full_since) early++;
            }
            if (cv_at < 0 && c.cv) cv_at = m;
            if (a.b.state == BATT_FULL) full_at = m;
        }
        CHECKF(early == 0, "gain %.3f, a load every %d minutes: at the top %d readings before it", gain, every, early);
        CHECKF(falls == 0, "gain %.3f, a load every %d minutes: the charge fell %d times", gain, every, falls);
        CHECKF(cv_at >= 0 && full_at >= 0 && full_at - (every >= 10 || cv_at > 120 ? cv_at : 120) <= 35,
               "gain %.3f, a load every %d minutes: at the top at %d minutes, full at %d", gain, every, cv_at, full_at);
    }
}

static void slow_charge_not_full()
{
    // a port that barely keeps up near the top (the cell rising 1.2 mV a minute: 0.1 C): never at
    // the top while it rises, the charge never falling; then held there: full
    for (double gain : { 1.0, 0.975 }) {
        Board a;
        a.s3_gain = gain;
        a.ocv = 3990;
        a.run(10);
        a.host_s3 = true;
        a.lift = 20;
        int early = 0, falls = 0, last = a.b.pct;
        while (a.ocv < 4180) {
            a.ocv += 1.2 / 30.0;
            a.run(1);
            if (a.b.full_since) early++;
            if (a.b.pct < last) falls++;
            last = a.b.pct;
        }
        CHECKF(early == 0 && falls == 0, "gain %.3f, a slow charge: at the top %d readings early, the charge fell %d times", gain, early,
               falls);
        a.ocv = 4180;
        int s = a.until([&] { return a.b.state == BATT_FULL; }, 3600);
        CHECKF(s >= 0 && s <= 35 * 60, "gain %.3f, a slow charge held at the top: full after %d s", gain, s);
    }
}

static void sits_full()
{
    // full, then the cell sits on USB: relaxing 25 mV (the display's port), or run down by the S3
    // 1 mV a minute to 4.05 V and charged back (the C5's port): full and 100 % all the while
    for (int port : { 0, 1 }) {
        Board a;
        a.ocv = 4000;
        a.run(10);
        plug(a, port, true);
        Cccv c{ 90, 3.0 };
        for (int m = 0; m < 300 && !c.done; ++m)
            for (int k = 0; k < 30; ++k) {
                c.step(a);
                a.run(1);
            }
        a.run(30 * 10);
        CHECKF(a.b.state == BATT_FULL && a.b.pct == 100, "port %d: %s %d %% after the charge", port, batt_state_name(a.b.state),
               a.b.pct);
        int lost = 0;
        if (port == 0) {
            for (int i = 0; i < 60 * 30; ++i) {
                a.ocv -= (a.ocv - 4172) * 0.002;
                a.run(1);
                if (a.b.state != BATT_FULL || a.b.pct != 100) lost++;
            }
        } else {
            while (a.ocv > 4050) {
                a.ocv -= 1.0 / 30.0;
                a.run(1);
                if (a.b.state != BATT_FULL || a.b.pct != 100) lost++;
            }
            Cccv r{ 60, 3.0 };
            a.power = false;
            for (int i = 0; i < 60 * 30; ++i) {
                r.step(a);
                a.run(1);
                if (a.b.state != BATT_FULL || a.b.pct != 100) lost++;
            }
        }
        CHECKF(lost == 0, "port %d, sitting full: not full or under 100 %% for %d readings", port, lost);
    }
}

static void level_follows_the_cell()
{
    // a full charge teaches the top; then a whole run down at 0.4 % a minute (480 mA from the 2000
    // mAh cell: the Recon draws under 600): the charge within 5 % of the cell's own all the way,
    // never rising, whatever the reading's gain; one put back on its charger at once is steady and
    // its top known (full again with it)
    for (double gain : { 1.0, 0.975, 1.02 }) {
        Board a;
        a.s3_gain = gain;
        a.load = 30;
        a.ocv = 4000;
        a.run(10);
        plug(a, 0, true);
        Cccv c{ 90, 3.0 };
        for (int m = 0; m < 300 && !c.done; ++m)
            for (int k = 0; k < 30; ++k) {
                c.step(a);
                a.run(1);
            }
        a.run(30 * 10);
        int top = (int)lround(4192 * gain);
        CHECKF(a.b.state == BATT_FULL && abs(a.b.top3 - top) <= 6 && (a.b.top_sure & 1), "gain %.3f: %s, the top learned %d (it reads %d there)",
               gain, batt_state_name(a.b.state), a.b.top3, top);
        plug(a, 0, false);
        a.run(30);
        int worst = 0, at = 0, rises = 0, last = a.b.pct;
        double p = pct_of(a.ocv);
        while (p > 2) {
            p -= 0.4 / 30.0;
            a.ocv = ocv_of(p);
            a.run(1);
            int d = abs(a.b.pct - cell_pct(a));
            if (d > worst) {
                worst = d;
                at = (int)a.ocv;
            }
            if (a.b.pct > last) rises++;
            last = a.b.pct;
        }
        CHECKF(worst <= 5 && rises == 0, "gain %.3f: %d %% off the cell's at worst (at %d mV), up %d times", gain, worst, at, rises);
        if (worst > g_level_worst) g_level_worst = worst;
    }
    // the top kept (the caller's, after a restart): the charge right from the first reading
    Board k;
    k.s3_gain = 0.975;
    k.load = 30;
    batt_set_top(&k.b, (int)lround(4192 * 0.975), 0, 1);
    k.ocv = 3850;
    k.run(5);
    CHECKF(abs(k.b.pct - cell_pct(k)) <= 4, "the top kept: %d %% shown, the cell's %d %%", k.b.pct, cell_pct(k));
    batt_set_top(&k.b, 3000, 5000, 3);                       // out of range: none
    CHECK(k.b.top3 == 0 && k.b.top5 == 0 && k.b.top_sure == 0);
}

// ------------------------------------------------------------------ round 4: EC2BD0 off its charger
static int g_hold_s = -1, g_fall60 = 0, g_told_worst = 0, g_switch_worst = 0, g_unplug_worst = 0;

// EC2BD0 on the hub's bench: its S3 reads 4097 at the chargers' 4.2 V, its C5 4170 (70 mV apart);
// on the battery its loads take 75 mV off the cell, and on the display's port 15 of them stay on it
// (the C5's, which runs from the cell there).
static void ec2bd0(Board &a)
{
    a.s3_gain = 4097.0 / 4192.0;                             // (4200 less the S3's 8 under the C5's pad) reads 4097
    a.c5_gain = 4170.0 / 4200.0;
    a.load = 75;
    a.pass_range = 40;
    a.pass_sigma = 8;
}

// On the display's port (the Mac's), charged from ocv to full, then left there `rest` minutes.
static void charge_full(Board &a, double ocv, int rest)
{
    a.ocv = ocv;
    a.run(30);
    plug(a, 0, true);
    a.usb_share = 0.2;
    Cccv c{ 90, 1.5 };
    for (int m = 0; m < 400 && a.b.state != BATT_FULL; ++m)
        for (int k = 0; k < 30; ++k) {
            c.step(a);
            a.run(1);
        }
    for (int m = 0; m < rest; ++m)
        for (int k = 0; k < 30; ++k) {
            c.step(a);
            a.run(1);
        }
}

// The charge's worst fall over any 60 s (30 readings) so far: ring of the charge shown.
struct Fall60 {
    int v[30] = {}, n = 0, worst = 0;
    void put(int pct)
    {
        if (n >= 30 && v[n % 30] - pct > worst) worst = v[n % 30] - pct;
        v[n % 30] = pct;
        n++;
    }
};

static void unplug_at_full()
{
    // The hub's replay: EC2BD0 full on the Mac's USB, pulled. 100 % through the first 2 minutes
    // (it went 100 to 96 in them), and until the cell's own says less; then never more than 1 % in
    // 60 s, never up, within 4 % of the cell's own down to half at 0.3 % a minute (360 mA); the
    // loads' share learned at that pull, for both chips. Put back at 85 %: never down, never more
    // than 1 % up in 60 s, full again. A second pull: the share kept, 100 % again.
    Board a;
    ec2bd0(a);
    charge_full(a, 3900, 30);
    CHECKF(a.b.state == BATT_FULL && a.b.pct == 100, "EC2BD0 on the Mac: %s %d %%", batt_state_name(a.b.state), a.b.pct);
    for (int pull = 0; pull < 2; ++pull) {
        plug(a, 0, false);
        double p = pct_of(a.ocv);
        int lo2 = 100, held = -1, own = -1, worst = 0, rises = 0, last = a.b.pct;
        Fall60 f;
        for (int r = 0; p > (pull ? 85 : 50); ++r) {
            p -= 0.3 / 30.0;
            a.ocv = ocv_of(p);
            a.run(1);
            if (r < 60 && a.b.pct < lo2) lo2 = a.b.pct;
            if (held < 0 && a.b.pct < 100) held = r * 2;
            if (own < 0 && p < 99.5) own = r * 2;
            if (r >= 60) worst = std::max(worst, abs(a.b.pct - cell_pct(a)));
            if (a.b.pct > last) rises++;
            last = a.b.pct;
            f.put(a.b.pct);
        }
        CHECKF(lo2 == 100, "pull %d: %d %% at least in the 2 minutes after (100 %% wanted)", pull + 1, lo2);
        // (to the cell's own within 1 %: 200 s at this drain, 6 mV at the top; a load's share learned
        // from a pull or two is that close)
        CHECKF(held >= own - 200 && held <= own + 200, "pull %d: 100 %% held %d s, the cell's own under 99.5 %% at %d s", pull + 1, held,
               own);
        CHECKF(f.worst <= 1 && rises == 0, "pull %d: fell %d %% in 60 s at worst, up %d times", pull + 1, f.worst, rises);
        CHECKF(worst <= 4, "pull %d: %d %% off the cell's at worst on the battery", pull + 1, worst);
        CHECKF(a.b.load3 >= 50 && a.b.load3 <= 75 && a.b.load5 >= 50 && a.b.load5 <= 75,
               "pull %d: the loads' share learned s3 %d mV, c5 %d (60 the step, 75 in all)", pull + 1, a.b.load3, a.b.load5);
        printf("  EC2BD0 pulled at full (%d): 100 %% for %d s (the cell's own %d s), %d %% at most in 60 s, %d %% off the cell's; "
               "loads s3 %d c5 %d mV\n", pull + 1, held, own, f.worst, worst, a.b.load3, a.b.load5);
        g_hold_s = g_hold_s < 0 || held < g_hold_s ? held : g_hold_s;
        g_fall60 = std::max(g_fall60, f.worst);
        g_unplug_worst = std::max(g_unplug_worst, worst);
        if (pull) break;
        // put back at the 50 % it ran down to ... no: at 85 % (a second run), charged to full again
        while (pct_of(a.ocv) < 85) a.ocv = ocv_of(85);
        a.run(30);
        int p0 = a.b.pct, falls = 0, up60 = 0;
        plug(a, 0, true);
        a.usb_share = 0.2;
        Cccv c{ 90, 1.5 };
        int v[30] = {}, n = 0;
        last = a.b.pct;
        for (int m = 0; m < 400 && a.b.state != BATT_FULL; ++m)
            for (int k = 0; k < 30; ++k) {
                c.step(a);
                a.run(1);
                if (a.b.pct < last) falls++;
                if (n >= 30) up60 = std::max(up60, a.b.pct - v[n % 30]);
                v[n++ % 30] = a.b.pct;
                last = a.b.pct;
            }
        CHECKF(falls == 0 && up60 <= 1 && a.b.state == BATT_FULL && a.b.pct == 100,
               "put back at %d %%: fell %d times, up %d %% in 60 s at most, %s %d %%", p0, falls, up60, batt_state_name(a.b.state), a.b.pct);
        for (int m = 0; m < 30; ++m)
            for (int k = 0; k < 30; ++k) {
                c.step(a);
                a.run(1);
            }
    }
}

static void told_loads_hold_the_charge()
{
    // On the battery, EC2BD0 telling of its loads (batt_loads) as they come and go: the FPV picture
    // (40 mV more off the cell; the C5 switching images, 7 s held, at each end), the screen off
    // (12 mV less), SDR (25 more, the C5 switching too), each for minutes, the cell running down at
    // 0.3 % a minute: the charge moves with the cell's own only (1 % at most besides, across each),
    // never up, within 3 % of it.
    Board a;
    ec2bd0(a);
    charge_full(a, 3900, 30);
    plug(a, 0, false);
    double p = pct_of(a.ocv);
    for (int r = 0; r < 300; ++r) {                          // 10 minutes off the charger first
        p -= 0.3 / 30.0;
        a.ocv = ocv_of(p);
        a.run(1);
    }
    struct Ev {
        int at_s;
        uint8_t mask;
        double load;
        bool hold;
        const char *what;
    } ev[] = { { 60, 1, 115, true, "the FPV picture" },  { 660, 0, 75, true, "the FPV picture gone" }, { 960, 16, 63, false, "the screen off" },
               { 2160, 0, 75, false, "the screen on" }, { 2460, 4, 100, true, "SDR" },               { 2760, 0, 75, true, "SDR gone" } };
    int worst = 0, rises = 0, last = a.b.pct, e = 0, edge_worst = 0, pre_pct = 0, pre_cell = 0, after = -1;
    const char *edge_what = "";
    for (int s2 = 0; s2 < 3300; s2 += 2) {
        if (e < 6 && s2 == ev[e].at_s) {
            pre_pct = a.b.pct;
            pre_cell = cell_pct(a);
            after = s2 + 90;
            if (ev[e].hold) {                                // the C5 restarting into another image
                a.hold = true;
                a.c5 = false;
                a.mask = ev[e].mask;
                a.run(2);
                a.load = ev[e].load;
                a.run(2);
                a.hold = false;
                a.c5 = true;
            } else {
                a.mask = ev[e].mask;
                a.load = ev[e].load;
            }
            edge_what = ev[e].what;
            e++;
        }
        p -= 0.3 / 30.0;
        a.ocv = ocv_of(p);
        a.run(1);
        worst = std::max(worst, abs(a.b.pct - cell_pct(a)));
        if (a.b.pct > last) rises++;
        last = a.b.pct;
        if (s2 == after) {
            int moved = abs((pre_pct - a.b.pct) - (pre_cell - cell_pct(a)));
            CHECKF(moved <= 1, "%s: the charge %d to %d %%, the cell's own %d to %d %%", edge_what, pre_pct, a.b.pct, pre_cell, cell_pct(a));
            edge_worst = std::max(edge_worst, moved);
        }
    }
    CHECKF(worst <= 3 && rises == 0, "told loads: %d %% off the cell's at worst, up %d times", worst, rises);
    printf("  told loads on the battery: %d %% moved across one at most, %d %% off the cell's\n", edge_worst, worst);
    g_told_worst = std::max(g_told_worst, edge_worst);

    // The FPV picture opened 4 s after a pull at full (the readings still the USB's: no step of it
    // taken then, the pull's own counted twice; the loads' share not learned at this pull, the one
    // learned before kept), for 5 minutes; then the stream to the phone coming and going every 3 s
    // for 5 minutes (the charge not held all that while): within 4 % of the cell's own
    // throughout, never up.
    Board c;
    ec2bd0(c);
    batt_set_load(&c.b, 60, 60);                             // learned at an earlier pull (its step: 60 of the 75)
    charge_full(c, 3900, 30);
    plug(c, 0, false);
    c.run(2);
    c.mask = 1;
    c.load = 115;
    double q = pct_of(c.ocv);
    int w2 = 0, up2 = 0, last2 = c.b.pct;
    for (int r = 0; r < 600; ++r) {
        if (r == 150) {                                      // the picture closed
            c.mask = 0;
            c.load = 75;
        }
        if (r >= 300) {                                      // the stream on and off, 3 s each
            bool on = ((r - 300) / 3) % 2 == 0;
            c.mask = on ? 2 : 0;
            c.load = on ? 90 : 75;
        }
        q -= 0.3 / 30.0;
        c.ocv = ocv_of(q);
        c.run(1);
        if (r > 30) w2 = std::max(w2, abs(c.b.pct - cell_pct(c)));
        if (c.b.pct > last2) up2++;
        last2 = c.b.pct;
    }
    CHECKF(w2 <= 4 && up2 == 0, "FPV 4 s after a pull, a stream coming and going: %d %% off the cell's at worst, up %d times", w2, up2);
    printf("  told loads at a pull, and coming and going: %d %% off the cell's at worst\n", w2);
}

static void told_at_the_pull()
{
    // Pulled at full with a told load on (no share learned at it): the step taken from the level
    // just before less the loads' share, so 100 % holds; and once none is told of again, what the
    // steps leave over is the share's error, learned then. The screen put out on the charger, a
    // board whose share is not learned yet (EC2BD0: 60 mV, not 30): pulled, the screen on 5 minutes
    // later; and the FPV picture on as it is pulled (the share learned), closed 5 minutes later.
    // Each: 100 % the 2 minutes after, within 1 % of the cell's own (2 learning the share from two
    // steps taken one after the other, each a few mV off with EC2BD0's rough passes), never up,
    // never 2 % in 60 s; the share learned near 60 at the end (with the FPV picture on at the pull
    // not learned there: its share on the cell on USB is in the level before; kept at 60).
    for (int k = 0; k < 2; ++k) {
        Board a;
        ec2bd0(a);
        if (k) batt_set_load(&a.b, 60, 60);
        charge_full(a, 3900, 30);
        a.mask = k ? 1 : 16;                                 // the screen out / the FPV picture
        a.load = k ? 115 : 63;
        for (int m = 0; m < 2; ++m) a.run(30);              // a minute more on the charger so
        plug(a, 0, false);
        double p = pct_of(a.ocv);
        int lo2 = 100, worst = 0, rises = 0, last = a.b.pct;
        Fall60 f;
        for (int r = 0; r < 1200; ++r) {                     // 40 minutes
            if (r == 150) {                                  // 5 minutes in: none told of
                a.mask = 0;
                a.load = 75;
            }
            p -= 0.3 / 30.0;
            a.ocv = ocv_of(p);
            a.run(1);
            if (r < 60) lo2 = std::min(lo2, a.b.pct);
            if (r >= 30) worst = std::max(worst, abs(a.b.pct - cell_pct(a)));
            if (a.b.pct > last) rises++;
            last = a.b.pct;
            f.put(a.b.pct);
        }
        const char *what = k ? "the FPV picture on at the pull" : "the screen out at the pull, no share learned";
        CHECKF(lo2 == 100 && worst <= (k ? 1 : 2) && rises == 0 && f.worst <= 1, "%s: %d %% at least the 2 minutes after, %d %% off the cell's, up %d times, "
               "%d %% in 60 s", what, lo2, worst, rises, f.worst);
        CHECKF(k ? a.b.load3 == 60 : a.b.load3 >= 50 && a.b.load3 <= 70, "%s: the share %s %d mV (60)", what, k ? "kept" : "learned",
               a.b.load3);
        printf("  %s: %d %% off the cell's at worst; the share %d mV after\n", what, worst, a.b.load3);
        g_told_worst = std::max(g_told_worst, worst);
    }
}

static void adc_offset_70()
{
    // EC2BD0's two ADCs 70 mV apart at 4.2 V: both tops learned at one full (the C5's from the
    // S3's, their readings eased side by side), both loads' shares at one pull; on the battery the
    // S3's readings stopping, the C5's taken: the charge moves 2 % at most, and again as the S3's
    // come back.
    Board a;
    ec2bd0(a);
    charge_full(a, 3900, 30);
    // (the chargers' 4.2 V less the C5's 15 mV still on the cell on the display's port; the S3's
    // node 8 under the C5's pad)
    int t3 = (int)lround((4200 - 15 - 8) * a.s3_gain), t5 = (int)lround((4200 - 15) * a.c5_gain);
    CHECKF(abs(a.b.top3 - t3) <= 8 && abs(a.b.top5 - t5) <= 10, "the tops: s3 %d (reads %d there), c5 %d (reads %d)", a.b.top3, t3,
           a.b.top5, t5);
    plug(a, 0, false);
    double p = pct_of(a.ocv);
    for (int r = 0; r < 600; ++r) {                          // 20 minutes off the charger
        p -= 0.3 / 30.0;
        a.ocv = ocv_of(p);
        a.run(1);
    }
    int jump = 0;
    for (int way = 0; way < 2; ++way) {
        int before = a.b.pct, cell0 = cell_pct(a);
        a.s3 = way == 1;                                     // the S3's readings stop, then come back
        int lo = 100, hi = 0, src = -1;
        for (int r = 0; r < 60; ++r) {
            p -= 0.3 / 30.0;
            a.ocv = ocv_of(p);
            a.run(1);
            lo = std::min(lo, a.b.pct);
            hi = std::max(hi, a.b.pct);
            if (r == 59) src = a.b.src;
        }
        int moved = std::max(abs(before - lo), abs(hi - before)) - abs(cell0 - cell_pct(a));
        CHECKF(src == (way ? BATT_SRC_S3 : BATT_SRC_C5) && moved <= 2, "the %s's readings %s: using %s, the charge %d, then %d-%d %%",
               "s3", way ? "back" : "stopped", batt_src_name(src), before, lo, hi);
        jump = std::max(jump, moved);
    }
    printf("  70 mV between the chips' ADCs: tops s3 %d c5 %d, loads s3 %d c5 %d; a change of source moved the charge %d %%\n",
           a.b.top3, a.b.top5, a.b.load3, a.b.load5, jump);
    g_switch_worst = std::max(g_switch_worst, jump);
}

// The chargers as on EC2BD0 (round 5): CC, the node cc_lift over the cell, the cell rising per_min mV
// a minute (U2's 500 mA and the XIAOs' into 2000 mAh: 3), to their 4.2 V; then CV, the current and
// so the lift tapering (tau_s) until it is term of CC's (U2's 7.5 %): done, USB power still in.
// s3_cv(s): the S3's node against the C5's pad s seconds into CV, mV (the chargers handing the cell
// over to one another), its own again when they finish.
struct Chargers {
    double cc_lift = 90, per_min = 3.0, tau_s = 1650, term = 0.075;
    double (*s3_cv)(double) = nullptr;
    bool cv = false, done = false;
    int t = 0, t_cv = -1, t_done = -1;
    void step(Board &a)
    {
        t += 2;
        if (done) return;
        if (!cv) {
            a.lift = cc_lift;
            a.ocv += per_min / 30.0;
            if (a.ocv + cc_lift >= 4200) {
                cv = true;
                t_cv = t;
                a.lift = 4200 - a.ocv;
            }
            return;
        }
        a.lift *= exp(-2.0 / tau_s);
        a.ocv = 4200 - a.lift;
        if (s3_cv) a.s3_gap = -8 + s3_cv(t - t_cv);
        if (a.lift < term * cc_lift) {
            done = true;
            t_done = t;
            a.lift = 0;
            a.power = true;
            a.s3_gap = -8;
        }
    }
};

static double s3_settles(double s) { return s < 60 ? -3.5 * s / 60.0 : -3.5; }   // 3.5 mV down in the first minute
static double s3_drifts(double s) { return s < 1500 ? 0.8 * s / 60.0 : 20; }      // 0.8 mV a minute for 25 minutes
static double s3_climbs(double s) { return s < 600 ? 1.5 * s / 60.0 : 15; }       // 1.5 mV a minute for 10 minutes

static int g_r5_after_lo = -1, g_r5_after_hi = 0, g_r5_sit = 0, g_r5_worst = 0, g_r5_hold = -1, g_r5_own = 0, g_r5_done = 0;
static char g_r5_trace[320];

struct From60 {
    const char *name;
    int port;                   // 0 the display's (the Mac), 1 the C5's (the Mac), 2 a wall charger
    double (*s3_cv)(double);    // the S3's node at the top (Chargers)
    bool booted;                // started on USB at 60 % (no plug seen)
    uint8_t flick;              // a told load coming and going, 2-20 s at a time, until the chargers finish
    double flick_mv;            // ... its own mV off the cell on the battery
    int top_off;                // the top learned this much high
    int ok;                     // % off the cell's own at most while it charges (-1 unchecked)
    int early, late;            // s the 100 % may end before / after the cell's own does, pulled (-1 unchecked)
    double cc_lift, per_min;
};

static void from_60(const From60 &k, bool trace)
{
    Board a;
    ec2bd0(a);
    int t3 = (int)lround((4200 - 15 - 8) * a.s3_gain);
    batt_set_top(&a.b, t3 + k.top_off, (int)lround((4200 - 15) * a.c5_gain), 3);
    batt_set_load(&a.b, 60, 60);
    a.ocv = ocv_of(60);
    Chargers c;
    c.cc_lift = k.cc_lift;
    c.per_min = k.per_min;
    c.s3_cv = k.s3_cv;
    if (k.booted) {
        a.host_s3 = k.port == 0;
        a.host_c5 = k.port == 1;
        a.lift = c.cc_lift;
    } else {
        a.run(150);                                          // 5 minutes on the battery first (a start settled)
        if (k.port < 2) plug(a, k.port, true);
    }
    a.usb_share = k.port == 1 ? 0.6 : 0.2;
    int last = -1, falls = 0, sit = 0, sit98 = 0, sit_pct = -1, sit_from = 0, up60 = 0, v[30] = {}, n = 0, to100 = -1, full = -1, worst = 0,
        next = 0;
    bool on = false;
    size_t tl = 0;
    for (int s = 0; s < 4 * 3600; s += 2) {
        c.step(a);
        if (k.flick) {
            if (s >= next) {
                on = !on;
                next = s + 2 + 2 * (int)(hash32((uint32_t)s * 7u + 3u) % 10u);
            }
            bool o = on && !c.done;
            a.mask = o ? k.flick : 0;
            a.load = 75 + (o ? k.flick_mv : 0);
        }
        a.run(1);
        int p = a.b.pct;
        if (last >= 0 && p < last) falls++;
        if (n >= 30) up60 = std::max(up60, p - v[n % 30]);
        v[n++ % 30] = p;
        if (p != sit_pct) {
            sit_pct = p;
            sit_from = s;
        } else if (p >= 85 && p <= 99) {
            sit = std::max(sit, s - sit_from);
            if (p < 99) sit98 = std::max(sit98, s - sit_from);
        }
        last = p;
        if (trace && s % 600 == 0 && tl < sizeof g_r5_trace - 16)
            tl += snprintf(g_r5_trace + tl, sizeof g_r5_trace - tl, " %d:%d", s / 60, p);
        if (to100 < 0 && p >= 100) to100 = s;
        if (full < 0 && a.b.state == BATT_FULL) full = s;
        if (!c.done) worst = std::max(worst, abs(p - cell_pct(a)));
        if (c.done && s >= c.t_done + 1200) break;
    }
    if (!c.done) {
        // (a weak port: no CV, or no end of it, in 4 hours; not full before its CV, 99 % at most till then:
        // the sit under it)
        CHECKF(to100 < 0 || (c.t_cv >= 0 && to100 >= c.t_cv), "from 60 %%, %s: 100 %% at %d min, its CV at %d min", k.name, to100 / 60,
               c.t_cv / 60);
        CHECKF(falls == 0 && up60 <= 1 && sit98 <= 600 && worst <= k.ok, "from 60 %%, %s: down %d times, %d %% up in 60 s at most, %d s at one %% (85-98), %d %% off",
               k.name, falls, up60, sit98, worst);
        printf("  from 60 %%, %s: %d %% after 4 hours (the cell's own %d %%), never full; %d s at most at one %% (85-98), %d %% off the cell's\n",
               k.name, a.b.pct, cell_pct(a), sit98, worst);
        return;
    }
    CHECKF(to100 >= 0 && full >= 0 && to100 <= c.t_done && full <= c.t_done && to100 - c.t_cv <= 40 * 60,
           "from 60 %%, %s: 100 %% at %d min, full at %d, the chargers' CV at %d, done at %d", k.name, to100 / 60, full / 60, c.t_cv / 60,
           c.t_done / 60);
    CHECKF(falls == 0 && up60 <= 1 && sit <= 600, "from 60 %%, %s: down %d times, %d %% up in 60 s at most, %d s at one %% (85-99)", k.name,
           falls, up60, sit);
    if (k.ok >= 0) CHECKF(worst <= k.ok, "from 60 %%, %s: %d %% off the cell's own while it charged (%d at most)", k.name, worst, k.ok);
    if (k.top_off)                                           // full all the same: the top half way back to the chargers'
        CHECKF(a.b.top3 <= t3 + k.top_off / 2 + 6, "from 60 %%, %s: the top now %d (%d learned, %d right)", k.name, a.b.top3, t3 + k.top_off, t3);
    // pulled 20 minutes after the chargers finish, the cell running down at 0.3 % a minute
    if (k.port < 2) plug(a, k.port, false);
    else {
        a.lift = 0;
        a.power = false;
    }
    double q = pct_of(a.ocv);
    int held = -1, own = -1, lo2 = 100, rises = 0, off = 0;
    Fall60 f;
    last = a.b.pct;
    for (int r = 0; r < 1800; ++r) {
        q -= 0.3 / 30.0;
        a.ocv = ocv_of(q);
        a.run(1);
        int p = a.b.pct;
        if (r < 60) lo2 = std::min(lo2, p);
        if (held < 0 && p < 100) held = r * 2;
        if (own < 0 && q < 99.5) own = r * 2;
        if (r >= 60) off = std::max(off, abs(p - cell_pct(a)));
        if (p > last) rises++;
        last = p;
        f.put(p);
    }
    CHECKF(f.worst <= 1 && rises == 0, "from 60 %%, %s, pulled: %d %% in 60 s at most, up %d times", k.name, f.worst, rises);
    if (k.early >= 0)
        CHECKF(lo2 == 100 && held >= own - k.early && (k.late < 0 || held <= own + k.late) && off <= 2,
               "from 60 %%, %s, pulled: %d %% at least the first 2 minutes, 100 %% held %d s (the cell's own %d), %d %% off it after", k.name, lo2,
               held, own, off);
    printf("  from 60 %%, %-36s CV at %3d min, 100 %% at %3d (full), the chargers done at %3d; %3d s at most at one %%, %d %% off the cell's; "
           "pulled: 100 %% %4d s (its own %d), %d %% off after\n",
           k.name, c.t_cv / 60, to100 / 60, c.t_done / 60, sit, worst, held, own, off);
    int after = (to100 - c.t_cv) / 60;
    if (g_r5_after_lo < 0 || after < g_r5_after_lo) g_r5_after_lo = after;
    g_r5_after_hi = std::max(g_r5_after_hi, after);
    g_r5_done = (c.t_done - c.t_cv) / 60;
    g_r5_sit = std::max(g_r5_sit, sit);
    if (k.ok >= 0) g_r5_worst = std::max(g_r5_worst, worst);
    if (k.early >= 0 && k.late >= 0 && (g_r5_hold < 0 || held < g_r5_hold)) {
        g_r5_hold = held;
        g_r5_own = own;
    }
}

static void charged_from_60()
{
    // Round 5: EC2BD0 charged from 60 %, the display on, its USB loads as they are (the display's
    // port: the S3's on VBUS, 15 of the 75 mV on the cell; the C5's: the S3's on it, 0.6 of them),
    // the chargers as on the board. It sat at 89-91 % and was never full: a told load coming and
    // going more often than once a minute cut every minute at the top; a top learned 70 high never
    // passed; the S3 drifting up at the top held it off 50 minutes. Each way: 100 % and full by the
    // time the chargers finish, within 40 minutes of their CV; while it charges never down, 1 % up
    // in 60 s at most, 10 minutes at one % (85-99) at most, within ok % of the cell's own; pulled 20
    // minutes after they finish: 100 % the first 2 minutes and to the cell's own (early / late s),
    // within 2 % of it after, never more than 1 % in 60 s, never up. The C5's port: no top learned
    // there over the one seen (its level under the chargers' 4.2 V by the S3's loads' share, 45 mV
    // here: moved half way down, round 4 held 100 % 8 minutes long off it and read 3 % high). A top
    // learned high: full all the same, the top half way back (the next full the rest). The S3 still
    // climbing as CV began: no knee, the top dated back as its minutes were level. A weak port (1.2
    // mV a minute, no knee): never full before its CV. ok and early: the most of 160 noise seeds;
    // round 4 strayed as far or further in each.
    static const From60 k[] = {
        { "the Mac (the display's port)", 0, nullptr, false, 0, 0, 0, 2, 200, 200, 90, 3.0 },
        { "the Mac, the S3 settling 3.5 mV", 0, s3_settles, false, 0, 0, 0, 2, 200, 200, 90, 3.0 },
        { "the Mac, the S3 up 0.8 mV a minute", 0, s3_drifts, false, 0, 0, 0, 2, 200, 200, 90, 3.0 },
        { "the Mac, the S3 up 1.5 mV a minute", 0, s3_climbs, false, 0, 0, 0, 4, 340, 200, 90, 3.0 },
        { "a wall charger", 2, nullptr, false, 0, 0, 0, 2, 200, 200, 90, 3.0 },
        { "a wall charger, the S3 settling", 2, s3_settles, false, 0, 0, 0, 2, 200, 200, 90, 3.0 },
        { "booted on the Mac at 60 %", 0, nullptr, true, 0, 0, 0, 3, 200, 200, 90, 3.0 },
        { "the C5's port", 1, nullptr, false, 0, 0, 0, 3, 200, 200, 90, 3.0 },
        { "the Mac, FPV frames coming and going", 0, nullptr, false, 8, 20, 0, 2, 200, 200, 90, 3.0 },
        { "the Mac, the screen out and on", 0, nullptr, false, 16, -12, 0, 2, 200, 200, 90, 3.0 },
        { "the C5's port, FPV frames", 1, nullptr, false, 8, 20, 0, 3, 200, 200, 90, 3.0 },
        { "the Mac, the top learned 40 high", 0, nullptr, false, 0, 0, 40, -1, -1, -1, 90, 3.0 },
        { "the Mac, the top learned 70 high", 0, nullptr, false, 0, 0, 70, -1, -1, -1, 90, 3.0 },
        { "a weak wall charger", 2, nullptr, false, 0, 0, 0, 4, -1, -1, 40, 1.2 },
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; ++i) from_60(k[i], i == 0);
    printf("    the first, the %% every 10 minutes:%s\n", g_r5_trace);

    // Pulled a minute after it said full (the chargers still in CV, their lift 37 mV, the cell at
    // about 99 %): no more than 1 % in 60 s, never up, within 2 % of the cell's own, and no loads'
    // share learned from that pull (its step has the lift in it: learned, 79 mV, it read 4 % high).
    Board a;
    ec2bd0(a);
    batt_set_top(&a.b, (int)lround((4200 - 15 - 8) * a.s3_gain), (int)lround((4200 - 15) * a.c5_gain), 3);
    batt_set_load(&a.b, 60, 60);
    a.ocv = ocv_of(60);
    a.run(150);
    plug(a, 0, true);
    a.usb_share = 0.2;
    Chargers c;
    int s = 0;
    for (; s < 4 * 3600 && a.b.state != BATT_FULL; s += 2) {
        c.step(a);
        a.run(1);
    }
    for (int r = 0; r < 30; ++r) {
        c.step(a);
        a.run(1);
    }
    double cell0 = pct_of(a.ocv);
    plug(a, 0, false);
    double q = cell0;
    int rises = 0, off = 0, last = a.b.pct;
    Fall60 f;
    for (int r = 0; r < 900; ++r) {
        q -= 0.3 / 30.0;
        a.ocv = ocv_of(q);
        a.run(1);
        if (r >= 60) off = std::max(off, abs(a.b.pct - cell_pct(a)));
        if (a.b.pct > last) rises++;
        last = a.b.pct;
        f.put(a.b.pct);
    }
    CHECKF(c.cv && !c.done && f.worst <= 1 && rises == 0 && off <= 2 && a.b.load3 == 60 && a.b.load5 == 60,
           "pulled a minute after full (the cell %.1f %%, the chargers %s): %d %% in 60 s at most, up %d times, %d %% off the cell's; "
           "loads s3 %d c5 %d mV (60 before)", cell0, c.done ? "done" : "in CV", f.worst, rises, off, a.b.load3, a.b.load5);
    printf("  pulled a minute after it said full (%d min in, the cell's own %.1f %%): %d %% at most in 60 s, %d %% off the cell's after\n",
           s / 60, cell0, f.worst, off);
}

// Round 6: restarted on the charger (a crash, an update by USB or over the air, a mode that restarts
// the display). On the bench (round 4 on both boards) 99 % and 94 % before a reflash were 90 % after
// it, the top's minutes at 0 again: only the lift and full or not were kept (a reflash's USB reset
// kept nothing), and with no lift seen the reading less the chargers' whole lift (80 mV, theirs in
// CC) was taken for the cell. EC2BD0 from 60 % as charged_from_60, restarted at a charge, the
// chargers going on through its 3 s of boot: kept, back at the charge it showed or more and never
// under it after (round 5: 92 % from 96 and 99); either way never down, 100 % and full by the time
// the chargers finish (nothing kept: within 31 minutes), never more than 3 % over the cell's own, and
// pulled 20 minutes after: as charged_from_60.
struct Restart {
    const char *name;
    int port;                   // 0 the display's (the Mac), 1 the C5's, 2 a wall charger
    int at;                     // the charge shown as it restarts (101: full, the chargers still in CV;
                                // 102: full, the chargers finished 5 minutes before)
    bool keep;                  // what it kept survived (false: a power-on, a new image's first start)
};

static int g_r6_back_lo = 101, g_r6_cold_back = -1, g_r6_cold_100 = -1, g_r6_cold_worst = 0, g_r6_hold = -1, g_r6_own = 0;

// The display restarting: what batt_keep kept (or nothing), its NVS (the tops, the loads' shares)
// read again, millis() from 0 again.
static void restart_board(Board &a, bool keep)
{
    batt_keep_t k;
    batt_keep(&a.b, a.t, &k);
    if (!keep) memset(&k, 0, sizeof k);
    int t3 = a.b.top3, t5 = a.b.top5, sure = a.b.top_sure, l3 = a.b.load3, l5 = a.b.load5;
    batt_init(&a.b, BATT_AUTO, true);
    batt_set_top(&a.b, t3, t5, sure);
    batt_set_load(&a.b, l3, l5);
    batt_resume(&a.b, &k);
    a.c5_said = -2;
    a.t = 3000;
}

static void restart_case(const Restart &k)
{
    Board a;
    ec2bd0(a);
    int t3 = (int)lround((4200 - 15 - 8) * a.s3_gain);
    batt_set_top(&a.b, t3, (int)lround((4200 - 15) * a.c5_gain), 3);
    batt_set_load(&a.b, 60, 60);
    a.ocv = ocv_of(60);
    Chargers c;
    a.run(150);
    if (k.port < 2) plug(a, k.port, true);
    a.usb_share = k.port == 1 ? 0.6 : 0.2;
    for (int s = 0; s < 4 * 3600; s += 2) {
        if (k.at <= 100 ? a.b.pct >= k.at : a.b.state == BATT_FULL && (k.at == 101 || (c.done && c.t >= c.t_done + 300))) break;
        c.step(a);
        a.run(1);
    }
    int before = a.b.pct, cell0 = cell_pct(a);
    bool done0 = c.done;
    restart_board(a, k.keep);
    c.step(a);                                               // its boot
    int back = -1, lo = 101, falls = 0, last = -1, to100 = -1, full = -1, worst = 0, t0 = c.t;
    for (int s = 0; s < 4 * 3600; s += 2) {
        c.step(a);
        a.run(1);
        int p = a.b.pct;
        if (p < 0) continue;
        if (back < 0) back = p;
        lo = std::min(lo, p);
        if (last >= 0 && p < last) falls++;
        last = p;
        if (to100 < 0 && p >= 100) to100 = s;
        if (full < 0 && a.b.state == BATT_FULL) full = s;
        if (!c.done) worst = std::max(worst, p - cell_pct(a));
        if (c.done && c.t >= c.t_done + 1200 && s >= 3600) break;
    }
    int done_in = c.t_done - t0;
    if (k.keep)
        CHECKF(back >= before && lo >= before, "restarted at %d %%, %s: back at %d %%, %d at the lowest", before, k.name, back, lo);
    int by = std::max(done_in, k.keep ? 0 : 30 * 60) + 60;   // nothing kept: from the reading, the top's 20 minutes and its rule's
    CHECKF(falls == 0 && to100 >= 0 && full >= 0 && to100 <= by && full <= by,
           "restarted at %d %%, %s%s: down %d times, 100 %% at %d s, full at %d s, the chargers done at %d s", before, k.name,
           k.keep ? "" : ", nothing kept", falls, to100, full, done_in);
    CHECKF(worst <= 3, "restarted at %d %%, %s%s: %d %% over the cell's own while it charged", before, k.name, k.keep ? "" : ", nothing kept", worst);
    if (k.port < 2) plug(a, k.port, false);
    else {
        a.lift = 0;
        a.power = false;
    }
    double q = pct_of(a.ocv);
    int held = -1, own = -1, lo2 = 100, rises = 0, off = 0;
    Fall60 f;
    last = a.b.pct;
    for (int r = 0; r < 1800; ++r) {
        q -= 0.3 / 30.0;
        a.ocv = ocv_of(q);
        a.run(1);
        int p = a.b.pct;
        if (r < 60) lo2 = std::min(lo2, p);
        if (held < 0 && p < 100) held = r * 2;
        if (own < 0 && q < 99.5) own = r * 2;
        if (r >= 60) off = std::max(off, abs(p - cell_pct(a)));
        if (p > last) rises++;
        last = p;
        f.put(p);
    }
    CHECKF(f.worst <= 1 && rises == 0 && lo2 == 100 && held >= own - 300 && off <= 2 && abs(a.b.load3 - 60) <= 8,
           "restarted at %d %%, %s%s, pulled: %d %% in 60 s at most, up %d times, %d %% at least the first 2 minutes, 100 %% held %d s "
           "(the cell's own %d), %d %% off it after; the S3's loads' share %d mV (60)",
           before, k.name, k.keep ? "" : ", nothing kept", f.worst, rises, lo2, held, own, off, a.b.load3);
    printf("  restarted at %3d %% (the cell's own %3d, the chargers %s), %-24s %-14s back at %3d %%, %3d at the lowest; 100 %% %3d min after, "
           "full %3d (the chargers done %3d); %d %% over the cell's own; pulled: 100 %% %4d s (its own %d), %d %% off after\n",
           before, cell0, done0 ? "done" : c.cv && c.t_cv <= t0 ? "in CV" : "in CC", k.name, k.keep ? "kept:" : "nothing kept:", back, lo,
           to100 / 60, full / 60, done_in / 60, worst, held, own, off);
    if (k.keep) g_r6_back_lo = std::min(g_r6_back_lo, back - before);
    else if (k.at == 99 && k.port == 0) {
        g_r6_cold_back = back;
        g_r6_cold_100 = to100 / 60;
    }
    if (!k.keep) g_r6_cold_worst = std::max(g_r6_cold_worst, worst);
    if (g_r6_hold < 0 || held < g_r6_hold) {
        g_r6_hold = held;
        g_r6_own = own;
    }
}

// Pulled as it restarted (EC2BD0, the passes as noisy as its own): the battery from its first state
// on, within 3 s, never charging or full; the charge then within 2 % of the cell's own, never up,
// 1 % in 60 s at most.
static void pulled_as_it_restarted(int port, int at)
{
    Board a;
    ec2bd0(a);
    batt_set_top(&a.b, (int)lround((4200 - 15 - 8) * a.s3_gain), (int)lround((4200 - 15) * a.c5_gain), 3);
    batt_set_load(&a.b, 60, 60);
    a.ocv = ocv_of(60);
    Chargers c;
    a.run(150);
    if (port < 2) plug(a, port, true);
    a.usb_share = port == 1 ? 0.6 : 0.2;
    for (int s = 0; s < 4 * 3600; s += 2) {
        if (at <= 100 ? a.b.pct >= at : a.b.state == BATT_FULL) break;
        c.step(a);
        a.run(1);
    }
    int before = a.b.pct;
    restart_board(a, true);
    if (port < 2) plug(a, port, false);
    else {
        a.lift = 0;
        a.power = false;
    }
    int known = -1, wrong = 0, rises = 0, off = 0, last = -1;
    double q = pct_of(a.ocv);
    Fall60 f;
    for (int r = 0; r < 24 * 16; ++r) {                       // its first 48 s, 125 ms a step
        a.step();
        if (a.b.state == BATT_UNKNOWN) continue;
        if (known < 0) known = (r + 1) * 125;
        if (a.b.state != BATT_DISCHARGING) wrong++;
    }
    last = a.b.pct;
    for (int r = 0; r < 900; ++r) {
        q -= 0.3 / 30.0;
        a.ocv = ocv_of(q);
        a.run(1);
        if (r >= 60) off = std::max(off, abs(a.b.pct - cell_pct(a)));
        if (a.b.pct > last) rises++;
        last = a.b.pct;
        f.put(a.b.pct);
    }
    const char *name = port == 0 ? "the Mac" : port == 1 ? "the C5's port" : "a wall charger";
    CHECKF(known >= 0 && known <= 3000 && wrong == 0 && f.worst <= 1 && rises == 0 && off <= 2,
           "pulled as it restarted at %d %%, %s: the battery after %d ms (%d other states), %d %% in 60 s at most, up %d times, %d %% off the cell's",
           before, name, known, wrong, f.worst, rises, off);
    printf("  pulled as it restarted at %3d %%, %-14s the battery after %4d ms; %d %% off the cell's own after\n", before, name, known, off);
}

// Started on the battery (a power-on, a restart off USB), EC2BD0's noise: the S3's first reading is
// of 4 passes (a quick start), 10 mV off at times, 2 % near full. Round 5 took the charge from it as
// it was: shown low, it rose 2 minutes later (60 of 800 noisy starts) or sat up to 6 % under the
// cell's own. Now the first full readings may raise it, in its first 6 s only: never up after, and
// from a minute on within 2 % of the cell's own (3 at 30 %, the curve flat there).
static int g_cold_worst = 0, g_cold_known = 0;

static void started_on_the_battery(int q0)
{
    Board a;
    ec2bd0(a);
    batt_set_top(&a.b, (int)lround((4200 - 15 - 8) * a.s3_gain), (int)lround((4200 - 15) * a.c5_gain), 3);
    batt_set_load(&a.b, 60, 60);
    double q = q0;
    a.ocv = ocv_of(q);
    int known = -1, last = -1, ups = 0, off = 0;
    for (int r = 0; r < 24 * 16; ++r) {                       // its first 48 s, 125 ms a step
        a.step();
        if (a.b.pct < 0) continue;
        if (known < 0) known = (r + 1) * 125;
        if (last >= 0 && a.b.pct > last && (r + 1) * 125 > 8000) ups++;
        last = a.b.pct;
    }
    for (int r = 0; r < 900; ++r) {                           // 30 minutes, the cell down 0.3 % a minute
        q -= 0.3 / 30.0;
        a.ocv = ocv_of(q);
        a.run(1);
        if (a.b.pct > last) ups++;
        last = a.b.pct;
        if (r >= 30) off = std::max(off, abs(a.b.pct - cell_pct(a)));
    }
    int lim = q0 <= 40 ? 3 : 2;
    CHECKF(known >= 0 && known <= 3000 && a.b.state == BATT_DISCHARGING && ups == 0 && off <= lim,
           "started on the battery at %d %%: shown after %d ms, up %d times after its first 8 s, %d %% off the cell's own after a minute",
           q0, known, ups, off);
    g_cold_worst = std::max(g_cold_worst, q0 <= 40 ? 0 : off);
    g_cold_known = std::max(g_cold_known, known);
}

static void restarts_on_the_charger()
{
    static const Restart k[] = {
        { "the Mac", 0, 75, true },
        { "the Mac", 0, 92, true },
        { "the Mac", 0, 96, true },
        { "the Mac", 0, 99, true },
        { "the Mac", 0, 101, true },
        { "the Mac", 0, 102, true },
        { "a wall charger", 2, 99, true },
        { "a wall charger", 2, 101, true },
        { "the C5's port", 1, 99, true },
        { "the C5's port", 1, 101, true },
        { "the Mac", 0, 75, false },
        { "the Mac", 0, 92, false },
        { "the Mac", 0, 99, false },
        { "the Mac", 0, 101, false },
        { "the Mac", 0, 102, false },
        { "a wall charger", 2, 99, false },
    };
    for (size_t i = 0; i < sizeof k / sizeof k[0]; ++i) restart_case(k[i]);
    pulled_as_it_restarted(0, 99);
    pulled_as_it_restarted(0, 101);
    pulled_as_it_restarted(2, 101);
    pulled_as_it_restarted(1, 99);
    for (int q0 : {99, 95, 80, 60, 30}) started_on_the_battery(q0);
    printf("  started on the battery (99-30 %%): shown after %d ms at most, never up after its first 8 s; from a minute on within %d %% of the cell's own (99-60 %%)\n",
           g_cold_known, g_cold_worst);
}

// Round 7. SW1 on with a charger in, after a start with it off (the chargers hunting: no cell, on
// USB): charging from its first reading, never "on the battery" while the charger is in (the C5's
// reading came first and the S3's, 60 mV under it on EC2BD0, was taken for a pull from the C5's
// peak: on the battery, the charger's lift in the reading took the charge 23 % over the cell's own),
// never over the cell's own by more than 3 % while it charges, never down, full and 100 % by the
// chargers' end or the top's 30 minutes. SW1 off and on again at a charge: back at it, never the
// battery. A restart with the C5's line first (the S3's passes 2.5 s late): never the battery,
// back at the charge kept. A cold start (a power-on, nothing kept: a flat cell revived) on a wall
// charger: the first readings have its lift in them (nothing to tell them from a cell on the
// battery), found by the rise within 12 minutes; then its lift the guess, none seen, and the charge
// taken again from the estimate: within 3 % of the cell's own from a minute after; pulled after 40
// minutes, within 2 % from a minute on (it ran up to 41 % over the cell, and took 55 minutes to
// come back after the pull). At the top it is found by the start's own rule, as before. SW1 off
// and on in the chargers' CV: the charge from the reading again, the top's low end (3 % under at
// worst over 160 noise runs).
static int g_r7_sw_over = 0, g_r7_sw_batt = 0, g_r7_c5_batt = 0, g_r7_c5_back = 101, g_r7_cold_found = 0, g_r7_cold_first = 0,
           g_r7_cold_after = 0, g_r7_cold_pulled = 0;

static void r7_board(Board &a, double q0, int port)
{
    ec2bd0(a);
    batt_set_top(&a.b, (int)lround((4200 - 15 - 8) * a.s3_gain), (int)lround((4200 - 15) * a.c5_gain), 3);
    batt_set_load(&a.b, 60, 60);
    a.ocv = ocv_of(q0);
    if (port < 2) plug(a, port, true);
    a.usb_share = port == 1 ? 0.6 : 0.2;
}

static const char *port_name(int port) { return port == 0 ? "the Mac" : port == 1 ? "the C5's port" : "a wall charger"; }

static void switched_on_with_a_charger(int port, double q0)
{
    Board a;
    r7_board(a, q0, port);
    a.cell = false;
    a.lift = 60;
    a.run(30);
    CHECKF(a.b.state == BATT_NO_CELL, "booted with SW1 off on %s: %s", port_name(port), batt_state_name(a.b.state));
    a.cell = true;
    Chargers c;
    int first = -1, batt = 0, falls = 0, last = -1, to100 = -1, full = -1, over = 0;
    for (int s = 0; s < 5 * 3600; s += 2) {
        c.step(a);
        a.run(1);
        int p = a.b.pct;
        if (p < 0) continue;
        if (first < 0) first = s;
        if (a.b.state == BATT_DISCHARGING) batt++;
        if (last >= 0 && p < last) falls++;
        last = p;
        if (to100 < 0 && p >= 100) to100 = s;
        if (full < 0 && a.b.state == BATT_FULL) full = s;
        if (!c.done) over = std::max(over, p - cell_pct(a));
        if (c.done && c.t >= c.t_done + 1200 && s >= 3600) break;
    }
    int by = std::max(c.t_done, 30 * 60) + 60;
    CHECKF(first >= 0 && first <= 14 && batt == 0 && falls == 0 && over <= 3 && to100 >= 0 && to100 <= by && full >= 0 && full <= by,
           "SW1 on with the cell at %.1f %% on %s: shown after %d s, on the battery %d readings, down %d times, %d %% over the cell's own; "
           "100 %% at %d s, full at %d s (the chargers done at %d s)",
           q0, port_name(port), first, batt, falls, over, to100, full, c.t_done);
    g_r7_sw_over = std::max(g_r7_sw_over, over);
    g_r7_sw_batt += batt;
}

static void switched_off_and_on(int port, int at, int off_s)
{
    Board a;
    r7_board(a, 60, port);
    a.run(150);
    Chargers c;
    for (int s = 0; s < 4 * 3600; s += 2) {
        if (at <= 100 ? a.b.pct >= at : a.b.state == BATT_FULL && (at == 101 || (c.done && c.t >= c.t_done + 300))) break;
        c.step(a);
        a.run(1);
    }
    int before = a.b.pct, cell0 = cell_pct(a);
    a.cell = false;
    a.run(off_s / 2);
    CHECKF(a.b.state == BATT_NO_CELL, "SW1 off at %d %% on %s: %s", before, port_name(port), batt_state_name(a.b.state));
    a.cell = true;
    int back = -1, lo = 101, batt = 0, falls = 0, last = -1;
    for (int s = 0; s < 4 * 3600; s += 2) {
        c.step(a);
        a.run(1);
        int p = a.b.pct;
        if (p < 0) continue;
        if (back < 0) back = p;
        lo = std::min(lo, p);
        if (a.b.state == BATT_DISCHARGING) batt++;
        if (last >= 0 && p < last) falls++;
        last = p;
        if (c.done && c.t >= c.t_done + 1200 && s >= 3600) break;
    }
    int least = std::min(before, cell0) - 3;                 // (in the chargers' CV, from the reading again: the top's low end)
    CHECKF(back >= least && lo >= least && batt == 0 && falls == 0 && a.b.state == BATT_FULL && a.b.pct == 100,
           "SW1 off %d s at %d %% (the cell's own %d) on %s, then on: back at %d %%, %d at the lowest, on the battery %d readings, "
           "down %d times; then %s %d %%",
           off_s, before, cell0, port_name(port), back, lo, batt, falls, batt_state_name(a.b.state), a.b.pct);
    if (port < 2) plug(a, port, false);
    else {
        a.lift = 0;
        a.power = false;
    }
    double q = pct_of(a.ocv);
    int held = -1, own = -1, rises = 0, off = 0;
    last = a.b.pct;
    for (int r = 0; r < 1800; ++r) {
        q -= 0.3 / 30.0;
        a.ocv = ocv_of(q);
        a.run(1);
        int p = a.b.pct;
        if (held < 0 && p < 100) held = r * 2;
        if (own < 0 && q < 99.5) own = r * 2;
        if (r >= 60) off = std::max(off, abs(p - cell_pct(a)));
        if (p > last) rises++;
        last = p;
    }
    CHECKF(rises == 0 && held >= own - 300 && off <= 2,
           "SW1 off %d s at %d %% on %s, then on, pulled at full: 100 %% held %d s (the cell's own %d), up %d times, %d %% off it after",
           off_s, before, port_name(port), held, own, rises, off);
    g_r7_sw_batt += batt;
}

static void restarted_c5_first(int port, int at, bool keep)
{
    Board a;
    r7_board(a, 60, port);
    a.run(150);
    Chargers c;
    for (int s = 0; s < 4 * 3600; s += 2) {
        if (a.b.pct >= at) break;
        c.step(a);
        a.run(1);
    }
    int before = a.b.pct;
    restart_board(a, keep);
    a.sub = 15;                                              // the C5's line at the first step
    a.s3 = false;                                            // the S3's passes 2.5 s late (its boot)
    for (int ms = 0; ms < 2500; ms += 125) a.step();
    a.s3 = true;
    int src = -1, back = -1, lo = 101, batt = 0;
    for (int s = 0; s < 3600; s += 2) {
        c.step(a);
        a.run(1);
        int p = a.b.pct;
        if (p < 0) continue;
        if (src < 0) src = a.b.src;
        if (back < 0) back = p;
        lo = std::min(lo, p);
        if (a.b.state == BATT_DISCHARGING) batt++;
    }
    CHECKF(src == BATT_SRC_C5, "restarted at %d %% on %s: the first reading the %s's", before, port_name(port), src == BATT_SRC_S3 ? "S3" : "?");
    CHECKF(batt == 0 && (!keep || (back >= before && lo >= before)),
           "restarted at %d %% on %s, %s, the C5's line first: back at %d %%, %d at the lowest, on the battery %d readings of 1800",
           before, port_name(port), keep ? "kept" : "nothing kept", back, lo, batt);
    g_r7_c5_batt += batt;
    if (keep) g_r7_c5_back = std::min(g_r7_c5_back, back - before);
}

static void cold_on_a_charger(int port, double q0)
{
    Board a;
    r7_board(a, q0, port);
    Chargers c;
    c.step(a);
    int first = -1, found = -1, over = 0, after = 0, falls = 0, last = -1;
    for (int s = 0; s < 40 * 60; s += 2) {
        c.step(a);
        a.run(1);
        int p = a.b.pct;
        if (p < 0) continue;
        int d = p - cell_pct(a);
        if (first < 0) first = d;
        if (found < 0 && a.b.ext) found = s;
        if (found >= 0 && s >= found + 60) after = std::max(after, abs(d));
        if (found >= 0) over = std::max(over, d);
        if (last >= 0 && p < last) falls++;
        last = p;
    }
    // a wall charger: found by the rise, then the cell's own; a host (known at once): its lift guessed
    // (round 2's limit, about 12 %: 7 at worst over 160 noise runs), never down
    bool ok = port == 2 ? found >= 0 && found <= 720 && after <= 3 : found == 0 && after <= 8 && over <= 8 && falls == 0;
    CHECKF(ok,
           "a cold start on %s with the cell at %.0f %%: charging known after %d s; from a minute after, %d %% off the cell's own at most, "
           "%d over it after it was known; down %d times",
           port_name(port), q0, found, after, over, falls);
    int was = a.b.pct;
    if (port < 2) plug(a, port, false);
    else {
        a.lift = 0;
        a.power = false;
    }
    double q = pct_of(a.ocv);
    int off = 0;
    for (int r = 0; r < 1800; ++r) {
        q -= 0.3 / 30.0;
        a.ocv = ocv_of(q);
        a.run(1);
        if (r >= 30) off = std::max(off, abs(a.b.pct - cell_pct(a)));
    }
    CHECKF(off <= 2, "a cold start on %s with the cell at %.0f %%, pulled at %d %% after 40 minutes: %d %% off the cell's own from a minute on",
           port_name(port), q0, was, off);
    if (port == 2) {
        g_r7_cold_found = std::max(g_r7_cold_found, found);
        g_r7_cold_first = std::max(g_r7_cold_first, first);
        g_r7_cold_after = std::max(g_r7_cold_after, after);
        g_r7_cold_pulled = std::max(g_r7_cold_pulled, off);
    }
}

static void round7()
{
    for (int port : { 0, 2, 1 })
        for (double q0 : { 99.5, 92.0, 80.0, 50.0 }) switched_on_with_a_charger(port, q0);
    for (int port : { 0, 2, 1 })
        for (int at : { 92, 99, 101 })
            for (int off_s : { 60, 1800 }) switched_off_and_on(port, at, off_s);
    for (int port : { 2, 0, 1 })
        for (int at : { 75, 92, 99 }) {
            restarted_c5_first(port, at, true);
            if (port < 2) restarted_c5_first(port, at, false);
        }
    for (int port : { 2, 0 })
        for (double q0 : { 5.0, 15.0, 30.0, 50.0, 74.0 }) cold_on_a_charger(port, q0);   // (at the top: by the start's rule, as before)
}

// Round 8. 496A6C on the bench (12-10), charging on the Mac's display port: 86 % (round 6) with
// "the cell about 4193 mV at rest", then reflashed with round 7: 100 % at 121 s, "the cell about 4220
// at rest", 4190 on the cell's scale both times. Not round 7: replayed on round 6's code and round
// 7's, each case the same. Two ways the charger's lift was taken for the cell's:
// - nothing kept over the restart (a power-on, a new image's first start, or a keep refused) and the
//   display's host seen late (its USB coming back after the reset): the first readings, lift and
//   all, were the battery's (a start's seed: the reading and the loads, 100 % here), and the host,
//   once seen, a plug whose step was measured from them (none): 11 % over the cell's own (89), for
//   good. Now a host first seen at the run's start, no plug's step from the readings within 10 s:
//   its lift guessed (none seen), the charge taken again from the estimate (once down);
// - the display's USB data gone 1-2 s mid-charge, its power staying, and back before its going was
//   judged: a plug again, its step measured from readings that still had the lift (none): the lift
//   lost, the reading and the load the cell's, up to 7 % over it. Now back as it was: the lift and
//   the top as they were.
// Checked: the bench's own case (charged from 86 % on the display's port until the S3 reads 4190 on
// the cell's scale, then restarted, kept or nothing kept, its host seen at once or 4-30 s late):
// from 12 s after the host never more than 3 % over the cell's own, never the battery from 2 s after
// it, down at most once (nothing kept and its host late: the charge taken again), within 3 % of the
// cell's own at 121 s; the display's or the C5's USB data gone 1-60 s at 1, 5 or 15 minutes into a
// charge: never over the cell's own by more than 3 %, never down, never the battery after it;
// plugged in the first 10 minutes from power-on (30-95 %), the host at once or late: as round 6.
// Limits: a host never seen after a restart with nothing kept at the top (the chargers in CV, no
// rise) stays the battery's 100 % (round 7's); a host port that neither charges nor carries the
// loads (no step: power only) plugged within the run's first readings, the host seen late, takes
// the guess and reads low until a charger's lift shows (not a port the Recon meets: its loads move).
static int g_r8_flash_over = 0, g_r8_flash_batt = 0, g_r8_flash_off = 0, g_r8_drop_over = 0, g_r8_drop_falls = 0, g_r8_early_lo = 0,
           g_r8_early_hi = -100;

static int on_cell_scale(const Board &a)
{
    int t = a.b.src == BATT_SRC_C5 ? a.b.top5 : a.b.top3;
    return t ? (int)((int32_t)a.b.mv * BATT_TOP_TRUE_MV / t) : a.b.mv;
}

static void reflashed_on_the_mac(bool keep, int plug_late, int boot_late)
{
    Board a;
    r7_board(a, 86, 2);                                      // on the battery, nothing plugged yet
    a.run(150);
    Chargers c;
    a.usb_share = 0.2;
    int s = 0;
    for (; s < 3600; s += 2) {                               // the charger, the display's host plug_late s later
        a.host_s3 = s >= plug_late;
        c.step(a);
        a.run(1);
        if (s >= 30 && a.b.src == BATT_SRC_S3 && on_cell_scale(a) >= 4190) break;
    }
    int before = a.b.pct, cs = on_cell_scale(a);
    restart_board(a, keep);
    a.host_s3 = boot_late == 0;
    int at121 = -1, own121 = -1, over = -100, batt = 0, falls = 0, last = -1;
    for (int t = 0; t < 1800; t += 2) {
        if (t >= boot_late) a.host_s3 = true;
        c.step(a);
        a.run(1);
        int p = a.b.pct;
        if (t == 120) {
            at121 = p;
            own121 = cell_pct(a);
        }
        if (p < 0) continue;
        if (t >= boot_late + 12) over = std::max(over, p - cell_pct(a));
        if (t >= boot_late + 2 && a.b.state == BATT_DISCHARGING) batt++;
        if (last >= 0 && p < last) falls++;
        last = p;
    }
    int may_fall = !keep && boot_late > 0 ? 1 : 0;
    CHECKF(over <= 3 && batt == 0 && falls <= may_fall && at121 >= 0 && abs(at121 - own121) <= 3,
           "charged on the Mac from 86 %% to %d %% (%d on the cell's scale, its host %d s after the charger), restarted, %s, its host %d s "
           "late: %d %% over the cell's own at most from 12 s after it, on the battery %d readings after it, down %d times; %d %% at 121 s "
           "(the cell's own %d)",
           before, cs, plug_late, keep ? "kept" : "nothing kept", boot_late, over, batt, falls, at121, own121);
    g_r8_flash_over = std::max(g_r8_flash_over, over);
    g_r8_flash_batt += batt;
    g_r8_flash_off = std::max(g_r8_flash_off, abs(at121 - own121));
}

static void usb_data_dropped(int port, int at, int gone)
{
    Board a;
    r7_board(a, 86, 2);
    a.run(150);
    Chargers c;
    plug(a, port, true);
    a.usb_share = port == 1 ? 0.6 : 0.2;
    for (int s = 0; s < at; s += 2) {
        c.step(a);
        a.run(1);
    }
    int before = a.b.pct, over = -100, falls = 0, last = -1, batt = 0;
    for (int t = 0; t < 1800; t += 2) {
        (port == 1 ? a.host_c5 : a.host_s3) = t >= gone;     // its data gone, its power (and the charger) still in
        c.step(a);
        a.run(1);
        int p = a.b.pct;
        if (p < 0) continue;
        over = std::max(over, p - cell_pct(a));
        if (last >= 0 && p < last) falls++;
        last = p;
        if (t >= gone + 2 && a.b.state == BATT_DISCHARGING) batt++;
    }
    CHECKF(over <= 3 && falls == 0 && batt == 0,
           "%s's USB data gone %d s at %d s into a charge (%d %%): %d %% over the cell's own at most, down %d times, on the battery %d "
           "readings after it came back",
           port == 1 ? "the C5" : "the display", gone, at, before, over, falls, batt);
    g_r8_drop_over = std::max(g_r8_drop_over, over);
    g_r8_drop_falls += falls;
}

static void plugged_early(double q0, int at, int late)
{
    Board a;
    r7_board(a, q0, 2);                                      // a power-on on the battery, nothing kept
    Chargers c;
    int lo = 100, hi = -100, falls = 0, last = -1, batt = 0;
    for (int t = 0; t < 1800; t += 2) {
        if (t >= at) {
            a.host_s3 = t >= at + late;
            c.step(a);
        }
        a.run(1);
        int p = a.b.pct;
        if (p < 0 || t < at + late + 12) continue;
        lo = std::min(lo, p - cell_pct(a));
        hi = std::max(hi, p - cell_pct(a));
        if (last >= 0 && p < last) falls++;
        last = p;
        if (a.b.state == BATT_DISCHARGING) batt++;
    }
    CHECKF(lo >= -6 && hi <= 3 && falls == 0 && batt == 0,
           "powered on at %.0f %%, plugged into the Mac at %d s, its host %d s after the charger: from 12 s after it %+d..%+d %% off the "
           "cell's own, down %d times, on the battery %d readings",
           q0, at, late, lo, hi, falls, batt);
    g_r8_early_lo = std::min(g_r8_early_lo, lo);
    g_r8_early_hi = std::max(g_r8_early_hi, hi);
}

static void round8()
{
    for (bool keep : { true, false })
        for (int plug_late : { 0, 10 })
            for (int boot_late : { 0, 4, 10, 30 }) reflashed_on_the_mac(keep, plug_late, boot_late);
    for (int port : { 0, 1 })
        for (int at : { 60, 300, 900 })
            for (int gone : { 1, 2, 4, 10, 60 }) usb_data_dropped(port, at, gone);
    for (double q0 : { 30.0, 70.0, 95.0 })
        for (int at : { 20, 60, 150, 600 })
            for (int late : { 0, 4, 10 }) plugged_early(q0, at, late);
}

int main()
{
    curve();
    boot_on_battery();
    host_plug(false);
    host_plug(true);
    wall_charger();
    wall_charger_pulled_at_full();
    load_falls_on_battery();
    an_hour_on_battery();
    sag_comes_back();
    charger_replugged();
    load_then_charger();
    creep_after_load();
    long_uptime();
    no_cell();
    learns_its_cell_on_usb();
    charging_to_full(1.0);
    charging_to_full(0.985);
    charging_pct_unseen_lift();
    charger_since_start();
    c5_host_and_sleep();
    sources();
    stale_and_held();
    trace_computer();
    trace_wall(K_WALL, { 45, 70, 130 });
    trace_wall(K_CABLE, { 50 });
    trace_weak_port();
    trace_nearly_full();
    trace_full_relaxing();
    trace_told_loads();
    trace_untold();
    trace_switch_off();
    trace_replug();
    trace_c5_port();
    trace_lower_port();
    trace_lone_noisy();
    trace_unplug_steps();
    trace_noise_run();
    trace_pull_then_hunt();
    trace_holds();
    trace_restart();
    trace_pct_steady();
    hub_board("EC2BD0", 0.975, 40, 8, 0, 8);
    hub_board("EC2BD0, the c5 first", 0.975, 40, 8, 0, 20);
    hub_board("496A6C", 0.98, -1, 0, 0, 8);
    hub_board("EC2BD0 on the c5's port", 0.975, 40, 8, 1, 8);
    hub_board("a board reading right", 1.0, -1, 0, 0, 8);
    charge_on_either_port();
    weak_port_no_top();
    full_through_loads();
    slow_charge_not_full();
    sits_full();
    level_follows_the_cell();
    unplug_at_full();
    told_loads_hold_the_charge();
    told_at_the_pull();
    adc_offset_70();
    charged_from_60();
    restarts_on_the_charger();
    round7();
    round8();
    bat_log();
    for (int k = 0; k < K_N; ++k) {
        char in[16] = "    -";
        if (g_in_seen[k]) snprintf(in, sizeof in, "%5d", g_in[k]);
        printf("  %-30s in %s ms, out %5d ms (the worst)\n", k_name[k], in, g_out[k]);
    }
    printf("  the charge shown across a plug or a pull: %d %% off at most, the minute after\n", g_pct_worst);
    printf("  the charge against the cell's own (its resting voltage), the top learned: %d %% off at most on the battery, %d %% charging;"
           " full %d minutes after the top at most\n",
           g_level_worst, g_charge_worst, g_full_after);
    printf("  off the charger at full: 100 %% held %d s at least, %d %% at most in 60 s, %d %% off the cell's; told loads moved it %d %%;"
           " a change of source %d %%\n",
           g_hold_s, g_fall60, g_unplug_worst, g_told_worst, g_switch_worst);
    printf("  charged from 60 %%: 100 %% %d-%d minutes into the chargers' CV (they finish %d in), %d s at most at one %% (85-99), %d %% off "
           "the cell's; pulled 20 minutes after they finish: 100 %% held %d s at least (the cell's own %d)\n",
           g_r5_after_lo, g_r5_after_hi, g_r5_done, g_r5_sit, g_r5_worst, g_r5_hold, g_r5_own);
    printf("  restarted on the charger: kept, back at the charge shown %+d %% at worst; nothing kept (a power-on, a new image's first "
           "start), from 99 %% back at %d %%, 100 %% %d minutes after, %d %% over the cell's own at most; pulled after: 100 %% held %d s "
           "at least (the cell's own %d)\n",
           g_r6_back_lo, g_r6_cold_back, g_r6_cold_100, g_r6_cold_worst, g_r6_hold, g_r6_own);
    printf("  SW1 on with a charger in: %d %% over the cell's own at most, on the battery %d readings; a restart with the C5's line first: "
           "on the battery %d readings, kept: back at the charge %+d %% at worst; a cold start on a wall charger: %d %% over the cell's own "
           "at first, charging known in %d s at most, then %d %% off it at most, pulled after: %d %%\n",
           g_r7_sw_over, g_r7_sw_batt, g_r7_c5_batt, g_r7_c5_back, g_r7_cold_first, g_r7_cold_found, g_r7_cold_after, g_r7_cold_pulled);
    printf("  reflashed on the Mac at 4190 on the cell's scale: %d %% over the cell's own at most from 12 s after its host, on the "
           "battery %d readings after it, %d %% off it at 121 s; its USB data gone a moment mid-charge: %d %% over it at most, down %d "
           "times; plugged in the first 10 minutes: %+d..%+d %% off it\n",
           g_r8_flash_over, g_r8_flash_batt, g_r8_flash_off, g_r8_drop_over, g_r8_drop_falls, g_r8_early_lo, g_r8_early_hi);
    printf("%d checks, %d failed (a wall charger found in %d s at most, its going in %d s, pulled at full in %d ms; "
           "one in since the start in %d s, a slow one in %d s; a sag back in %d s)\n",
           checks, fails, g_on_s, g_off_s, g_full_off_ms, g_trend_s, g_slow_s, g_sag_back_s);
    return fails ? 1 : 0;
}
