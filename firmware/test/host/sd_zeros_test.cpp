// sd_zeros_test.cpp - runs of zero sectors written at once (lib/recon_shell/src/sd_zeros_core.h): a disk written through
// it against one written straight, whatever is read in between, and the same after every sync; a folder's cluster
// cleared in one go; a card that fails.
//
//   test/host/run_tests.sh
#include "sd_zeros_core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

enum { SECTORS = 400 };
struct Disk {
    std::vector<uint8_t> b = std::vector<uint8_t>(SECTORS * 512, 0xee);
    int writes = 0;
    bool broken = false;
    bool put(const uint8_t *s, uint32_t at, uint32_t n)
    {
        ++writes;
        if (broken) return false;
        memcpy(b.data() + at * 512, s, n * 512);
        return true;
    }
    bool zeros(uint32_t at, uint32_t n)
    {
        ++writes;
        if (broken) return false;
        CHECK(n && at + n <= SECTORS, "%u sectors at %u", n, at);
        memset(b.data() + at * 512, 0, n * 512);
        return true;
    }
};

int main()
{
    srand(1);
    for (int round = 0; round < 300; ++round) {
        Disk is, want;
        SdZeros z;
        uint32_t next = 0;
        for (int op = 0; op < 200; ++op) {
            const int what = rand() % 10;
            uint32_t at = rand() % 3 ? next : (uint32_t)(rand() % SECTORS), n = rand() % 4 ? 1 : 1 + (uint32_t)(rand() % 8);
            if (at + n > SECTORS) at = SECTORS - n;
            std::vector<uint8_t> s(n * 512);
            if (what < 7) {                                             /* a write, mostly of zeros, mostly right after the last */
                if (rand() % 4 == 0) s[(size_t)rand() % s.size()] = (uint8_t)(1 + rand() % 255);
                bool waits = true;
                CHECK(z.write(is, s.data(), at, n, &waits), "a write failed");
                if (!waits) is.put(s.data(), at, n);
                want.put(s.data(), at, n);
                next = at + n;
            } else if (what < 9) {                                      /* a read */
                CHECK(z.settle(is), "a read failed");
                CHECK(!memcmp(is.b.data() + at * 512, want.b.data() + at * 512, n * 512), "round %d: %u sectors at %u read wrong", round, n, at);
            } else {
                CHECK(z.settle(is), "a sync failed");
                CHECK(is.b == want.b && !z.n, "round %d: not the same after a sync", round);
            }
        }
        z.settle(is);
        CHECK(is.b == want.b, "round %d: not the same in the end", round);
    }
    {
        Disk d;
        SdZeros z;
        const std::vector<uint8_t> none(512);
        std::vector<uint8_t> entry(512);
        entry[0] = '.';
        bool waits;
        for (uint32_t i = 0; i < 128; ++i) CHECK(z.write(d, none.data(), 100 + i, 1, &waits) && waits, "sector %u does not wait", i);
        CHECK(!d.writes, "%d writes before the run is over", d.writes);
        CHECK(z.write(d, entry.data(), 100, 1, &waits) && !waits, "the folder's first entries wait");
        CHECK(d.writes == 1 && !z.n, "%d writes for the cluster", d.writes);
        d.broken = true;
        CHECK(z.write(d, none.data(), 7, 1, &waits) && waits, "nothing is written yet, and it failed");
        CHECK(!z.settle(d), "a card that fails is not told");
        CHECK(z.settle(d), "and told again, with nothing left to write");
        z.write(d, none.data(), 7, 1, &waits);
        CHECK(!z.write(d, none.data(), 70, 1, &waits) && waits && z.at == 70 && z.n == 1, "the run before it failed, and the next is not kept");
    }
    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
