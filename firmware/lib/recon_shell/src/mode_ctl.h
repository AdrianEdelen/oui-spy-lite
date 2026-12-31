#pragma once
/**
 * mode_ctl.h - the Unified Blue modes run with no AP: their console verbs
 * (USB, the Bluetooth console, so the phone app) and their capture files on
 * the microSD card. The verbs and their reply lines are listed in MESH.md
 * ("Mode control verbs"). The screen (app_blue.cpp) calls rb_modectl.h
 * directly and the capture-file helpers below.
 */
#include <Arduino.h>
#include <stddef.h>
#include <stdint.h>

/* Console verbs: webui, fox (and fox sweep, fox track, fox est), imu, hdg (hdg.h), det, pcap, sniff, capfiles,
 * capget, capdel (`capdel *`: every capture), logget, and the card log's log, logfiles, logdel (sd_log.h).
 * True = handled (rb_mesh.cpp consoleCommand calls it). */
bool modectl_console(const String &verb, const String &rest);

/* A mode verb line that came over the mesh (MESH_CMD_BLUECTL): 0 done,
 * 1 refused / failed, 2 not allowed over the mesh (reads, transfers). */
int modectl_remote(const char *line);

/* From shell_service_tick: saves a stopped capture to the card a piece at a
 * time, paces a capget transfer to what USB / Bluetooth take, and deletes the
 * card files of a `capdel *` a few at a time. */
void modectl_tick(void);

/* The card's state for the capture screens: "SD 3 FILES", "SAVING 42%",
 * "DELETING 12" (files left), "NO CARD"; and the last file saved ("" none). */
void modectl_sd_state(char *out, size_t n);
const char *modectl_last_saved(void);

/* A capture is being saved, a file sent or the files deleted: the card must not be mounted
 * again now. */
bool modectl_card_busy(void);
/* The card was formatted: its captures are counted and numbered afresh (sd_fmt.cpp). */
void modectl_card_new(void);
