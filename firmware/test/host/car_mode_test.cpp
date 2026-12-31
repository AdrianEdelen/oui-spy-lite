// car_mode_test.cpp - CAR MODE's pure part (lib/recon_shell/src/car_mode_core.h): the Recon plugging itself in again for
// a car's radio whose Android came up after its port did, or whose app is gone, at its three times each and never while
// the app has it open, nothing at all while the switch is off; and how it knows that somebody reads its port.
//
//   test/host/run_tests.sh
#include "car_mode_core.h"

#include <stdio.h>

#include <vector>

static int checks, fails;
#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        ++checks;                                                          \
        if (!(cond)) {                                                     \
            ++fails;                                                       \
            printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond);         \
            printf(__VA_ARGS__);                                           \
            printf("\n");                                                  \
        }                                                                  \
    } while (0)

/* The Recon plugging itself in again for a radio whose Android came up after its port did, or whose app is gone. */
static void test_replug(void)
{
    auto run = [](bool on, uint32_t t0, auto host, auto open, uint32_t ms, uint32_t back = 1500) {
        replug_t r = {};
        std::vector<uint32_t> at;
        for (uint32_t t = 0; t < ms; t += 20) {
            const bool ours = !at.empty() && t - at.back() < back;          /* off the line, then set up anew */
            if (rp_tick(&r, on, host(t) && !ours, !ours && open(t, at), t0 + t)) at.push_back(t);
        }
        return at;
    };
    const auto yes = [](uint32_t) { return true; };
    using V = std::vector<uint32_t>;
    const auto never = [](uint32_t, const V &) { return false; };
    for (uint32_t t0 : { 0u, 5000u, 0xFFFFFFFFu - 50000u }) {               /* (the clock's turn after 49 days in it) */
        CHECK(run(true, t0, yes, never, 900000) == V({ 40000, 75000, 130000 }), "three times");
        CHECK(run(false, t0, yes, never, 900000).empty(), "switched off");
        CHECK(run(true, t0, [](uint32_t) { return false; }, never, 900000).empty(), "no host");
        /* the app opens for the first one: no second */
        CHECK(run(true, t0, yes, [](uint32_t t, const V &at) { return !at.empty() && t > at[0] + 5000; }, 900000) == V({ 40000 }), "it opens");
        /* open for hours: never */
        CHECK(run(true, t0, yes, [](uint32_t t, const V &) { return t > 8000; }, 7200000).empty(), "open");
        /* the radio sleeps and wakes: from the start again */
        const V two = run(true, t0, [](uint32_t t) { return t < 300000 || t >= 400000; }, [](uint32_t t, const V &) { return t > 4000 && t < 300000; }, 900000);
        CHECK(two == V({ 440000, 475000, 530000 }), "awake again: %zu", two.size());

        /* the app was open and is gone, the radio still there: back at the first one, and the same each time it goes */
        const auto gone = [](uint32_t t, const V &at) {
            if (t < 8000) return false;
            if (t < 200000) return true;                                    /* ended at 200 s ... */
            if (at.empty() || t < at[0] + 9000) return false;               /* ... back 9 s after the Recon came again ... */
            if (t < 600000) return true;                                    /* ... ended at 600 s */
            return at.size() > 1 && t > at[1] + 9000;
        };
        const V g = run(true, t0, yes, gone, 1200000);
        CHECK(g.size() == 2 && g[0] - 199980 == 20000 && g[1] - 599980 == 20000, "gone twice: %zu, %u", g.size(), g.empty() ? 0 : g[0]);
        /* ... or for good (a serial monitor closed on a desk): three times, then left alone */
        const V shut = run(true, t0, yes, [](uint32_t t, const V &) { return t > 8000 && t <= 100000; }, 1200000);
        CHECK(shut == V({ 120000, 160000, 250000 }), "closed by hand: %zu", shut.size());
        /* a moment's gap in the reading is nothing */
        CHECK(run(true, t0, yes, [](uint32_t t, const V &) { return t > 8000 && t % 60000 > 15000; }, 900000).empty(), "gaps of 15 s");

        /* a host that takes longer to come back than its going is told by: not without end */
        const V slow = run(true, t0, yes, never, 7200000, 9000);
        CHECK(slow.size() == RP_VAIN, "a slow host: %zu", slow.size());
        /* ... nor one whose own reset passes for a moment's reading, each time it is plugged in */
        const V blip = run(true, t0, yes, [](uint32_t t, const V &at) { return !at.empty() && t - at.back() > 4000 && t - at.back() < 7000; }, 7200000);
        CHECK(blip.size() == RP_VAIN, "a moment each time: %zu", blip.size());
        /* ... and the next start of the car counts from the beginning */
        const V next = run(true, t0, [](uint32_t t) { return t < 7200000 || t >= 7260000; }, never, 7600000, 9000);
        CHECK(next.size() > RP_VAIN && next[RP_VAIN] == 7300000, "the next start: %zu", next.size());
    }
    for (size_t i = 1; i < RP_TIMES; i++)
        CHECK(k_rpAt[i] - k_rpAt[i - 1] >= RP_GAP_MS && k_rpShut[i] - k_rpShut[i - 1] >= RP_GAP_MS, "room for the app to open");
}

