/**
 * hdg_core.h - which way the Recon points, as the one console line the phone app reads to draw it
 * on its map (hdg.cpp prints it): plain C, no hardware, tested on the host (test/host/hdg_test.cpp).
 *
 *   HDG {"deg":<0-359.9|null>,"rel":<0-359.9>,"north":"walk"|"set"|"none","age":<s|-1>,"still":true|false}
 *
 *   deg    the true heading: where the Recon's back points, degrees clockwise from true north; null
 *          while north is not known (never learnt, forgotten, or past the 15 min it is trusted for)
 *   rel    the IMU's own heading (imu.h imu_heading: the gyro's turn about the vertical, clockwise;
 *          0 is wherever the count started, as there is no compass), within one turn
 *   north  how north was learnt (fox_sweep.h fsw_north): "walk" from walking with the Recon pointing
 *          ahead (a few steady steps by the GPS's course, or 20 m straight by its track), "set" by
 *          hand (fox sweep north <deg>), or "none"
 *   age    whole seconds since north was learnt, -1 with none
 *   still  the Recon rests (imu.h imu_still: the gyro's bias is learnt then)
 *
 * The keys always come in that order. Each angle is rounded to a tenth of a degree and then kept
 * within one turn, so 359.96 reads 0.0 (never 360.0) and a heading a hair under 0 never reads -0.0.
 * No position goes in this line, ever.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* How north was learnt (fsw_north's how). */
enum { HDG_NORTH_NONE, HDG_NORTH_WALK, HDG_NORTH_SET };

#define HDG_LINE_MAX 80   /* room for the longest line (72 characters) and its NUL */

/* fsw_north's how ("walk", "set") as HDG_NORTH_*; NULL or any other word is HDG_NORTH_NONE. */
int hdg_north_kind(const char *how);

/* An angle in tenths of a degree, 0..3599: rounded to the nearest tenth, then kept within one turn
 * (359.96 is 0, -90 is 2700, 725.2 is 52); 0 for NaN or an infinity. */
int hdg_tenths(double deg);

/* The HDG line, without its line end, into out (cap bytes, its NUL included): its length, or 0
 * when it does not fit (out is "" then, unless cap is 0). rel is imu_heading() as it comes (a
 * running count: two turns right is 720), off north's offset (true heading = rel + off) and age_ms
 * how long ago north was learnt; with north HDG_NORTH_NONE (or anything not HDG_NORTH_*) both are
 * left out: deg null, age -1. deg is null too when rel or off is not a number. */
size_t hdg_format(char *out, size_t cap, float rel, int north, float off, uint32_t age_ms, bool still);

#ifdef __cplusplus
}
#endif
