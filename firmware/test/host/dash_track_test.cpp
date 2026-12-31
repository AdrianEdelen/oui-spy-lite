// dash_track_test - a drone's path on the Recon's own map (lib/oui_mesh/src/dash_track.h), as
// rb_dash.cpp feeds it: every fix that is not late goes to dash_trk_add, a late one (another
// node's report of an older fix) is held back by dash_trk_late. The map kept the last 24 points
// (about half a minute of a flight); drone-mesh-mapper draws the whole flight.
#include "dash_track.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <vector>

static long checks = 0, fails = 0;
#define CHECK(c, ...)                                                       \
    do {                                                                    \
        ++checks;                                                           \
        if (!(c)) {                                                         \
            if (++fails <= 40) {                                            \
                printf("FAIL %s:%d: ", __FILE__, __LINE__);                 \
                printf(__VA_ARGS__);                                        \
                printf("\n");                                               \
            }                                                               \
        }                                                                   \
    } while (0)

static void *ra(void *p, size_t n) { return realloc(p, n); }
static size_t s_budget = 0;   // bytes the failing allocator still gives
static void *raLimited(void *p, size_t n)
{
    if (n > s_budget) return nullptr;
    return realloc(p, n);
}

static const double LAT0 = 39.0, LON0 = -84.5;
// A point east and north of the start, in metres.
static void at(double east, double north, double &lat, double &lon)
{
    lat = LAT0 + north / 111195.0;
    lon = LON0 + east / (111195.0 * cos(LAT0 * M_PI / 180.0));
}
static double eastOf(const DashTrkPt &p) { return (p.lon7 / 1e7 - LON0) * 111195.0 * cos(LAT0 * M_PI / 180.0); }

static void testMove()
{
    DashTrk t = {};
    double la, lo;
    at(0, 0, la, lo);
    CHECK(dash_trk_add(&t, la, lo, 1000, ra) && t.n == 1 && t.flights == 1, "the first fix: a flight and its first point");
    for (int i = 1; i <= 20; i++) {   // GPS noise about one spot
        at((i % 3) * 0.9, (i % 2) * 0.9, la, lo);
        dash_trk_add(&t, la, lo, 1000 + i * 1000, ra);
    }
    CHECK(t.n == 1, "hovering within 3 m: still one point (%u)", t.n);
    at(10, 0, la, lo);
    CHECK(dash_trk_add(&t, la, lo, 30000, ra) && t.n == 2 && !t.pt[1].gap, "moved 10 m: a second point, seen");
    at(12.9, 0, la, lo);
    dash_trk_add(&t, la, lo, 31000, ra);
    CHECK(t.n == 2, "2.9 m on: no point");
    at(13.2, 0, la, lo);
    dash_trk_add(&t, la, lo, 32000, ra);
    CHECK(t.n == 3, "3.2 m on: a point");
    dash_trk_free(&t, free);
}

static void testFlightGap()
{
    DashTrk t = {};
    double la, lo;
    uint32_t ms = 5000;
    for (int i = 0; i < 30; i++, ms += 1000) {   // flies 30 s east
        at(i * 8.0, 0, la, lo);
        dash_trk_add(&t, la, lo, ms, ra);
    }
    uint32_t n = t.n;
    CHECK(n == 30, "30 fixes 8 m apart: 30 points (%u)", n);
    for (int i = 0; i < 600; i++, ms += 1000) {   // hovers ten minutes, a fix a second
        at(29 * 8.0 + (i % 2), 0, la, lo);
        dash_trk_add(&t, la, lo, ms, ra);
    }
    CHECK(t.n == n && t.flights == 1, "ten minutes hovering, fixes coming: the same flight (%u flights)", t.flights);
    at(29 * 8.0 + 20, 0, la, lo);
    dash_trk_add(&t, la, lo, ms, ra);
    CHECK(t.n == n + 1 && t.flights == 1 && !t.pt[t.n - 1].gap, "then on: the same flight, a point, seen");
    ms += 299000;
    at(29 * 8.0 + 60, 0, la, lo);
    dash_trk_add(&t, la, lo, ms, ra);
    CHECK(t.n == n + 2 && t.flights == 1 && t.pt[t.n - 1].gap, "299 s with no fix: the same flight, the stretch unseen");
    ms += 300001;
    at(500, 500, la, lo);
    CHECK(dash_trk_add(&t, la, lo, ms, ra) && t.n == 1 && t.flights == 2 && !t.pt[0].gap, "over 5 min with no fix: a new flight from here");
    dash_trk_free(&t, free);
}

