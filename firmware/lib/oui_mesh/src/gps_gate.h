/*
 * gps_gate.h - which of the onboard receiver's fixes the display takes (rb_gps.cpp). No Arduino:
 * the host tests (test/host/gps_test.cpp) run it.
 *
 * The receiver calls a fix good by its own tests, but the first fixes after a cold start can be
 * tens of metres out while it settles, and a fix from few satellites in a narrow slice of sky
 * can be worse. So, with none taken: three lines in a row with a 3D fix from at least four
 * satellites and HDOP 10 or under. From then on every fix the receiver calls good with HDOP 20
 * or under, and after a gap of under 10 s at once again (the receiver still has the sky: its
 * first fix back is as good as its last). A line from an older C5 image says no quality and no
 * 2D/3D ("q", "dim" -1): those tests pass.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define GPS_GATE_RUN    1        /* good fixes to take the first */
#define GPS_GATE_GAP_MS 10000u   /* a gap shorter than this needs no new run */

typedef struct {
    uint8_t run;                 /* strong fixes in a row, toward the first */
    bool locked;                 /* fixes are taken */
    uint32_t okMs;               /* the last one taken */
} gps_gate_t;

/* One of the receiver's lines at `now`: true when the display takes its fix. */
static inline bool gps_gate(gps_gate_t *g, uint32_t now, bool fix, int q, int dim, int sats, float hdop)
{
    /* At 9600 baud the receiver drops a sentence most seconds. A fix whose GGA went missing (the C5
     * says q 0, HDOP 99: nothing heard, not a bad fix) is the receiver's good fix all the same: taken
     * while locked, and while not, it neither counts toward the run nor breaks it. A GSA gone missing
     * (dim 0) is unknown, as from an older C5 image. */
    if (fix && q == 0 && hdop >= 99.0f) {
        if (g->locked && now - g->okMs < GPS_GATE_GAP_MS) {
            g->okMs = now;
            return true;
        }
        return false;
    }
    if (dim == 0) dim = -1;
    bool ok = fix && (q < 0 || (q >= 1 && q <= 5)) && hdop <= 20.0f;
    if (!ok) {
        g->run = 0;
        return false;
    }
    if (g->locked && now - g->okMs < GPS_GATE_GAP_MS) {
        g->okMs = now;
        return true;
    }
    g->locked = false;
    /* The first fix is taken as soon as one is good enough: 4+ satellites, HDOP 10, 2D or 3D. A weaker
     * one waits and breaks nothing. Three strong 3D fixes in a row, any weaker one starting the count
     * again, held a moving car off its lock for minutes (the user, 2026-12-09: "lock notification is
     * way slow", "we used to have great gps"; before 1a4d57c0 a fix was taken at once). */
    (void)dim;
    bool strong = sats >= 4 && hdop <= 10.0f;
    if (strong) g->run = (uint8_t)(g->run < 255 ? g->run + 1 : 255);
    if (g->run < GPS_GATE_RUN) return false;
    g->locked = true;
    g->okMs = now;
    return true;
}

/* Taken now: a fix whose line came within the gap (for the screens: SETTLING vs FIX). */
static inline bool gps_gate_locked(const gps_gate_t *g, uint32_t now)
{
    return g->locked && now - g->okMs < GPS_GATE_GAP_MS;
}
