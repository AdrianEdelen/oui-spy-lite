#pragma once
/**
 * ms_time.h - millis() times that stay right on a unit left running. The clock comes round every
 * 49.7 days; a signed difference, (int32_t)(now - at) < 0, reads a time long passed as still ahead
 * once 24.8 days have gone by since it, and keeps doing so for 24.8 days more: a wait that never
 * ends (a C5 switch "under way", a map that never downloads, a battery meter judging nothing).
 * Every wait here is set a bounded time ahead, so a time further ahead than that has passed.
 */
#include <stdbool.h>
#include <stdint.h>

/* `at` still ahead of `now`, by at most `max` ms (the furthest ahead it is ever set); 0 (none) and
 * `now` itself are not ahead. A time passed reads as passed however long ago, but within `max` of
 * each 49.7 days after it. */
static inline bool ms_ahead(uint32_t at, uint32_t now, uint32_t max) { return at && (uint32_t)(at - now) - 1u < max; }

/* How long ago `at` was: right to 49.7 days less `max`; 0 when it is a little ahead, by up to `max`
 * ms (taken from a later reading of the clock than `now`). `max` over 0. */
static inline uint32_t ms_since(uint32_t now, uint32_t at, uint32_t max)
{
    uint32_t d = now - at;
    return d >= 0u - max ? 0u : d;
}

/* `now` kept as the time of something, where 0 says never: `now` itself, and 1 in the one millisecond
 * of a 49.7 day round that is 0. Never `now | 1`: that is a millisecond ahead of every even `now`, and
 * an age taken without a sign in that same millisecond comes out as 49.7 days (TALK's C5 let go and
 * asked back all through an over, a press forgotten as it was made). */
static inline uint32_t ms_stamp(uint32_t now) { return now ? now : 1u; }
