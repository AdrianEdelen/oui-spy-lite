#pragma once
/**
 * sdr_marks.h - the marks on the SDR's spectrum (SDR.md, "Marks"): what the identifier
 * (sdr_ident.h) named, FPV transmitters, Wi-Fi, BLE advertising and cell carriers, kept while it
 * goes on naming them, so the marks hold steady between its windows and go a while after it last
 * named one; and the channel names the screen and the marks use.
 *
 * Plain C, no allocation (host-tested: test/host/sdr_marks_test.cpp).
 */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SDR_MARKS_MAX   8
#define SDR_MARK_SLOTS  16

enum { SDR_MARK_FPV = 'f', SDR_MARK_CELL = 'c', SDR_MARK_WIFI = 'w', SDR_MARK_BLE = 'b' };

typedef struct {
    char k;             /* SDR_MARK_* */
    uint16_t mhz;       /* the channel's frequency, or the signal's centre when it is on none */
    char l[6];          /* the channel: "R3", "6", "153", "6E1", "37", a cell band "n41"; "" for an FPV signal on no channel */
    uint8_t db;         /* the signal's peak over the noise floor */
    uint8_t w;          /* its occupied width, MHz */
} sdr_mark_t;

typedef struct {
    sdr_mark_t m;
    uint32_t last;      /* when it was last seen, ms */
    uint8_t hits;       /* lines it was seen on, 0 = a free slot */
} sdr_mark_slot_t;

typedef struct {
    sdr_mark_slot_t s[SDR_MARK_SLOTS];
} sdr_marks_t;

void sdr_marks_reset(sdr_marks_t *t);

/* What the identifier (sdr_ident.h) named in a window, kept as the marks to show. */
void sdr_marks_ingest(sdr_marks_t *t, const sdr_mark_t *m, int n, uint32_t now_ms);

/* The marks to show now, FPV first, then cell, then the strongest: each until it has not been
 * named again for hold_ms (a sweep decides slowly, so its marks are held longer). */
int sdr_marks_current(sdr_marks_t *t, uint32_t now_ms, uint32_t hold_ms, sdr_mark_t *out, int max);

/* The FPV scan's finds: an FPV mark on a channel (named) whose carrier no find holds is a new find;
 * a find is held while its carrier is marked at all (named or not), and for `grace` more looks after
 * (a pass that misses it, the marks cleared for a moment), then let go: found again, it is new again.
 * `tick` moves on with each look (the sweep's passes), so a pause (a watch, a USB session) ages
 * nothing. */
#define SDR_FPV_FOUND_MAX SDR_MARKS_MAX
#define SDR_FPV_FOUND_MHZ 3     /* one carrier, as the marks keep it */
typedef struct {
    uint16_t mhz[SDR_FPV_FOUND_MAX];
    uint32_t last[SDR_FPV_FOUND_MAX];   /* the tick it was last marked */
    uint8_t n;
} sdr_fpv_found_t;

void sdr_fpv_found_reset(sdr_fpv_found_t *f);
/* The marks now (cur, n: sdr_marks_current's, by rank): how many are new finds; *first (if not NULL)
 * the first of them, the strongest. */
int sdr_fpv_found(sdr_fpv_found_t *f, const sdr_mark_t *cur, int n, uint32_t tick, uint32_t grace, sdr_mark_t *first);

/* "fpv", "cell", "wifi", "ble" (the console and the phone); "FPV", "CELL", "WIFI", "BLE" (the screen). */
const char *sdr_mark_kind_id(char k);
const char *sdr_mark_kind_name(char k);

/* The channels the marks name, also for the screen's ticks: -1 when mhz is on none. Wi-Fi: 2.4 GHz
 * 1-14, 5 GHz 36-177, and the bottom of 6E (1, 5, 9: returned as 1001, 1005, 1009). */
int sdr_wifi_channel(double mhz, uint16_t *at);
int sdr_ble_channel(double mhz, uint16_t *at);
const char *sdr_fpv_channel(double mhz, double tol_mhz, uint16_t *at);

#ifdef __cplusplus
}
#endif
