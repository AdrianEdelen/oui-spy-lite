/* sd_zeros_core.h - the card as FatFs writes it, for one thing that takes long (map_tiles.cpp, sdMount; tested on the
 * host, test/host/sd_zeros_test.cpp).
 *
 * FatFs clears a new folder's cluster a sector at a time: 64 KB on a card of 64 GB and up, 128 writes of some 6 ms each,
 * which the card log's new session does at every start. Here a sector of zeros waits for the next one; a run of them goes
 * out in a few long writes, before anything else is done on the card: the next read, another write, a sync. FatFs ends
 * whatever it does with a sync, so nothing waits longer than its call lasts. */
#pragma once
#include <stdint.h>

/* Disk: bool zeros(at, n): n sectors of zeros written from at on.
 * Every one of these: false, the card failed, be it with what had waited. */
struct SdZeros {
    uint32_t at = 0, n = 0;                                 /* the run that waits */

    static bool zero(const uint8_t *b)                      /* a sector of nothing else */
    {
        for (int i = 0; i < 512; ++i)
            if (b[i]) return false;
        return true;
    }
    template <class Disk> bool settle(Disk &d)              /* before a read and a sync */
    {
        const uint32_t k = n;
        n = 0;
        return !k || d.zeros(at, k);
    }
    /* Before a write. *waits: it is zeros, and goes out with the run: not to be written. */
    template <class Disk> bool write(Disk &d, const uint8_t *b, uint32_t sector, uint32_t count, bool *waits)
    {
        *waits = count == 1 && zero(b);
        if (*waits && n && sector == at + n) {
            ++n;
            return true;
        }
        const bool ok = settle(d);
        if (*waits) at = sector, n = 1;
        return ok;
    }
};
