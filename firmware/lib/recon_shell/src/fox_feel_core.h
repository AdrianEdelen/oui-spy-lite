#pragma once
/**
 * fox_feel_core.h - FOXHUNTER's spin sweep in the hand and on the lights: while the SWEEP view runs
 * (fox_hunt.cpp) the motor hums constantly, weak where the target's signal is weak and strong where
 * it is strong, and pulses instead while the Recon points at the strongest spot (hold_core.h); the
 * two LEDs show the same level as a colour from cold to hot and pulse with the motor
 * (feedback_core.h fb_hunt_scene). Plain C, no hardware, tested on the host
 * (test/host/fox_feel_test.cpp).
 *
 *   the level   the sweep's smoothed bins (fox_sweep.h fsw_smooth: the chart's white line) at the
 *               heading the Recon points now, read between the two bins either side, mapped from the
 *               sweep's floor (the median of its bins: 0) to its peak (255), FF_SPAN_MIN_DB apart at
 *               least so a flat circle never reads strong everywhere. Where the sweep has not heard
 *               yet: the nearest heard bin within FF_NEAR_BINS, else the latest reading if it is
 *               FF_LIVE_MS fresh. Before the sweep has a floor and a peak (its first three bins) the
 *               reading on FOXHUNTER's own scale, -95 (0) .. -35 dBm (255).
 *   the spot    the sweep's bearing (the centre of its strongest lobe, the one the screen's BEST
 *               SIGNAL points to: within FF_SPOT_IN_DEG it says ON IT), faced within FF_SPOT_IN_DEG
 *               once the sweep has turned FF_SPOT_TURNED (before that its few bins are all "the
 *               strongest"), held until turned FF_SPOT_OUT_DEG off it: the same 5 and 12 degrees as
 *               the beep a finished sweep gives each time you face its bearing (fox_sweep.cpp fsw_tick).
 */
#include <stdbool.h>
#include <stdint.h>

#include "fox_sweep.h"   /* FSW_BINS, FSW_BIN_DEG, FSW_EMPTY */

#ifdef __cplusplus
extern "C" {
#endif

#define FF_SPOT_IN_DEG   5      /* facing the strongest spot within this: the pulses ... */
#define FF_SPOT_OUT_DEG  12     /* ... until turned this far off it */
#define FF_SPOT_TURNED   90     /* ... once the sweep has turned this far */
#define FF_SPAN_MIN_DB   6      /* the floor and the peak this far apart at least */
#define FF_NEAR_BINS     3      /* an unheard heading: the nearest heard bin this close (15 deg) ... */
#define FF_LIVE_MS       2000   /* ... else the latest reading, this fresh */
#define FF_ABS_LO        (-95)  /* no floor and peak yet: FOXHUNTER's own scale (feedback.cpp, fox_hunt.cpp) */
#define FF_ABS_HI        (-35)

typedef struct {
    const int8_t *smooth;    /* FSW_BINS smoothed bins, dBm, FSW_EMPTY unheard (NULL: none) */
    float rel;               /* where the Recon points, deg from the sweep's start, clockwise */
    bool fix;                /* the sweep has a floor and a peak (fox_sweep.h fsw_result_t.fix) */
    int floor, peak;         /* dBm */
    int rssi;                /* the hunt's latest reading, dBm (0: none) */
    uint32_t rssi_age;       /* ms since it */
} ff_in_t;

/* The level where the Recon points, 0 (the floor or under) .. 255 (the peak); -1 nothing to go by. */
int ff_level(const ff_in_t *in);

/* On the strongest spot now, from whether it was (the hysteresis): the sweep's bearing found (fix),
 * how far it has turned (deg), and how far to turn to face the bearing (deg, -180 .. 180). */
bool ff_spot(bool was, bool fix, int turned, float turn);

#ifdef __cplusplus
}
#endif
