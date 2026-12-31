#pragma once
// flood_core.h - the ESP-NOW mesh's flood rules (mesh.cpp), as plain functions for the host tests
// (test/host/flood_core_test.cpp): the (origin, seq) duplicate cache, the hop limit, and the managed
// flood's relay (who waits how long, and when enough others carried a frame for ours to be dropped).
// mesh.cpp calls these and nothing else for them; moved here unchanged on 2026-12-09 for the mesh
// detect's relay tests.
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

// One entry of the duplicate cache. copies: how many other copies of the frame were heard since.
struct FloodSeen { uint8_t origin[6]; uint8_t seq; uint32_t ts; bool live; volatile uint8_t copies; };

// True if (origin, seq) was already taken within ttlMs: the caller drops the frame (and the entry
// counts the copy). Else claims a slot and returns false. The whole table is searched for a hit
// before any slot is claimed, so a fresh entry stored behind a free or expired slot is still found;
// with no free slot the oldest goes.
static inline bool flood_seen(FloodSeen* t, int n, const uint8_t* origin, uint8_t seq, uint32_t now, uint32_t ttlMs) {
    int freeSlot = -1, oldest = -1;
    uint32_t oldestAge = 0;
    for (int i = 0; i < n; i++) {
        if (!t[i].live) { if (freeSlot < 0) freeSlot = i; continue; }
        uint32_t age = now - t[i].ts;   // wrap-safe
        if (age >= ttlMs) { if (freeSlot < 0) freeSlot = i; continue; }
        if (t[i].seq == seq && memcmp(t[i].origin, origin, 6) == 0) {
            if (t[i].copies < 255) t[i].copies++;   // another node relayed it
            return true;
        }
        if (age >= oldestAge) { oldestAge = age; oldest = i; }
    }
    int slot = (freeSlot >= 0) ? freeSlot : oldest;
    if (slot < 0) return false;
    memcpy(t[slot].origin, origin, 6);
    t[slot].seq = seq;
    t[slot].ts = now;
    t[slot].copies = 0;
    t[slot].live = true;
    return false;
}

// How many other copies of a frame have been heard (0 = only the first).
static inline uint8_t flood_copies(const FloodSeen* t, int n, const uint8_t* origin, uint8_t seq) {
    for (int i = 0; i < n; i++) {
        if (t[i].live && t[i].seq == seq && memcmp(t[i].origin, origin, 6) == 0) return t[i].copies;
    }
    return 0;
}

// The hop limit: a frame is carried on only while its ttl (header byte 4) is above 1; each relay
// takes one off. The origin sends MESH_TTL (5): itself and up to 4 relays.
static inline bool flood_may_relay(uint8_t ttl) { return ttl > 1; }

// A relay's wait, from how loud the frame came in: -95 dBm (edge of range) -> ~0 ms, -40 dBm (next
// door) -> ~110 ms, unknown (0) -> the middle; plus up to 24 ms of jitter (rnd) so equal links don't
// collide. The node that heard it weakest, the one that extends it furthest, goes first.
static inline uint32_t flood_relay_delay_ms(int8_t rssi, uint32_t rnd) {
    int r = rssi ? rssi : -70;
    if (r < -95) r = -95;
    if (r > -40) r = -40;
    return (uint32_t)((r + 95) * 2) + (rnd % 25);
}

// One waiting relay at now: what to do with it.
enum { FLOOD_WAIT = 0, FLOOD_STALE = 1, FLOOD_ENOUGH = 2, FLOOD_SEND = 3 };
static inline int flood_relay_step(uint32_t at, uint32_t dueAt, uint8_t copies, uint32_t now, uint32_t maxMs, uint8_t enough) {
    if (now - at > maxMs) return FLOOD_STALE;
    if ((int32_t)(now - dueAt) < 0) return FLOOD_WAIT;
    if (copies >= enough) return FLOOD_ENOUGH;
    return FLOOD_SEND;
}
