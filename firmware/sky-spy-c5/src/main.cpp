/**
 * sky-spy-c5 - the Recon board's C5 as the co-scan radio.
 *
 * The Recon's C5 holds two images: C5VRX (FPV video, slot 0) and this one
 * (slot 1). The display's S3 boots C5VRX only while FPV is open and this
 * image the rest of the time (c5_coscan.cpp on the S3). Here the C5 does all
 * the Wi-Fi sniffing, 2.4 and 5 GHz, plus 802.15.4 (Zigbee / Thread) in
 * slices of the same radio, so the S3 keeps BLE and the mesh to itself.
 *
 * The S3 picks the role (link_proto.h, LINK_T_SCAN) from the mode it runs:
 *   RID     drone Remote ID on UNII-3 149-165 (Sky Spy; the default until the
 *           display says otherwise, exactly as the first sky-spy-c5)
 *   DETECT  match the display's list (OUI / MAC / SSID): HIT lines
 *   PCAP    every frame, as FRAME packets for the S3's capture
 *   SURVEY  every device heard: DEV lines
 *   IDLE    radio off
 * Remote ID frames are decoded in every role but IDLE, so a drone shows up
 * whatever the S3 runs. Each drone report is one Sky Spy JSON line (now with
 * "band"), on the C5's USB and over the link. So are probe requests, while the
 * display asks (LINK_SF_PROBES): every device's ask for a network, PROBE packets,
 * for the phone's probe lists (the display's probe_gate.h). Over the link each
 * drone line comes just after a DRONEX packet (link_proto.h): the drone's Location
 * and System messages as it sent them (the fix's time, speed, heights, positions
 * to 1e-7 degrees), which the line has no room for.
 *
 * The drone watch (hop_task): wherever the survey's hop runs (SURVEY, DETECT, RID
 * with wardrive on), the radio drops in on Remote ID's channels, 6 and 149, after
 * every step, and while a drone is heard it spends most of its time on that drone's
 * channel: a drone in the air is heard frame after frame, not once a cycle. Sky Spy's
 * own plan (RID) sits on 6 and 149 already, so there only the heard drone's channel
 * is added.
 *
 * Firmware updates come from the display over the same link (link_ota.h).
 *
 * TALK (link_proto.h LINK_T_TALK): the walkie-talkie's radio. While the display asks, no scan: parked
 * on its 2.4 GHz channel with ESP-NOW at the Long Range rate, it sends the sealed frames the display
 * hands over and passes back what it hears. The fleet key and the voice never come here.
 *
 * SIGGEN (link_proto.h LINK_SCAN_SIGGEN, siggen_core.h): the display can also make this image a
 * test signal generator for a Faraday cage. It restarts into a test mode that does no scanning
 * at all (siggen.c: Espressif's RF test library has the radio), sends the carrier or the test
 * packets asked for, and restarts as the scanner when told, on any ROLE, or when the display
 * has said nothing for 3 s.
 *
 * The NeoPixels (fx_core.h, link_proto.h LINK_T_FX): the display sends the look of the screen it
 * shows and a one-shot light for each touch and detection; this image animates them, the front and
 * the back each their own, at the level of SETTINGS > LED (LINK_CMD_LED). Dark before an update or a
 * switch to another image (ESP-SDR leaves them as they were last written). The display's FLASHLIGHT
 * (LINK_CMD_TORCH) holds the back one to its colour at full scale while it keeps coming. Level 0 (the
 * display's LED switch off: the top button twice) is every light dark, this image's own too: the look,
 * FLASHLIGHT's colour, a colour sent as it is (LINK_CMD_RGB) and SIGGEN's red.
 *
 * The battery: its voltage every 2 s (LINK_LINE_BAT), with whether a USB host is on this XIAO's USB-C
 * (the display tells charging from it, and from the voltage, batt_core.h), and at once when that host
 * comes or goes.
 *
 * Pins (carrier, see the factory test): link TX GPIO11 -> display GPIO38,
 * link RX GPIO12, NeoPixels GPIO23 (2 chained). Never touch D0-D3, D10 or
 * MTDI/MTDO/MTCK: they carry C5VRX's I/Q bus on this board.
 */
#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_now.h>
#include <esp_ieee802154.h>
#include <esp_ota_ops.h>
#include <nvs_flash.h>

#include "link_proto.h"
#include "fx_core.h"
#include "fx_now.h"
#include "gps_core.h"
#define LINK_OTA_RECEIVER
#include "link_ota.h"
#include "probe_gate.h"
#include "opendroneid.h"
#include "odid_wifi.h"
#include "ble_scan.h"
#include "grove.h"
#include "siggen.h"
#include "siggen_core.h"
#include "rid_serial.h"
#include "mac_privacy.h"
#include "ms_time.h"
#include "netcheck.h"

#define PIN_LINK_TX 11
#define PIN_LINK_RX 12
#define PIN_NEO     23
#define PIN_GPS_RX  24          /* the SAM-M10Q's TXD, 9600 baud (its default: nothing writes to it) */
#define PIN_BAT     6           /* XIAO ESP32-C5: battery through a 1:2 divider (2 x 100K) */
#define PIN_BAT_EN  26          /* ...switched on by this pin, high (Seeed's wiki), and left on (bat_begin) */
#define NEO_COUNT   2
#define LINK_BAUD   4000000     /* the first of the display's two link rates */

/* This image's kind (link_ota.h reports it; tools sort images by it). */
extern "C" const char FW_KIND[] = "OUISPY-KIND=reconrid";
/* ...and its build, as the S3 images carry theirs: an Arduino build's app description names only
 * its library's date (arduino-lib-builder), so the app reads this one (firmware.dart buildStamp). */
extern "C" const char FW_BUILD[] = "OUISPY-BUILD=" __DATE__ " " __TIME__;
/* Arduino: a freshly updated image is confirmed by link_ota.h once the
 * display answers, not at boot. */
extern "C" bool verifyRollbackLater() { return true; }

/* ------------------------------------------------------------ channels */
static const uint8_t k_rid_ch[] = { 149, 153, 157, 161, 165 };
static const uint8_t k_5g_ch[] = { 36,  40,  44,  48,  52,  56,  60,  64,  100, 104, 108, 112, 116,
                                   120, 124, 128, 132, 136, 140, 144, 149, 153, 157, 161, 165 };
#define RID_DWELL_MS 60

/* The drone watch (hop_task): after every step of the survey's hop, a visit to where Remote ID is.
 * With no drone heard, 50 ms on channel 6 (NAN Remote ID's channel, and most beacon Remote ID's),
 * every 4th visit on 149 instead (5 GHz Remote ID) when the plan has 5 GHz. A channel Remote ID was
 * heard on in the last 60 s takes the visits instead, 300 ms each, such channels taking turns; after
 * every 4th, a 110 ms look at 6 or 149 where no drone is held (in turn when it is both), so a second
 * drone there is found. Sky Spy's own plan (10 steps of 60 ms, 6 three times and 149 once) gets the
 * drone visits and looks alone. The default survey plan (13 x 2.4 GHz and 25 x 5 GHz at 100 ms,
 * 16 x 802.15.4 at 50 ms: 4.6 s; the driver refuses 2.4 GHz 12-13, so those steps stay on the
 * channel before), simulated with beacon Remote ID every 100 TU, gives (share of the time, the
 * longest time away in ms; a new drone found in: median, 95%):
 *                        cycle   6           149         new drone on 6     on 149
 *   no drone             7.3 s   30% (250)   12% (500)   0.2 s, 0.7 s       0.5 s, 1.5 s
 *   a drone on 6         22.3 s  74% (210)   8% (1550)                      0.8 s, 1.6 s
 *   a drone on 149       22.3 s  8% (1550)   74% (210)   0.8 s, 1.6 s
 *   drones on 6 and 149  20.8 s  40% (500)   39% (500)
 *   Sky Spy, no drone    0.6 s   30% (180)   10% (540)   0.2 s, 0.6 s       0.5 s, 2.2 s
 *   Sky Spy, drone on 6  3.9 s   82% (170)   9% (1440)                      0.7 s, 1.5 s
 *   Sky Spy, 6 and 149   3.6 s   47% (420)   43% (420)
 * and every other channel keeps its one step a cycle. A look lasts 110 ms because beacon Remote ID
 * comes every 100 TU (102.4 ms): a look longer than that, with room for the frame itself, hears a
 * drone on the channel the first time, where a 50 ms one heard it about half the time and a second
 * drone could wait 4 s or more. The BLE scan's window (50 ms in every 100, ble_scan.cpp) is not
 * touched: the visits only choose the Wi-Fi channel the radio is on. */
#define WATCH_MS         50      /* no drone: a visit to 6 or 149 */
#define WATCH_5G_EVERY   4       /* no drone: every 4th visit to 149 */
#define WATCH_LOOK_MS    110     /* drones held: a look at 6 or 149, longer than a beacon interval */
#define WATCH_LOOK_EVERY 4       /* drones held: a look after every 4th visit, at 6 or 149 where none is held (in turn) */
#define DRONE_VISIT_MS   300     /* a visit to a drone's channel */
#define DRONE_HOLD_MS    60000   /* a channel stays a drone's this long after its last frame */
#define DRONE_CH_N       4       /* drone channels held at once, visited in turn */
#define DRONE_MOVE_DB    6       /* a drone's frame this much louder next door: its channel moves there */

/* A hop step: Wi-Fi channel (1-14, 36-177) or 802.15.4 channel (11-26). */
struct Step { uint8_t phy, ch; uint16_t ms; };
#define MAX_STEPS 64

/* ---------------------------------------------------------------- state */
static void talk_leave(const char *why);   /* TALK (below): an update or SIGGEN takes the radio back */
static void on_talk(uint8_t op, uint8_t b, const uint8_t *p, int len);
static volatile uint8_t s_role = LINK_ROLE_RID;
static link_scan_role_t s_cfg = { LINK_BAND_ALL, LINK_FT_MGMT | LINK_FT_CTRL | LINK_FT_DATA, 256, 0, 0x1fff, 100, 0 };
static volatile bool s_plan_dirty = true;
static volatile uint8_t s_channel = k_rid_ch[0], s_phy = LINK_PHY_WIFI;
static volatile bool s_paused;           /* a firmware update has the link and the CPU */
static volatile bool s_hopParked;        /* the hop task stands still (TALK, an update, FREEDRIVER's check) */
static uint8_t s_bad5[24];               /* 5 GHz channels the driver refused */
static int s_nbad5;
static bool s_zb_ok;                     /* 802.15.4 came up */

static volatile uint32_t s_n_frames, s_n_zb, s_n_hits, s_n_drop, s_n_rid, s_n_dev;
static volatile uint32_t s_n_ridlost;    /* drone reports lost to a full queue (the Wi-Fi task) */
static volatile uint32_t s_n_dv, s_n_wv; /* the drone watch's visits (hop_task): to drones' channels, to 6 / 149 */
static uint8_t s_top2g = 11;             /* the last 2.4 GHz channel the driver tunes (its country, setup) */

/* The filter list (DETECT), replaced whole by LIST_BEGIN .. LIST_END. */
struct Flt { uint8_t type, n; uint8_t b[32]; };
#define MAX_FLT 96
static Flt s_flt[MAX_FLT], s_flt_new[MAX_FLT];
static volatile int s_nflt;
static int s_nflt_new;
static uint32_t s_flt_crc, s_flt_crc_new;
static portMUX_TYPE s_flt_mux = portMUX_INITIALIZER_UNLOCKED;