static void testGapMark()
{
    DashTrk t = {};
    double la, lo;
    at(0, 0, la, lo);
    dash_trk_add(&t, la, lo, 1000, ra);
    at(5, 0, la, lo);
    dash_trk_add(&t, la, lo, 10999, ra);
    CHECK(t.n == 2 && !t.pt[1].gap, "9.999 s: seen");
    at(10, 0, la, lo);
    dash_trk_add(&t, la, lo, 20999, ra);
    CHECK(t.n == 3 && t.pt[2].gap, "10 s: unseen");
    at(11, 0, la, lo);
    dash_trk_add(&t, la, lo, 40000, ra);   // back after 19 s within 3 m: it had not moved
    CHECK(t.n == 3, "19 s with no fix, then the same spot: no point");
    at(20, 0, la, lo);
    dash_trk_add(&t, la, lo, 41000, ra);
    CHECK(t.n == 4 && !t.pt[3].gap, "then on, a fix a second: seen");
    dash_trk_free(&t, free);
}

static void testLate()
{
    DashTrk t = {};
    CHECK(!dash_trk_late(&t, 100), "the first time");
    CHECK(!dash_trk_late(&t, 100), "the same time again before the clock was seen to run: taken (a drone that never moves it)");
    CHECK(!dash_trk_late(&t, 110), "1 s on: taken, the clock runs");
    CHECK(dash_trk_late(&t, 110), "the same fix again (another node): late");
    CHECK(dash_trk_late(&t, 105), "0.5 s older: late");
    CHECK(dash_trk_late(&t, (36000 + 110 - 299) % 36000), "29.9 s older: late");
    CHECK(!dash_trk_late(&t, 120), "newer: taken");
    CHECK(!dash_trk_late(&t, 0xFFFF) && !dash_trk_late(&t, 36000), "no time: taken");
    CHECK(!dash_trk_late(&t, 120 - 300 + 36000), "30 s back: a clock set back, taken");
    CHECK(dash_trk_late(&t, 120 - 300 + 36000 - 1), "and the order runs from it");
    DashTrk w = {};
    dash_trk_late(&w, 35990);
    dash_trk_late(&w, 35995);
    CHECK(!dash_trk_late(&w, 5), "the hour's turn: 3599.5 s, then 0.5 s, newer");
    CHECK(dash_trk_late(&w, 35999), "and 3599.9 s after it, late");
    DashTrk z = {};
    for (int i = 0; i < 50; i++) CHECK(!dash_trk_late(&z, 777), "a clock that never moves: every report taken");
}

// A drone flies straight east at 6 m/s, a fix a second. Node A hears each fix at once; node B
// hears the same fixes and its reports come 1.5-2.5 s late, in among A's. With its fix times
// the path never steps back; without them (an old node) the path is as it arrives.
static void testZigzag()
{
    std::mt19937 r(7);
    for (int withTimes = 0; withTimes < 2; withTimes++) {
        DashTrk t = {};
        struct Rep { double at; int fix; };
        std::vector<Rep> reps;
        for (int f = 0; f < 120; f++) {
            reps.push_back({f * 1.0, f});
            reps.push_back({f * 1.0 + 1.5 + (r() % 1000) / 1000.0, f});
        }
        std::sort(reps.begin(), reps.end(), [](const Rep &a, const Rep &b) { return a.at < b.at; });
        double lastEast = -1e9;
        int back = 0;
        for (const Rep &e : reps) {
            uint16_t ds = withTimes ? (uint16_t)((600 + e.fix * 10) % 36000) : 0xFFFF;
            if (dash_trk_late(&t, ds)) continue;
            double la, lo;
            at(e.fix * 6.0, 0, la, lo);
            dash_trk_add(&t, la, lo, (uint32_t)(e.at * 1000) + 1, ra);
        }
        for (uint32_t k = 0; k < t.n; k++) {
            double e = eastOf(t.pt[k]);
            if (e < lastEast - 0.5) back++;
            lastEast = e;
        }
        if (withTimes) CHECK(back == 0 && t.n >= 119, "fix times: the path never steps back (%d back, %u points)", back, t.n);
        else CHECK(back > 20, "no fix times (an old node): the path zigzags as reports arrive (%d back): what drone-mesh-mapper draws", back);
        dash_trk_free(&t, free);
    }
}

