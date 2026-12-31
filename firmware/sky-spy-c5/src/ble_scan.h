#pragma once
/**
 * ble_scan.h - the C5 as the Recon's BLE scanner (link_proto.h LINK_SF_BLE).
 *
 * The display's S3 asks for BLE in the scan role's flags; then this image
 * runs a NimBLE observer scan and sends every advertising report, as the
 * controller gives it, to the S3 in LINE BLE packets. The S3's modes and its
 * wardriver take them as their own scans' reports (rb_scan.cpp there), so
 * the S3's radio is left to the phone's link and the mesh.
 */
#include <stdint.h>

void ble_scan_begin(void);                /* setup(): NimBLE up (the controller's memory kept) */
void ble_scan_set(bool on, bool active);  /* the S3's role: scan or not, with scan requests or not */
void ble_scan_pause(bool on);             /* an update over the link, TALK: no scanning meanwhile */
enum { BLE_SHARE_ALL, BLE_SHARE_SMALL, BLE_SHARE_NONE };
void ble_scan_share(uint8_t share);       /* loop(): how much of the radio a check of FREEDRIVER leaves it */
void ble_scan_tick(void);                 /* loop(): (re)starts the scan, sends the reports */

bool ble_scan_ok(void);                   /* NimBLE came up: this image can scan BLE */
bool ble_scan_running(void);              /* scanning now */
bool ble_scan_on(void);                   /* ... or still for the moment a check needs: told that it is not scanning, the
                                           * display sends its role and the Detector's whole list again */
uint32_t ble_scan_reports(void);          /* reports heard */
uint32_t ble_scan_dropped(void);          /* reports lost (the link could not take them) */