static uint32_t crc32_upd(uint32_t c, const uint8_t *p, size_t n)
{
    c = ~c;
    while (n--) {
        c ^= *p++;
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

/* ------------------------------------------------------------- queues */
/* Drones, hits, devices, 802.15.4 frames and PCAP frames are queued from the
 * Wi-Fi task / the 802.15.4 ISR and sent from loop(), the link's only writer. */
struct Drone {
    uint8_t mac[6];
    int8_t rssi;
    uint8_t channel;
    char uav_id[ODID_ID_SIZE + 1];
    uint8_t id_type;             /* ODID ID type: 1 a serial (CTA-2063-A) */
    uint8_t via;                 /* RID_VIA_*: what it came in */
    double lat, lon, pilot_lat, pilot_lon;
    int alt_msl;
    uint8_t has;                 /* LINK_DRONEX_*: which of loc, sys this report holds (DRONEX) */
    uint8_t loc[ODID_MESSAGE_SIZE];  /* its Location message, byte for byte as the drone sent it */
    uint8_t sys[ODID_MESSAGE_SIZE];  /* its System message, the same */
};
static_assert(sizeof(link_dronex_t::loc) == ODID_MESSAGE_SIZE && sizeof(link_dronex_t::sys) == ODID_MESSAGE_SIZE,
              "DRONEX carries Remote ID messages whole");
enum { RID_VIA_BEACON, RID_VIA_NAN, RID_VIA_SSID };
struct Hit {
    uint8_t mac[8], maclen;      /* 6 Wi-Fi, 8 EUI-64 */
    int8_t rssi;
    uint8_t ch, phy, fi;         /* fi 0xff: a survey device, not a filter hit */
    char kind[8];
    char ssid[33];
    uint16_t pan;                /* 802.15.4: PAN ID (0xffff none) */
    uint8_t lqi;                 /* 802.15.4: link quality */
};
struct ZbFrame { uint8_t len, ch; int8_t rssi; uint8_t lqi; uint8_t data[127]; };

static QueueHandle_t s_drones, s_hits, s_zbq;
static ODID_UAS_Data s_uas;              /* callback scratch (Wi-Fi task only), cleared before every
                                          * frame's decode (rid_frame): a report holds its own frame's
                                          * messages, never another drone's */

/* PCAP: a byte ring of [PHdr | bytes], filled by the Wi-Fi task and loop(),
 * drained by loop(). When the link cannot keep up (4 Mbaud is about
 * 400 KB/s) frames are dropped and counted. */
#define PRING_SIZE (48 * 1024)
static uint8_t *s_pring;
static volatile uint32_t s_ph, s_pt;     /* head (writer), tail (reader), running byte counts */
static portMUX_TYPE s_pmux = portMUX_INITIALIZER_UNLOCKED;
struct PHdr { uint8_t phy, ch; int8_t rssi; uint8_t rate; uint16_t cap, orig; };

static bool pring_put(const PHdr &h, const uint8_t *d)
{
    uint32_t need = sizeof(PHdr) + h.cap;
    bool ok = false;
    portENTER_CRITICAL(&s_pmux);
    if (s_ph - s_pt + need <= PRING_SIZE) {
        uint32_t at = s_ph;
        const uint8_t *src = (const uint8_t *)&h;
        for (uint32_t i = 0; i < sizeof(PHdr); ++i) s_pring[(at + i) % PRING_SIZE] = src[i];
        at += sizeof(PHdr);
        uint32_t first = PRING_SIZE - at % PRING_SIZE;
        if (first > h.cap) first = h.cap;
        memcpy(s_pring + at % PRING_SIZE, d, first);
        memcpy(s_pring, d + first, h.cap - first);
        s_ph += need;
        ok = true;
    }
    portEXIT_CRITICAL(&s_pmux);
    if (!ok) s_n_drop++;
    return ok;
}

/* ---------------------------------------------------------- wardrive */
/* Every access point once per BSSID per 2 s (it beacons ~10 times a second);
 * the S3's wardriver (rb_wardrive.cpp) decides what to print and send. */
static uint32_t s_wdKey[256], s_wdMs[256];
static bool wd_held(const uint8_t *mac)
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < 6; ++i) h = (h ^ mac[i]) * 16777619u;
    if (!h) h = 1;
    uint32_t now = millis();
    uint8_t s = h & 255;
    if (s_wdKey[s] == h && now - s_wdMs[s] < 2000) return true;
    s_wdKey[s] = h;
    s_wdMs[s] = now;
    return false;
}

/* ------------------------------------------------------ probe requests */
/* While the display asks (LINK_SF_PROBES), every probe request heard, whatever the role: who
 * asked, for which network (none: any), how loud, on which channel. A burst's repeats of one ask
 * stop here (probe_gate.h ph_held: a pair once every 2 s); the rest are queued from the Wi-Fi
 * task and sent from loop() as PROBE packets, the display's probe gate deciding what goes on to
 * the phone. */
struct ProbeRq {
    uint8_t sa[6];
    int8_t rssi;
    uint8_t ch;
    uint8_t n;                   /* the name's bytes, 0 for a wildcard probe */
    uint8_t ssid[32];
};
#define PR_HOLD_SLOTS 512        /* pairs held at once (4 KB): a crowd's every burst */
static QueueHandle_t s_prq;
static ProbeHold *s_prHold;
static uint32_t s_n_pr;                  /* sent (loop() alone) */
static volatile uint32_t s_n_prlost;     /* lost to a full queue (the Wi-Fi task) */

static void probe_frame(const uint8_t *p, int len, int8_t rssi, uint8_t ch)
{
    const uint8_t *ss;
    size_t sn;
    if (!s_prq || !s_prHold || !pg_probe_ssid(p, (size_t)len, &ss, &sn)) return;
    uint32_t key = pg_key(p + 10, ss, sn);
    if (ph_held(s_prHold, PR_HOLD_SLOTS, key, millis())) return;
    ProbeRq r;
    memcpy(r.sa, p + 10, 6);
    r.rssi = rssi;
    r.ch = ch;
    r.n = (uint8_t)sn;
    memcpy(r.ssid, ss, sn);
    if (xQueueSend(s_prq, &r, 0) == pdTRUE) return;
    s_n_prlost = s_n_prlost + 1;
    ph_unmark(s_prHold, PR_HOLD_SLOTS, key);    /* the device's next probe takes it */
}

/* -------------------------------------------------------- Remote ID */
/* The drone watch's channels (hop_task): where Remote ID was heard. A channel stays a drone's for
 * DRONE_HOLD_MS after its last frame; the Wi-Fi task writes, the hop task reads. */
struct DroneCh {
    uint8_t ch;                  /* 0: free */
    int8_t rssi;                 /* the last frame heard on the channel itself */
    uint8_t mac[6];              /* whose */
    uint32_t ms;                 /* when */
};
static DroneCh s_dch[DRONE_CH_N];
static portMUX_TYPE s_dmux = portMUX_INITIALIZER_UNLOCKED;

/* A Remote ID frame from mac, sent on ch (sure: certainly; rid_sent_on). A 2.4 GHz frame that may
 * be a neighbour's is the drone's own channel heard off it while that drone holds a channel within
 * reach (a drone on 6 must not take a second channel on 5), unless it is DRONE_MOVE_DB louder here:
 * then this was its channel all along. Else the channel's entry, a free or lapsed one, or the oldest. */
static void drone_heard(const uint8_t *mac, int8_t rssi, uint8_t ch, bool sure)
{
    uint32_t now = millis(), spareAge = 0;
    portENTER_CRITICAL(&s_dmux);
    DroneCh *same = nullptr, *mine = nullptr, *spare = nullptr;
    for (DroneCh &e : s_dch) {
        bool live = e.ch && now - e.ms < DRONE_HOLD_MS;
        if (live && e.ch == ch) same = &e;
        else if (live && !sure && ch <= 14 && e.ch <= 14 && e.ch + 4 >= ch && e.ch <= ch + 4 && !memcmp(e.mac, mac, 6))
            mine = &e;
        uint32_t age = live ? now - e.ms : UINT32_MAX;
        if (!spare || age > spareAge) {
            spare = &e;
            spareAge = age;
        }
    }
    if (mine && !same) {
        if (rssi >= mine->rssi + DRONE_MOVE_DB) {
            mine->ch = ch;
            mine->rssi = rssi;
        }
        mine->ms = now;
    } else {
        DroneCh *e = same ? same : spare;
        e->ch = ch;
        e->rssi = rssi;
        memcpy(e->mac, mac, 6);
        e->ms = now;
    }
    portEXIT_CRITICAL(&s_dmux);
}

/* The channel a Remote ID frame heard on ch was sent on, *sure when certain. A 2.4 GHz receiver hears
 * its neighbours too (a drone on 6 turns up on 4 to 8), so there a NAN frame is on 6 (NAN's channel)
 * and a beacon on the channel its DS Parameter Set names (one this driver tunes, within reach of ch);
 * anything else is ch, not certain. 5 GHz channels do not overlap. */
static uint8_t rid_sent_on(const uint8_t *p, int len, uint8_t ch, bool nan, bool *sure)
{
    *sure = true;
    if (ch > 14) return ch;
    if (nan) {
        if (ch >= 2 && ch <= 10) return 6;
    } else {
        for (int off = 36; off + 1 < len; off += p[off + 1] + 2) {
            if (off + 2 + p[off + 1] > len) break;
            if (p[off] != 3 || p[off + 1] != 1) continue;
            uint8_t ds = p[off + 2];
            if (ds >= 1 && ds <= s_top2g && ds + 4 >= ch && ds <= ch + 4) return ds;
            break;
        }
    }
    *sure = false;
    return ch;
}

/* The pack's Location and System messages byte for byte as the drone sent them (DRONEX): only those
 * this frame's decode took, which s_uas's flags say (it is cleared for every frame, rid_frame). The
 * flags also vouch for the pack: set, it passed the decoder's checks and lies inside the frame. */
static void rid_raw(Drone &d, const uint8_t *pack)
{
    if (!pack || !(s_uas.LocationValid || s_uas.SystemValid)) return;
    const ODID_MessagePack_encoded *mp = (const ODID_MessagePack_encoded *)pack;
    for (int k = 0; k < mp->MsgPackSize && k < ODID_PACK_MAX_MESSAGES; ++k) {
        const uint8_t *m = mp->Messages[k].rawData;
        ODID_messagetype_t t = decodeMessageType(m[0]);
        if (t == ODID_MESSAGETYPE_LOCATION && s_uas.LocationValid) {
            memcpy(d.loc, m, ODID_MESSAGE_SIZE);
            d.has |= LINK_DRONEX_LOC;
        } else if (t == ODID_MESSAGETYPE_SYSTEM && s_uas.SystemValid) {
            memcpy(d.sys, m, ODID_MESSAGE_SIZE);
            d.has |= LINK_DRONEX_SYS;
        }
    }
}

/* A Remote ID frame's drone, from what s_uas holds now, queued for loop(); sent_on / sure: where it
 * was sent (rid_sent_on), for the drone watch; pack: its message pack (nullptr: none). */
static void rid_report(const uint8_t *mac, int8_t rssi, uint8_t via, uint8_t sent_on, bool sure, const uint8_t *pack)
{
    Drone d;
    memset(&d, 0, sizeof(d));
    memcpy(d.mac, mac, 6);
    d.rssi = rssi;
    d.channel = s_channel;
    d.via = via;
    if (s_uas.BasicIDValid[0]) {
        strncpy(d.uav_id, (const char *)s_uas.BasicID[0].UASID, ODID_ID_SIZE);
        uint8_t t = (uint8_t)s_uas.BasicID[0].IDType;
        d.id_type = t <= ODID_IDTYPE_SPECIFIC_SESSION_ID ? t : ODID_IDTYPE_NONE;
    }
    if (s_uas.LocationValid) {
        d.lat = s_uas.Location.Latitude;
        d.lon = s_uas.Location.Longitude;
        d.alt_msl = (int)s_uas.Location.AltitudeGeo;
    }
    if (s_uas.SystemValid) {
        d.pilot_lat = s_uas.System.OperatorLatitude;
        d.pilot_lon = s_uas.System.OperatorLongitude;
    }
    rid_raw(d, pack);
    drone_heard(mac, rssi, sent_on, sure);
    if (xQueueSend(s_drones, &d, 0) == pdTRUE) s_n_rid = s_n_rid + 1;
    else s_n_ridlost = s_n_ridlost + 1;
}

/* A beacon whose network is named RID-<serial> (rid_serial.h) and carries no Remote ID we could
 * read: the name alone says which drone it is, so it is reported as that drone with its serial
 * and nothing else (no position), and the S3 matches it to the same serial heard on another
 * radio. Only a well-formed serial counts. Once per access point per 2 s (it beacons about ten
 * times a second). true: it was one. */
static bool rid_ssid(const uint8_t *p, int len, int8_t rssi)
{
    if (len < 38 || p[36] != 0) return false;     /* the SSID element comes first */
    int n = p[37];
    if (38 + n > len) return false;
    char id[RID_SERIAL_MAX + 1];
    if (!rid_ssid_serial(p + 38, n, id)) return false;
    static uint32_t s_key[32], s_at[32];
    uint32_t h = 2166136261u;
    for (int i = 0; i < 6; ++i) h = (h ^ p[10 + i]) * 16777619u;
    if (!h) h = 1;
    uint32_t now = millis();
    uint8_t k = h & 31;
    if (s_key[k] == h && now - s_at[k] < 2000) return true;
    s_key[k] = h;
    s_at[k] = now;
    Drone d;
    memset(&d, 0, sizeof(d));
    memcpy(d.mac, p + 10, 6);
    d.rssi = rssi;
    d.channel = s_channel;
    strlcpy(d.uav_id, id, sizeof(d.uav_id));
    d.id_type = ODID_IDTYPE_SERIAL_NUMBER;
    d.via = RID_VIA_SSID;
    if (xQueueSend(s_drones, &d, 0) == pdTRUE) s_n_rid = s_n_rid + 1;
    else s_n_ridlost = s_n_ridlost + 1;
    return true;
}

/* Where a NAN frame's message pack starts, as wifi.c reads it there: the 802.11 header, NAN's service
 * discovery header, the service descriptor attribute and the message counter. */
static const size_t k_nan_pack = sizeof(ieee80211_mgmt) + sizeof(nan_service_discovery) +
                                 sizeof(nan_service_descriptor_attribute) + sizeof(ODID_service_info);

/* true: the frame was Remote ID (decoded and queued). ch: the channel it was heard on. */
static bool rid_frame(uint8_t *p, int len, int8_t rssi, uint8_t ch)
{
    static const uint8_t nan_dest[6] = { 0x51, 0x6f, 0x9a, 0x01, 0x00, 0x00 };
    bool sure;
    if (memcmp(nan_dest, p + 4, 6) == 0) {
        char src[6] = { 0 };
        memset(&s_uas, 0, sizeof(s_uas));
        if (odid_wifi_receive_message_pack_nan_action_frame(&s_uas, src, p, len) == 0) {
            uint8_t on = rid_sent_on(p, len, ch, true, &sure);
            rid_report(p + 10, rssi, RID_VIA_NAN, on, sure, p + k_nan_pack);
        }
        return true;
    }
    if (p[0] != 0x80) return false;            /* beacon with a Remote ID vendor IE */
    bool any = false;
    for (int off = 36; off + 1 < len; off += p[off + 1] + 2) {
        int typ = p[off], ielen = p[off + 1];
        if (off + 2 + ielen > len) break;
        bool rid = typ == 0xdd && ielen > 5 &&
                   ((p[off + 2] == 0x90 && p[off + 3] == 0x3a && p[off + 4] == 0xe6) ||
                    (p[off + 2] == 0xfa && p[off + 3] == 0x0b && p[off + 4] == 0xbc));
        if (!rid) continue;
        int j = off + 7;
        memset(&s_uas, 0, sizeof(s_uas));
        odid_message_process_pack(&s_uas, p + j, len - j);
        uint8_t on = rid_sent_on(p, len, ch, false, &sure);
        rid_report(p + 10, rssi, RID_VIA_BEACON, on, sure, p + j);
        any = true;
    }
    if (!any) any = rid_ssid(p, len, rssi);
    return any;
}

