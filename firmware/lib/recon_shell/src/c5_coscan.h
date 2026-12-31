#pragma once
/**
 * c5_coscan.h - the Recon's C5 as the S3's second scanner (C5 co-scan).
 *
 * The C5 holds two images: C5VRX (FPV video) and the scanner (sky-spy-c5).
 * The S3 boots C5VRX only while FPV is wanted (the FPV app is open, or the
 * phone streams video) and the scanner otherwise, then tells the scanner what
 * to do for the running mode (link_proto.h LINK_T_SCAN):
 *   DETECTOR  match the Detector's filters on Wi-Fi 2.4 + 5 GHz and 802.15.4
 *             -> rb_detection (USB detection line, mesh, DASH)
 *   PCAP      every frame -> the capture (USB lines, web table, session pcap;
 *             802.15.4 in its own pcap)
 *   SKY SPY   5 GHz Remote ID (as the first sky-spy-c5)
 *   others    survey: every device heard -> C5DEV {...} lines on USB
 * Remote ID is decoded in every role; drones arrive as LINK_LINE_DRONE lines
 * (app_blue.cpp). Probe requests too, in every role (LINK_LINE_PROBE): each goes
 * to the phone through the probe gate as a PROBE line (probe_gate.h,
 * rb_capture.h rb_probe_offer). All state lives in PSRAM: the S3's internal RAM
 * is tight.
 *
 * USB lines: C5SCAN {...} (the scanner's state, every 10 s), C5DEV {...},
 * [C5] ... logs. USB and the phone: PROBE {...}.
 */
#include <stddef.h>
#include <stdint.h>

void coscan_tick(void);                                     /* shell_service_tick */
void coscan_line(uint8_t kind, const char *text, int len);  /* LINE packets other than DRONE */

/* For the firmware screens: what the C5 does now ("2G 5G ZB", "5G RID",
 * "FPV", "NO LINK") and a colour for it: the theme's accent while it runs, yellow on its way
 * there, red for the signal generator, dim with no link. */
void coscan_summary(char *value, size_t n, uint16_t *col);

/* The battery (batt_core.h), from the S3's own reading of its BAT pad (GPIO10, every 2 s, whatever
 * the C5 runs), the C5's BAT lines (the scanner, C5VRX and the Recon's ESP-SDR, every 2 s) and both USB hosts: on its
 * battery, charging, full, on USB with no cell to read, or not known. The launcher's corner, TLM
 * and `bat` read it. */
#include "batt_core.h"
const batt_t *coscan_batt(void);
/* A cell's reading: false when there is none to read (no cell, the switch off, nothing heard). */
bool coscan_battery(int *mv, int *pct);
bool coscan_battery_charging(void);      /* on USB with a cell: charging or full */
/* A load started or stopped (a transmitter on or off): the meter takes no step from it as a
 * charger plugged in or pulled. */
void coscan_batt_quiet(void);
/* Console: bat [auto|fitted|none] (whether a cell is fitted, NVS), bat cal <mV>|off (the cell's
 * voltage on a meter: both readings trimmed to it, NVS), bat log (its last changes, when and why),
 * and what it reads. True when the line was ours. */
#include <WString.h>
bool coscan_console(const String &verb, const String &rest);

/* What the C5 runs, as the display knows it: the scanner, C5VRX (FPV), ESP-SDR (an SDR session has
 * it), or not known (starting, switching). */
enum { COSCAN_IMG_UNKNOWN, COSCAN_IMG_SCAN, COSCAN_IMG_VRX, COSCAN_IMG_SDR };
int coscan_c5_image(void);

/* For `probes` (rb_capture.cpp): " c5 every-role|survey-only in N went N", whether the scanner
 * sends every probe request it hears or only its survey's, and how many came and went on. */
void coscan_probe_note(char *o, size_t n);

/* Hooks into the other parts (weak where the part may be absent). */
bool video_app_open(void);       /* app_video.cpp */
bool fpv_stream_on(void);        /* fpv_service.cpp */
void fpv_stream_set(bool on);    /* fpv_service.cpp: the phone's video stream, as `fpv stream 0|1` */