/* The port itself, as far as this goes: one packet, fetched by a host that reads; a host's reset may empty it too.
 * tokens: whether this port says that it was asked, or only its packet tells. busy: of 100 looks, so many find it full
 * again already while much is being sent. */
static void test_reads(bool tokens)
{
    auto run = [tokens](uint32_t t0, auto host, auto reads, auto reset, uint32_t ms, unsigned busy = 0) {
        reads_t r = {};
        std::vector<uint32_t> turns;                                        /* when the answer changed, and how many were sent */
        bool was = false, full = false, asked = false;
        uint32_t sent = 0, rnd = 12345;
        for (uint32_t t = 0; t < ms; t++) {
            if (host(t) && reads(t)) {
                full = false;
                asked = tokens;
            }
            if (reset(t)) full = false;
            if (t % 20) continue;                                           /* (a pass of the loop) */
            rnd = rnd * 1103515245u + 12345u;
            bool send;
            const bool is = rd_tick(&r, host(t), !full && rnd / 65536 % 100 >= busy, asked, t0 + t, &send);
            asked = false;
            if (send) {
                full = true;
                sent++;
            }
            if (is != was) turns.push_back(t);
            was = is;
        }
        turns.push_back(sent);
        return turns;
    };
    const auto yes = [](uint32_t) { return true; };
    const auto no = [](uint32_t) { return false; };
    for (uint32_t t0 : { 0u, 0xFFFFFFFFu - 9000u }) {
        /* the app open and as much sent as goes, for hours: it never passes for closed */
        CHECK(run(t0, yes, yes, no, 7200000, 90).size() == 2, "a full stream");
        /* a host that only came: never, and one packet waits for it, not one a second */
        auto v = run(t0, yes, no, no, 600000);
        CHECK(v.size() == 1 && v[0] == 1, "nobody: %zu turns, %u sent", v.size(), v.back());
        /* its resets as it sets the port up, and one later, pass for nothing */
        v = run(t0, yes, no, [](uint32_t t) { return t == 100 || t == 300 || t == 5100 || t == 60100; }, 600000);
        CHECK(v.size() == 1, "resets: %zu turns", v.size());
        /* read from 10 s on: known within a few seconds, and that it is over as soon */
        v = run(t0, yes, [](uint32_t t) { return t >= 10000 && t < 100000; }, no, 200000);
        CHECK(v.size() == 3 && v[0] <= 12500 && v[1] >= 101000 && v[1] <= 104500, "read for a while: %zu, %u, %u", v.size(), v[0], v.size() > 1 ? v[1] : 0);
        /* the host gone: at once */
        v = run(t0, [](uint32_t t) { return t < 50000; }, yes, no, 100000);
        CHECK(v.size() == 3 && v[0] <= 6000 && v[1] == 50000, "gone: %zu, %u, %u", v.size(), v[0], v.size() > 1 ? v[1] : 0);
        /* a reader that stops for two seconds now and then still reads */
        v = run(t0, yes, [](uint32_t t) { return t % 20000 > 1500; }, no, 300000);
        CHECK(v.size() == 2, "a reader that stops for a moment: %zu turns", v.size());
        /* and while a port is being set up, what it asks is nobody's reading */
        v = run(t0, yes, [](uint32_t t) { return t < 2500; }, no, 60000);
        CHECK(v.size() == 1, "set up: %zu turns", v.size());
    }
}

int main()
{
    test_replug();
    test_reads(true);
    test_reads(false);
    /* switched on with the radio long there: at once, then at the times that are left; long after them one by one */
    replug_t r = {};
    int n = 0;
    for (uint32_t t = 0; t < 300000; t += 20) n += rp_tick(&r, t >= 60000, true, false, t);
    CHECK(n == 3, "switched on late: %d times", n);
    r = {};
    std::vector<uint32_t> at;
    for (uint32_t t = 0; t < 900000; t += 20)
        if (rp_tick(&r, t >= 600000, at.empty() || t - at.back() > 1500, false, t)) at.push_back(t);
    CHECK(at == std::vector<uint32_t>({ 600000, 630000, 660000 }), "switched on very late: %zu", at.size());
    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