/* ------------------------------------------------------------ matching */
/* SSID of a beacon / probe response (IEs from 36) or probe request (from 24). */
static void frame_ssid(const uint8_t *p, int len, char *out)
{
    out[0] = 0;
    uint8_t st = p[0] & 0xfc;
    int off = st == 0x40 ? 24 : (st == 0x80 || st == 0x50) ? 36 : -1;
    if (off < 0 || off + 2 > len || p[off] != 0) return;
    int n = p[off + 1];
    if (n > 32 || off + 2 + n > len) return;
    for (int i = 0; i < n; ++i) out[i] = (p[off + 2 + i] >= 0x20 && p[off + 2 + i] < 0x7f) ? (char)p[off + 2 + i] : '?';
    out[n] = 0;
}

static bool ci_contains(const char *hay, const uint8_t *needle, uint8_t n)
{
    if (!n) return false;
    for (const char *h = hay; *h; ++h) {
        uint8_t i = 0;
        while (i < n && h[i] && tolower((unsigned char)h[i]) == tolower(needle[i])) ++i;
        if (i == n) return true;
    }
    return false;
}

/* The first filter that matches this address (6 or 8 bytes) or SSID, -1 none. */
static int match(const uint8_t *addr, int alen, const char *ssid)
{
    int n = s_nflt;
    for (int i = 0; i < n; ++i) {
        const Flt &f = s_flt[i];
        if (f.type == LINK_LF_OUI && addr && f.n == 3 && !memcmp(addr, f.b, 3)) return i;
        if (f.type == LINK_LF_MAC && addr && alen == 6 && f.n == 6 && !memcmp(addr, f.b, 6)) return i;
        if (f.type == LINK_LF_SSID && ssid && ssid[0] && ci_contains(ssid, f.b, f.n)) return i;
    }
    return -1;
}

static const char *mgmt_kind(uint8_t fc0)
{
    switch (fc0 & 0xfc) {
    case 0x80: return "beacon";
    case 0x40: return "probe";
    case 0x50: return "presp";
    default: return "mgmt";
    }
}

static void queue_hit(const uint8_t *addr, int alen, int8_t rssi, uint8_t ch, uint8_t phy, int fi,
                      const char *kind, const char *ssid)
{
    Hit h;
    memset(&h, 0, sizeof(h));
    memcpy(h.mac, addr, alen);
    h.maclen = (uint8_t)alen;
    h.rssi = rssi;
    h.ch = ch;
    h.phy = phy;
    h.fi = (uint8_t)fi;
    strlcpy(h.kind, kind, sizeof(h.kind));
    if (ssid) strlcpy(h.ssid, ssid, sizeof(h.ssid));
    if (xQueueSend(s_hits, &h, 0) == pdTRUE) s_n_hits++;
    else s_n_drop++;
}

/* ------------------------------------------------------ Wi-Fi capture */
static void rx_cb(void *buf, wifi_promiscuous_pkt_type_t type)
{
    if (s_paused || s_phy != LINK_PHY_WIFI) return;
    const wifi_promiscuous_pkt_t *pkt = (const wifi_promiscuous_pkt_t *)buf;
    uint8_t *p = (uint8_t *)pkt->payload;
    int len = pkt->rx_ctrl.sig_len;
    if (type == WIFI_PKT_MGMT || type == WIFI_PKT_DATA) len -= 4;   /* no FCS */
    if (len < 10) return;
    int8_t rssi = pkt->rx_ctrl.rssi;
    uint8_t ch = pkt->rx_ctrl.channel ? pkt->rx_ctrl.channel : s_channel;
    s_n_frames++;
    uint8_t role = s_role;

    if (type == WIFI_PKT_MGMT && len >= 24 && role != LINK_ROLE_IDLE) {
        if (rid_frame(p, len, rssi, ch) && role == LINK_ROLE_RID) return;
    }
    /* a probe request, whatever the role, for the display's probe gate (PROBE packets) */
    if ((s_cfg.flags & LINK_SF_PROBES) && type == WIFI_PKT_MGMT && role != LINK_ROLE_IDLE && (p[0] & 0xfc) == 0x40)
        probe_frame(p, len, rssi, ch);
    if ((s_cfg.flags & LINK_SF_WARDRIVE) && type == WIFI_PKT_MGMT && len >= 36 &&
        ((p[0] & 0xfc) == 0x80 || (p[0] & 0xfc) == 0x50) && !wd_held(p + 10)) {
        PHdr w = { 2, ch, rssi, (uint8_t)pkt->rx_ctrl.rate, (uint16_t)(len < 600 ? len : 600), (uint16_t)len };
        pring_put(w, p);                         /* phy 2: a wardrive frame (WDFRAME) */
    }
    /* FREEDRIVER: the open networks, while the display asks (netcheck.cpp) */
    if (type == WIFI_PKT_MGMT && len >= 36 && role != LINK_ROLE_IDLE && ((p[0] & 0xfc) == 0x80 || (p[0] & 0xfc) == 0x50) &&
        net_listening())
        net_beacon(p, len, rssi, ch);
    if (role == LINK_ROLE_PCAP) {
        uint8_t bit = type == WIFI_PKT_MGMT ? LINK_FT_MGMT : type == WIFI_PKT_CTRL ? LINK_FT_CTRL :
                      type == WIFI_PKT_DATA ? LINK_FT_DATA : 0;
        if (!(s_cfg.ft & bit)) return;
        PHdr h = { LINK_PHY_WIFI, ch, rssi, (uint8_t)pkt->rx_ctrl.rate, 0, (uint16_t)len };
        uint16_t snap = type == WIFI_PKT_MGMT ? 2346 : s_cfg.snap ? s_cfg.snap : 256;
        h.cap = (uint16_t)(len < snap ? len : snap);
        pring_put(h, p);
        return;
    }
    if (len < 24 || (type != WIFI_PKT_MGMT && type != WIFI_PKT_DATA)) return;
    char ssid[33] = "";
    if (type == WIFI_PKT_MGMT) frame_ssid(p, len, ssid);
    const char *kind = type == WIFI_PKT_MGMT ? mgmt_kind(p[0]) : "data";
    if (role == LINK_ROLE_DETECT) {
        /* the transmitter, and the BSSID of a beacon (often the same) */
        int fi = match(p + 10, 6, ssid);
        if (fi >= 0) { queue_hit(p + 10, 6, rssi, ch, LINK_PHY_WIFI, fi, kind, ssid); return; }
        if ((p[0] & 0xfc) == 0x80 && memcmp(p + 10, p + 16, 6)) {
            fi = match(p + 16, 6, nullptr);
            if (fi >= 0) queue_hit(p + 16, 6, rssi, ch, LINK_PHY_WIFI, fi, kind, ssid);
        }
        return;
    }
    if (role == LINK_ROLE_SURVEY) {
        /* access points by their beacons, stations by their probes */
        uint8_t st = p[0] & 0xfc;
        if (st == 0x80 || st == 0x40) queue_hit(p + 10, 6, rssi, ch, LINK_PHY_WIFI, 0xff, kind, ssid);
    }
}

/* ------------------------------------------------------------ 802.15.4 */
static void IRAM_ATTR zb_rx_done(uint8_t *frame, esp_ieee802154_frame_info_t *info)
{
    ZbFrame f;
    uint8_t n = frame[0];
    f.len = n >= 2 ? (uint8_t)(n - 2) : 0;     /* the FCS bytes carry RSSI / LQI */
    if (f.len > sizeof(f.data)) f.len = sizeof(f.data);
    f.ch = info->channel;
    f.rssi = info->rssi;
    f.lqi = info->lqi;
    memcpy(f.data, frame + 1, f.len);
    BaseType_t woke = pdFALSE;
    if (f.len && xQueueSendFromISR(s_zbq, &f, &woke) != pdTRUE) s_n_drop++;
    esp_ieee802154_receive_handle_done(frame);
    if (woke) portYIELD_FROM_ISR();
}

/* The best address an 802.15.4 frame carries for its sender: the MAC
 * header's extended source, else the Zigbee NWK header's source IEEE address.
 * The EUI-64 (little endian on air) is reversed into eui[0..7]. */
static bool zb_source(const uint8_t *d, int len, uint8_t eui[8], uint16_t *pan)
{
    if (len < 3) return false;
    uint16_t fc = d[0] | (d[1] << 8);
    int type = fc & 7, dm = (fc >> 10) & 3, sm = (fc >> 14) & 3;
    bool comp = fc & 0x40, sec = fc & 0x08;
    int o = 3;
    *pan = 0xffff;
    if (dm) { if (o + 2 > len) return false; *pan = d[o] | (d[o + 1] << 8); o += 2; o += dm == 3 ? 8 : 2; }
    if (sm) {
        if (!comp) { if (o + 2 > len) return false; *pan = d[o] | (d[o + 1] << 8); o += 2; }
        if (sm == 3) {
            if (o + 8 > len) return false;
            for (int i = 0; i < 8; ++i) eui[i] = d[o + 7 - i];
            return true;
        }
        o += 2;
    }
    if (o > len) return false;
    /* Zigbee NWK: frame control, dst16, src16, radius, seq, [dst IEEE], [src IEEE] */
    if (type != 1 || sec || o + 8 > len) return false;
    uint16_t nfc = d[o] | (d[o + 1] << 8);
    if (((nfc >> 2) & 0xf) < 2) return false;   /* protocol version 2 (Zigbee 2007 and later) */
    int q = o + 8;
    if (nfc & 0x0800) q += 8;
    if (!(nfc & 0x1000) || q + 8 > len) return false;
    for (int i = 0; i < 8; ++i) eui[i] = d[q + 7 - i];
    return true;
}

static void queue_zb(const uint8_t eui[8], const ZbFrame &f, uint16_t pan, int fi)
{
    Hit h;
    memset(&h, 0, sizeof(h));
    memcpy(h.mac, eui, 8);
    h.maclen = 8;
    h.rssi = f.rssi;
    h.ch = f.ch;
    h.phy = LINK_PHY_154;
    h.fi = (uint8_t)fi;
    strlcpy(h.kind, "154", sizeof(h.kind));
    h.pan = pan;
    h.lqi = f.lqi;
    if (xQueueSend(s_hits, &h, 0) == pdTRUE) s_n_hits++;
    else s_n_drop++;
}

static void zb_handle(const ZbFrame &f)
{
    s_n_zb++;
    uint8_t role = s_role;
    uint8_t eui[8];
    uint16_t pan;
    bool wd = (s_cfg.flags & LINK_SF_WARDRIVE) && role != LINK_ROLE_SURVEY;
    if (role == LINK_ROLE_PCAP) {
        PHdr h = { LINK_PHY_154, f.ch, f.rssi, 0, f.len, f.len };
        pring_put(h, f.data);
        if (wd && zb_source(f.data, f.len, eui, &pan)) queue_zb(eui, f, pan, 0xff);
        return;
    }
    if (!zb_source(f.data, f.len, eui, &pan)) return;
    if (wd) queue_zb(eui, f, pan, 0xff);
    if (role == LINK_ROLE_DETECT) {
        int fi = match(eui, 8, nullptr);
        if (fi >= 0) queue_zb(eui, f, pan, fi);
    } else if (role == LINK_ROLE_SURVEY) {
        queue_zb(eui, f, pan, 0xff);
    }
}

static void zb_begin()
{
    esp_ieee802154_event_cb_list_t cb;
    memset(&cb, 0, sizeof(cb));
    cb.rx_done_cb = zb_rx_done;
    esp_ieee802154_event_callback_list_register(cb);
    if (esp_ieee802154_enable() != ESP_OK) {
        Serial.println("[C5SCAN] 802.15.4 failed to start");
        return;
    }
    esp_ieee802154_set_promiscuous(true);
    esp_ieee802154_set_coordinator(false);
    esp_ieee802154_set_rx_when_idle(false);
    esp_ieee802154_sleep();
    s_zb_ok = true;
}

/* ---------------------------------------------------------- NeoPixels */
/* WS2812B at 10 MHz RMT ticks: 0 = 0.3 us high, 0.9 us low; 1 = 0.9 / 0.3. LED1, the front (the
 * art's side), is first in the chain, LED2, the back, second. */
static rmt_data_t s_bits[NEO_COUNT * 24];
static fx_rgb_t s_neo[NEO_COUNT];           /* what they show */

static void neo_show2(fx_rgb_t front, fx_rgb_t back)
{
    int i = 0;
    s_neo[FX_FRONT] = front;
    s_neo[FX_BACK] = back;
    for (int led = 0; led < NEO_COUNT; ++led) {
        fx_rgb_t c = s_neo[led];
        uint32_t grb = ((uint32_t)c.g << 16) | ((uint32_t)c.r << 8) | c.b;
        for (int bit = 23; bit >= 0; --bit, ++i) {
            bool one = grb & (1u << bit);
            s_bits[i].level0 = 1;
            s_bits[i].duration0 = one ? 9 : 3;
            s_bits[i].level1 = 0;
            s_bits[i].duration1 = one ? 3 : 9;
        }
    }
    rmtWrite(PIN_NEO, s_bits, NEO_COUNT * 24, RMT_WAIT_FOR_EVER);
}

