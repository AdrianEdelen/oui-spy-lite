// map_pack_test: a tile's place in a map pack's index (lib/recon_shell/src/map_pack_core.h), each block's
// first key read only when a search asks for it. Against packs made at random: every key of a pack found in
// its own block, keys it does not have put where they would be, the same block as a search over every block's
// first key read beforehand (how it was); at most log2(blocks) reads a search, none for the next tile beside
// it; the middle of the deepest zoom the same as before; a read that fails says so and is asked again.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <random>
#include <set>
#include <vector>

#include "map_pack_core.h"

static int fails = 0, checks = 0;
#define CHECKF(c, ...)                                              \
    do {                                                            \
        checks++;                                                   \
        if (!(c)) {                                                 \
            fails++;                                                \
            if (fails < 20) {                                       \
                printf("FAIL %s:%d %s: ", __FILE__, __LINE__, #c);  \
                printf(__VA_ARGS__);                                \
                printf("\n");                                       \
            }                                                       \
        }                                                           \
    } while (0)

static const uint32_t BLOCK = 256;
static uint64_t key_of(int z, long x, long y) { return (uint64_t)z << 48 | (uint64_t)x << 24 | (uint64_t)y; }

// a pack as the card has it, its blocks' first keys behind a reader that counts and can fail
struct Pack {
    std::vector<uint64_t> k;
    std::vector<uint64_t> sparse;
    int reads = 0, failAt = -1;          // the read that fails (counting from 0), -1 none
    uint32_t ns() const { return (uint32_t)((k.size() + BLOCK - 1) / BLOCK); }
    void fresh() { sparse.assign(ns(), ~0ULL); reads = 0; failAt = -1; }
    bool at(uint32_t b, uint64_t *key)
    {
        if (b >= ns()) { CHECKF(false, "asked for block %u of %u", b, ns()); return false; }
        if (sparse[b] == ~0ULL) {
            if (reads++ == failAt) return false;
            sparse[b] = k[b * BLOCK];
        }
        *key = sparse[b];
        return true;
    }
};

// the search as it was, over every block's first key
static uint32_t old_block(const Pack &p, uint64_t key)
{
    uint32_t lo = 0, hi = p.ns();
    while (hi - lo > 1) {
        uint32_t mid = (lo + hi) / 2;
        (p.k[mid * BLOCK] <= key ? lo : hi) = mid;
    }
    return lo;
}
// and the middle of the deepest zoom
static uint64_t old_middle(const Pack &p)
{
    uint64_t key = p.k.back();
    int zd = (int)(p.k.back() >> 48 & 0xff), a = -1, b = -1;
    for (uint32_t i = 0; i < p.ns(); ++i)
        if ((int)(p.k[i * BLOCK] >> 48 & 0xff) == zd) {
            if (a < 0) a = (int)i;
            b = (int)i;
        }
    if (a >= 0) key = p.k[(uint32_t)((a + b) / 2) * BLOCK];
    return key;
}

static Pack make(std::mt19937 &g, int z0, int z1, long side, double have)
{
    Pack p;
    std::uniform_real_distribution<double> u(0, 1);
    for (int z = z0; z <= z1; ++z) {
        const long w = std::max(1L, side >> (z1 - z)), x0 = 4000L << (z - z0), y0 = 6000L << (z - z0);
        for (long x = x0; x < x0 + w; ++x)
            for (long y = y0; y < y0 + w; ++y)
                if (u(g) < have) p.k.push_back(key_of(z, x, y));
    }
    if (p.k.empty()) p.k.push_back(key_of(z0, 4000, 6000));
    std::sort(p.k.begin(), p.k.end());
    p.fresh();
    return p;
}

static int bits(uint32_t n) { int b = 0; while ((1u << b) < n) ++b; return b; }

int main()
{
    std::mt19937 g(20261212);
    int packs = 0, worst = 0;
    long searches = 0, readsAll = 0;
    for (int round = 0; round < 60; ++round) {
        const int z0 = 8 + (int)(g() % 5), z1 = z0 + (int)(g() % 5);
        const long side = 1 + (long)(g() % 220);
        Pack p = make(g, z0, z1, side, round % 3 ? 1.0 : 0.6);
        packs++;
        const uint32_t ns = p.ns();
        auto at = [&p](uint32_t b, uint64_t *k) { return p.at(b, k); };

        for (int i = 0; i < 200; ++i) {
            const size_t j = g() % p.k.size();
            uint64_t key = p.k[j];
            if (i % 3 == 1) key += 1 + g() % 3;                 // most likely not there
            if (i % 50 == 2) key = p.k[0] - 1 - g() % 1000;     // under them all
            p.fresh();
            uint32_t b = 12345;
            CHECKF(pack_block_of(ns, key, at, &b), "nothing failed");
            CHECKF(b == old_block(p, key), "block %u, was %u", b, old_block(p, key));
            if (i % 3 != 1 && i % 50 != 2) CHECKF(b == j / BLOCK, "key %zu in block %u", j, b);
            CHECKF(p.reads <= bits(ns), "%d reads for %u blocks", p.reads, ns);
            worst = std::max(worst, p.reads);
            searches++;
            readsAll += p.reads;
            const int r = p.reads;                              // the tile beside it: its blocks are known
            if (j + 1 < p.k.size() && (j + 1) / BLOCK == j / BLOCK && i % 3 == 0 && i % 50 != 2) {
                CHECKF(pack_block_of(ns, p.k[j + 1], at, &b) && b == j / BLOCK, "the one beside it");
                CHECKF(p.reads == r, "%d more reads", p.reads - r);
            }
        }

        // a whole view after another: each block's first key read once at most
        p.fresh();
        for (int i = 0; i < 3000; ++i) {
            uint32_t b;
            pack_block_of(ns, p.k[g() % p.k.size()], at, &b);
        }
        CHECKF(p.reads <= (int)ns, "%d reads for %u blocks", p.reads, ns);

        // the middle of the deepest zoom
        p.fresh();
        uint64_t mid = p.k.back();
        pack_middle_of(ns, PACK_ZOOM(p.k.back()), at, &mid);
        CHECKF(mid == old_middle(p), "the middle %llx, was %llx", (unsigned long long)mid, (unsigned long long)old_middle(p));
        CHECKF(p.reads <= bits(ns) + 2, "%d reads for the middle of %u", p.reads, ns);

        // a read that fails: said, nothing kept of it, and the next search reads it
        if (ns > 2) {
            const size_t j = g() % p.k.size();
            for (int f = 0; f < bits(ns); ++f) {
                p.fresh();
                p.failAt = f;
                uint32_t b = 777;
                const bool ok = pack_block_of(ns, p.k[j], at, &b);
                CHECKF(ok == (p.reads <= f), "the failed read %d of %d said", f, p.reads);
                if (!ok) CHECKF(b == 777, "no block given");
                CHECKF(pack_block_of(ns, p.k[j], at, &b) && b == j / BLOCK, "asked again");
            }
            p.fresh();
            p.failAt = 0;
            uint64_t m = 42;
            pack_middle_of(ns, PACK_ZOOM(p.k.back()), at, &m);
            CHECKF(m == 42, "left alone");
        }
    }
    // none, one, two blocks
    {
        uint32_t b = 9;
        auto none = [](uint32_t, uint64_t *) { CHECKF(false, "nothing to read"); return false; };
        CHECKF(!pack_block_of(0, 5, none, &b), "an empty pack has no block");
        CHECKF(pack_block_of(1, 5, none, &b) && b == 0, "one block: no read");
        auto two = [](uint32_t i, uint64_t *k) { *k = i ? 100 : 0; return true; };
        CHECKF(pack_block_of(2, 99, two, &b) && b == 0, "under the second");
        CHECKF(pack_block_of(2, 100, two, &b) && b == 1, "the second's first");
    }
    printf("%d checks, %d failed: %d packs, %ld searches, %.1f reads each, %d at most\n", checks, fails, packs, searches,
           (double)readsAll / searches, worst);
    return fails ? 1 : 0;
}
