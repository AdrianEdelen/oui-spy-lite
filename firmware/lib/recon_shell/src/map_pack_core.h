/**
 * map_pack_core.h - finding a tile's place in a map pack's index (map_tiles.cpp): plain C++, no hardware,
 * tested on the host (test/host/map_pack_test.cpp).
 *
 * A pack's index is its tiles' keys in order (zoom, x, y), read off the card a block at a time. Which block
 * a key is in is found by halves from the blocks' first keys, and each of those is read off the card the
 * first time it is asked for and kept. All of them used to be read as the card was mounted, one read each
 * at 4.5 ms: with 13 packs (307,142 tiles, 1,206 blocks) the first mount held the shell's loop 5.4 s, just
 * as the menu came up. A search asks for log2(blocks) of them, 7 or 8, and the next one near it for none.
 *
 * at(b, &key): block b's first key; false when it could not be read.
 */
#pragma once

#include <stdint.h>

#define PACK_ZOOM(key) ((int)((key) >> 48 & 0xff))

/* The block key is in, if the pack has it: the last of the ns whose first key is at or under it (the first
 * block for a key under them all). False: one of them could not be read. */
template <typename At> static inline bool pack_block_of(uint32_t ns, uint64_t key, At at, uint32_t *b)
{
    uint32_t lo = 0, hi = ns;
    while (hi - lo > 1) {
        const uint32_t mid = lo + (hi - lo) / 2;
        uint64_t k;
        if (!at(mid, &k)) return false;
        (k <= key ? lo : hi) = mid;
    }
    *b = lo;
    return ns > 0;
}

/* A key from the middle of the pack's deepest zoom z (its blocks that start at it), for a first look at what
 * the card has; *key is left alone when no block starts there (the zoom's few tiles share a block with the one
 * above) or one could not be read. */
template <typename At> static inline void pack_middle_of(uint32_t ns, int z, At at, uint64_t *key)
{
    uint32_t lo = 0, hi = ns;                       /* the first block that starts at z or deeper */
    uint64_t k;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (!at(mid, &k)) return;
        if (PACK_ZOOM(k) >= z) hi = mid;
        else lo = mid + 1;
    }
    if (lo < ns && at((lo + ns - 1) / 2, &k)) *key = k;
}