static void neo_show(uint8_t r, uint8_t g, uint8_t b)
{
    fx_rgb_t c = { r, g, b };
    neo_show2(c, c);
}

/* ---------------------------------------------------------------- out */
static void link_send(uint8_t kind, const uint8_t *p, int n)
{
    uint8_t pkt[LINK_PKT_MAX];
    int m = link_packet(pkt, LINK_T_LINE, kind, 0, p, n);
    if (m > 0) Serial0.write(pkt, m);
}

static void line_out(uint8_t kind, const char *line, int n, bool usb)
{
    if (n <= 0) return;
    if (n >= LINK_PAYLOAD_MAX) n = LINK_PAYLOAD_MAX;
    if (usb) Serial.println(line);
    link_send(kind, (const uint8_t *)line, n);
}

static const char *band_of(uint8_t phy, uint8_t ch)
{
    return phy == LINK_PHY_154 ? "154" : ch > 14 ? "5g" : "2g";
}

/* The S3 reads "idt" (the ID's type) and "via" ("wifi" a beacon's Remote ID, "nan" a NAN frame,
 * "ssid" a network named RID-<serial>), lib/oui_mesh/src/rb_mesh.cpp rbmesh_c5_drone. The longest
 * line (a 20-character ID, every number at its widest Remote ID can say) is 254 bytes: one link
 * payload. */
static void emit_drone(const Drone &d)
{
    char line[LINK_PAYLOAD_MAX + 1];
    const char *band = d.channel > 14 ? "5GHz" : "2.4GHz";
    static const char *const via[] = { "wifi", "nan", "ssid" };
    int n = snprintf(line, sizeof(line),
                     "{\"mac\":\"%02x:%02x:%02x:%02x:%02x:%02x\",\"rssi\":%d,\"band\":\"%s\",\"channel\":%u,"
                     "\"drone_lat\":%.6f,\"drone_long\":%.6f,\"drone_altitude\":%d,"
                     "\"pilot_lat\":%.6f,\"pilot_long\":%.6f,\"basic_id\":\"%s\",\"src\":\"c5\",\"idt\":%u,\"via\":\"%s\"}",
                     d.mac[0], d.mac[1], d.mac[2], d.mac[3], d.mac[4], d.mac[5], d.rssi, band, d.channel,
                     d.lat, d.lon, d.alt_msl, d.pilot_lat, d.pilot_lon, d.uav_id, d.id_type, via[d.via < 3 ? d.via : 1]);
    if (n >= (int)sizeof(line)) n = sizeof(line) - 1;
    line_out(LINK_LINE_DRONE, line, n, true);
}

/* DRONEX (link_proto.h link_dronex_t): the report's Location and System messages as the drone sent
 * them, over the link alone (binary: the USB keeps the JSON lines it always had). loop(), the link's
 * one writer, sends it just before the report's DRONE line, so nothing comes between them; every
 * report has one, "has" 0 when it carries neither, so a display never pairs a line with an older
 * report's messages. */
static void emit_dronex(const Drone &d)
{
    link_dronex_t x;
    memset(&x, 0, sizeof(x));
    x.ver = LINK_DRONEX_VER;
    memcpy(x.mac, d.mac, sizeof(x.mac));      /* the order the DRONE line prints */
    x.has = d.has;
    memcpy(x.loc, d.loc, sizeof(x.loc));      /* zeros where "has" says none */
    memcpy(x.sys, d.sys, sizeof(x.sys));
    link_send(LINK_LINE_DRONEX, (const uint8_t *)&x, (int)sizeof(x));
}

static void json_str(char *o, size_t cap, const char *s)
{
    size_t j = 0;
    for (; *s && j + 2 < cap; ++s) {
        if (*s == '"' || *s == '\\') o[j++] = '\\';
        o[j++] = *s;
    }
    o[j] = 0;
}

static void mac_text(char *o, const uint8_t *m, int n)
{
    char *q = o;
    for (int i = 0; i < n; ++i) q += sprintf(q, i ? ":%02x" : "%02x", m[i]);
}

/* Hits are rate-limited per address and filter: once, then at most every 2 s
 * (the S3's mesh layer limits mesh traffic again: new, then every 10 s).
 * Survey devices: once, then every 60 s. */
struct Seen { uint8_t mac[8]; uint8_t fi; uint32_t ms; };
#define SEEN_N 256
static Seen *s_seen;

static bool seen_due(const Hit &h, uint32_t every_ms)
{
    uint32_t now = millis();
    int slot = -1, oldest = 0;
    for (int i = 0; i < SEEN_N; ++i) {
        if (s_seen[i].ms && s_seen[i].fi == h.fi && !memcmp(s_seen[i].mac, h.mac, 8)) { slot = i; break; }
        if (s_seen[i].ms < s_seen[oldest].ms) oldest = i;
    }
    if (slot >= 0) {
        if (now - s_seen[slot].ms < every_ms) return false;
        s_seen[slot].ms = now ? now : 1;
        return true;
    }
    memcpy(s_seen[oldest].mac, h.mac, 8);
    s_seen[oldest].fi = h.fi;
    s_seen[oldest].ms = now ? now : 1;
    return true;
}

static void emit_hit(const Hit &h)
{
    bool dev = h.fi == 0xff;
    if (!seen_due(h, dev ? 60000 : 2000)) return;
    char mac[24], eui[24] = "", ssid[70] = "", line[LINK_PAYLOAD_MAX + 1];
    if (h.maclen == 8) {
        /* the S3's tables hold 6-byte addresses: OUI + the last three bytes */
        uint8_t m6[6] = { h.mac[0], h.mac[1], h.mac[2], h.mac[5], h.mac[6], h.mac[7] };
        mac_text(mac, m6, 6);
        mac_text(eui, h.mac, 8);
    } else {
        mac_text(mac, h.mac, 6);
    }
    json_str(ssid, sizeof(ssid), h.ssid);
    const char *sq = ssid[0] ? ",\"ssid\":\"" : "", *se = ssid[0] ? "\"" : "";
    const char *eq = eui[0] ? ",\"eui\":\"" : "", *ee = eui[0] ? "\"" : "";
    int n;
    if (dev) {
        char zx[32] = "";
        if (h.phy == LINK_PHY_154) snprintf(zx, sizeof(zx), ",\"pan\":\"%04X\",\"lqi\":%u", h.pan, h.lqi);
        n = snprintf(line, sizeof(line), "{\"t\":\"%s\",\"mac\":\"%s\",\"rssi\":%d,\"ch\":%u,\"band\":\"%s\",\"kind\":\"%s\"%s%s%s%s%s%s%s}",
                     h.phy == LINK_PHY_154 ? "154" : "wifi", mac, h.rssi, h.ch, band_of(h.phy, h.ch), h.kind,
                     sq, ssid, se, eq, eui, ee, zx);
        s_n_dev++;
    } else {
        n = snprintf(line, sizeof(line), "{\"mac\":\"%s\",\"rssi\":%d,\"ch\":%u,\"band\":\"%s\",\"fi\":%u,\"kind\":\"%s\"%s%s%s%s%s%s}",
                     mac, h.rssi, h.ch, band_of(h.phy, h.ch), h.fi, h.kind, sq, ssid, se, eq, eui, ee);
    }
    if (n >= (int)sizeof(line)) n = sizeof(line) - 1;
    line_out(dev ? LINK_LINE_DEV : LINK_LINE_HIT, line, n, !dev);
}

/* A probe request to the display: a PROBE packet (link_proto.h). */
static void emit_probe(const ProbeRq &r)
{
    uint8_t pl[sizeof(link_probe_t) + 32];
    int n = pr_pack(pl, sizeof pl, r.sa, r.rssi, r.ch, r.ssid, r.n);
    if (n <= 0) return;
    link_send(LINK_LINE_PROBE, pl, n);
    s_n_pr++;
}

/* That this image sends them (PROBE of LINK_PROBE_ON alone), while the role asks: the display
 * then takes probe requests from PROBE alone, none from the survey's DEV lines. */
static void probe_on_say()
{
    if (!(s_cfg.flags & LINK_SF_PROBES)) return;
    const uint8_t on = LINK_PROBE_ON;
    link_send(LINK_LINE_PROBE, &on, 1);
}

/* One queued frame from the PCAP ring, in pieces. */
static bool send_one_frame()
{
    static uint16_t s_id;
    static uint8_t frame[2400];
    PHdr h;
    portENTER_CRITICAL(&s_pmux);
    bool have = s_ph != s_pt;
    if (have) {
        uint8_t *dst = (uint8_t *)&h;
        for (uint32_t i = 0; i < sizeof(PHdr); ++i) dst[i] = s_pring[(s_pt + i) % PRING_SIZE];
        uint32_t at = s_pt + sizeof(PHdr);
        uint16_t cap = h.cap <= sizeof(frame) ? h.cap : sizeof(frame);
        uint32_t first = PRING_SIZE - at % PRING_SIZE;
        if (first > cap) first = cap;
        memcpy(frame, s_pring + at % PRING_SIZE, first);
        memcpy(frame + first, s_pring, cap - first);
        s_pt += sizeof(PHdr) + h.cap;
        h.cap = cap;
    }
    portEXIT_CRITICAL(&s_pmux);
    if (!have || !h.cap) return have;
    uint8_t pl[LINK_PAYLOAD_MAX];
    uint8_t kind = h.phy == 2 ? LINK_LINE_WDFRAME : LINK_LINE_FRAME;
    link_frame_hdr_t fh = { (uint8_t)(h.phy == 2 ? LINK_PHY_WIFI : h.phy), h.ch, h.rssi, h.rate, s_id++, h.cap, h.orig, 0 };
    const int room = LINK_PAYLOAD_MAX - (int)sizeof(fh);
    for (uint16_t off = 0; off < h.cap;) {
        int n = h.cap - off < room ? h.cap - off : room;
        fh.off = off;
        memcpy(pl, &fh, sizeof(fh));
        memcpy(pl + sizeof(fh), frame + off, n);
        link_send(kind, pl, (int)sizeof(fh) + n);
        off += n;
    }
    return true;
}

/* "rmac": 1 the radio's Wi-Fi address is this start's random one (mac_privacy.cpp), 0 the factory's,
 * -1 not known yet; read again for every line, so a mode change that put the factory one back shows */
static int s_rmac = -1;

static void emit_stat()
{
    char line[LINK_PAYLOAD_MAX + 1], bad[80] = "", cnt[96], cnt2[32], ext[64];
    char *q = bad;
    for (int i = 0; i < s_nbad5 && q < bad + sizeof(bad) - 5; ++i) q += sprintf(q, i ? ",%u" : "%u", s_bad5[i]);
    /* "sg", "net": this image has SIGGEN, FREEDRIVER (an older one does not say so; never left out below)
     * "bon": 1 scanning BLE for the S3, 0 able to, -1 not (ble_scan.cpp) */
    int bon = ble_scan_ok() ? (ble_scan_on() ? 1 : 0) : -1, n = 0;
    uint8_t m[6];
    int rm = mac_privacy_now(m);
    if (rm >= 0) s_rmac = rm;
    snprintf(cnt, sizeof(cnt), ",\"fr\":%lu,\"zb\":%lu,\"hit\":%lu,\"dev\":%lu,\"rid\":%lu,\"drop\":%lu", (unsigned long)s_n_frames,
             (unsigned long)s_n_zb, (unsigned long)s_n_hits, (unsigned long)s_n_dev, (unsigned long)s_n_rid, (unsigned long)s_n_drop);
    snprintf(cnt2, sizeof(cnt2), ",\"ble\":%lu,\"bdr\":%lu", (unsigned long)ble_scan_reports(), (unsigned long)ble_scan_dropped());
    /* "rdr": drone reports a full queue lost; "dv", "wv": the drone watch's visits to drones' channels
     * and to 6 / 149 (hop_task) */
    snprintf(ext, sizeof(ext), ",\"rdr\":%lu,\"dv\":%lu,\"wv\":%lu", (unsigned long)s_n_ridlost, (unsigned long)s_n_dv,
             (unsigned long)s_n_wv);
    /* Too long for a packet, again shorter: without the bad 5 GHz list, then without the drone
     * watch's numbers, then without the counts (grown over days of a busy street they reach the
     * packet's end), so the display always has a whole line it can read: role, list, uptime, BLE */
    for (int pass = 0; pass < 4; ++pass) {
        n = snprintf(line, sizeof(line),
                     "{\"role\":%u,\"sg\":1,\"net\":1,\"wd\":%u,\"lcrc\":\"%08lx\",\"nf\":%d,\"bands\":%u%s,\"ch\":%u,\"phy\":%u,\"zbok\":%d,\"bon\":%d%s,"
                     "\"bad5\":[%s],\"up\":%lu,\"heap\":%lu,\"rmac\":%d%s}",
                     s_role, (unsigned)(s_cfg.flags & LINK_SF_WARDRIVE), (unsigned long)s_flt_crc, s_nflt, s_cfg.bands,
                     pass < 3 ? cnt : "", s_channel, s_phy, s_zb_ok ? 1 : 0, bon, pass < 3 ? cnt2 : "", pass ? "" : bad,
                     (unsigned long)(millis() / 1000), (unsigned long)ESP.getFreeHeap(), s_rmac, pass < 2 ? ext : "");
        if (n < (int)sizeof(line)) break;
    }
    if (n >= (int)sizeof(line)) n = sizeof(line) - 1;
    line_out(LINK_LINE_STAT, line, n, false);
    probe_on_say();
    Serial.printf("[C5SCAN] %s probes %lu lost %lu drones lost %lu\n", line, (unsigned long)s_n_pr, (unsigned long)s_n_prlost,
                  (unsigned long)s_n_ridlost);
}

