#pragma once
/*
 * rb_wardrive.h - wardriving on the OUI SPY RECON, a switch next to whatever
 * mode runs (or none): every Wi-Fi access point, every BLE device and every
 * 802.15.4 device heard, no filters, as ouispy-detector's wardriver does it
 * (src/wardrive.*: the same WD / RAW lines, the same MESH_T_WD batches, so the
 * dashboard, the Tab5 and the phone read it unchanged).
 *
 *   Wi-Fi 2.4 + 5 GHz and 802.15.4: the C5 scanner (C5 co-scan) sends every
 *     access point's beacon once per BSSID per 2 s (LINK_LINE_WDFRAME) and
 *     802.15.4 devices as DEV lines; while FPV is open they pause.
 *   BLE: the running mode's scan (each mode's advert callback calls
 *     rb_wd_nimble(), rb_wd_nimble.h), or the wardriver's own scan when the
 *     mode scans none (no mode, PCAP, MESH NODE).
 *   Position: rb_gps (the onboard GPS or the phone's), on every sighting it has a
 *     fix for; local WD lines say which ("gsrc":"onboard|phone").
 *
 * Lines (USB and the Bluetooth console):
 *   WD {"t":"wifi","mac","ssid","ch","band":"2g|5g","rssi","sec",...,"new","boot","seq"}
 *   WD {"t":"ble","mac","name","rssi","rnd",...,"new","boot","seq"}
 *   WD {"t":"154","mac","eui","ch","rssi","new","boot","seq"}   (new kind; mesh: not sent)
 *     "boot": this boot's id (8 hex digits, random each boot), "seq": the line's number
 *     (1, 2, 3 ... each boot). A line relayed from another node ("node") has neither.
 *   RAW {...} with `wd raw on`, as on a wardriver
 *   WDST {"on","wifi","ble","zb","gps","fix","sats","gsrc","c5","ch",...,
 *         "boot","seq","kept","span_s","log_kb","replay"}   for `wd`, `wd on|off`
 * The switch is kept in NVS ("wd" / "on") and reported in every TLM ("wdon"), with
 * "wdboot" and "wdseq" (the newest line's number) for the app's catch-up.
 * Buffers are PSRAM, allocated when it first turns on: the S3's internal RAM
 * is tight.
 *
 * Catch-up (store and forward): every WD line is kept in a 2 MB PSRAM log, about
 * 50,000 lines. `wd since <boot|-> <seq> [<to>]` sends the asking link alone the kept
 * lines after seq (all of this boot's when boot is not this boot's id), paced so live
 * lines and the phone's link always go first:
 *   WDSINCE {"boot","from","to","n","lost","same"}   first: what follows, and how many
 *            of the lines asked for are older than the log's oldest
 *   WDR {...the WD fields...,"boot","seq","age"}   each kept line; age = ms since heard
 *   WDDONE {"boot","from","to","sent","lost"}   last
 */
#include <Arduino.h>

bool wdOn();
bool wdCapturing();                  /* the all-radio capture is on (it wants a BLE scan running) */
void wdSet(bool on);                 /* the switch (NVS); prints OK wd and WDST when asked by a verb */
void wdBegin(const char *modeId);    /* from rbmesh_begin: NVS, and whether the mode scans BLE */
bool wdSaved();                      /* the switch as kept (NVS, else the build's default): before wdBegin too */
void wdLoop();                       /* rbmesh_tick */

/* Producers (any task, heap-free). */
void wdWifiFrame(const uint8_t *f, int len, uint8_t subtype, int8_t rssi, uint8_t rxChan);
void wdBleAdvert(const uint8_t mac[6], bool randomAddr, int8_t rssi, const char *name, bool hasMfr, uint16_t mfr,
                 uint16_t appearance, const uint8_t *adv, int advLen);
void wdWifiSeen(const char *mac, const char *ssid, uint8_t ch, int8_t rssi);   /* an AP from a C5 survey line */
void wd154(const char *mac6, const char *eui, int8_t rssi, uint8_t ch, uint16_t pan, uint8_t lqi);

bool wdConsole(const String &verb, const String &arg);   /* `wd ...`; true when the line was ours */
bool wdApplyMesh(const uint8_t *p, uint16_t len);         /* MESH_CMD_WARDRIVE */
bool wdMeshPayload(const String &words, uint8_t out[4]);  /* for `rwd`: on|off, raw on|off, ch ... */

uint16_t wdMask2g();                 /* 2.4 GHz channels for the C5, bit 0 = channel 1 */
void wdChannelsText(char *out, size_t cap);
uint32_t wdWifiCount();
uint32_t wdBleCount();
uint32_t wdZbCount();
bool wdGpsFix(double &lat, double &lon, float &acc);

uint32_t wdBoot();                   /* this boot's id, random, never 0 */
uint32_t wdSeq();                    /* the newest WD line's number (0: none yet this boot) */
void wdLogRelease();                 /* gives the log's PSRAM back (a firmware update needs it) */
void wdLogLend(bool lend);           /* RB_QUAKE: its empty part to a game, and back (the loop) */

/* The card log (recon_shell sd_log.cpp; weak, absent in other images): every WD line as it
 * is made, whoever listens or not, with what a WiGLE row needs; and every WD line relayed
 * from the mesh. */
struct WdSight {
    uint8_t kind;                    /* 1 Wi-Fi, 2 BLE, 3 802.15.4 */
    const uint8_t *mac;              /* most significant byte first */
    const char *txt;                 /* SSID, BLE name, EUI-64 */
    uint8_t ch, sec, wcap;           /* sec as the WD line's (255 unknown); wcap 8 WPS, 16 hidden */
    int8_t rssi;
    bool rnd, hasPos;
    double lat, lon;
    float acc;
    uint16_t mfr;                    /* BLE: the company ID of its manufacturer data (0: none) */
};
void sdlog_wd(const WdSight &s, const char *line, int len) __attribute__((weak));
void sdlog_wd_mesh(const char *line, int len) __attribute__((weak));
