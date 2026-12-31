/**
 * map_points.h - the Recon's wardrive table: every device the wardriver
 * reports (Wi-Fi, BLE, Zigbee; RBL_WD), for the WARDRIVE screen and the MAP.
 *
 * Each device keeps the GPS position where it was heard strongest, as
 * wardrive maps do, taken from the fix at the moment it was heard (a short
 * history of fixes, interpolated); a device heard with no fix has none yet.
 * Filled from the shell's service tick (live_service), whatever is on
 * screen. 512 devices in PSRAM, the longest silent one goes when full.
 * `map_points_reset` starts a new session (an empty table).
 */
#pragma once

#include <stdint.h>

enum { WS_OPEN, WS_WEP, WS_WPA, WS_WPA2, WS_WPA3, WS_WPA23, WS_UNKNOWN = 255 };

struct MapPt {
    char addr[18];
    char name[33];
    uint8_t radio;          /* 0 Wi-Fi, 1 BLE, 2 Zigbee */
    bool open;              /* Wi-Fi: an open network */
    bool hasPos;
    uint8_t sec;            /* Wi-Fi: WS_*; else WS_UNKNOWN */
    uint8_t ch;
    int8_t rssi;            /* the strongest heard (where it was placed) */
    int8_t rssiNow;         /* the latest */
    uint16_t seen;
    double lat, lon;        /* where it was, when hasPos */
    uint32_t posMs;         /* when it was heard there (millis()) */
    bool posEst;            /* heard after the newest fix: run on from it, placed again when the next comes */
    uint32_t first, last;   /* millis() */
    bool counted;           /* this row was counted into the session (map_session_totals) */
    bool sesNew;            /* the device's first row this session (not one heard again after it was dropped) */
    uint8_t sesKind;        /* the MPK_* it was counted as */
    int32_t ses;            /* its place in the session's placed devices, -1 none yet */
};

void map_points_service(void);
void map_points_reset(void);
int map_points_count(void);
const MapPt *map_point(int i);         /* 0..count-1, nullptr past the end */
const MapPt *map_point_by(const char *addr);
uint32_t map_points_version(void);     /* bumps on every change */
uint32_t map_points_session_ms(void);  /* when this session began */

/* The session, since NEW SESSION (map_points_reset): every device found, past the table's 512
 * (which drops its longest silent), each counted once a session by its address (WARDRIVE's
 * totals), and every one placed, for the MAP: as many as SES_N, where it is placed (moved as it
 * is heard stronger while it is in the table, kept where it was once it is dropped). */
enum { MPK_WIFI24, MPK_WIFI5, MPK_BLE, MPK_ZB, MPK_N };
void map_session_totals(uint32_t out[MPK_N]);
int map_session_count(void);           /* devices placed this session */
/* Placed device i: its Web Mercator position over the whole world, 0 .. 2^32 each way (the
 * MAP's world() at zoom 0, over 256, times 2^32), its radio (0 Wi-Fi, 1 BLE, 2 Zigbee), and
 * for Wi-Fi whether it is an open network. */
bool map_session_pt(int i, uint32_t *u, uint32_t *v, uint8_t *radio, bool *open);
/* The session's places near the MAP's window, for its frame: world pixels at zoom z with 8 bits of
 * fraction (map_fx.h), cx, cy the window's middle, those within hw, hh pixels of it either way (and
 * a pixel more: the caller clips); radio -1 any, else that one; open: open Wi-Fi only. fn gets each
 * one's offset from the middle, in screen pixels, the newest first. One pass over the packed places,
 * a shift and a subtraction each. Returns how many it gave. */
typedef void (*map_ses_fn)(int dx, int dy, void *ctx);
int map_session_each(int z, int64_t cx, int64_t cy, int hw, int hh, int radio, bool open, map_ses_fn fn, void *ctx);
const char *map_sec_name(uint8_t sec); /* "OPEN" "WEP" "WPA" "WPA2" "WPA3" "WPA2/3" "?" */
/* Made-up places for the MAP's timing (`mapfill`, testing from USB): n devices scattered as far as
 * half (same units) either way about u, v, after the session's own; n 0 takes them away again (not
 * once a real one has come after them: NEW SESSION or a restart does). Only the MAP draws the
 * session's places, so nothing else sees them, and the session's totals don't move. Returns how
 * many it put down. */
int map_session_test_fill(int n, uint32_t u, uint32_t v, uint32_t half);