/* ---------------------------------------------------------------- GPS */
/* The board's SAM-M10Q on GPIO24: its sentences read, a fix sent as it lands, else a line every
 * 2 s (gps_core.h says what each line holds and why). */
static gps_rx_t s_gps;

static void gps_open()
{
    gps_rx_init(&s_gps, millis());
    Serial1.setRxBufferSize(4096);              /* 4 s of NMEA: the loop can stall that long and lose none */
    Serial1.begin(s_gps.baud, SERIAL_8N1, PIN_GPS_RX, -1);
}

static void gps_tick()
{
    uint32_t now = millis();
    uint8_t b[256];
    int avail;
    while ((avail = Serial1.available()) > 0) {
        int n = (int)Serial1.read(b, avail < (int)sizeof(b) ? avail : (int)sizeof(b));
        if (n <= 0) break;
        for (int i = 0; i < n; ++i) gps_rx_byte(&s_gps, (char)b[i], now, (uint32_t)(avail - i - 1));
    }
    char line[LINK_PAYLOAD_MAX + 1];
    uint32_t baud;
    int n = gps_rx_tick(&s_gps, now, line, sizeof(line), &baud);
    if (n > 0) line_out(LINK_LINE_GPS, line, n, false);
    if (baud) Serial1.updateBaudRate(baud);
}

/* ------------------------------------------------------------ battery */
/* The board's LiPo (after SW1) reaches the XIAO's BAT pad; the XIAO reads it
 * on GPIO6 through a 1:2 divider that GPIO26 switches on through a load
 * switch. On once at the start and left on: the switch's soft start takes
 * longer than the 0.5 ms a reading used to wait, so readings taken as it came
 * on were low and spread; on, the divider draws about 21 uA. 16 calibrated
 * samples averaged, their spread sent too: with no cell fitted the pad shows
 * the chargers' output, which the display uses to tell "no battery". Every
 * 2 s, and at once ("chg":1) when a USB host comes or goes on this XIAO's
 * USB-C (bat_tick), so the display takes its going from that line, not from
 * a second one saying so. */
static void bat_begin()
{
    pinMode(PIN_BAT_EN, OUTPUT);
    digitalWrite(PIN_BAT_EN, HIGH);
    analogSetPinAttenuation(PIN_BAT, ADC_11db);
}

static void emit_bat(bool usb, bool chg)
{
    uint32_t sum = 0, lo = UINT32_MAX, hi = 0, got = 0;
    for (int i = 0; i < 16; ++i) {
        uint32_t v = analogReadMilliVolts(PIN_BAT);
        if (!v) continue;                         /* a read that failed (0), not a sample: C5VRX skips them too */
        sum += v;
        got++;
        if (v < lo) lo = v;
        if (v > hi) hi = v;
    }
    if (!got) return;
    char line[88];
    int n = snprintf(line, sizeof(line), "{\"mv\":%lu,\"min\":%lu,\"max\":%lu,\"usb\":%d%s}", (unsigned long)(sum / got * 2),
                     (unsigned long)(lo * 2), (unsigned long)(hi * 2), usb ? 1 : 0, chg ? ",\"chg\":1" : "");
    line_out(LINK_LINE_BAT, line, n, false);
}

/* Every pass: the BAT line every 2 s, or at once when the host came or went (200 ms apart at most). */
static void bat_tick(uint32_t now)
{
    static uint32_t s_ms, s_chg_ms;
    static int8_t s_usb = -1;
    int8_t usb = HWCDC::isPlugged() ? 1 : 0;     /* a host's start-of-frame packets on this XIAO's USB-C */
    bool chg = s_usb >= 0 && usb != s_usb && now - s_chg_ms >= 200;
    if (!chg && s_usb >= 0 && now - s_ms < 2000) return;
    s_ms = now;
    if (chg) s_chg_ms = now;
    s_usb = usb;
    emit_bat(usb, chg);
}

/* ------------------------------------------------------------- SIGGEN */
/* The test signal generator (link_proto.h, siggen_core.h, siggen.c). Asked for, the scanner
 * keeps the wish and restarts; the next start finds it and runs the test mode instead of the
 * scanner (setup, loop): the link, the RF test, the GPS and the battery, nothing else. The mode
 * ends with another restart: on SIGGEN 0, on any ROLE, when the display has sent nothing for
 * 3 s (5 s after the start), or on a firmware update. */
#define SG_QUIET_MS 3000

static bool s_sg;                        /* this start is the test mode */
static void sg_red(void);                /* SIGGEN's light: red while it sends, at a level over 0 (below) */
static link_siggen_t s_sgWish;           /* the display's wish being sent (or refused) */
static const char *s_sgErr = "";         /* why it is not sent, "" when it is */
static uint32_t s_sgHeardMs, s_sgLineMs;

/* SIGGEN {"tx","seq","kind","ch","mhz","att","rate","duty","wave","lo","hi","pat","err","off","pw","rt"}, to
 * the display and the C5's USB (lo .. hi: the band a carrier's waveform covers, the frequency otherwise;
 * rt: its longest retune, microseconds) */
static void sg_line(bool tx, const link_siggen_t &w, const char *err)
{
    char line[240];
    int off = 0, pw = 0, rt = 0;                 /* the library's numbers: the carrier's offset, backoff / level, retune */
    if (s_sg) siggen_rf_numbers(&off, &pw, &rt);
    unsigned f = sg_wish_mhz(&w), lo = f, hi = f;
    sg_api_t a;
    if (w.kind == SG_CW && sg_api(&w, &a)) {
        lo = a.lo;
        hi = a.hi;
    }
    int n = snprintf(line, sizeof(line),
                     "{\"tx\":%d,\"seq\":%u,\"kind\":%u,\"ch\":%u,\"mhz\":%u,\"att\":%u,\"rate\":%u,\"duty\":%u,\"wave\":%u,"
                     "\"lo\":%u,\"hi\":%u,\"pat\":%u,\"err\":\"%s\",\"off\":%d,\"pw\":%d,\"rt\":%d}",
                     tx ? 1 : 0, w.seq, w.kind, w.ch, f, w.att, w.rate, w.duty, w.wave, lo, hi, w.pat, err, off, pw, rt);
    if (n >= (int)sizeof(line)) n = sizeof(line) - 1;
    line_out(LINK_LINE_SIGGEN, line, n, true);
}

/* The scanner, asked to send: a fresh update is confirmed first (the display is plainly talking
 * to it, and the bootloader takes a restart before that for a failed update), only ever its own
 * start (link_ota_settle: never a switch already written), then the wish is kept and the C5
 * restarts. */
static void sg_enter(const link_siggen_t &w)
{
    Serial.printf("[SIGGEN] restarting into the test mode: %s, channel %u (%u MHz), %u dB under its most\n",
                  k_sg_kind_id[w.kind], w.ch, sg_wish_mhz(&w), w.att);
    link_ota_settle();
    esp_wifi_set_promiscuous(false);
    siggen_keep(&w);
    Serial0.flush();
    delay(20);
    esp_restart();
}

/* The test mode, done: stopped, said so, and the scanner again. */
static void sg_leave(const char *why)
{
    siggen_rf_stop();
    neo_show(0, 0, 0);
    Serial.printf("[SIGGEN] stopped (%s): back to the scanner\n", why);
    sg_line(false, s_sgWish, "");
    Serial0.flush();
    delay(20);
    esp_restart();
}

static void sg_stat()
{
    char line[96];
    int n = snprintf(line, sizeof(line), "{\"role\":%u,\"sg\":1,\"net\":1,\"lcrc\":\"00000000\",\"up\":%lu,\"heap\":%lu}",
                     LINK_ROLE_SIGGEN, (unsigned long)(millis() / 1000), (unsigned long)ESP.getFreeHeap());
    line_out(LINK_LINE_STAT, line, n, false);
}

/* A SCAN packet in the test mode. */
static void sg_on_scan(uint8_t op, uint8_t b, const uint8_t *p, int len)
{
    if (op == LINK_SCAN_ROLE) { sg_leave("a role"); return; }
    if (op != LINK_SCAN_SIGGEN) return;
    if (b == 0) { sg_leave("asked"); return; }
    link_siggen_t w;
    if (!sg_wish_from(p, len, &w)) return;
    uint32_t now = millis();
    if ((int32_t)(now - s_sgHeardMs) > 0) s_sgHeardMs = now;     /* the keep-alive (not before the start's grace) */
    if (sg_same(&w, &s_sgWish) && !s_sgErr[0]) {                 /* what it sends already */
        if (w.seq != s_sgWish.seq) {
            s_sgWish.seq = w.seq;
            sg_line(siggen_rf_on(), s_sgWish, s_sgErr);
        }
        return;
    }
    const char *why = sg_check(&w);
    if (why && !siggen_rf_stop()) {                              /* not the old wish either: it is not wanted */
        sg_leave("a test that would not end");
        return;
    }
    if (!why) why = siggen_rf_start(&w);
    if (why && !strcmp(why, "busy")) {                           /* the last test did not end: a fresh start */
        siggen_keep(&w);
        Serial0.flush();
        delay(20);
        esp_restart();
    }
    s_sgWish = w;
    s_sgErr = why ? why : "";
    sg_red();                                                    /* red while it sends */
    Serial.printf("[SIGGEN] %s, channel %u (%u MHz), %u dB under its most: %s\n", k_sg_kind_id[w.kind], w.ch,
                  sg_wish_mhz(&w), w.att, why ? why : "sending");
    sg_line(!why, s_sgWish, s_sgErr);
}

/* ------------------------------------------------------- the display */
static void ota_write(const uint8_t *pkt, int n) { Serial0.write(pkt, n); }

static void ota_pause(bool on)
{
    s_paused = on;
    if (s_sg) {                                  /* the test mode: no scanner to pause, the test ends */
        if (on) {
            siggen_rf_stop();
            neo_show(0, 0, 0);
            Serial0.flush();
        } else {
            sg_leave("an update");               /* one given up: the scanner again (a finished one restarts anyway) */
        }
        return;
    }
    if (on) talk_leave("an update");
    if (on) net_yield();                         /* FREEDRIVER's check, off its network */
    ble_scan_pause(on);
    grove_pause(on);
    if (on) {
        neo_show(0, 0, 0);                       /* dark: the next image may not drive them (ESP-SDR) */
        esp_wifi_set_promiscuous(false);
        if (s_zb_ok) esp_ieee802154_sleep();
        xQueueReset(s_drones);
        xQueueReset(s_hits);
        if (s_prq) xQueueReset(s_prq);
        Serial0.flush();
    } else {
        s_phy = LINK_PHY_WIFI;
        s_plan_dirty = true;
    }
}

static void on_scan(uint8_t op, uint8_t b, const uint8_t *p, int len)
{
    if (s_sg) {
        sg_on_scan(op, b, p, len);
        return;
    }
    switch (op) {
    case LINK_SCAN_SIGGEN: {                     /* SIGGEN: checked here, sent from a fresh start */
        link_siggen_t w;
        if (b != 1 || !sg_wish_from(p, len, &w)) break;          /* a stop: nothing is being sent */
        if (const char *why = sg_check(&w)) {
            Serial.printf("[SIGGEN] refused: %s\n", why);
            sg_line(false, w, why);
            break;
        }
        sg_enter(w);
        break;
    }
    case LINK_SCAN_ROLE: {
        link_scan_role_t c = s_cfg;
        c.flags = 0;                             /* a display that predates flags sends none */
        memcpy(&c, p, len < (int)sizeof(c) ? len : sizeof(c));
        if (!c.bands) c.bands = LINK_BAND_ALL;
        if (!c.hop2g) c.hop2g = 0x1fff;
        if (c.dwell < 30) c.dwell = 100;
        if (c.dwell > 2000) c.dwell = 2000;
        bool changed = memcmp(&c, &s_cfg, sizeof(c)) || s_role != b;
        s_cfg = c;
        if (changed) Serial.printf("[C5SCAN] role %u bands %u lock %u dwell %u flags %u\n", b, c.bands, c.lock, c.dwell, c.flags);
        s_role = b;
        if (changed) s_plan_dirty = true;
        /* the S3's BLE scans, when it asks (ble_scan.cpp) */
        ble_scan_set((c.flags & LINK_SF_BLE) && b != LINK_ROLE_IDLE, !(c.flags & LINK_SF_BLE_PASSIVE));
        probe_on_say();                          /* probe requests asked for: said at once, not at the next STAT */
        break;
    }
    case LINK_SCAN_NET:                          /* FREEDRIVER: what the display asks (netcheck.cpp) */
        net_ask(p, len);
        break;
    case LINK_SCAN_LIST_BEGIN:
        s_nflt_new = 0;
        s_flt_crc_new = 0;
        break;
    case LINK_SCAN_LIST_REC:
        for (int o = 0; o + 2 <= len;) {
            uint8_t t = p[o], n = p[o + 1];
            if (o + 2 + n > len) break;
            s_flt_crc_new = crc32_upd(s_flt_crc_new, p + o, 2 + n);
            if (s_nflt_new < MAX_FLT && n <= sizeof(s_flt_new[0].b)) {
                Flt &f = s_flt_new[s_nflt_new++];
                f.type = t;
                f.n = n;
                memcpy(f.b, p + o + 2, n);
            }
            o += 2 + n;
        }
        break;
    case LINK_SCAN_LIST_END:
        if (len >= 6) {
            uint16_t cnt = p[0] | (p[1] << 8);
            uint32_t crc = link_ota_get32(p + 2);
            if (cnt != s_nflt_new || crc != s_flt_crc_new) {
                Serial.printf("[C5SCAN] list rejected (%d of %u records, crc %08lx/%08lx)\n", s_nflt_new, cnt,
                              (unsigned long)s_flt_crc_new, (unsigned long)crc);
                break;
            }
            portENTER_CRITICAL(&s_flt_mux);
            s_nflt = 0;
            memcpy(s_flt, s_flt_new, sizeof(Flt) * s_nflt_new);
            s_flt_crc = crc;
            s_nflt = s_nflt_new;
            portEXIT_CRITICAL(&s_flt_mux);
            Serial.printf("[C5SCAN] filter list: %d records\n", s_nflt);
        }
        break;
    default: break;
    }
}

