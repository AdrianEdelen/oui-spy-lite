// det_sound_test.cpp - the detection sounds' timing (lib/recon_shell/src/det_sound_core.h): the
// heartbeat's rate by signal, a threat beating while it is there, anything else for its first minute,
// lost once when nothing is left, millis() wrapping.
#include <cstdio>

#include "det_sound_core.h"

static int g_pass, g_fail;
#define CHECK(c) do { if (c) ++g_pass; else { ++g_fail; std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); } } while (0)

// beats in [t0, t1) ticking every 10 ms
static int beats(dsnd_t *s, uint32_t &t, uint32_t ms, int n, int rssi, bool threat, int *lost = nullptr)
{
    int b = 0;
    for (uint32_t e = t + ms; (int32_t)(e - t) > 0; t += 10) {
        int r = dsnd_tick(s, t, n, rssi, threat);
        if (r == DSND_BEAT) ++b;
        if (r == DSND_LOST && lost) ++*lost;
    }
    return b;
}

int main()
{
    // the period: far, near, between, beyond
    CHECK(dsnd_period(-100) == 2000);
    CHECK(dsnd_period(-90) == 2000);
    CHECK(dsnd_period(-40) == 250);
    CHECK(dsnd_period(-20) == 250);
    CHECK(dsnd_period(-65) == 1125);
    for (int r = -90; r < -40; ++r) CHECK(dsnd_period(r) >= dsnd_period(r + 1));

    // nothing: no sound, no lost
    dsnd_t s = {};
    uint32_t t = 1000;
    int lost = 0;
    CHECK(beats(&s, t, 5000, 0, 0, false, &lost) == 0 && lost == 0);

    // a threat, strong: the first beat after the arpeggio, then every 250 ms, for 5 minutes
    CHECK(dsnd_tick(&s, t, 1, -40, true) == DSND_NONE);
    CHECK(beats(&s, t, 600, 1, -40, true) == 0);
    int b = beats(&s, t, 300000, 1, -40, true);
    CHECK(b >= 1195 && b <= 1205);
    // weak: every 2 s
    b = beats(&s, t, 20000, 1, -95, true);
    CHECK(b >= 9 && b <= 11);
    // gone: lost once, then quiet
    lost = 0;
    CHECK(beats(&s, t, 10000, 0, 0, false, &lost) == 0 && lost == 1);

    // a non-threat: beats for its first minute, then quiet while it stays
    dsnd_t m = {};
    t = 500000;
    b = beats(&m, t, 60000, 1, -65, false);
    CHECK(b >= 52 && b <= 54);                       // 59.3 s of beats at 1.125 s
    CHECK(beats(&m, t, 120000, 1, -65, false) == 0);
    // a second one comes: its minute
    b = beats(&m, t, 60000, 2, -65, false);
    CHECK(b >= 52 && b <= 54);
    CHECK(beats(&m, t, 60000, 2, -65, false) == 0);
    // one of them goes (2 -> 1): still quiet; both go: lost once
    CHECK(beats(&m, t, 5000, 1, -65, false) == 0);
    lost = 0;
    beats(&m, t, 1000, 0, 0, false, &lost);
    CHECK(lost == 1);
    // a threat among calm ones beats at once again
    CHECK(dsnd_tick(&m, t, 1, -60, false) == DSND_NONE);
    beats(&m, t, 70000, 1, -60, false);
    CHECK(beats(&m, t, 10000, 2, -60, true) > 0);

    // millis() wrapping past 2^32 while beating
    dsnd_t w = {};
    t = 0xFFFFF000u;
    b = beats(&w, t, 10000, 1, -40, true);
    CHECK(b >= 37 && b <= 39);
    lost = 0;
    beats(&w, t, 100, 0, 0, false, &lost);
    CHECK(lost == 1);

    // due-in: the beat's own time
    dsnd_t d = {};
    CHECK(dsnd_due_in(&d, 0) == 1000);
    dsnd_tick(&d, 100, 1, -40, true);
    CHECK(dsnd_due_in(&d, 100) == DSND_FIRST_MS);

    std::printf("ok: %d checks, %d failed\n", g_pass + g_fail, g_fail);
    return g_fail ? 1 : 0;
}
