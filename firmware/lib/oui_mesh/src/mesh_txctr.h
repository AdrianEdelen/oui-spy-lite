#pragma once
// mesh_txctr.h - the fleet key's send counter (mesh.cpp keyTxCtr): plain functions, nothing from
// Arduino, so the host tests check them (test/host/mesh_txctr_test.cpp).
//
// Every signed command carries its commander's counter. A node keeps the highest counter it has
// taken from each commander (its NVS mk_rx) and refuses any not above it: ack status 3, "replayed
// (old counter)". The Recon kept its counter in NVS alone (mk_tx), so whatever empties NVS
// (SETTINGS > RESET > RESET ALL, an erase over USB) put it back at 0, and an NVS too full to take
// the save (the bench Recon's on 2026-11-20: the Detector's filters and devices filled it) put it
// back at the last counter it took on every restart. Every node that had taken more from the Recon
// then refused all of its commands, update offers included, until the counter climbed past that
// node's number again: a node that had taken a thousand waited for a thousand more. Typing the
// same fleet key on the node again clears nothing (meshSetKey returns when the key is unchanged).
//
// So the counter never stands below the seconds since 2026-01-01 UTC: this build's time when the
// Recon starts, the clock's at every send once the phone or a GPS fix has set it (rb_gps.cpp). A
// command's rounds keep the next one waiting (about 4 s for a short one), so the counter keeps
// pace with the clock instead of running ahead of it. A counter started after a reset is above
// every one this Recon sent before as soon as the clock is set; before that, above those sent
// before this build. While NVS stays full every restart is such a reset: commands before the
// clock is set can be refused, never after. Seconds since 2026 fit 32 bits until 2162; a clock
// past 2100 is wrong and never used.
#include <stdint.h>

#define MESH_TXCTR_EPOCH 1767225600LL       // 2026-01-01 00:00:00 UTC
#define MESH_TXCTR_CLOCK_MAX 4102444800LL   // 2100-01-01 00:00:00 UTC

// The floor a clock reading (seconds since 1970) gives: 0 for a clock not set (it reads 1970 plus
// the time since the start), one more than a day before this build (a build machine's clock a
// little fast is not a clock not set), or one past 2100. buildUnix 0: no build time to compare.
static inline uint32_t mesh_txctr_floor(int64_t unixS, int64_t buildUnix)
{
    if (unixS < MESH_TXCTR_EPOCH || unixS >= MESH_TXCTR_CLOCK_MAX) return 0;
    if (buildUnix > 0 && unixS < buildUnix - 86400) return 0;
    return (uint32_t)(unixS - MESH_TXCTR_EPOCH);
}

// The counter at the start: the one saved, or this build's time if that is higher.
static inline uint32_t mesh_txctr_start(uint32_t saved, int64_t buildUnix)
{
    uint32_t f = mesh_txctr_floor(buildUnix, buildUnix);
    return saved > f ? saved : f;
}

// The counter for the next signed command: one above the last, or the clock's floor if that is
// higher. Never back to 0 (a node takes no counter of 0).
static inline uint32_t mesh_txctr_next(uint32_t last, uint32_t floor)
{
    uint32_t n = last == UINT32_MAX ? last : last + 1;
    return floor > n ? floor : n;
}