/* The display's colour for the NeoPixels (LINK_CMD_RGB: an older display's boot clip, a colour each
 * frame, already at its LED level; a display from 12-08 on sends its boot look as a SCENE instead):
 * shown while it keeps coming, the looks held off; black, or 2 s without one, gives them back. At
 * level 0 (the lights off) it is black. */
static uint32_t s_rgb_ms;

/* FLASHLIGHT (LINK_CMD_TORCH): the back LED this colour as it comes, at full scale (the level does not
 * scale it; level 0, the lights off, darkens it with the rest), over every look and light, while it
 * keeps coming: LINK_TORCH_HOLD_MS after the last at most; black gives the back to its look. Not in the
 * test mode (SIGGEN) or through an update. */
static fx_rgb_t s_torch;
static bool s_torch_on;
static uint32_t s_torch_ms;                  /* when the last lit one came */

/* The NeoPixels' look (fx_core.h): the look of the screen the display shows (LINK_T_FX SCENE, sent
 * again every few seconds), its one-shot lights (EVENT) and the level of SETTINGS > LED
 * (LINK_CMD_LED, before every look); drawn 50 times a second at most and written only when a colour
 * changes. Before a look comes (a display from before them) or after FX_QUIET_MS without one, the
 * flash on a hit as before, at the level. */
#define FX_DRAW_MS  20
#define FX_QUIET_MS 30000
static fx_t s_fx;
static uint32_t s_fx_heard;                  /* the last look's time, 0: none */
static uint32_t s_fx_drawn;

/* The level, kept as C5VRX keeps it (status_led.c: the same namespace and key, the C5's one NVS),
 * so the lights come up at it after a restart, before the display says; written only when it
 * changes. */
#define LED_NVS "c5led"
static uint8_t led_level_load(void)
{
    uint8_t l = 2;
    nvs_handle_t h;
    if (nvs_open(LED_NVS, NVS_READONLY, &h) == ESP_OK) {
        if (nvs_get_u8(h, "lvl", &l) != ESP_OK || l >= FX_LEVELS) l = 2;
        nvs_close(h);
    }
    return l;
}

/* SIGGEN's light: red while it sends (not refused, not stopped for an update), dark at level 0 (the
 * display's LED switch off) as every light; its red is the same at every other level. */
static void sg_red(void)
{
    bool red = s_sg && !s_sgErr[0] && !s_paused && s_fx.level;
    neo_show(red ? 40 : 0, 0, 0);
}

