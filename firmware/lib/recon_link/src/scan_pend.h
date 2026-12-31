#pragma once
/**
 * scan_pend.h - the scan responses an active BLE scan still waits for (rb_scan.cpp).
 *
 * NimBLE-Arduino 1.4 (NimBLEScan::handleGapEvent) holds back an active scan's report of a
 * scannable advert (ADV_IND, ADV_SCAN_IND) until the device's scan response comes, and keeps
 * a NimBLEAdvertisedDevice for it in internal RAM meanwhile. Only a scan's end (DISC_COMPLETE)
 * reports and lets go of the ones still waiting, and the wardriver's own scan and FOXHUNTER's
 * never end. So every address whose last advert went unanswered (a device that never answers,
 * an answer the C5 or the link lost, a random address that changed) stayed for good, about a
 * hundred bytes each: in a few hours the S3's internal RAM was gone, and the Bluetooth
 * controller, short of it, asserted and the task watchdog restarted the Recon.
 *
 * This table follows the waits of a scan that never ends (a timed scan's end does it): a
 * scannable advert begins one, its scan response ends it, and a wait older than the session's
 * wait (SP_WAIT_MS; SP_WAIT_DUP_MS where duplicates are filtered, so a device is reported only
 * once and its scan response is worth a longer wait), or the oldest when the table is full, is
 * ended here with an empty scan response that rb_scan.cpp hands to NimBLE: the device is
 * reported as a scan's end would report it, and let go. One table per scan session, used by
 * the NimBLE host task alone.
 *
 * Plain C, no allocation (host-tested: test/host/scan_pend_test.cpp).
 */
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SP_N        64          /* waits kept: the most NimBLE is left holding back at once */
#define SP_WAIT_MS  1000u       /* a scan response follows its advert within milliseconds (the C5
                                 * batches its reports for 25 ms at most) */
#define SP_WAIT_DUP_MS 10000u   /* duplicates filtered: one report a device, worth its answer */

/* HCI LE advertising report types (event_type of BLE_GAP_EVENT_DISC) */
#define SP_ADV_IND       0      /* connectable, scannable */
#define SP_ADV_DIRECT    1
#define SP_ADV_SCAN_IND  2      /* scannable */
#define SP_ADV_NONCONN   3
#define SP_SCAN_RSP      4

typedef struct {
    uint8_t addr[6];            /* as NimBLE holds it (least significant byte first) */
    uint8_t type;               /* its address type */
    int8_t rssi;                /* the latest report's */
    uint32_t at;                /* when the wait began (0: a free slot) */
} sp_wait_t;

typedef struct {
    sp_wait_t w[SP_N];
    uint32_t gen;               /* the scan session the waits belong to */
    uint32_t nEnded;            /* waits ended here, an empty scan response made for each */
    uint32_t nFull;             /* of them, ended early for room */
} sp_tab_t;

/* No waits, for session gen (the counters go on). */
void sp_reset(sp_tab_t *t, uint32_t gen);

/* One report the scan's callback was given. A scannable advert begins a wait, unless its
 * address waits already (the signal is kept fresh, the wait's start stays); a scan response
 * ends the address's wait; other reports only freshen a wait's signal (NimBLE goes by the
 * type its first report had). A passive scan waits for nothing. A new wait in a full table
 * ends the oldest: then 1, with *ended that wait (its empty scan response to hand over now);
 * else 0. now: milliseconds, wrapping. */
int sp_report(sp_tab_t *t, const uint8_t addr[6], uint8_t type, uint8_t evt, int8_t rssi, int passive,
              uint32_t now, sp_wait_t *ended);

/* The next wait to end at now: the oldest of those at least wait ms old (0: of any). 1,
 * *ended that wait and its slot free; 0 when there is none. */
int sp_due(sp_tab_t *t, uint32_t now, uint32_t wait, sp_wait_t *ended);

/* Waits kept now. */
int sp_count(const sp_tab_t *t);

#ifdef __cplusplus
}
#endif
