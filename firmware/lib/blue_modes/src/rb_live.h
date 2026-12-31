#pragma once
/*
 * rb_live.h - the Recon screen's live feeds: what a mode captures, one row
 * per frame or advert, newest first, for the live list on the mode's screen
 * (recon_shell blue_live.cpp).
 *
 *   RBL_MODE  PCAP: every Wi-Fi frame (2.4 / 5 GHz) and 802.15.4 frame;
 *             BLE SNIFF: every advert. Fed from the mode's loop (its
 *             dashboard ring, which nothing else drains without `webui 1`)
 *             and the C5's 802.15.4 frames (mode_pcap.cpp).
 *   RBL_WD    the wardriver: each device it reports (new or seen again),
 *             fed from wdLoop (rb_wardrive.cpp, wd_live_obs).
 *
 * Rings live in PSRAM, allocated by rb_live_begin (loop context) and freed
 * on the mode's stop; a push to a ring not allocated does nothing. Pushes
 * and reads take a portMUX, so any task may push.
 */
#include <stddef.h>
#include <stdint.h>

enum { RBL_MODE = 0, RBL_WD = 1, RBL_RINGS = 2 };
enum : uint8_t { RBL_K_WIFI = 1, RBL_K_BLE = 2, RBL_K_154 = 3 };

#define RBL_F_NEW    1      /* wardrive: first time seen */
#define RBL_F_RANDOM 2      /* BLE: random address */
#define RBL_F_RETRY  4      /* Wi-Fi: retry bit */
#define RBL_F_PROT   8      /* Wi-Fi: protected */
#define RBL_F_OPEN   16     /* wardrive Wi-Fi: an open network */
#define RBL_F_MESH   32     /* wardrive: another node's sighting, over the mesh (dst: its id) */
#define RBL_F_POS    64     /* with RBL_F_MESH: raw[0..15] holds its lat, lon (doubles)  */
#define RBL_RAW      32     /* first bytes of the frame kept for the detail */

struct RbLiveRow {
    uint32_t ms;            /* millis() when it arrived */
    uint32_t idx;           /* the capture's own frame number (0 = none) */
    uint8_t kind;           /* RBL_K_* */
    uint8_t ch;             /* channel, 0 = unknown */
    int8_t rssi;
    uint8_t flags;          /* RBL_F_* */
    uint16_t len;           /* frame / payload length */
    int8_t txp;             /* BLE TX power, -128 = not sent */
    uint8_t atype;          /* BLE address type: 0 public 1 static 2 NRPA 3 RPA */
    uint16_t pan;           /* 802.15.4 PAN, 0xFFFF none; BLE: company ID, 0 none; RBL_WD Wi-Fi: security 0-5, 255 unknown */
    uint8_t nraw;
    char type[14];          /* "BEACON" "PROBE-REQ" "ADV_IND" "DATA" ... */
    char src[24];           /* transmitter / advertiser / 802.15.4 source */
    char dst[24];
    char bssid[18];
    char name[33];          /* SSID, BLE name, wardrive text */
    uint8_t raw[RBL_RAW];
};

bool rb_live_begin(int ring, int rows);    /* allocate (PSRAM); true when ready */
void rb_live_free(int ring);
void rb_live_reset(int ring);              /* empty it, keep the memory */
bool rb_live_ready(int ring);
void rb_live_push(int ring, const RbLiveRow &r);
uint32_t rb_live_seq(int ring);            /* rows pushed so far (bumps on every push) */
int rb_live_count(int ring);
bool rb_live_get(int ring, int i, RbLiveRow *out);   /* 0 = newest */
uint32_t rb_live_rate(int ring);           /* rows in the last whole second */

/* The wardriver's hook (rb_wardrive.cpp wdLoop): kind WD_WIFI 1, WD_BLE 2,
 * WD_154 3; mac is 6 bytes, most significant first; sec the Wi-Fi security
 * (0 open, 255 unknown). */
void wd_live_obs(uint8_t kind, const uint8_t *mac, const char *txt, uint8_t ch, int8_t rssi, bool isNew, uint8_t sec);
