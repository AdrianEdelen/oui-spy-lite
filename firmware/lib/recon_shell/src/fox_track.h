#pragma once
/**
 * fox_track.h - the fox track on the board (fox_track.cpp; its points, lines and estimates are
 * fox_track_core.h's): while a hunt runs, each second with a reading of the target is a point
 * at where the board was. Built for the Recon and the OUI SPY (lib/recon_shell/headless.py).
 *
 * A hunt is Foxhunter's target (a MAC, or a probe hunt's network: fox_probe.h, by its key), or
 * (the Recon) another radio's hunt in FOXHUNTER's views: FPV's receiver on a channel, the SDR on a
 * frequency (fox_hunt.h fox_src_t). A new target or source is a new hunt: a new id, the ring
 * emptied. A hunt that stops and comes back with the same target (STOP, then the same device or
 * network again) goes on as the same hunt.
 *
 * The readings come from where they are heard, any task: Foxhunter's BLE scan (fox_track_ble,
 * from its NimBLE callback), a Wi-Fi or 802.15.4 target's frames once fox_feed has counted them
 * (the Recon's C5's: fox_hunt.cpp; the OUI SPY's own radio's: hl_sniff.cpp), the probe requests
 * for a probe hunt's network (fox_probe.cpp, as FT_PROBE: a probe hunt takes those alone) and
 * FPV's and the SDR's samples (fox_hunt.cpp src_service). Each is a few adds under a spinlock; the
 * second is closed, its position taken (gpsFixNow, half way through it) and the estimates brought
 * up to date in the loop.
 *
 * Console (mode_ctl.cpp's fox verb, both boards; MESH.md):
 *   fox track [since <i>]   FOXPT {...} for each point with an index over i, oldest first, 120 at
 *                           most, then OK fox track <h> <count> <last i> <more 0|1> <nofix>
 *                           (paced: rb_pace.h); with no hunt running OK fox track 0 0 0 0 0
 *   fox track clear         the ring emptied, a new id: OK fox track clear
 *   fox est                 FOXEST {...}: the hot spot, the centroid and the grid fit
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <Arduino.h>

#include "fox_track_core.h"

void fox_track_feed(int kind, int rssi);      /* a reading of the hunted target, FT_* (any task) */
void fox_track_ble(int rssi);                 /* the same from Foxhunter's BLE scan (its NimBLE callback) */
void fox_track_service(void);                 /* the shell loop's service tick, every pass */
bool fox_track_console(const String &rest);   /* `fox track ...`: rest is what follows "track" */
void fox_track_est_line(void);                /* `fox est`: the FOXEST line */

/* For the screen (shell loop only): the hunt's track while one runs, else NULL; the grid fit's
 * latest for this hunt (false: none yet); and that something shows the fit, so it keeps being
 * worked out (for a minute after the last ask: the map open, `fox est`). */
const ft_track_t *fox_track_now(void);
bool fox_track_fit(ft_fitres_t *out);
void fox_track_want_fit(void);
