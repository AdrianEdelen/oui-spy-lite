#pragma once
/**
 * rb_scan.h - the S3's BLE scans, run by the Recon's C5 whenever it can.
 *
 * Every BLE scan on the S3 (NimBLEScan in the modes and the wardriver) goes
 * through NimBLE's ble_gap_disc / ble_gap_disc_cancel / ble_gap_disc_active,
 * which are wrapped at link time (common.ini). While the C5's scanner scans
 * BLE for us, a scan here is a session fed with the C5's advertising reports
 * and the S3's own radio never scans: it is left to the phone's link and the
 * mesh. Otherwise (FPV, a C5 restart, an older C5 image) the session runs on
 * the S3's radio as before, capped while a phone is linked, and moves back to
 * the C5 as soon as it scans again. See rb_scan.cpp.
 */
#include <stddef.h>
#include <stdint.h>

/* The scans run on the C5 now (none on the S3's radio). */
bool rb_scan_c5(void);
/* A scan runs on the S3's own radio now. */
bool rb_scan_local(void);

/* c5_coscan.cpp: what the C5's role asks for (LINK_SF_BLE / LINK_SF_BLE_PASSIVE),
 * each STAT ("bon" there: can / does scan BLE), and the LINE BLE packets. */
uint8_t rb_scan_c5_flags(void);
void rb_scan_c5_stat(bool canBle, bool scanning);
bool rb_scan_c5_idle(void);       /* the C5 can scan BLE and says it does not */
void rb_scan_c5_reports(const uint8_t *p, int len);

/* rb_ble_tick: hand-overs between the radios, the end of timed scans. */
void rb_scan_tick(void);

#ifdef BOARD_OUISPY_XIAO
/* The OUI-SPY board (no C5, its own radio scans with a phone linked too): the share of the radio
 * a scan gets while a phone is linked (5-100 %) and whether those scans are passive, kept in
 * NVS; set takes effect on the running scan at once (`blescan`, hl_shell.cpp). */
void rb_scan_cap(uint8_t *pct, bool *passive);
void rb_scan_set_cap(uint8_t pct, bool passive);
#endif

/* BLEDIAG fields: ,"c5ble":..,"c5rx":.. (leading comma). Among them: "res" the devices
 * NimBLEScan holds (counted every 5 s); "rescap" the ones let go because a scan that never
 * ends held over 200 (one with no callback, which NimBLE never empties); "rspwait" the
 * scannable adverts of such a scan waiting for their scan response now; "rspnone" the ones
 * not answered in time (1 s, 10 s with duplicates filtered) and handed over empty
 * (scan_pend.h); "rspfull" of those, the ones ended early for room; "settle" the stops and
 * starts that waited for a report being handed over; "late" the ones refused after 1.5 s;
 * "yield" the times a scan on this radio looked only now and then while a text of this board's
 * waited for its receipts; "dupre" the times one was started again to empty the controller's
 * duplicate cache (a phone linked); "lrep" the reports scans on this radio handed over. */
const char *rb_scan_diag(void);

/* The devices NimBLEScan held at the last count (the crash heartbeat). */
uint32_t rb_scan_results(void);

/* Scans begun and scans stopped so far: a caller that paused a scan can tell whether
 * anything else started or stopped one meanwhile (rb_ble.cpp's phone hold). */
uint32_t rb_scan_gen(void);
uint32_t rb_scan_stops(void);
