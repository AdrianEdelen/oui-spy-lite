// ms_time_test: millis() times on a unit left running (lib/recon_shell/src/ms_time.h). A wait set a
// bounded time ahead reads as ahead until its time and as over from then on, however long ago (past
// the 24.8 days where a signed difference reads it as ahead again, to 49.7 days less its bound),
// from starts all over the clock and across its wrap; 0 is never ahead; ms_since is right to 49.7
// days less its bound and 0 for a time a little ahead; ms_stamp, a time kept where 0 says never, has
// no age in the millisecond it is taken.
#include <cstdint>
#include <cstdio>
#include <initializer_list>

#include "ms_time.h"

static int checks = 0, fails = 0;
static void check(bool c, const char *what, uint32_t a, uint32_t b)
{
    checks++;
    if (c) return;
    fails++;
    if (fails <= 20) printf("FAIL %s (%u, %u)\n", what, (unsigned)a, (unsigned)b);
}

int main()
{
    const uint32_t max = 600000u;
    for (uint32_t s : { 1u, 5000u, 0x7fffffffu - 3000u, 0x80000000u, 0xffffffffu - 4000u, 0xffffffffu, 123456789u }) {
        for (uint32_t ahead : { 1u, 300u, 8000u, 120000u, max }) {
            uint32_t at = s + ahead;
            if (!at) continue;                                   /* (0 is none) */
            check(ms_ahead(at, s, max), "ahead when set", at, s);
            check(ms_ahead(at, at - 1u, max), "ahead a millisecond before", at, at - 1u);
            check(!ms_ahead(at, at, max), "over at its time", at, at);
            for (uint64_t later = 1; later < 0x100000000ull - max; later = later * 3 + 7)
                check(!ms_ahead(at, (uint32_t)(at + later), max), "over long after", at, (uint32_t)(at + later));
            check(!ms_ahead(at, at + 0x7fffffffu, max), "over 24.8 days on", at, at + 0x7fffffffu);
            check(!ms_ahead(at, at + 0x80000001u, max), "over just past 24.8 days", at, at + 0x80000001u);
            check(!ms_ahead(at, at + 0xffffffffu - max, max), "over 49.7 days on, less the bound", at, at + 0xffffffffu - max);
        }
        check(!ms_ahead(0, s, max), "0 never ahead", 0, s);
        for (uint64_t ago = 0; ago < 0x100000000ull - max; ago = ago * 3 + 1)
            check(ms_since(s + (uint32_t)ago, s, max) == (uint32_t)ago, "since", s, (uint32_t)ago);
        for (uint32_t a : { 1u, 50u, max })
            check(ms_since(s, s + a, max) == 0, "a little ahead: 0", s, a);
    }
    /* a time kept for later (0 says never): its age in the same millisecond is 0, even or odd, so what
     * it holds is not over as it begins (a loop's pass is far under a millisecond) */
    for (uint32_t s : { 1u, 2u, 3u, 1000u, 1001u, 0x7ffffffeu, 0x80000000u, 0xfffffffeu, 0xffffffffu }) {
        check(ms_stamp(s) == s && s - ms_stamp(s) == 0, "a stamp's age as it is taken", s, ms_stamp(s));
        for (uint32_t ago : { 0u, 1u, 3999u }) check(s + ago - ms_stamp(s) < 4000u, "held", s, ago);
        check(!(s + 4000u - ms_stamp(s) < 4000u), "let go", s, 4000u);
    }
    check(ms_stamp(0) == 1u, "never 0", 0, ms_stamp(0));
    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