static void led_level(uint8_t l)
{
    if (l >= FX_LEVELS || l == s_fx.level) return;
    fx_set_level(&s_fx, l);
    if (s_sg) sg_red();                          /* the test mode draws no look: its red follows here */
    nvs_handle_t h;
    if (nvs_open(LED_NVS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, "lvl", l);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void on_fx(uint8_t a, const uint8_t *p, int len)
{
    uint32_t now = millis();
    if (a == LINK_FX_SCENE) {
        fx_scene_t sc;
        if (!fx_scene_unpack(p, len, &sc)) return;
        if (fx_scene_now(p, len)) fx_show_scene(&s_fx, &sc, now ? now : 1u);   /* a colour with its picture */
        else fx_set_scene(&s_fx, &sc, now ? now : 1u);
        s_fx_heard = now ? now : 1u;
    } else if (a == LINK_FX_EVENT) {
        fx_event_t ev;
        if (fx_event_unpack(p, len, &ev)) fx_fire(&s_fx, &ev, now);
    }
}

static void fx_tick(uint32_t now, bool hit)
{
    if (s_fx_heard && now - s_fx_heard >= FX_QUIET_MS) {   /* the display stopped sending looks */
        fx_scene_t dark;
        memset(&dark, 0, sizeof dark);
        fx_default_scene(&s_fx, &dark);
        s_fx.have = false;
        s_fx_heard = 0;
    }
    /* out when the display went quiet, or paused for an update or a switch (dark with the rest: the next
     * image may not drive the LEDs); the display sends it again once there is an image to tell */
    if (s_torch_on && (s_paused || (int32_t)(now - s_torch_ms) >= (int32_t)LINK_TORCH_HOLD_MS)) s_torch_on = false;
    /* No blink of its own on a hit: before the display's first look (every power-on, while the boot clip
     * comes up) it flashed blue over the boot's breath. The user, 2026-12-09: "led has to breathe on boot
     * not flash". The display says every light (feedback.cpp); with none, dark. */
    (void)hit;
    if (s_rgb_ms || now - s_fx_drawn < FX_DRAW_MS) return;
    s_fx_drawn = now;
    fx_rgb_t out[FX_SIDES];
    fx_render(&s_fx, now, out);
    if (s_torch_on && s_fx.level) out[FX_BACK] = s_torch;   /* the flashlight, as it came (level 0: dark) */
    if (!fx_rgb_eq(out[FX_FRONT], s_neo[FX_FRONT]) || !fx_rgb_eq(out[FX_BACK], s_neo[FX_BACK]))
        neo_show2(out[FX_FRONT], out[FX_BACK]);
}

static void on_link_packet(void *ctx, uint8_t type, uint8_t a, uint8_t b, const uint8_t *p, int len)
{
    (void)ctx;
    if (type == LINK_T_OTA) link_ota_rx_packet(a, b, p, len);
    else if (type == LINK_T_SCAN) on_scan(a, b, p, len);
    else if (type == LINK_T_TALK && !s_sg) on_talk(a, b, p, len);
    else if (type == LINK_T_FX && !s_sg && !s_paused) on_fx(a, p, len);
    else if (type == LINK_T_CMD && a == LINK_CMD_LED) led_level(b);
    else if (type == LINK_T_CMD && a == LINK_CMD_RGB && len >= 3 && !s_paused) {
        bool lit = (p[0] | p[1] | p[2]) && s_fx.level;   /* the lights off (level 0): black, as every light */
        neo_show(lit ? p[0] : 0, lit ? p[1] : 0, lit ? p[2] : 0);
        s_rgb_ms = lit ? ms_stamp(millis()) : 0;
    }
    else if (type == LINK_T_CMD && a == LINK_CMD_TORCH && len >= 3 && !s_sg && !s_paused) {
        s_torch.r = p[0];                    /* the display's FLASHLIGHT: the back LED (fx_tick) */
        s_torch.g = p[1];
        s_torch.b = p[2];
        s_torch_on = (p[0] | p[1] | p[2]) != 0;
        s_torch_ms = millis();
    }
    else if (type == LINK_T_CMD && a == LINK_CMD_GROVE_TX) grove_send(p, len, b);   /* for the Grove port's serial unit (grove.cpp) */
    else if (type == LINK_T_CMD && a == LINK_CMD_GROVE_CTL) grove_ctl(p, len);      /* tare, a serial unit's rate (grove.cpp) */
}

static void link_poll()
{
    static link_parser_t parser;
    static bool init;
    if (!init) {
        link_parser_init(&parser);
        init = true;
    }
    uint8_t buf[256];
    int n;
    while ((n = Serial0.read(buf, sizeof(buf))) > 0) link_parser_feed(&parser, buf, n, on_link_packet, NULL);
    link_ota_rx_tick();
}

/* ----------------------------------------------------------- hopping */
static bool is_bad5(uint8_t ch)
{
    for (int i = 0; i < s_nbad5; ++i) if (s_bad5[i] == ch) return true;
    return false;
}

/* What the drone watch (hop_task) does with a plan: the bands it may visit (0: no watch), and
 * whether it visits drones' channels alone (drones_only: no 6 / 149 visits while none is heard). */
struct Watch {
    uint8_t bands;
    bool drones_only;
};

/* *watch: the survey's hop has the whole watch; Sky Spy's own plan has its drone visits alone, as it
 * sits on 6 and 149 already; a capture's or FOXHUNTER's (PCAP, locked or not) has none. */
static int build_plan(Step *st, Watch *watch)
{
    int n = 0;
    uint8_t role = s_role;
    link_scan_role_t c = s_cfg;
    *watch = { 0, false };
    if (role == LINK_ROLE_IDLE) return 0;
    if (role == LINK_ROLE_RID && !(c.flags & LINK_SF_WARDRIVE)) {
        /* Sky Spy is BLE (the S3), 5 GHz and 2.4 GHz: UNII-3 149-165, where
         * 5 GHz Remote ID lives, with 2.4 GHz 1, 6 and 11 between them (NAN
         * Remote ID is on 6; beacon Remote ID can be on any channel) */
        static const uint8_t k_rid_2g[] = { 6, 1, 6, 11, 6 };
        for (size_t i = 0; i < sizeof(k_rid_ch); ++i) {
            st[n++] = { LINK_PHY_WIFI, k_rid_ch[i], RID_DWELL_MS };
            st[n++] = { LINK_PHY_WIFI, k_rid_2g[i], RID_DWELL_MS };
        }
        /* a heard drone's channel takes most of the time here too: the mode is for drones */
        *watch = { LINK_BAND_2G | LINK_BAND_5G, true };
        return n;
    }
    uint16_t w = c.dwell, z = c.dwell / 2 < 30 ? 30 : c.dwell / 2;
    if (role == LINK_ROLE_PCAP && c.lock) {
        st[n++] = { LINK_PHY_WIFI, c.lock, 500 };
        return n;
    }
    /* 2.4 GHz, 5 GHz and 802.15.4 interleaved so no band waits a whole cycle */
    uint8_t g[14], ng = 0, f[25], nf = 0, zch[16], nz = 0;
    if (c.bands & LINK_BAND_2G)
        for (uint8_t ch = 1; ch <= 13; ++ch) if (c.hop2g & (1u << (ch - 1))) g[ng++] = ch;
    if (c.bands & LINK_BAND_5G)
        for (uint8_t ch : k_5g_ch) if (!is_bad5(ch)) f[nf++] = ch;
    if ((c.bands & LINK_BAND_154) && s_zb_ok)
        for (uint8_t ch = 11; ch <= 26; ++ch) zch[nz++] = ch;
    int ig = 0, i5 = 0, iz = 0;
    while ((ig < ng || i5 < nf || iz < nz) && n < MAX_STEPS - 4) {
        if (ig < ng) st[n++] = { LINK_PHY_WIFI, g[ig++], w };
        if (i5 < nf) st[n++] = { LINK_PHY_WIFI, f[i5++], w };
        if (i5 < nf) st[n++] = { LINK_PHY_WIFI, f[i5++], w };
        if (iz < nz) st[n++] = { LINK_PHY_154, zch[iz++], z };
    }
    if (role != LINK_ROLE_PCAP) *watch = { (uint8_t)(c.bands & (LINK_BAND_2G | LINK_BAND_5G)), false };
    return n;
}

/* false: the driver refused the channel (the radio stays where it was) */
static bool go_wifi(uint8_t ch)
{
    if (s_phy == LINK_PHY_154) {
        esp_ieee802154_sleep();
        s_phy = LINK_PHY_WIFI;
        esp_wifi_set_promiscuous(true);
    }
    if (esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE) != ESP_OK) {
        if (ch > 14 && s_nbad5 < (int)sizeof(s_bad5) && !is_bad5(ch)) {
            s_bad5[s_nbad5++] = ch;
            Serial.printf("[C5SCAN] 5 GHz channel %u refused by the driver: skipped\n", ch);
            s_plan_dirty = true;
        }
        return false;
    }
    s_channel = ch;
    return true;
}

static void go_zb(uint8_t ch)
{
    if (s_phy == LINK_PHY_WIFI) {
        s_phy = LINK_PHY_154;
        esp_wifi_set_promiscuous(false);         /* the radio to 802.15.4 */
    }
    s_channel = ch;
    esp_ieee802154_set_channel(ch);
    esp_ieee802154_receive();
}

static volatile bool s_talk;              /* TALK has the radio (below): no hopping, no sniffing */

/* ------------------------------------------------------ drone watch */
/* A channel the plan's bands take and the driver tunes. */
static bool can_visit(uint8_t ch, uint8_t bands)
{
    if (ch >= 1 && ch <= 14) return (bands & LINK_BAND_2G) && ch <= s_top2g;
    return ch > 14 && (bands & LINK_BAND_5G) && !is_bad5(ch);
}

/* The drone channels (s_dch) heard in the last DRONE_HOLD_MS that the plan's bands take, each once.
 * The clock is read after the copy: the Wi-Fi task, which preempts this one, may stamp an entry in
 * between, and a stamp newer than "now" would read as 49 days old. */
static int drone_chs(uint8_t bands, uint8_t *out)
{
    DroneCh copy[DRONE_CH_N];
    portENTER_CRITICAL(&s_dmux);
    memcpy(copy, s_dch, sizeof(copy));
    portEXIT_CRITICAL(&s_dmux);
    uint32_t now = millis();
    int m = 0;
    for (const DroneCh &e : copy) {
        if (!e.ch || now - e.ms >= DRONE_HOLD_MS || !can_visit(e.ch, bands)) continue;
        bool dup = false;
        for (int j = 0; j < m; ++j) dup = dup || out[j] == e.ch;
        if (!dup) out[m++] = e.ch;
    }
    return m;
}

/* A visit: to ch (unless the radio is on it, *on), for ms. false: TALK, an update or a new plan came
 * first, or the driver refused the channel (then no time is spent on the wrong one). */
static bool visit(uint8_t ch, uint16_t ms, uint8_t *on)
{
    if (s_talk || s_paused || s_plan_dirty) return false;
    if (*on != ch) {
        *on = go_wifi(ch) ? ch : 0;
        if (!*on) return false;
    }
    vTaskDelay(pdMS_TO_TICKS(ms));
    return true;
}

/* After a step of the plan: the drone watch's visit (WATCH_*, DRONE_* at the top). *k counts the
 * visits (every 4th goes elsewhere), *last is the drone channel visited last (they take turns). */
static void watch_visit(const Watch &w, uint8_t *on, uint32_t *k, uint8_t *last)
{
    uint8_t d[DRONE_CH_N];
    int nd = drone_chs(w.bands, d);
    if (nd) {
        int at = 0;
        bool six = false, top = false;
        for (int j = 0; j < nd; ++j) {
            if (d[j] == *last) at = (j + 1) % nd;
            six = six || d[j] == 6;
            top = top || d[j] == 149;
        }
        *last = d[at];
        if (visit(*last, DRONE_VISIT_MS, on)) s_n_dv = s_n_dv + 1;
        /* Remote ID's main channels, 6 and 149, where no drone is held: a look now and then (in turn
         * when it is both), so a second drone there shows within seconds, not a cycle later */
        uint8_t look[2];
        int nl = 0;
        if (!six && can_visit(6, w.bands)) look[nl++] = 6;
        if (!top && can_visit(149, w.bands)) look[nl++] = 149;
        if (!nl) return;
        *k += 1;
        if (*k % WATCH_LOOK_EVERY == 0 && visit(look[*k / WATCH_LOOK_EVERY % nl], WATCH_LOOK_MS, on)) s_n_wv = s_n_wv + 1;
        return;
    }
    if (w.drones_only) return;                   /* Sky Spy's own plan: 6 and 149 are among its steps */
    *k += 1;
    uint8_t ch = (*k % WATCH_5G_EVERY == 0 && can_visit(149, w.bands)) ? 149 : 6;
    if (can_visit(ch, w.bands) && visit(ch, WATCH_MS, on)) s_n_wv = s_n_wv + 1;
}

/* What the sniffer hears (every management, control and data frame; beside a check of FREEDRIVER's the first
 * alone), and who gets it. */
#define SNIFF_ALL (WIFI_PROMIS_FILTER_MASK_MGMT | WIFI_PROMIS_FILTER_MASK_CTRL | WIFI_PROMIS_FILTER_MASK_DATA)
static void sniff_setup(uint32_t what)
{
    wifi_promiscuous_filter_t flt = { what };
    esp_wifi_set_promiscuous_filter(&flt);
    esp_wifi_set_promiscuous_rx_cb(rx_cb);
}

static void hop_task(void *)
{
    static Step plan[MAX_STEPS];
    int n = 0, i = 0;
    Watch watch = { 0, false };                  /* what the drone watch does with the plan (build_plan) */
    uint8_t on = 0;                              /* the Wi-Fi channel the radio is known to be on, 0 not known */
    uint32_t k = 0;                              /* the drone watch's visits */
    uint8_t last = 0;                            /* the drone channel visited last */
    for (;;) {
        s_hopParked = false;                     /* (said before the look: FREEDRIVER takes the radio only once it is true) */
        if (s_paused || s_talk || net_radio_held()) {
            on = 0;                              /* (TALK parks the radio on a channel of its own; FREEDRIVER joins one,
                                                  * and is over once loop() has given the scan its radio back) */
            s_hopParked = true;
            vTaskDelay(pdMS_TO_TICKS(s_talk || net_radio_held() ? 20 : 100));
            continue;
        }
        if (s_plan_dirty) {
            s_plan_dirty = false;
            n = build_plan(plan, &watch);
            i = 0;
            on = 0;
            if (s_phy == LINK_PHY_154) esp_ieee802154_sleep();
            s_phy = LINK_PHY_WIFI;
            esp_wifi_set_promiscuous(n > 0);
        }
        if (!n) {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        const Step &s = plan[i];
        i = (i + 1) % n;
        if (s_talk || net_radio_held()) continue;   /* TALK or FREEDRIVER wants the radio since the top */
        if (s.phy == LINK_PHY_154) {
            go_zb(s.ch);
            on = 0;
        } else {
            on = go_wifi(s.ch) ? s.ch : 0;
        }
        vTaskDelay(pdMS_TO_TICKS(s.ms));
        if (watch.bands) watch_visit(watch, &on, &k, &last);
    }
}

/* --------------------------------------------------------------- TALK */
/* The display's walkie-talkie (link_proto.h LINK_T_TALK). Entering: the hop stands still, sniffing
 * and BLE scans stop, the Long Range protocol joins 2.4 GHz's set, ESP-NOW starts with one broadcast
 * peer at LR 250 kbps (the mesh's rate), parked on the channel asked. TX: the sealed bytes go out as
 * they are. RX: with LINK_TALK_F_RX every frame heard goes back with its RSSI (the display opens it,
 * or finds it is not the fleet's). Leaving (OFF, or 3 s with no word): ESP-NOW down, the protocols
 * as they were, the scan where it was. */
#define TALK_QUIET_MS 3000
struct TalkRx {
    int8_t rssi;
    uint8_t len;
    uint8_t d[250];
};
static uint8_t s_talkCh, s_talkFlags;
static uint32_t s_talkHeardMs, s_talkStateMs;
static QueueHandle_t s_talkq;
static wifi_protocols_t s_talkProto;          /* the protocols before TALK, put back after */
static wifi_band_mode_t s_talkBand;           /* and the band mode */
static wifi_mode_t s_talkMode;                /* and the mode (the scan's sniffer may run with none) */
static link_talk_state_t s_ts;
static volatile uint32_t s_talkSentUs, s_airSum, s_airN, s_airMax;
static volatile bool s_talkFlying;
static const uint8_t k_bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

static void talk_rx_cb(const esp_now_recv_info_t *info, const uint8_t *data, int len)
{
    if (!s_talk || !(s_talkFlags & LINK_TALK_F_RX) || len <= 0 || len > 250) return;
    TalkRx r;
    r.rssi = info && info->rx_ctrl ? (int8_t)info->rx_ctrl->rssi : 0;
    r.len = (uint8_t)len;
    memcpy(r.d, data, len);
    s_ts.rx++;
    if (xQueueSend(s_talkq, &r, 0) != pdTRUE) s_ts.rxdrop++;
}

static void talk_tx_cb(const esp_now_send_info_t *, esp_now_send_status_t st)
{
    if (s_talkFlying) {
        uint32_t d = micros() - s_talkSentUs;
        s_airSum += d;
        s_airN++;
        if (d > s_airMax) s_airMax = d;
        s_talkFlying = false;
    }
    if (st == ESP_NOW_SEND_SUCCESS) s_ts.tx++;
    else s_ts.txfail++;
}

static void talk_state_out()
{
    s_ts.on = s_talk ? 1 : 0;
    s_ts.ch = s_talkCh;
    uint32_t n = s_airN;                         /* since TALK began (talk_enter clears them) */
    s_ts.air_us = (uint16_t)(n ? s_airSum / n : 0);
    s_ts.air_max_us = (uint16_t)(s_airMax > 65535 ? 65535 : s_airMax);
    uint8_t pkt[LINK_PKT_MAX];
    int m = link_packet(pkt, LINK_T_TALK, LINK_TALK_STATE, 0, (const uint8_t *)&s_ts, (int)sizeof s_ts);
    if (m > 0) Serial0.write(pkt, m);
}

static void talk_leave(const char *why)
{
    if (!s_talk) return;
    esp_now_unregister_recv_cb();
    esp_now_unregister_send_cb();
    esp_now_deinit();
    esp_wifi_set_band_mode(s_talkBand);           /* both bands again for the scan */
    esp_wifi_set_protocols(WIFI_IF_STA, &s_talkProto);
    if (s_talkMode != WIFI_MODE_STA) esp_wifi_set_mode(s_talkMode);
    /* A driver TALK started stays started: stopped again, the scan's sniffer heard nothing more
     * (tried). A station that never joins and never scans sends nothing either way. */
    if (s_talkq) xQueueReset(s_talkq);
    s_phy = LINK_PHY_WIFI;
    s_talk = false;
    s_plan_dirty = true;                         /* the scan picks up where it was */
    ble_scan_pause(false);
    talk_state_out();
    Serial.printf("[TALK] off: %s\n", why);
}

static void talk_enter(uint8_t ch, uint8_t flags)
{
    if (!s_talk && net_radio_held()) {           /* FREEDRIVER's check gives the radio back first; TALK's next ON takes it */
        net_yield();
        return;
    }
    s_talkFlags = flags;
    s_talkHeardMs = millis();
    if (s_talk && ch == s_talkCh) return;        /* the lease, renewed */
    if (!s_talkq) s_talkq = xQueueCreate(12, sizeof(TalkRx));
    if (!s_talk) {
        s_talk = true;                           /* the hop task stands still from its next step */
        ble_scan_pause(true);
        esp_wifi_set_promiscuous(false);
        if (s_phy == LINK_PHY_154) {
            esp_ieee802154_sleep();
            s_phy = LINK_PHY_WIFI;
        }
        memset(&s_ts, 0, sizeof s_ts);
        s_airSum = s_airN = s_airMax = 0;
        s_ts.e_start = -1;                       /* -1: the radio was running, no start needed */
        /* In the order the C5's Wi-Fi takes it, each step's answer kept for the display: 2.4 GHz only
         * (Long Range and ESP-NOW are 2.4 GHz only here, and the 2.4 GHz calls are refused in the
         * dual-band mode the scan runs in), the radio started if the scan left it stopped, the
         * channel, Long Range into 2.4 GHz's protocols, ESP-NOW and its broadcast peer at LR. */
        /* ESP-NOW sends from the station interface: a sniffer can run with no mode at all */
        s_talkMode = WIFI_MODE_NULL;
        esp_wifi_get_mode(&s_talkMode);
        s_ts.mode0 = (uint8_t)s_talkMode;
        s_ts.e_mode = -1;
        if (s_talkMode != WIFI_MODE_STA && s_talkMode != WIFI_MODE_APSTA)
            s_ts.e_mode = (int16_t)esp_wifi_set_mode(WIFI_MODE_STA);
        s_talkBand = WIFI_BAND_MODE_AUTO;
        esp_wifi_get_band_mode(&s_talkBand);
        esp_wifi_get_protocols(WIFI_IF_STA, &s_talkProto);
        esp_err_t e = esp_wifi_set_band_mode(WIFI_BAND_MODE_2G_ONLY);
        if (e == ESP_ERR_WIFI_NOT_STARTED) {      /* the scan's sniffer runs with the driver stopped */
            s_ts.e_start = (int16_t)esp_wifi_start();
            e = esp_wifi_set_band_mode(WIFI_BAND_MODE_2G_ONLY);
        }
        s_ts.e_band = (int16_t)e;
        e = esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
        if (e == ESP_ERR_WIFI_NOT_STARTED && s_ts.e_start == -1) {
            s_ts.e_start = (int16_t)esp_wifi_start();
            e = esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
        }
        s_ts.e_chan = (int16_t)e;
        /* 2.4 GHz alone takes b/g/n with LR, or LR alone; the dual-band call is the last try */
        e = esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N | WIFI_PROTOCOL_LR);
        if (e != ESP_OK) e = esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_LR);
        if (e != ESP_OK) {
            wifi_protocols_t pr = s_talkProto;
            pr.ghz_2g = WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N | WIFI_PROTOCOL_LR;
            e = esp_wifi_set_protocols(WIFI_IF_STA, &pr);
        }
        s_ts.e_proto = (int16_t)e;
        wifi_band_mode_t bm = WIFI_BAND_MODE_AUTO;
        if (esp_wifi_get_band_mode(&bm) == ESP_OK) s_ts.band = (uint8_t)bm;
        wifi_protocols_t now_pr = {};
        if (esp_wifi_get_protocols(WIFI_IF_STA, &now_pr) == ESP_OK) s_ts.proto = (uint8_t)now_pr.ghz_2g;
        s_ts.e_init = (int16_t)esp_now_init();
        if (s_ts.e_init) s_ts.err = 1;
        esp_now_register_recv_cb(talk_rx_cb);
        esp_now_register_send_cb(talk_tx_cb);
        esp_now_peer_info_t peer = {};
        memcpy(peer.peer_addr, k_bcast, 6);
        peer.channel = 0;                        /* whatever channel the radio is on */
        peer.ifidx = WIFI_IF_STA;
        peer.encrypt = false;
        s_ts.e_peer = (int16_t)esp_now_add_peer(&peer);
        if (s_ts.e_peer) s_ts.err = 2;
        esp_now_rate_config_t rc = {};
        rc.phymode = WIFI_PHY_MODE_LR;
        rc.rate = WIFI_PHY_RATE_LORA_250K;
        esp_err_t er = esp_now_set_peer_rate_config(k_bcast, &rc);
        if (er != ESP_OK) {                      /* the older call, which some cores still need */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
            esp_err_t e2 = esp_wifi_config_espnow_rate(WIFI_IF_STA, WIFI_PHY_RATE_LORA_250K);
#pragma GCC diagnostic pop
            if (e2 == ESP_OK) er = ESP_OK;
        }
        s_ts.e_rate = (int16_t)er;
        s_ts.lr = er == ESP_OK ? 1 : 0;
    }
    esp_err_t ec = esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
    s_ts.e_chan = (int16_t)ec;
    if (ec != ESP_OK) s_ts.err = 3;
    s_talkCh = ch;
    s_channel = ch;
    Serial.printf("[TALK] on channel %u (%u MHz), LR rate %s, %s\n", ch, 2407 + 5 * ch, s_ts.lr ? "taken" : "REFUSED",
                  (flags & LINK_TALK_F_RX) ? "passing what it hears" : "sending only");
    talk_state_out();
}

