#pragma once
/*
 * rb_gps.h - where the OUI SPY RECON is: its onboard GPS (the receiver on the
 * C5, LINK_LINE_GPS) or the phone's, sent by the OUI-SPY app over the
 * Bluetooth console (or USB). One fix for everything that wants a position:
 * the wardriver's WD lines and mesh batches, the Recon's own detection lines,
 * its position on the mesh (MESH_T_POS, so the dashboard and DASH map place
 * it), the launcher's GPS badge and the DASH node page.
 *
 * The source setting (NVS "gps" / "src"):
 *   auto     the onboard fix while it has one, else the phone's (the default:
 *            a Recon with no GPS module fitted uses the phone at once)
 *   phone    the phone's fix; the onboard one only while the phone sends none
 *   onboard  the onboard fix only; phone fixes are ignored (as before)
 *
 * Console verbs (USB and the Bluetooth console):
 *   gps                               GPSST {...}
 *   gps src auto|phone|onboard        OK gps src <s>, then GPSST
 *   gps phone <lat> <lon> <acc_m> [<unix_s> [<age_ms> [<mps> <crs_deg|-1>]]]
 *                                     a phone fix, about once a second; no reply
 *                                     (ERR on a bad one). The time sets the clock
 *                                     (PCAP stamps) when it is off by over 2 s.
 *   gps phone off                     the phone stopped: its fix is dropped at once
 *
 * Lines:
 *   GPSST {"src","use":"phone|onboard|none","fix","lat","lon","acc","sats","age",
 *          "onboard":{"present","fix","sats","age","taken","q","dim","inview","trk","cn0","mrst"},
 *          "phone":{"fix","age"}}
 *          onboard: "fix" its fix in use (fresh and taken), "taken" its fixes pass gps_gate.h
 *          now, the rest as the receiver's last line says (gps_core.h; -1 not said)
 *   GPS {"fix":1,"lat","lon","acc","sats","src":"phone|onboard"[,"spd","crs"]}   each new fix (about 1 s), every 2 s while none is new
 *   TLM gains "gps":"phone|onboard|none","gsrc":"auto|phone|onboard","gon":{...} (gpsOnboardJson)
 */
#include <Arduino.h>

enum GpsSrc : uint8_t { GPS_SRC_AUTO = 0, GPS_SRC_PHONE = 1, GPS_SRC_ONBOARD = 2 };
enum GpsUse : uint8_t { GPS_USE_NONE = 0, GPS_USE_ONBOARD = 1, GPS_USE_PHONE = 2 };

void gpsBegin();                      /* NVS: the source setting */
void gpsTick();                       /* rbmesh_tick: GPS lines, the mesh position */

/* One line from the onboard receiver (the C5's LINK_LINE_GPS, gps_core.h). Fields an older C5
 * image does not send are -1 (ageMs 0). */
struct GpsLine {
    bool present;              /* the receiver talks ({"gps":0}: false) */
    bool fix;                  /* it has a fix it calls good */
    double lat, lon;
    float hdop, mps, crs;      /* mps, crs < 0: not given */
    int sats;                  /* in the fix (GGA) */
    int q, dim;                /* GGA's quality; GSA's 1 none, 2 2D, 3 3D */
    int inview, trk, cn0;      /* satellites in view, heard, the best one's signal (dBHz) */
    int mrst;                  /* the receiver's restarts the C5 saw */
    uint32_t ageMs;            /* how old the fix is */
};
/* From the C5 link (any task). The fix is taken when it passes gps_gate.h; a line with none
 * leaves the last one to age out (GPS_ONBOARD_FRESH_MS) rather than dropping it at once. */
void gpsOnboardLine(const GpsLine &l);
/* The receiver's last line, and whether its fixes are taken now: false when it has not been
 * heard for 5 s (the C5 runs FPV or the SDR, starts, or has no receiver). */
bool gpsOnboardRx(GpsLine &l, bool *taken = nullptr);
/* The same for TLM's "gon": {"st","used","heard","cn0"}, st one of fix3d fix2d fix (taken),
 * settling (a fix not taken yet), searching, silent (the C5 hears nothing from it), unheard (no
 * line: the C5 runs FPV or the SDR, starts, or has no receiver); -1 for what it did not say. */
void gpsOnboardJson(char *out, size_t n);
/* The time a fix came with (the onboard receiver's UTC, seconds since 1970): it sets the clock
 * when that is off by over 2 s, as the phone's time does. The card log's WiGLE rows and every
 * log line's time need it; without it only the phone set the clock. */
void gpsClock(double unixS);

/* The fix in use per the setting; false with none. *fixMs: when it was taken (millis(); a
 * phone fix is back-dated by the age it came with), so it can be placed in time. */
bool gpsFix(double &lat, double &lon, float &acc, GpsUse *use = nullptr, uint32_t *fixMs = nullptr);

/* The speed (m/s) and course (degrees from north, -1 none) the GPS measured
 * with the fix in use; false when it gave none. Doppler, true at the moment
 * of the fix: the map runs from these rather than from two fixes apart. */
bool gpsMotion(float &mps, float &crs);

/* Where we are now: the fix in use, run on from when it was taken by the
 * speed and course the GPS measured with it (up to 4 s). What is heard now is
 * placed here, not up to a second (15 m at 15 m/s) behind at the last fix. */
bool gpsFixNow(double &lat, double &lon, float &acc, GpsUse *use = nullptr);
/* Does the node with this id ride with this board (`ride`)? It is where this board is. */
bool gpsRides(const char *id);
GpsUse gpsUse();
GpsSrc gpsSrc();
const char *gpsUseName(GpsUse u);     /* "phone" "onboard" "none" */
const char *gpsSrcName(GpsSrc s);     /* "auto" "phone" "onboard" */
bool gpsOnboardPresent();             /* a receiver is talking (fix or not) */
int gpsSats();                        /* the onboard receiver's, 0 for the phone */

bool gpsConsole(const String &verb, const String &arg);   /* `gps ...`; true when the line was ours */
