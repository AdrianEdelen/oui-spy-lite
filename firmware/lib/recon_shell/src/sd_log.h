#pragma once
/*
 * sd_log.h - the Recon keeps every record it makes on its microSD card: on by default,
 * each kind switchable (SETTINGS > LOGS, `log <kind> on|off`; NVS "sdlog"), nothing capped.
 *
 * A session a boot (`log new` starts another), its files in /sd/log/NNNN/:
 *   wigle.csv       WiGLE CSV 1.6 (WigleWifi-1.6 header): every Wi-Fi access point and BLE
 *                   device the wardriver saw with a fix while the clock was set (the phone's
 *                   time, or the onboard GPS's from a C5 that sends it); uploads to wigle.net
 *   wardrive.jsonl  every wardrive line (Wi-Fi, BLE, 802.15.4; the mesh's relayed ones too),
 *                   the WD line's JSON with "utc" and "up" (ms since boot) first, fix or not
 *   drones.csv      every Remote ID report, a track point each: drone-mesh-mapper's columns
 *                   (timestamp, alias, mac, rssi, drone_lat ... basic_id, faa_data) and then
 *                   the flight, node, speeds, heading, operator, self ID, where the Recon was
 *   flights.csv     a row a flight when it ends (quiet 60 s, as drone-mesh-mapper): start,
 *                   end, serial, type, operator, distance, highest, fastest, pilot, FAA
 *   flights.kml     each flight as a folder: its whole path, start, end, the pilot's path and
 *                   place (a whole KML file after every folder: Google Earth opens it)
 *   detections.csv  every detection and alert, this Recon's and the mesh's, with where
 *   nodes.csv       every position report: this Recon's own track, each mesh node's
 *   fpv.csv         5.8 GHz video found and lost, with the channel
 *   probes.csv      Wi-Fi probe requests the C5 heard (its survey)
 *   sensors.jsonl   every Grove reading, and what is plugged in when that changes
 *   events.csv      the log's own: session start, clock set, card full or lost, lines lost
 * A file past 32 MB goes on in <name>-2.<ext>. Times are UTC ("" before the clock is set:
 * then up_ms, and events.csv's clock row, place them).
 *
 * The finders never wait on the card: each line is queued in PSRAM (about 140 KB for every
 * file; rows are built there too, and flights' paths grow there) and the shell loop writes
 * one piece at a time, at most 2 KB, one write or fsync every 20 ms, each holding the SPI
 * bus lock the LCD shares. A file is written once 1 KB waits or its oldest line is 2 s old,
 * and made safe (fsync) every 5 s; a write slower than 25 ms rests the card 250 ms (the loop
 * and the phone's link first). A full queue drops lines and counts them.
 * Lines are queued from power-up; the card is looked at behind the boot clip, on the loop's first pass. No
 * card: nothing more is queued. A full card (or under 8 MB free): logging stops with a
 * notice. A card pulled: logging pauses with a notice, what waits is kept, and the card is
 * mounted again after 5 s, 30 s, 2 min, then every 5 min (never while a capture or a
 * download uses it); `log mount` (or MOUNT CARD) at once. `log eject` writes everything,
 * closes the files and says when the card can come out. /sd/crash is the crash recorder's.
 *
 * Console (USB and the Bluetooth console):
 *   log                         LOGST {"on","card","session","clock","free_mb","total_mb",
 *                               "kinds":{...},"written","lines","waiting","dropped","open",
 *                               "max_ms","slow","wigle_rows","wigle_nofix","wigle_noclock",
 *                               "flights_up","flights_done","kml_waiting","kml_dropped","error"}
 *   log on|off                  every kind at once (off: written out and closed)
 *   log <kind> on|off           wigle wardrive drones detections nodes fpv probes sensors
 *   log new | mount | eject | sync
 *   logfiles [log/NNNN]         LOGSESS {"name":"log/0007","now":1} per session, then the
 *                               session's LOGFILE {"name":"log/0007/wigle.csv","size","mtime"};
 *                               OK logfiles <n>
 *   logget <log/NNNN/file> [offset] [length]   as capget (CAPGET, CAPD, CAPEND: mode_ctl.cpp)
 *   logdel log/NNNN | log/NNNN/<file>           not the session being written
 *   LOGERR {"error","errno","session"} when the card fails.
 */
#include <Arduino.h>

enum { LK_WIGLE, LK_WD, LK_DRONES, LK_DETS, LK_NODES, LK_FPV, LK_PROBES, LK_SENSORS, LK_N };
const char *sdlog_kind_name(int k);         /* "wigle" ... as the console says it */
const char *sdlog_kind_label(int k);        /* "WIGLE CSV" ... as the screen says it */
bool sdlog_on(void);
/* The card for the SD rune beside the Bluetooth one (launcher.cpp): 2 in and taking the log,
 * 1 in but full, 0 none (not found, lost, ejected, or not looked at yet). */
int sdlog_card(void);
bool sdlog_kind_on(int k);

void sdlog_tick(void);                      /* shell_service_tick */
bool sdlog_console(const String &verb, const String &rest);   /* log, logfiles, logdel */

/* For transfers (mode_ctl.cpp): a console name ("log/0007/wigle.csv") as a card path,
 * and the open files made current on the card before one is read. */
bool sdlog_path(const char *name, char *out, size_t n);
void sdlog_sync_open(void);
/* The card is about to be unmounted (map_tiles.cpp): every log file closed first. */
void sdlog_card_closing(void);
/* The card was just mounted, at the start, on a task of its own (map_sd_start), with that much free: the folder of the
 * session the loop is about to open made there, if there is to be one. */
void sdlog_card_ahead(uint64_t freeb);

/* Producers (the shell loop). rb_wardrive.h declares sdlog_wd / sdlog_wd_mesh, rid.cpp
 * sdlog_rid, rb_dash.cpp sdlog_det / sdlog_pos. */
void sdlog_fpv(bool lock, const char *ch, unsigned mhz, unsigned level);
void sdlog_probe(const char *json, int len);
void sdlog_sensor(const char *json, int len);

/* SETTINGS > LOGS: values from memory only (the menu asks twice a second). */
void sdlog_ui_state(char *o, size_t n);     /* "ON" "OFF" "NO CARD" "CARD FULL" "SAFE TO REMOVE" ... */
void sdlog_ui_kinds(char *o, size_t n);     /* "8 OF 8" */
void sdlog_ui_kind(int k, char *o, size_t n);   /* "ON" "OFF" "ON, WARDRIVER OFF" ... */
void sdlog_ui_session(char *o, size_t n);   /* "0007  2.4 MB" */
void sdlog_ui_space(char *o, size_t n);     /* "29.1 GB FREE" */
void sdlog_ui_written(char *o, size_t n);
void sdlog_ui_waiting(char *o, size_t n);
void sdlog_ui_dropped(char *o, size_t n);
int sdlog_ui_file(int i);                   /* the i-th file of this session with something in it; -1 past the end */
const char *sdlog_ui_file_label(int f);     /* "WIGLE.CSV" */
void sdlog_ui_file_value(int f, char *o, size_t n);   /* "1.2 MB"; "33.1 MB P2" on its second part */