static void talk_tx(const uint8_t *p, int len)
{
    if (!s_talk) return;
    s_talkHeardMs = millis();
    s_talkSentUs = micros();
    s_talkFlying = true;
    esp_err_t e = esp_now_send(k_bcast, p, (size_t)len);
    s_ts.e_send = (int16_t)e;
    if (e != ESP_OK) {
        s_ts.txfail++;
        s_talkFlying = false;
    }
}

static void on_talk(uint8_t op, uint8_t b, const uint8_t *p, int len)
{
    switch (op) {
    case LINK_TALK_ON:
        if (b >= 1 && b <= 13) talk_enter(b, len >= 1 ? p[0] : 0);
        break;
    case LINK_TALK_OFF: talk_leave("the display let go"); break;
    case LINK_TALK_TX:
        if (len >= 1 && len <= 250) talk_tx(p, len);
        break;
    default: break;
    }
}

static void talk_loop()
{
    if (!s_talk) return;
    uint32_t now = millis();
    if (now - s_talkHeardMs > TALK_QUIET_MS) {
        talk_leave("the display went quiet");
        return;
    }
    TalkRx r;
    for (int k = 0; k < 8 && xQueueReceive(s_talkq, &r, 0) == pdTRUE; ++k) {
        uint8_t pl[1 + 250];
        pl[0] = (uint8_t)r.rssi;
        memcpy(pl + 1, r.d, r.len);
        uint8_t pkt[LINK_PKT_MAX];
        int m = link_packet(pkt, LINK_T_TALK, LINK_TALK_RX, s_talkCh, pl, 1 + r.len);
        if (m > 0) Serial0.write(pkt, m);
    }
    if (now - s_talkStateMs >= 500) {
        s_talkStateMs = now;
        /* the channel held: a hop step that was under way as TALK began may have moved it */
        uint8_t prim = 0;
        wifi_second_chan_t sec;
        if (esp_wifi_get_channel(&prim, &sec) == ESP_OK && prim != s_talkCh) esp_wifi_set_channel(s_talkCh, WIFI_SECOND_CHAN_NONE);
        talk_state_out();
    }
}

/* ---------------------------------------------------- SIGGEN's start, loop */
/* The test mode's start: none of the scanner's radio work, its buffers or its tasks; the link,
 * the GPS and the battery as always (the display keeps its fix and its battery reading). */
static void sg_setup()
{
    s_sg = true;
    neo_show(0, 0, 0);
    nvs_flash_init();
    bat_begin();
    sg_stat();                              /* the display hears the mode at once */
    siggen_rf_init();
    const char *why = siggen_rf_start(&s_sgWish);
    s_sgErr = why ? why : "";
    s_sgHeardMs = millis() + 2000;          /* the display's first word: 5 s after the start */
    s_sgLineMs = millis();
    sg_red();                               /* red while it sends */
    Serial.printf("[SIGGEN] test mode: %s, channel %u (%u MHz), %u dB under its most: %s\n", k_sg_kind_id[s_sgWish.kind],
                  s_sgWish.ch, sg_wish_mhz(&s_sgWish), s_sgWish.att, why ? why : "sending");
    sg_line(!why, s_sgWish, s_sgErr);
}

static void sg_loop()
{
    link_poll();
    if (link_ota_rx_busy()) {
        delay(1);
        return;
    }
    uint32_t now = millis();
    if ((int32_t)(now - s_sgHeardMs) > SG_QUIET_MS) sg_leave("the display went quiet");
    if (now - s_sgLineMs >= 1000) {
        s_sgLineMs = now;
        sg_stat();
        sg_line(siggen_rf_on(), s_sgWish, s_sgErr);
    }
    gps_tick();
    bat_tick(now);
    delay(2);                               /* and the packet task has the core (siggen.c) */
}

/* -------------------------------------------------------------- setup */
void setup()
{
    Serial.begin(115200);
    Serial0.setRxBufferSize(8192);          /* a whole OTA block arrives in one burst */
    Serial0.setTxBufferSize(8192);
    Serial0.begin(LINK_BAUD, SERIAL_8N1, PIN_LINK_RX, PIN_LINK_TX);
    link_ota_rx_init(ota_write, ota_pause, FW_KIND);
    gps_open();                             /* first, so the receiver's lines wait in its buffer while the rest starts */
    Serial.printf("[C5SCAN] %s %s\n", FW_KIND, FW_BUILD);   /* (said, and so kept in the image) */
    rmtInit(PIN_NEO, RMT_TX_MODE, RMT_MEM_NUM_BLOCKS_1, 10000000);
    nvs_flash_init();                       /* (Arduino's start has; again is harmless) */
    fx_init(&s_fx, led_level_load());       /* the level kept, until the display says (LINK_CMD_LED) */
    if (siggen_take(&s_sgWish)) {           /* SIGGEN asked for this start: its test mode, not the scanner */
        sg_setup();
        return;
    }
    siggen_lend_ram();                      /* the RF test library's buffers: the scanner's heap this start */
    neo_show(0, 0, 0);                      /* dark until the display's look: at power-on its boot breath, faded in */

    s_drones = xQueueCreate(16, sizeof(Drone));
    s_hits = xQueueCreate(32, sizeof(Hit));
    s_zbq = xQueueCreate(24, sizeof(ZbFrame));
    s_prq = xQueueCreate(48, sizeof(ProbeRq));   /* more than a busy channel's dwell of new asks */
    s_prHold = (ProbeHold *)calloc(PR_HOLD_SLOTS, sizeof(ProbeHold));
    s_pring = (uint8_t *)malloc(PRING_SIZE);
    s_seen = (Seen *)calloc(SEEN_N, sizeof(Seen));
    nvs_flash_init();
    mac_privacy_boot();                     /* this start's own Wi-Fi addresses, before the driver reads them */
    /* Nothing of ours may stay in the Wi-Fi driver's NVS: C5VRX (the other
     * slot) inherits it, and a country code saved here (Arduino saves by
     * default) made C5VRX's 5865 MHz tune fail, its start abort and the
     * bootloader roll back. Settings from RAM only, and an older scanner's
     * saved ones wiped. */
    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    esp_wifi_restore();
    esp_wifi_set_storage(WIFI_STORAGE_RAM);
    /* The restore puts the driver back in its default mode, the soft-AP (TALK found it there), and
     * a started soft-AP sends beacons. The station, never joined and never scanning, sends nothing. */
    esp_wifi_set_mode(WIFI_MODE_STA);
    WiFi.disconnect();
    mac_privacy_seed();                     /* (the radio is on: its entropy for the next starts' secret) */
    {
        uint8_t m[6];
        s_rmac = mac_privacy_now(m);
        Serial.printf("[C5SCAN] Wi-Fi address: %s (TALK sends from it)\n",
                      s_rmac == 1 ? "random, new this start" : s_rmac == 0 ? "the factory one" : "not known");
    }
    /* Receive only (promiscuous; never a probe or a join). "US" lets the
     * driver tune every 5 GHz channel 36-165 (the world code "01" refused
     * UNII-3, 149-165, where Remote ID lives); 2.4 GHz 12-13 are skipped. */
    esp_wifi_set_country_code("US", false);
    wifi_country_t wc;                      /* ...and the last 2.4 GHz channel it tunes, for the drone watch */
    if (esp_wifi_get_country(&wc) == ESP_OK && wc.nchan) s_top2g = (uint8_t)(wc.schan + wc.nchan - 1);
    sniff_setup(SNIFF_ALL);
    esp_wifi_set_promiscuous(true);
    esp_wifi_set_channel(k_rid_ch[0], WIFI_SECOND_CHAN_NONE);
    zb_begin();
    ble_scan_begin();                       /* BLE for the S3, once its role asks (ble_scan.cpp) */
    grove_begin();                          /* sensor units on the Grove port, found by themselves (grove.cpp) */
    bat_begin();
    xTaskCreate(hop_task, "hop", 4096, NULL, 2, NULL);
    net_begin();                            /* FREEDRIVER: listens and checks only while the display asks */

    Serial.printf("[SKY-SPY-C5] C5 co-scan: Wi-Fi 2.4 + 5 GHz, 802.15.4 %s; Remote ID on 149-165 until the display "
                  "picks a role\n", s_zb_ok ? "up" : "OFF");
    neo_show(0, 0, 0);
}

/* --------------------------------------------------------- FREEDRIVER */
/* What netcheck.cpp needs of the scan (netcheck.h). */
bool net_host_may_check(void)
{
    uint8_t r = s_role, d[DRONE_CH_N];
    if (s_paused || s_talk || s_sg) return false;
    if (r == LINK_ROLE_RID) return !drone_chs(LINK_BAND_2G | LINK_BAND_5G, d);   /* (Sky Spy's drone first) */
    return r == LINK_ROLE_SURVEY || r == LINK_ROLE_DETECT;
}

bool net_host_hop_parked(void) { return s_hopParked; }

/* The sniffer for a check: the channel it is on goes on to the wardrive, the Detector and the drone watch
 * (rx_cb), its management frames alone, so that a busy channel's data does not take the station's own buffers. */
void net_host_listen(void)
{
    if (s_paused) return;                        /* (an update: nothing is heard) */
    sniff_setup(WIFI_PROMIS_FILTER_MASK_MGMT);
    esp_wifi_set_promiscuous(true);
}

void net_host_take(void)
{
    if (s_phy == LINK_PHY_154) {
        esp_ieee802154_sleep();
        s_phy = LINK_PHY_WIFI;
    }
    net_host_listen();
}

bool net_host_tune(uint8_t ch)
{
    if (esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE) != ESP_OK) return false;
    s_channel = ch;
    return true;
}

void net_host_ble(uint8_t how)
{
    ble_scan_share(how == NET_BLE_NONE ? BLE_SHARE_NONE : how == NET_BLE_SMALL ? BLE_SHARE_SMALL : BLE_SHARE_ALL);
}

/* The hop goes on at the step it had come to (a plan begun anew after each check never got to its last channels). */
void net_host_give(void)
{
    s_phy = LINK_PHY_WIFI;
    sniff_setup(SNIFF_ALL);                      /* (the station was stopped and started for its addresses) */
    esp_wifi_set_promiscuous(!s_paused);
}

uint32_t net_host_frames(void) { return s_n_frames; }
void net_host_line(uint8_t kind, const char *text, int len) { line_out(kind, text, len, false); }

void loop()
{
    if (s_sg) {
        sg_loop();
        return;
    }
    static uint32_t s_stat_ms;
    link_poll();
    if (link_ota_rx_busy()) {
        delay(1);
        return;
    }
    uint32_t now = millis();
    grove_out();                            /* a thermal camera's newest frame: ahead of everything else on the link */
    bool flash = false;
    Drone d;
    while (xQueueReceive(s_drones, &d, 0) == pdTRUE) {
        emit_dronex(d);                     /* its Location and System messages, just before its line */
        emit_drone(d);
        flash = true;
    }
    ZbFrame z;
    for (int k = 0; k < 8 && xQueueReceive(s_zbq, &z, 0) == pdTRUE; ++k) zb_handle(z);
    Hit h;
    for (int k = 0; k < 16 && xQueueReceive(s_hits, &h, 0) == pdTRUE; ++k) {
        emit_hit(h);
        if (h.fi != 0xff) flash = true;
    }
    ProbeRq pr;
    for (int k = 0; k < 16 && s_prq && xQueueReceive(s_prq, &pr, 0) == pdTRUE; ++k) emit_probe(pr);
    talk_loop();                            /* the walkie-talkie's frames back to the display */
    net_loop();                             /* FREEDRIVER: the radio handed over to a check and back, its lines */
    /* frames: as many as the UART takes without blocking the rest */
    for (int k = 0; k < 64 && Serial0.availableForWrite() > 1200 && send_one_frame(); ++k) {}
    ble_scan_tick();                        /* BLE reports to the S3 */
    grove_tick();                           /* the Grove port's units: looked for, read, reported */
    if (s_rgb_ms && now - s_rgb_ms >= 2000) {   /* the display's colours stopped coming */
        neo_show(0, 0, 0);
        s_rgb_ms = 0;
    }
    fx_tick(now, flash);
    if (now - s_stat_ms >= 2000) {
        s_stat_ms = now;
        emit_stat();
    }
    gps_tick();                             /* each fix as it lands, else a line every 2 s (GPS, above) */
    bat_tick(now);                          /* every 2 s, and at once when a USB host comes or goes */
    // Do not sleep after every LCD row. Still give the idle task time when
    // a panel stays busy, including during a disconnect.
    static uint32_t lastRest;
    const bool draining=grove_lcd_pending() && now-lastRest<12;
    if (!draining) lastRest=now;
    delay(s_ph != s_pt || draining ? 0 : 2);
}