static void testThin()
{
    DashTrk t = {};
    double la, lo;
    uint32_t ms = 1;
    for (int i = 0; i < DASH_TRK_MAX; i++, ms += 1000) {
        at(i * 4.0, 0, la, lo);
        // one unseen stretch, early, onto a point the thinning drops: its mark goes to the next
        dash_trk_add(&t, la, lo, i == 101 ? ms + 20000 : ms, ra);
        if (i == 101) ms += 20000;
    }
    CHECK(t.n == DASH_TRK_MAX && t.cap == DASH_TRK_MAX, "full: %u points, room for %u", t.n, t.cap);
    int gaps = 0;
    for (uint32_t k = 0; k < t.n; k++) gaps += t.pt[k].gap;
    CHECK(gaps == 1, "one unseen stretch (%d)", gaps);
    at(DASH_TRK_MAX * 4.0, 0, la, lo);
    dash_trk_add(&t, la, lo, ms, ra);
    CHECK(t.n < DASH_TRK_MAX && t.n > DASH_TRK_MAX * 7 / 10, "one more: the older half thinned (%u)", t.n);
    CHECK(fabs(eastOf(t.pt[0])) < 0.5, "the takeoff stays the first point (%.1f m)", eastOf(t.pt[0]));
    CHECK(fabs(eastOf(t.pt[t.n - 1]) - DASH_TRK_MAX * 4.0) < 0.5, "the newest the last");
    gaps = 0;
    for (uint32_t k = 0; k < t.n; k++) gaps += t.pt[k].gap;
    CHECK(gaps == 1, "the unseen stretch still marked (%d)", gaps);
    double last = -1;
    bool order = true;
    for (uint32_t k = 0; k < t.n; k++) {
        if (eastOf(t.pt[k]) <= last) order = false;
        last = eastOf(t.pt[k]);
    }
    CHECK(order, "in order");
    for (int i = 0; i < 5 * DASH_TRK_MAX; i++, ms += 1000) {
        at(DASH_TRK_MAX * 4.0 + (i + 1) * 4.0, 0, la, lo);
        dash_trk_add(&t, la, lo, ms, ra);
    }
    CHECK(t.n <= DASH_TRK_MAX && fabs(eastOf(t.pt[0])) < 0.5, "six times the room: still the whole flight from takeoff (%u points)", t.n);
    dash_trk_free(&t, free);
}

static void testNoMemory()
{
    DashTrk t = {};
    double la, lo;
    s_budget = 0;
    at(0, 0, la, lo);
    dash_trk_add(&t, la, lo, 1, raLimited);
    CHECK(t.n == 0 && t.flights == 1, "no memory at all: no point, the flight still begun");
    s_budget = 200 * sizeof(DashTrkPt);
    for (int i = 0; i < 2000; i++) {
        at(i * 5.0, 0, la, lo);
        dash_trk_add(&t, la, lo, 1000 + i * 1000, raLimited);
    }
    CHECK(t.cap <= 200 && t.n <= t.cap && t.n > 50, "memory for 200 points: %u points in room for %u", t.n, t.cap);
    CHECK(fabs(eastOf(t.pt[0])) < 0.5 && fabs(eastOf(t.pt[t.n - 1]) - 1999 * 5.0) < 0.5, "takeoff to the newest fix, coarser");
    dash_trk_free(&t, free);
}

// Two hours, a fix a second, flying a figure eight of about 400 m at 8 m/s with pauses and
// unseen stretches: the path keeps its takeoff, its last fix, never holds more than its room,
// and every point is on the flight.
static void testLongFlight()
{
    std::mt19937 r(11);
    DashTrk t = {};
    double la, lo, worst = 0;
    uint32_t ms = 1;
    double s = 0;   // metres along the eight
    for (int i = 0; i < 7200; i++) {
        bool hover = (i / 300) % 4 == 3;
        if (!hover) s += 8;
        double a = s / 200.0;
        double e = 200 * sin(a), n = 100 * sin(2 * a);
        at(e, n, la, lo);
        uint32_t step = (r() % 100) < 2 ? 15000 : 1000;   // now and then 15 s unseen
        ms += step;
        dash_trk_add(&t, la, lo, ms, ra);
        if (i == 0) CHECK(t.n == 1, "takeoff");
    }
    CHECK(t.flights == 1, "one flight (%u)", t.flights);
    CHECK(t.n <= DASH_TRK_MAX && t.n > 1000, "%u points", t.n);
    double e0 = eastOf(t.pt[0]);
    CHECK(fabs(e0 - 200 * sin(8 / 200.0)) < 0.5, "the first point is the takeoff");
    CHECK(fabs(t.pt[t.n - 1].lat7 / 1e7 - la) < 2e-7 && fabs(t.pt[t.n - 1].lon7 / 1e7 - lo) < 2e-7, "the last is the last fix");
    for (uint32_t k = 0; k < t.n; k++) {
        double e = eastOf(t.pt[k]), n = (t.pt[k].lat7 / 1e7 - LAT0) * 111195.0;
        // on the eight: n = 100 sin(2a) where e = 200 sin(a)
        double best = 1e9;
        for (int j = 0; j < 2000; j++) {
            double a = j * (2 * M_PI / 2000);
            double d = hypot(e - 200 * sin(a), n - 100 * sin(2 * a));
            if (d < best) best = d;
        }
        if (best > worst) worst = best;
    }
    CHECK(worst < 2.0, "every point on the flight (worst %.2f m off)", worst);
    dash_trk_free(&t, free);
}

int main()
{
    testMove();
    testFlightGap();
    testGapMark();
    testLate();
    testZigzag();
    testThin();
    testNoMemory();
    testLongFlight();
    printf("%ld checks, %ld failed\n", checks, fails);
    return fails ? 1 : 0;
}
