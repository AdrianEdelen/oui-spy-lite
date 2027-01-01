/*
 * rb_mesh.cpp - the Recon as an OUI-SPY Mesh node. See rb_mesh.h, MESH.md.
 *
 * mesh.cpp / mesh_ota.cpp / rid.cpp are the detector's, vendored; this file
 * is the part ouispy-detector's main.cpp plays for them: the host hooks
 * (meshApplyCommand, meshOnStatus, meshOnAck, meshReport, isSerialConnected),
 * the STATUS packet, the TLM line, the USB console the dashboard drives, and
 * the radio sharing between the running Unified Blue mode and ESP-NOW.
 * Line formats and command semantics follow ouispy-detector src/main.cpp
 * (dev, 2026-11) so the dashboard and the Tab5 need no changes.
 */
#include "rb_build_stamp.h"
#include "rb_mesh.h"
#include "link_proto.h"   /* link_dronex_t: the C5's DRONEX line */
#include "fleet_key.h"
#include "rb_dash.h"
#include "rb_buzz.h"   /* the BUZZER switch and its gate */
#include "rb_led.h"    /* the LED switch and its gate */

#include <Preferences.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <nvs.h>
#include <nvs_flash.h>
#include <esp_chip_info.h>
#include <esp_heap_caps.h>
#include <esp_system.h>

#include <mbedtls/sha256.h>
#include <rom/crc.h>
#include <NimBLEDevice.h>
#include <ArduinoJson.h>

#include "mesh.h"
#include "mesh_ota.h"
#include "ouispy_exp.h"
#if OUISPY_EXP_FAST_USB_FLASH
#include "fw_codec.h"
#endif
#include "radio_share.h"
#include "c5_ota.h"
#include "rid.h"
#include "rb_wardrive.h"
#include "rb_detlog.h"
#include "rb_pace.h"
#include "rb_gps.h"
#include "sense_core.h"
#include "sense_store.h"
#include "bridge_core.h"   /* BC_SENSE_LORA: a SENSE body put in from LoRa */
static void emitTelemetry(bool force = false);   /* TLM now (a switch changed or requested) */
static void emitDiag(void);                      /* DIAG snapshot for OUI-SPY Doctor */
bool coscan_battery(int *mv, int *pct) __attribute__((weak));   /* c5_coscan.cpp: the C5 reads the battery */
bool coscan_battery_charging(void) __attribute__((weak));       /* c5_coscan.cpp: on USB with a cell (batt_core.h) */
bool coscan_console(const String &verb, const String &rest) __attribute__((weak));   /* c5_coscan.cpp: bat */
bool rbmesh_mcp(const char *line, uint8_t src) __attribute__((weak));               /* rb_mcp.cpp: MCP (JSON-RPC lines) */
extern const char *rb_crash_last(void) __attribute__((weak));
extern void rb_scan_cap(uint8_t *pct, bool *passive) __attribute__((weak));
#include "rb_hooks.h"
#include "shell.h"
#include "map_tiles.h"
#include "ble_pin_core.h"   /* blepin */
#include "rb_ble.h"
#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console */

#define RB_NVS       "ouispy-mesh"     /* this layer's keys (alias, led, feed) */
#define ALIAS_MAX    32
#define LED_PIN      21                /* S3 Plus user LED, low = on */

/* The image's kind, read by the dashboard's firmware library (firmware.py
 * _kind: lowercase letters after the marker). */
#if defined(RB_MESH_BRIDGE)
/* The mesh detect (meshbridge/platformio.ini): the OUI SPY build plus the Meshtastic link and Remote ID
 * always on; its build stamp ends in 'B'. Images stay on their own kind's boards. */
extern "C" const char FW_KIND[] = "OUISPY-KIND=meshdetect";
#elif defined(BOARD_OUISPY_XIAO)
/* The OUI-SPY board running this firmware (ouispy/platformio.ini): its own kind, so the apps never
 * put a Recon image on it (or this one on a Recon); its build stamp ends in 'U', its TLM says so. */
extern "C" const char FW_KIND[] = "OUISPY-KIND=ouispyblue";
#else
extern "C" const char FW_KIND[] = "OUISPY-KIND=reconblue";
#endif
extern "C" const char FW_BUILD[] = RB_BUILD;   /* this build (tools/build_stamp.py), Settings shows it too */
#ifndef RB_BUILD_UNIX
#define RB_BUILD_UNIX 0                         /* a stamp from before RB_BUILD_UNIX: no build time */
#endif
extern "C" const uint32_t FW_BUILD_UNIX = RB_BUILD_UNIX;   /* the same, seconds since 1970 (mesh_txctr.h) */

/* ------------------------------------------------------------------ state */
static String s_mode;                  /* running Unified Blue mode id ("" = none) */
static RbMeshState s_state = RBM_OFF;
static bool s_feedAlways = false;
static volatile bool s_audioSay;   /* the buzzer switched: its status line out at the next tick (audioSayTick) */
static uint32_t s_localDet, s_meshDet;
static uint16_t s_lastCmd;
static char s_event[64];
static uint32_t s_eventMs;

static void note_event(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_event, sizeof(s_event), fmt, ap);
    va_end(ap);
    s_eventMs = millis();
}

bool isSerialConnected() { return (bool)Serial; }

bool rbmesh_feed_on(void) { return s_feedAlways || meshCfg.enabled; }

/* ---------------------------------------------------- serial for the modes */
RbSerial rb_serial;
static char s_rxq[1024];
static volatile uint16_t s_rxHead, s_rxTail;
static portMUX_TYPE s_rxMux = portMUX_INITIALIZER_UNLOCKED;

void RbSerial::feed(const char *text, size_t n)
{
    portENTER_CRITICAL(&s_rxMux);
    for (size_t i = 0; i < n; i++) {
        uint16_t next = (s_rxHead + 1) % sizeof(s_rxq);
        if (next == s_rxTail) s_rxTail = (s_rxTail + 1) % sizeof(s_rxq);   /* drop the oldest */
        s_rxq[s_rxHead] = text[i];
        s_rxHead = next;
    }
    portEXIT_CRITICAL(&s_rxMux);
}
int RbSerial::available()
{
    portENTER_CRITICAL(&s_rxMux);
    int n = (s_rxHead + sizeof(s_rxq) - s_rxTail) % sizeof(s_rxq);
    portEXIT_CRITICAL(&s_rxMux);
    return n;
}
int RbSerial::read()
{
    int c = -1;
    portENTER_CRITICAL(&s_rxMux);
    if (s_rxHead != s_rxTail) {
        c = (uint8_t)s_rxq[s_rxTail];
        s_rxTail = (s_rxTail + 1) % sizeof(s_rxq);
    }
    portEXIT_CRITICAL(&s_rxMux);
    return c;
}
int RbSerial::peek()
{
    int c = -1;
    portENTER_CRITICAL(&s_rxMux);
    if (s_rxHead != s_rxTail) c = (uint8_t)s_rxq[s_rxTail];
    portEXIT_CRITICAL(&s_rxMux);
    return c;
}

/* ------------------------------------------------------- small helpers */
static String jsonEsc(const String &in)
{
    String o;
    o.reserve(in.length() + 4);
    for (size_t i = 0; i < in.length(); i++) {
        char c = in[i];
        if (c == '"' || c == '\\') { o += '\\'; o += c; }
        else if ((uint8_t)c < 0x20) o += ' ';
        else o += c;
    }
    return o;
}

static bool aliasValid(const String &a)
{
    if (a.length() > ALIAS_MAX) return false;
    for (size_t i = 0; i < a.length(); i++) {
        char c = a[i];
        if (c < 0x20 || c > 0x7e || c == '"' || c == '\\') return false;
    }
    return true;
}

static const char *ftCode(uint8_t t) { return detlogTypeCode(t); }

static void selfIdBytes(uint8_t out[3]) { meshSelfId(out); }   /* eFuse tail, mesh up or not */

static void ledSet(bool on) { rb_led_pin_write(on ? LOW : HIGH); }   /* lit only with the LED switch on (rb_led.h) */

/* ------------------------------------------------------------- settings */
static void loadLocal(void)
{
    Preferences p;
    p.begin(RB_NVS, true);
    s_feedAlways = p.getBool("feed", false);
    p.end();
    rb_buzz_load();   /* (already, from the shell's start: once only, so nothing read later undoes a set) */
    rb_led_load();    /* (the same: the LED switch, "led" in this namespace, rb_led.h) */
}

bool rbmesh_enabled(void) { return meshCfg.enabled; }
bool rbmesh_home(void) { return meshCfg.home; }
uint8_t rbmesh_channel(void) { return meshCfg.channel; }
void rbmesh_set_config(bool enabled, bool home, uint8_t channel)
{
    meshCfg.enabled = enabled;
    meshCfg.home = home;
    if (channel >= 1 && channel <= 11) meshCfg.channel = channel;
    mesh_saveConfig();
}
bool rbmesh_key_set(void) { return meshKeySet(); }
bool rbmesh_key_weak(void) { return fleet_key_weak(meshCfg.key); }
bool rbmesh_set_key(const char *key)
{
    size_t n = strlen(key);
    if (n && (n < 8 || n > 63 || strchr(key, ' '))) return false;
    /* no key, no mesh: it stops before the key goes (nothing goes out in the clear between) */
    if (!n && (s_state == RBM_UP || s_state == RBM_STARTING)) {
        if (s_state == RBM_UP) mesh_deinit();
        s_state = RBM_NOKEY;
    }
    meshSetKey(key);   /* a new key (or none) forgets the remembered counters */
    if (n && meshCfg.enabled && s_state == RBM_NOKEY) s_state = RBM_STARTING;   /* a key: it starts */
    return true;
}

bool rbmesh_join(const char *key, uint8_t channel)
{
    size_t n = strlen(key);
    if (n < 8 || n > 63 || strchr(key, ' ')) return false;
    if (channel < 1 || channel > 11) channel = meshCfg.channel;
    /* on another channel (or off): down now, up again below on the new one */
    if (s_state == RBM_UP && (!meshCfg.enabled || channel != meshCfg.channel)) {
        mesh_deinit();
        s_state = RBM_STARTING;
    }
    meshCfg.enabled = true;
    meshCfg.channel = channel;
    /* a new key is saved with the rest and forgets the remembered counters (meshSetKey); the same
     * key leaves them, and the rest is saved here: NVS written once either way */
    if (strncmp(meshCfg.key, key, sizeof meshCfg.key) == 0) mesh_saveConfig();
    else meshSetKey(key);
    if (s_state == RBM_OFF || s_state == RBM_NOKEY || s_state == RBM_FAILED) s_state = RBM_STARTING;
    return true;
}

/* SHA-256("OUISPY-KEY-FP" | key)[0:4], all zeros without a key. */
static void keyFingerprint(uint8_t out[4])
{
    memset(out, 0, 4);
    if (!meshKeySet()) return;
    uint8_t h[32];
    mbedtls_sha256_context sh;
    mbedtls_sha256_init(&sh);
    mbedtls_sha256_starts(&sh, 0);
    mbedtls_sha256_update(&sh, (const unsigned char *)"OUISPY-KEY-FP", 13);
    mbedtls_sha256_update(&sh, (const unsigned char *)meshCfg.key, strlen(meshCfg.key));
    mbedtls_sha256_finish(&sh, h);
    mbedtls_sha256_free(&sh);
    memcpy(out, h, 4);
}
void rbmesh_key_fp(char out[9])
{
    uint8_t f[4];
    keyFingerprint(f);
    snprintf(out, 9, "%02X%02X%02X%02X", f[0], f[1], f[2], f[3]);
}

String rbmesh_alias(void)
{
    Preferences p;
    p.begin(RB_NVS, true);
    String a = p.getString("alias", "");
    p.end();
    return a;
}
bool rbmesh_set_alias(const String &alias)
{
    String a = alias;
    a.trim();
    if (!aliasValid(a)) return false;
    Preferences p;
    p.begin(RB_NVS, false);
    p.putString("alias", a);
    p.end();
    return true;
}
bool rbmesh_feed_always(void) { return s_feedAlways; }
void rbmesh_set_feed_always(bool on)
{
    s_feedAlways = on;
    Preferences p;
    p.begin(RB_NVS, false);
    p.putBool("feed", on);
    p.end();
}
/* the Detector's own beep (mode_detector.cpp); weak: a build without the Detector has none */
extern void det_set_beep_pref(bool on) __attribute__((weak));

/* The BUZZER switch, as the status's bit 0 says it (buildStatus) and as `audio` and AUDIO set it. */
bool rbmesh_buzzer_on(void) { return rb_buzz_on(); }
bool rbmesh_set_buzzer(bool on)
{
    /* live at once for every sound, the shell's and a running mode's (rb_buzz.h), then saved */
    bool saved = rb_buzz_set(on);
    /* one switch: the Detector's own beep goes with it, so a board muted once on its own never
       stays silent with this on */
    if (det_set_beep_pref) det_set_beep_pref(on);
    /* Told at once to whoever listens (audioSayTick): the app sends the buzzer bit it last heard with its
       Alert LED switch, and a bit from before this change (its status is asked every 2 min) put the
       old switch back. */
    s_audioSay = true;
    return saved;
}
/* The LED switch: every light of the board, the top button twice's (rb_led.h), as the status's bit 1 says
 * it and as `audio`, AUDIO, `led`, SETTINGS > LED and the phone set it. */
bool rbmesh_led_on(void) { return rb_led_on(); }
bool rbmesh_set_led(bool on)
{
    bool saved = rb_led_set(on);   /* live at once for every light, then saved */
    s_audioSay = true;             /* told at once to whoever listens (audioSayTick), as the buzzer is */
    return saved;
}
void rbmesh_self_id(char out[7]) { meshSelfIdHex(out); }
const char *rbmesh_rate(void) { return meshCfg.enabled && s_state == RBM_UP ? meshTxRateName() : "off"; }
const char *rbmesh_last_event(uint32_t &ms) { ms = s_eventMs; return s_event; }

/* --------------------------------------------------- detections (local) */
/* Producers in any task push here; rbmesh_tick drains, rate-limits per
 * device (new at once, then a signal update at most every 10 s, new again
 * after 5 min unseen), prints the detection line and queues it for the mesh. */
struct RbDet { char mac[18]; char match[18]; char desc[40]; int16_t rssi; uint8_t type; bool wifi; };
#define DETQ 16
static RbDet s_detq[DETQ];
static uint8_t s_detHead, s_detTail, s_detCount;
static portMUX_TYPE s_detMux = portMUX_INITIALIZER_UNLOCKED;

void rb_detection(const char *mac, const char *match, const char *desc, int rssi, uint8_t type, bool wifi)
{
    portENTER_CRITICAL(&s_detMux);
    if (s_detCount < DETQ) {
        RbDet &d = s_detq[s_detHead];
        strlcpy(d.mac, mac ? mac : "", sizeof(d.mac));
        strlcpy(d.match, match ? match : "", sizeof(d.match));
        strlcpy(d.desc, desc ? desc : "", sizeof(d.desc));
        d.rssi = (int16_t)rssi;
        d.type = type;
        d.wifi = wifi;
        s_detHead = (s_detHead + 1) % DETQ;
        s_detCount++;
    }
    portEXIT_CRITICAL(&s_detMux);
}

struct RbSeen { char mac[18]; uint8_t type; uint32_t first, reported, seen; };
#define SEEN_N 32
static RbSeen s_seen[SEEN_N];

/* 0 = drop, 1 = new detection, 2 = signal update */
static int seenClass(const RbDet &d, uint32_t now)
{
    int slot = -1, oldest = 0;
    for (int i = 0; i < SEEN_N; i++) {
        if (s_seen[i].mac[0] && s_seen[i].type == d.type && !strcasecmp(s_seen[i].mac, d.mac)) { slot = i; break; }
        if (s_seen[i].seen < s_seen[oldest].seen) oldest = i;
    }
    if (slot < 0 || now - s_seen[slot].seen > 300000UL) {
        if (slot < 0) slot = oldest;
        strlcpy(s_seen[slot].mac, d.mac, sizeof(s_seen[slot].mac));
        s_seen[slot].type = d.type;
        s_seen[slot].first = s_seen[slot].reported = s_seen[slot].seen = now;
        return 1;
    }
    s_seen[slot].seen = now;
    if (now - s_seen[slot].reported < 10000UL) return 0;
    s_seen[slot].reported = now;
    return 2;
}

/* A detection, this Recon's or the mesh's: kept for the phone's catch-up whoever listens (a new
 * one, numbered: rb_detlog.h), and printed to whoever does. This Recon's own carry where it
 * is (rb_gps: onboard or the phone's). */
/* The mesh detect (md_bridge.cpp, meshbridge/ only; weak: absent elsewhere): every detection this
 * board prints, its own and the mesh's, offered to its Meshtastic link. */
extern void md_on_det(const char *mac, const char *node, const char *desc, int rssi, uint8_t type, bool wifi,
                      bool update) __attribute__((weak));

static void printDetection(const char *mac, const char *match, const char *desc, int rssi,
                           uint8_t type, bool wifi, bool update, const char *node)
{
    if (md_on_det) md_on_det(mac, node, desc, rssi, type, wifi, update);
    char self[7];
    meshSelfIdHex(self);
    detlogDetection(mac, node, match, desc, rssi, type, wifi, update, !strcmp(node, self),
                    isSerialConnected() && rbmesh_feed_on());
}

static void drainDetections(void)
{
    for (int k = 0; k < 4; k++) {
        RbDet d;
        portENTER_CRITICAL(&s_detMux);
        if (!s_detCount) { portEXIT_CRITICAL(&s_detMux); return; }
        d = s_detq[s_detTail];
        s_detTail = (s_detTail + 1) % DETQ;
        s_detCount--;
        portEXIT_CRITICAL(&s_detMux);
        dash_raw(d.mac, d.rssi);
        int c = seenClass(d, millis());
        if (!c) continue;
        char self[7];
        meshSelfIdHex(self);
        String mac = d.mac;
        mac.toUpperCase();
        printDetection(mac.c_str(), d.match, d.desc, d.rssi, d.type, d.wifi, c == 2, self);
        dash_det(self, mac.c_str(), d.match, d.desc, d.rssi, d.type, d.wifi, c == 2);
        if (c == 1) {
            s_localDet++;
            note_event("DET %s %s", ftCode(d.type), mac.c_str());
        }
        if (s_state == RBM_UP)
            meshQueueDetection(mac.c_str(), d.match, d.desc, d.rssi, d.type, d.wifi, c == 2);
    }
}

/* A detection that came in over the mesh detect's Meshtastic link (md_bridge.cpp): printed and shown
 * under the far node that saw it, and put into this mesh as this board's (its desc "LORA <node> ...",
 * so no bridge sends it back over LoRa). */
void rbmesh_lora_det(const char *mac, const char *node, const char *desc, int rssi, uint8_t type, bool wifi,
                     bool update)
{
    printDetection(mac, "lora", desc, rssi, type, wifi, update, node);
    dash_det(node, mac, "lora", desc, rssi, type, wifi, update);
    if (s_state == RBM_UP) meshQueueDetection(mac, "lora", desc, rssi, type, wifi, update);
}

/* A detection that came over the mesh (mesh.cpp): its desc ends in
 * "[mesh XXXXXX]", the node that saw it. Printed like the detector does. */
void meshReport(const char *mac, const char *ident, const char *desc, int rssi, uint8_t dtype, bool wifi,
                bool update, const uint8_t *info, uint8_t infoLen)
{
    (void)info; (void)infoLen;
    String ds = desc;
    char node[7] = "";
    int tag = ds.lastIndexOf("[mesh ");
    if (tag >= 0 && ds.length() >= (unsigned)tag + 13 && ds.charAt(tag + 12) == ']')
        strlcpy(node, ds.c_str() + tag + 6, sizeof(node));
    else
        meshSelfIdHex(node);
    printDetection(mac, ident, desc, rssi, dtype, wifi, update, node);
    dash_det(node, mac, ident, desc, rssi, dtype, wifi, update);
    if (update || dash_muted(mac)) return;
    s_meshDet++;
    note_event("MESH %s %s %s", node, ftCode(dtype), mac);
    char t[40];
    snprintf(t, sizeof(t), "MESH %s %s", node, ftCode(dtype));
    /* a notice over an app; never on the home screen (the DASH app lists them) */
    if (!shell_at_home()) shell_toast(t, C_CYAN, 2500);
    /* its sound: on the Recon the arrival's arpeggio, then the heartbeat while it is heard (feedback.cpp
     * det_sound); the bare OUI SPY (no feedback.cpp) the arpeggio here, as its home node did the beep */
#ifdef BOARD_OUISPY_XIAO
    if (meshCfg.home && rb_buzz_on()) shell_sound_arrive(false);
#endif
}

/* ------------------------------------------------------- drones (RID) */
/* Decoded whenever the radio is ours (the DASH app lists them); printed per ridPrintOn: with the
 * feed on, and always to a linked phone (as TLM is). The Sky Spy mode's own JSON lines go to USB
 * alone (raw/skyspy.cpp), so the phone's drones are these lines, every one of them. */
static bool ridOn(void) { return s_state != RBM_PAUSED; }
bool ridPrintOn(void) { return rbmesh_feed_on() || rb_ble_ready(); }
void rb_rid_wifi(const uint8_t *frame, int len, int8_t rssi) { if (ridOn()) ridWifiFrame(frame, len, rssi); }
int rb_rid_ble(const uint8_t *adv, int len, const uint8_t mac[6], int8_t rssi, uint8_t to[6]) { return ridBleAdvert(adv, len, mac, rssi, to, ridOn()); }
bool rb_ds_bridge_adv(const uint8_t *adv, int len, const uint8_t mac[6]) { return ridDsBridgeAdvert(adv, len, mac); }
void ridOnNewDrone() {
    note_event("DRONE %u in view", (unsigned)ridActive());
#ifdef BOARD_OUISPY_XIAO
    if (rb_buzz_cat_on(RB_CAT_DRONE)) shell_sound_cat(RB_CAT_DRONE);
#endif
}

/* A Sky Spy JSON line from the C5 (5 GHz): into the Remote ID table, so it
 * is reported as RID and flooded over the mesh like the S3's own drones. The
 * C5 says its ID's type ("idt", 1 a serial) and what it came in ("via":
 * "wifi" a beacon's Remote ID, "nan" a NAN frame, "ssid" a network named
 * RID-<serial>); an older C5 says neither (a NAN frame, no type, as before). */
static link_dronex_t s_dx;       /* the C5's DRONEX for the drone line that follows it */
static uint32_t s_dxAt;
static bool s_dxHave;
static uint32_t s_nDx, s_nDxUsed;

void rbmesh_c5_dronex(const uint8_t *p, int len)
{
    if (len < (int)sizeof(link_dronex_t) || p[0] != LINK_DRONEX_VER) return;
    memcpy(&s_dx, p, sizeof(s_dx));
    s_dxAt = millis();
    s_dxHave = true;
    s_nDx++;
}

void rbmesh_c5_drone(const char *text, int len)
{
    /* the DRONEX sent just before this line, if it is this drone's (the C5 sends them back to back) */
    const link_dronex_t *x = nullptr;
    if (s_dxHave && millis() - s_dxAt < 500) x = &s_dx;
    s_dxHave = false;
    if (!ridOn()) return;
    JsonDocument doc;
    if (deserializeJson(doc, text, len)) return;
    const char *macs = doc["mac"] | "";
    uint8_t mac[6];
    if (sscanf(macs, "%hhx:%hhx:%hhx:%hhx:%hhx:%hhx", &mac[0], &mac[1], &mac[2], &mac[3], &mac[4], &mac[5]) != 6) return;
    const char *via = doc["via"] | "nan";
    uint8_t src = strcmp(via, "nan") ? 0 : 1;   /* rid.h: 0 a Wi-Fi beacon, 1 a NAN frame */
    if (x && memcmp(x->mac, mac, 6)) x = nullptr;
    if (x) s_nDxUsed++;
    ridInject(mac, (int8_t)(doc["rssi"] | 0), doc["basic_id"] | "", doc["drone_lat"] | 0.0, doc["drone_long"] | 0.0,
              doc["drone_altitude"] | 0.0f, doc["pilot_lat"] | 0.0, doc["pilot_long"] | 0.0, doc["idt"] | 0, src,
              x && (x->has & LINK_DRONEX_LOC) ? x->loc : nullptr, x && (x->has & LINK_DRONEX_SYS) ? x->sys : nullptr);
}

/* --------------------------------------------------------------- STATUS */
#define STATUS_MAX (STATUS_LEN + 1 + 8 * 5 + 1 + ALIAS_MAX)
static void put16(uint8_t *d, uint8_t &n, uint16_t v) { memcpy(d + n, &v, 2); n += 2; }
static void put32(uint8_t *d, uint8_t &n, uint32_t v) { memcpy(d + n, &v, 4); n += 4; }
static uint16_t get16(const uint8_t *d) { uint16_t v; memcpy(&v, d, 2); return v; }
static uint32_t get32(const uint8_t *d) { uint32_t v; memcpy(&v, d, 4); return v; }

// The running Detector owns the list. Single-mode images may omit it.
extern int det_filter_count(void) __attribute__((weak));
static uint16_t activeFilterCount()
{
    const int count = det_filter_count ? det_filter_count() : 0;
    return count > 0 ? (uint16_t)count : 0;
}

static uint32_t activeFilterCrc(uint16_t count);

/* Layout matches ouispy-detector buildStatus(). */
static uint8_t buildStatus(uint8_t *d)
{
    uint32_t sent = 0, retries = 0, acked = 0, expired = 0;
    uint8_t pend = 0;
    if (s_state == RBM_UP) meshDeliveryStats(sent, retries, acked, expired, pend);
    uint8_t n = 0;
    d[n++] = STATUS_FMT;
    d[n++] = meshCfg.home ? 1 : 0;
    d[n++] = 1;                                   /* scanning */
    d[n++] = meshCfg.channel;
    /* bit 0: the BUZZER switch, exactly what `audio` and AUDIO set. The apps send it back as they heard it
       when they change the LED or the boot sound (board_view, fleet_view), so it must be the switch alone:
       as the switch and the Detector's own beep together, a board whose Detector beep was off in its own
       menu read 0 with the switch on, and the app's next LED change muted it. */
    d[n++] = (rb_buzz_on() ? 1 : 0) | (rb_led_on() ? 2 : 0) | (meshKeySet() ? 4 : 0) |
             ((s_state == RBM_UP && meshHealing()) ? 32 : 0) | (rbmesh_key_weak() ? 64 : 0);
    d[n++] = s_state == RBM_UP ? meshNodeCount() : 0;
    d[n++] = (uint8_t)(s_state == RBM_UP ? meshLinkRssi() : 0);
    d[n++] = 0;
    const uint16_t filters = activeFilterCount();
    put16(d, n, filters);
    put32(d, n, activeFilterCrc(filters));
    put32(d, n, millis() / 1000);
    put32(d, n, ESP.getFreeHeap());
    put16(d, n, 0);
    put32(d, n, sent);
    put32(d, n, acked);
    put32(d, n, expired);
    memset(d + n, 0, 16);
    {
        const char *b = FW_BUILD;                 /* "Nov  4 2026 21:21:25" -> "Nov04 21:21:25R" */
        char *o = (char *)d + n;
        o[0] = b[0]; o[1] = b[1]; o[2] = b[2];
        o[3] = b[4] == ' ' ? '0' : b[4]; o[4] = b[5];
        o[5] = ' ';
        memcpy(o + 6, b + 12, 8);
#if defined(RB_MESH_BRIDGE)
        o[14] = 'M';                              /* a mesh detect (an OUI SPY with the Meshtastic link) */
#elif defined(BOARD_OUISPY_XIAO)
        o[14] = 'U';                              /* an OUI-SPY board running the Recon's firmware */
#else
        o[14] = 'R';                              /* a Recon Blue node */
#endif
    }
    n += 16;
    keyFingerprint(d + n);
    n += 4;
    uint8_t cnt = s_state == RBM_UP ? meshNeighbors(d + n + 1, 8) : 0;
    d[n] = cnt;
    n += 1 + cnt * 5;
    String a = rbmesh_alias();
    uint8_t al = (uint8_t)min((unsigned)a.length(), (unsigned)ALIAS_MAX);
    d[n++] = al;
    memcpy(d + n, a.c_str(), al);
    n += al;
    return n;
}

static void printStatusLine(const char *id, const uint8_t *d, uint8_t len)
{
    if (!isSerialConnected()) return;
    if (len < STATUS_LEN_BASE || d[0] != STATUS_FMT) {
        Serial.printf("RST {\"node\":\"%s\",\"fmt\":%u}\n", id, len ? d[0] : 0);
        return;
    }
    uint8_t f = d[4];
    char fw[17];
    memcpy(fw, d + 36, 16);
    fw[16] = '\0';
    for (int i = 0; fw[i]; i++) if (fw[i] == '"' || fw[i] == '\\' || fw[i] < 0x20) fw[i] = ' ';
    char kfp[24] = "";
    if (len >= STATUS_LEN) snprintf(kfp, sizeof(kfp), ",\"kfp\":\"%02X%02X%02X%02X\"", d[52], d[53], d[54], d[55]);
    char nbr[8 * 22 + 12] = "";
    if (len > STATUS_LEN) {
        uint8_t cnt = d[STATUS_LEN];
        if (cnt > 8 || len < STATUS_LEN + 1 + cnt * 5) cnt = 0;
        int w = snprintf(nbr, sizeof(nbr), ",\"nbr\":[");
        for (uint8_t i = 0; i < cnt; i++) {
            const uint8_t *e = d + STATUS_LEN + 1 + i * 5;
            w += snprintf(nbr + w, sizeof(nbr) - w, "%s[\"%02X%02X%02X\",%d,%u]", i ? "," : "",
                          e[0], e[1], e[2], (int)(int8_t)e[3], e[4]);
        }
        snprintf(nbr + w, sizeof(nbr) - w, "]");
    }
    String aliasJson;
    if (len > STATUS_LEN && d[STATUS_LEN] <= 8) {
        uint16_t at = STATUS_LEN + 1 + d[STATUS_LEN] * 5;
        if (at < len && d[at] <= ALIAS_MAX && at + 1 + d[at] <= len) {
            char tmp[ALIAS_MAX + 1];
            memcpy(tmp, d + at + 1, d[at]);
            tmp[d[at]] = '\0';
            aliasJson = ",\"alias\":\"" + jsonEsc(String(tmp)) + "\"";
        }
    }
    Serial.printf("RST {\"node\":\"%s\",\"role\":\"%s\",\"mode\":\"%s\",\"ch\":%u,"
                  "\"buzzer\":%d,\"led\":%d,\"key\":%d,\"locked\":%d,\"mqtt\":%d,\"heal\":%d,"
                  "\"peers\":%u,\"lrssi\":%d,\"filters\":%u,\"fcrc\":\"%08lX\",\"up\":%lu,"
                  "\"heap\":%lu,\"dev\":%u,\"dsent\":%lu,\"dacked\":%lu,\"dexp\":%lu,\"fw\":\"%s\"%s%s%s%s}\n",
                  id, d[1] ? "home" : "remote", d[2] ? "scan" : "config", d[3],
                  (f & 1) ? 1 : 0, (f & 2) ? 1 : 0, (f & 4) ? 1 : 0, (f & 8) ? 1 : 0,
                  (f & 16) ? 1 : 0, (f & 32) ? 1 : 0, d[5], (int)(int8_t)d[6],
                  get16(d + 8), (unsigned long)get32(d + 10), (unsigned long)get32(d + 14),
                  (unsigned long)get32(d + 18), get16(d + 22), (unsigned long)get32(d + 24),
                  (unsigned long)get32(d + 28), (unsigned long)get32(d + 32), fw, kfp, nbr,
                  aliasJson.c_str(), (f & 64) ? ",\"kweak\":1" : "");
}

/* Filter records (ouispy-detector filterRecordsValid, types 0-11): validated
 * before a home forwards them. The Recon's own Detector takes types 0-5 and
 * 8-11, and skips the Wi-Fi OUIs 6 and 7 (rb_det_filters_apply). */
static bool filterRecordsValid(const uint8_t *buf, uint16_t len, uint8_t &countOut)
{
    uint16_t off = 0;
    uint8_t count = 0;
    while (off < len) {
        if (off + 4 > len || count >= 255) return false;
        uint8_t type = buf[off], idLen = buf[off + 2], descLen = buf[off + 3];
        off += 4;
        if (type > RB_FT_LAST || idLen == 0 || idLen > 40 || descLen > 48 || off + idLen + descLen > len) return false;
        const char *id = (const char *)(buf + off);
        uint8_t needHex = 0;
        switch (type) {
            case RB_FT_OUI: case RB_FT_PROBE: case RB_FT_BEACON: needHex = 6; break;
            case RB_FT_MAC: needHex = 12; break;
            case RB_FT_CID: case RB_FT_SVC: needHex = 4; break;
            case RB_FT_UUID128: needHex = 32; break;
            default: break;
        }
        for (uint8_t i = 0; i < idLen; i++) {
            unsigned char c = (unsigned char)id[i];
            if (type == RB_FT_MFRDATA ? !(isxdigit(c) || c == ':' || c == '/')
                : needHex ? !isxdigit(c) : (c < 0x20 || c > 0x7E)) return false;
        }
        if (needHex && idLen != needHex) return false;
        for (uint8_t i = 0; i < descLen; i++)
            if ((unsigned char)buf[off + idLen + i] < 0x20) return false;
        off += idLen + descLen;
        count++;
    }
    countOut = count;
    return count > 0;
}

static void printFilterReport(const char *id, const uint8_t *buf, uint16_t len)
{
    if (!isSerialConnected()) return;
    uint8_t count = 0;
    bool ok = filterRecordsValid(buf, len, count) || len == 0;
    Serial.printf("RFL {\"node\":\"%s\",\"ok\":%d,\"filters\":[", id, ok ? 1 : 0);
    uint16_t off = 0;
    for (uint8_t i = 0; ok && i < count; i++) {
        uint8_t type = buf[off], idLen = buf[off + 2], descLen = buf[off + 3];
        bool full = (buf[off + 1] & 1) != 0;
        off += 4;
        char ident[41], tmp[49];
        memcpy(ident, buf + off, idLen); ident[idLen] = 0;
        memcpy(tmp, buf + off + idLen, descLen); tmp[descLen] = 0;
        off += idLen + descLen;
        Serial.printf("%s{\"t\":\"%s\",\"id\":\"%s\",\"d\":\"%s\",\"full\":%d}", i ? "," : "", ftCode(type),
                      jsonEsc(ident).c_str(), jsonEsc(tmp).c_str(), full ? 1 : 0);
    }
    Serial.println("]}");
}

void meshOnStatus(const uint8_t *nodeId, const uint8_t *data, uint8_t len)
{
    char hex[7];
    snprintf(hex, sizeof(hex), "%02X%02X%02X", nodeId[0], nodeId[1], nodeId[2]);
    printStatusLine(hex, data, len);
    dash_status(hex, data, len);
}

extern void md_on_sense(const uint8_t *body, uint8_t len) __attribute__((weak));   /* md_bridge.cpp */

/* A mesh sensor's readings (sense_core.h, MESH_T_SENSE): one SENSE line for the USB and the phone,
 * as a detection line goes, while the feed is on. A body whose text is not fit for a line is
 * passed over (the mesh still carries it on). One no newer than the last the store took (a relay's
 * copy overtaken, the LoRa bridge's seconds late) goes no further: not to the phone, nor out over
 * LoRa, so nobody is shown again anywhere after they went. One that came from LoRa still goes to
 * the mesh detect, which drops its own copy of it (bridge_core.h bc_in_seen). */
#ifdef BOARD_OUISPY_RECON
#include "cpz_bridge.inc"
#endif
void meshOnSense(const uint8_t *nodeId, const uint8_t *body, uint8_t len)
{
    (void)nodeId;   /* the body names it first */
    int took = sense_store_put(body, len, millis());   /* for the screen: the Recon's PRESENCE (sense_store.h), feed or not */
#ifdef CPZ_USB_BRIDGE
    if (took != SENSE_STORE_LATE) cpzDownlink(body,len);
#endif
    bool lora = len > 6 && (body[6] & BC_SENSE_LORA);
    if (md_on_sense && (took != SENSE_STORE_LATE || lora)) md_on_sense(body, len);   /* the mesh detect: to its Meshtastic link */
    if (took == SENSE_STORE_LATE || !isSerialConnected() || !rbmesh_feed_on()) return;
    char line[SENSE_LINE_MAX];
    if (sense_line(line, sizeof line, body, len) > 0) Serial.println(line);
}

/* A radar's people, fast (sense_core.h TRACK): for the screen, and a TRACK line for the apps, only when the
 * store takes it as the newest (its copies and late ones go no further). */
static uint32_t s_trackLines, s_trackSkipped;

void rbmesh_track_lines(uint32_t *lines, uint32_t *skipped)
{
    if (lines) *lines = s_trackLines;
    if (skipped) *skipped = s_trackSkipped;
}

void meshOnTrack(const uint8_t *nodeId, const uint8_t *body, uint8_t len)
{
    (void)nodeId;   /* the body names it first */
    if (!sense_store_track(body, len, millis())) return;
    if (!isSerialConnected() || !rbmesh_feed_on()) return;
    char line[SENSE_TRACK_LINE_MAX];
    int n = sense_track_line(line, sizeof line, body, len);
    if (n <= 0) return;
    /* whole or not at all while the phone's link is backed up (its queue would cut the tail off): the
     * next comes within a tenth of a second, and the link stays free for the rest */
    if (rb_pace_up(RBM_SRC_BLE) && !rb_pace_room(RBM_SRC_BLE, (size_t)n + 2)) {
        s_trackSkipped++;
        return;
    }
    Serial.println(line);
    s_trackLines++;
}

void meshOnPos(const uint8_t *nodeId, double lat, double lon, float acc, uint8_t sats)
{
    char hex[7];
    snprintf(hex, sizeof(hex), "%02X%02X%02X", nodeId[0], nodeId[1], nodeId[2]);
    dash_pos(hex, lat, lon, acc, sats);
}

void meshOnAck(const uint8_t *nodeId, uint8_t cmd, uint16_t cmdId, uint8_t status, uint8_t count)
{
    if (!isSerialConnected()) return;
    Serial.printf("ACK {\"node\":\"%02X%02X%02X\",\"cmd\":%u,\"id\":%u,\"st\":%u,\"n\":%u}\n",
                  nodeId[0], nodeId[1], nodeId[2], cmd, cmdId, status, count);
}

/* ------------------------------------------------------ remote commands */
static uint32_t s_statusDueAt;
static uint8_t s_statusCopies;
static uint32_t s_filtersReportDueAt;
static uint32_t s_identifyUntil, s_identifyNextAt, s_identifyLedOff;
static uint8_t s_identifyFlags;
static uint8_t s_locateMode, s_locateStep;
static uint32_t s_locateNextAt, s_locateUntil;

static void flushAndRestart(const char *why)
{
    for (int i = 0; i < 30 && s_state == RBM_UP && meshTxPending() > 0; i++) { meshFlushTxNow(); delay(100); }
    if (isSerialConnected()) { Serial.printf("[MESH] %s, restarting\n", why); Serial.flush(); }
    if (s_state == RBM_UP) mesh_deinit();
    delay(200);
    ESP.restart();
}

static void locateStart(uint8_t mode)
{
    s_locateMode = mode > 2 ? 2 : mode;
    s_locateStep = 0;
    s_locateNextAt = 0;
    s_locateUntil = millis() + 30UL * 60 * 1000;
    if (!s_locateMode) ledSet(false);
}

/* Erase settings, keys, logs and the firmware (ouispy-detector wipeNode):
 * a lost node can't be read or rejoin until reflashed over USB. */
static void wipeNode(const char *why)
{
    if (isSerialConnected()) { Serial.printf("WIPE {\"why\":\"%s\"}\n", why); Serial.flush(); }
    nvs_flash_deinit();
    nvs_flash_erase();
    const esp_partition_t *fs = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_SPIFFS, nullptr);
    if (fs) esp_partition_erase_range(fs, 0, fs->size);
    const esp_partition_t *od = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_OTA, nullptr);
    if (od) esp_partition_erase_range(od, 0, od->size);
    const esp_partition_t *other = esp_ota_get_next_update_partition(nullptr);
    if (other) esp_partition_erase_range(other, 0, 0x10000);
    const esp_partition_t *run = esp_ota_get_running_partition();
    if (run) esp_partition_erase_range(run, 0, 0x10000);
    esp_restart();
}

/* The running Detector's list (mode_detector.cpp); images without the
 * Detector link these: "not running". */
int rb_det_filters_apply(uint8_t, const uint8_t *, uint16_t, uint8_t &skipped) __attribute__((weak));
int rb_det_filters_apply(uint8_t, const uint8_t *, uint16_t, uint8_t &skipped) { skipped = 0; return -1; }
int rb_det_preset(const char *) __attribute__((weak));
int rb_det_preset(const char *) { return -1; }
int rb_det_filters_records(uint8_t *, uint16_t, bool) __attribute__((weak));
int rb_det_filters_records(uint8_t *, uint16_t, bool) { return -1; }

static const char *const PRESET_NAMES[] = {   /* MESH_CMD_PRESET's index (ouispy-detector PRESETS) */
    "axon", "meta", "ipro", "verkada", "trackers", "flipper", "police", "drones", "wearables", "vehicles",
};

// Use exactly the records the app reads. Never report a prefix checksum
// as verification of the entire list if it exceeds the report buffer.
static uint32_t activeFilterCrc(uint16_t count)
{
    if (!count) return 0;
    uint8_t *buf = (uint8_t *)malloc(4096);
    if (!buf) return 0;
    const int n = rb_det_filters_records(buf, 4096, true);
    uint8_t records = 0;
    const uint32_t crc = n > 0 && filterRecordsValid(buf, n, records) && records == count
        ? crc32_le(0, buf, n) : 0;
    free(buf);
    return crc;
}

/* The Detector's list as RFL (the `filters` reply). */
static void printOwnFilters(const char *selfHex)
{
    uint8_t *buf = (uint8_t *)malloc(4096);
    int n = buf ? rb_det_filters_records(buf, 4096, true) : -1;
    printFilterReport(selfHex, buf, n > 0 ? (uint16_t)n : 0);
    free(buf);
}

void meshApplyCommand(uint8_t cmd, uint16_t cmdId, const uint8_t *payload, uint16_t len)
{
    switch (cmd) {
    case MESH_CMD_AUDIO: {
        if (len < 2) { meshSendAck(cmd, cmdId, 1, 0); return; }
        bool saved = rbmesh_set_buzzer(payload[0] != 0);
        bool ledSaved = rbmesh_set_led(payload[1] != 0);   /* every light (rb_led.h) */
        if (isSerialConnected())
            Serial.printf("[MESH] audio set by home (buzzer %s, LED %s)%s%s\n", rb_buzz_on() ? "on" : "MUTED",
                          rb_led_on() ? "on" : "off", saved ? "" : "; the buzzer switch could not be saved (NVS full?): it holds until a restart",
                          ledSaved ? "" : "; the LED switch could not be saved (NVS full?): it holds until a restart");
        meshSendAck(cmd, cmdId, 0, 0);
        break;
    }
    case MESH_CMD_FILTERS:
    case MESH_CMD_FILTER_ADD:
    case MESH_CMD_FILTER_DEL: {
        /* applied to the running Detector's list; refused in other modes */
        uint8_t count = 0, skipped = 0;
        uint8_t op = cmd == MESH_CMD_FILTERS ? RB_FOP_SET : cmd == MESH_CMD_FILTER_ADD ? RB_FOP_ADD : RB_FOP_DEL;
        int n = filterRecordsValid(payload, len, count) ? rb_det_filters_apply(op, payload, len, skipped) : -2;
        meshSendAck(cmd, cmdId, n < 0 ? 1 : 0, n < 0 ? 0 : (uint8_t)min(n, 255));
        if (isSerialConnected()) {
            if (n == -1) Serial.println("[MESH] filter command refused: the Detector is not the running mode");
            else if (n == -4) Serial.println("[MESH] filter command refused: the Detector's scan would not stop for it (send it again)");
            else if (n < 0) Serial.println("[MESH] filter command refused: list invalid");
            else Serial.printf("[MESH] filters %s by home: %d (%u skipped)\n", op == RB_FOP_SET ? "set" : op == RB_FOP_ADD ? "added" : "removed", n, skipped);
        }
        break;
    }
    case MESH_CMD_PRESET: {
        int n = len >= 1 && payload[0] < sizeof(PRESET_NAMES) / sizeof(PRESET_NAMES[0]) ? rb_det_preset(PRESET_NAMES[payload[0]]) : -2;
        meshSendAck(cmd, cmdId, n < 0 ? 1 : 0, n < 0 ? 0 : (uint8_t)min(n, 255));
        if (isSerialConnected()) {
            if (n >= 0) Serial.printf("[MESH] preset %s installed by home (%d new)\n", PRESET_NAMES[payload[0]], n);
            else if (n == -4) Serial.println("[MESH] preset command refused: the Detector's scan would not stop for it (send it again)");
            else Serial.println("[MESH] preset command refused (Detector not running, or nothing it can match)");
        }
        break;
    }
    case MESH_CMD_WARDRIVE:   /* rb_wardrive.cpp: on/off (Recon), raw, channel plan */
        if (wdApplyMesh(payload, len)) {
            meshSendAck(cmd, cmdId, 0, 0);
            if (isSerialConnected()) Serial.printf("[MESH] wardrive %s by the mesh\n", wdOn() ? "on" : "off");
            emitTelemetry();
        } else {
            meshSendAck(cmd, cmdId, 1, 0);
        }
        break;
    case MESH_CMD_WIPE:
        if (len != 4 || memcmp(payload, "WIPE", 4)) { meshSendAck(cmd, cmdId, 1, 0); return; }
        meshSendAck(cmd, cmdId, 0, 0);
        for (int i = 0; i < 30 && meshTxPending() > 0; i++) { meshFlushTxNow(); delay(100); }
        wipeNode("commanded over the mesh");
        break;
    case MESH_CMD_DENY:
        if (len % 3) { meshSendAck(cmd, cmdId, 1, 0); return; }
        meshSetDeny(payload, (uint8_t)min<uint16_t>(len / 3, 255));
        meshSendAck(cmd, cmdId, 0, (uint8_t)(len / 3));
        break;
    case MESH_CMD_REBOOT:
        meshSendAck(cmd, cmdId, 0, 0);
        flushAndRestart("reboot commanded by home");
        break;
    case MESH_CMD_SETCHAN:
        if (len < 1 || payload[0] < 1 || payload[0] > 11) { meshSendAck(cmd, cmdId, 1, 0); return; }
        meshCfg.channel = payload[0];
        mesh_saveConfig();
        meshSendAck(cmd, cmdId, 0, meshCfg.channel);
        flushAndRestart("re-channeled by home");
        break;
    case MESH_CMD_TARGET: {
        if (len < 4) { meshSendAck(cmd, cmdId, 1, 0); return; }
        uint8_t me[3];
        selfIdBytes(me);
        bool all = !payload[0] && !payload[1] && !payload[2];
        if (!all && memcmp(payload, me, 3) != 0) return;
        uint8_t inner = payload[3];
        if (inner == MESH_CMD_TARGET || inner == MESH_CMD_SETCHAN || inner == MESH_CMD_FILTERS_REPORT) {
            meshSendAck(inner, cmdId, 1, 0);
            return;
        }
        meshApplyCommand(inner, cmdId, payload + 4, len - 4);
        break;
    }
    case MESH_CMD_STATUS:
        s_statusDueAt = millis() + random(150, 2500);
        if (!s_statusDueAt) s_statusDueAt = 1;
        s_statusCopies = 3;
        meshHoldRadio(5500);
        break;
    case MESH_CMD_IDENTIFY: {
        uint8_t secs = len >= 1 ? payload[0] : 10;
        secs = constrain(secs, 1, 120);
        s_identifyFlags = len >= 2 ? payload[1] : 3;
        s_identifyUntil = millis() + secs * 1000UL;
        s_identifyNextAt = 0;
        shell_toast("IDENTIFY (HOME ASKED)", C_YELLOW, secs * 1000UL);
        meshSendAck(cmd, cmdId, 0, secs);
        break;
    }
    case MESH_CMD_LOCATE: {
        uint8_t mode = len >= 1 ? payload[0] : 1;
        locateStart(mode);
        meshSendAck(cmd, cmdId, 0, mode);
        break;
    }
    case MESH_CMD_ALIAS: {
        String a;
        for (uint16_t i = 0; i < len && i < ALIAS_MAX; i++) a += (char)payload[i];
        if (!rbmesh_set_alias(a)) { meshSendAck(cmd, cmdId, 1, 0); return; }
        meshSendAck(cmd, cmdId, 0, 0);
        break;
    }
    case MESH_CMD_BLUECTL: {   /* a mode verb line (mode_ctl.cpp): fox target, det preset, pcap record ... */
        extern int modectl_remote(const char *line) __attribute__((weak));
        char line[128];
        uint16_t n = len < sizeof(line) - 1 ? len : sizeof(line) - 1;
        bool ok = n > 0;
        for (uint16_t i = 0; i < n; i++) {
            line[i] = (char)payload[i];
            if (payload[i] < 0x20 || payload[i] > 0x7e) ok = false;
        }
        line[n] = 0;
        int r = ok && modectl_remote ? modectl_remote(line) : 2;
        meshSendAck(cmd, cmdId, r == 0 ? 0 : 1, (uint8_t)r);
        break;
    }
    case MESH_CMD_GETFILTERS:
        meshHoldRadio(4000);
        s_filtersReportDueAt = millis() + random(200, 3000);
        if (!s_filtersReportDueAt) s_filtersReportDueAt = 1;
        break;
    case MESH_CMD_OTA_OFFER: {
        bool ok = meshOtaOffer(payload, len);
        meshSendAck(cmd, cmdId, ok ? 0 : 1, 0);
        break;
    }
    case MESH_CMD_FILTERS_REPORT: {
        if (len < 3) return;
        char hex[7];
        snprintf(hex, sizeof(hex), "%02X%02X%02X", payload[0], payload[1], payload[2]);
        printFilterReport(hex, payload + 3, len - 3);
        break;
    }
    default:
        meshSendAck(cmd, cmdId, 1, 0);
        break;
    }
}

/* The buzzer switched (rbmesh_set_buzzer): its status line out now to whoever listens (USB, the app over
 * Bluetooth), the mesh up or not, and a STATUS to the mesh as it next can (mgmtTick). */
static void audioSayTick(void)
{
    if (!s_audioSay) return;
    s_audioSay = false;
    if (isSerialConnected()) {
        uint8_t d[STATUS_MAX];
        char id[7];
        meshSelfIdHex(id);
        printStatusLine(id, d, buildStatus(d));
    }
    if (!s_statusDueAt) { s_statusDueAt = millis() | 1; s_statusCopies = 0; }
}

static void mgmtTick(void)
{
    uint32_t now = millis();
    static uint32_t topoAt = 15000;
    if (!meshOtaBusy() && (int32_t)(now - topoAt) >= 0) {
        topoAt = now + 20000 + random(0, 5000);
        if (meshCfg.home && isSerialConnected()) {
            uint8_t d[STATUS_MAX];
            char id[7];
            meshSelfIdHex(id);
            printStatusLine(id, d, buildStatus(d));
        }
        if (!s_statusDueAt) { s_statusDueAt = now; s_statusCopies = 0; }
    }
    if (s_statusDueAt && (int32_t)(now - s_statusDueAt) >= 0) {
        uint8_t d[STATUS_MAX];
        meshSendStatus(d, buildStatus(d));
        s_statusDueAt = s_statusCopies > 1 ? now + 600 + random(0, 400) : 0;
        if (s_statusCopies) s_statusCopies--;
    }
    if (s_filtersReportDueAt && (int32_t)(now - s_filtersReportDueAt) >= 0) {
        /* the running Detector's list, or an empty one (other modes have none);
         * without descriptions when it would not fit one transfer */
        const uint16_t room = 4000 - 3 - 64;   /* one mesh transfer, signed */
        uint8_t *buf = (uint8_t *)malloc(4000);
        int n = -1;
        if (buf) {
            selfIdBytes(buf);
            n = rb_det_filters_records(buf + 3, room, true);
            if (n >= room - 60) n = rb_det_filters_records(buf + 3, room, false);
        }
        static uint8_t tries;
        bool sent = buf && meshQueueCommand(MESH_CMD_FILTERS_REPORT, meshNewCmdId(), buf, 3 + (n > 0 ? n : 0));
        free(buf);
        if (sent || ++tries >= 30) {
            s_filtersReportDueAt = 0;
            tries = 0;
        } else {
            s_filtersReportDueAt = now + 1000;
        }
    }
}

/* Identify / locate: buzzer + LED. The beeps go through the BUZZER switch as every sound does (rb_buzz.h):
   a muted board only flashes. */
static void alertTick(void)
{
    uint32_t now = millis();
    if (s_locateMode && (int32_t)(now - s_locateNextAt) >= 0) {
        if (s_locateMode == 2 && (int32_t)(now - s_locateUntil) >= 0) {
            locateStart(0);
        } else if (s_locateStep < 6) {
            bool on = !(s_locateStep & 1);
            if (on) shell_beep(RB_NOTICE(RB_PIEZO_HZ, 2000), 110);
            ledSet(on);
            s_locateNextAt = now + (on ? 110 : 120);
            s_locateStep++;
        } else {
            s_locateStep = 0;
            if (s_locateMode == 1) s_locateMode = 0;
            else s_locateNextAt = now + 1100;
        }
    }
    if (s_identifyUntil) {
        if ((int32_t)(now - s_identifyUntil) >= 0) {
            s_identifyUntil = 0;
            ledSet(false);
        } else if ((int32_t)(now - s_identifyNextAt) >= 0) {
            s_identifyNextAt = now + 900;
            s_identifyLedOff = now + 120;
            if (s_identifyFlags & 1) shell_beep(RB_NOTICE(RB_PIEZO_HZ, 2000), 90);
            ledSet(s_identifyFlags & 2);
        } else if (s_identifyLedOff && (int32_t)(now - s_identifyLedOff) >= 0) {
            s_identifyLedOff = 0;
            ledSet(false);
        }
    }
}

/* --------------------------------------------------------------- console */
/* The dashboard / web flasher talk to the node over USB with one-line
 * commands (ouispy-detector serialConsoleTick + remoteConsoleCommand);
 * every reply is one OK/ERR/CMD/RST/RFL line. Lines that aren't ours go to
 * the running mode (rb_serial), which has its own commands (CMD:..., JSON). */
static uint8_t reoffer[4 + 48];
static uint16_t reofferLen;
static uint32_t reofferAt;
static uint8_t *mfBuf;
static uint16_t mfLen;
static uint8_t mfTarget[3];
static bool mfAll, mfSelf;
static uint8_t mfOp;                     /* 0 replace, 1 add, 2 remove */
static uint16_t s_consoleCmdId;
static uint32_t s_consoleCmdAt;
static const char *s_consoleCmdName;

static bool parseTarget(String t, uint8_t out[3], bool &all)
{
    t.trim();
    t.toUpperCase();
    if (t == "ALL" || t == "*") { memset(out, 0, 3); all = true; return true; }
    if (t.length() != 6) return false;
    for (int i = 0; i < 6; i++) if (!isxdigit((unsigned char)t[i])) return false;
    for (int i = 0; i < 3; i++) out[i] = (uint8_t)strtol(t.substring(i * 2, i * 2 + 2).c_str(), nullptr, 16);
    all = false;
    return true;
}

static bool sendMgmt(const char *op, const uint8_t t[3], bool all, uint8_t cmd, const uint8_t *p, uint16_t len)
{
    if (s_state != RBM_UP) { if (isSerialConnected()) Serial.printf("ERR %s: mesh disabled on this node\n", op); return false; }
    uint16_t id = meshNewCmdId();
    bool ok;
    if (all) {
        ok = meshQueueCommand(cmd, id, p, len);
    } else {
        uint8_t *buf = (uint8_t *)malloc(len + 4);
        if (!buf) { Serial.printf("ERR %s: out of memory\n", op); return false; }
        memcpy(buf, t, 3);
        buf[3] = cmd;
        if (len) memcpy(buf + 4, p, len);
        ok = meshQueueCommand(MESH_CMD_TARGET, id, buf, len + 4);
        free(buf);
    }
    if (!ok) { if (isSerialConnected()) Serial.printf("ERR %s: mesh busy (transfer in progress) or down\n", op); return false; }
    s_lastCmd = id;
    char hex[7] = "all";
    if (!all) snprintf(hex, sizeof(hex), "%02X%02X%02X", t[0], t[1], t[2]);
    if (isSerialConnected()) Serial.printf("CMD {\"op\":\"%s\",\"id\":%u,\"target\":\"%s\",\"cmd\":%u}\n", op, id, hex, cmd);
    return true;
}

static void reofferTick(void)
{
    if (!reofferLen) return;
    if (!otaOffering()) { reofferLen = 0; return; }
    if (millis() - reofferAt < 4000) return;
    reofferAt = millis();
    meshQueueCommand(MESH_CMD_TARGET, meshNewCmdId(), reoffer, reofferLen);
}

static void saveBlueMode(const String &id)
{
    Preferences p;
    p.begin("recon-blue", false);
    p.putString("mode", id);
    p.end();
}

#ifdef BOARD_OUISPY_RECON
#include "cpz.h"
// A tethered Cardputer is a sensor on this node, not a second mesh identity.
static void cardputerUsb(const String &verb, const String &rest)
{
    static uint32_t last;
    static uint16_t seq;
    if (verb == "cpzver") { Serial.println("OK cpzver 1"); return; }
    bool up = s_state == RBM_UP && meshCfg.enabled && meshKeySet()
              && !strcmp(meshTxRateName(), "lr250k");
    bool home = up && (meshCfg.home || (meshHomeHeard() && meshLinkFresh()));
    if (verb == "cpzstatus") {
        Serial.printf("OK cpzstatus rate=%s ch=%u encrypted=%d home=%d\n",
                      up ? meshTxRateName() : "off", meshCfg.channel, meshKeySet(), home);
        return;
    }
    if (!home || meshOtaBusy()) { Serial.println("ERR cpz offline"); return; }
#if defined(MESH_ESPNOW_LR_RATE) && !defined(BOARD_OUISPY_XIAO)
    if (verb == "cpzcheck") {
        extern bool meshCpzCheck(const uint8_t *);
        uint8_t request[14];
        if (rest.length() != 28) { Serial.println("ERR cpz length"); return; }
        for (unsigned i=0; i<sizeof(request); ++i) {
            if (!isxdigit(rest[2*i]) || !isxdigit(rest[2*i+1])) {
                Serial.println("ERR cpz hex"); return;
            }
            request[i] = strtoul(rest.substring(2*i,2*i+2).c_str(), nullptr, 16);
        }
        Serial.println(meshCpzCheck(request) ? "OK cpzcheck queued" : "ERR cpz busy");
        return;
    }
#endif
    char text[SENSE_TEXT_MAX+1];
    if (!cpzFormat(rest.c_str(), text, sizeof text)) { Serial.println("ERR cpz format"); return; }
    uint32_t now = millis();
    if (last && now-last < 5000) { Serial.println("ERR cpz busy"); return; }
    uint8_t id[3], body[SENSE_HDR + SENSE_TEXT_MAX];
    meshSelfId(id);
    size_t len = sense_pack(body, sizeof body, id, seq+1, 0, text, strlen(text));
    if (!len || !meshSendSense(body, (uint8_t)len)) { Serial.println("ERR cpz busy"); return; }
    last = now ? now : 1;
    ++seq;
    meshOnSense(id, body, (uint8_t)len);
    Serial.println("OK cpz queued");
}
#endif

#if OUISPY_EXP_FAST_USB_FLASH
static bool handleFwDataLine(const char *s, bool b64)
{
    while (*s == ' ' || *s == '\t') s++;
    s += b64 ? 8 : 6;
    if (*s != ' ' && *s != '\t') {
        Serial.println(b64 ? "ERR fwdata: bad b64" : "ERR fwdata: bad hex");
        Serial.flush();
        return true;
    }
    while (*s == ' ' || *s == '\t') s++;
    char *endp = nullptr;
    uint32_t off = (uint32_t)strtoul(s, &endp, 10);
    if (endp == s || (*endp != ' ' && *endp != '\t')) {
        Serial.println(b64 ? "ERR fwdata: bad b64" : "ERR fwdata: bad hex");
        Serial.flush();
        return true;
    }
    const char *data = endp;
    while (*data == ' ' || *data == '\t') data++;
    size_t dlen = strlen(data);
    while (dlen > 0 && (data[dlen - 1] == ' ' || data[dlen - 1] == '\t' || data[dlen - 1] == '\r' || data[dlen - 1] == '\n')) {
        dlen--;
    }
    static uint8_t *buf = nullptr;
    if (!buf) {
        buf = (uint8_t *)heap_caps_malloc(OTA_STAGE_B64_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!buf) buf = (uint8_t *)malloc(OTA_STAGE_B64_MAX);
        if (!buf) {
            Serial.println("ERR fwdata: out of memory");
            Serial.flush();
            return true;
        }
    }
    int dec = dlen == 0 ? -1 : (b64 ? fw_b64_decode(data, dlen, buf, OTA_STAGE_B64_MAX) : fw_hex_decode(data, dlen, buf, 1024));
    if (dec <= 0) {
        Serial.println(b64 ? "ERR fwdata: bad b64" : "ERR fwdata: bad hex");
        Serial.flush();
        return true;
    }
    String err;
    if (!otaStageData(off, buf, (uint16_t)dec, err)) {
        Serial.printf("ERR fwdata: %s\n", err.c_str());
        Serial.flush();
        return true;
    }
    Serial.printf("OK fwdata %u\n", off + (uint32_t)dec);
    Serial.flush();
    return true;
}
#endif

static bool consoleCommand(const String &line)
{
    otaConsoleHeard();                    /* a fresh update proves itself (mesh_ota.cpp) */
#if OUISPY_EXP_FAST_USB_FLASH
    const char *cs = line.c_str();
    while (*cs == ' ' || *cs == '\t') cs++;
    if (strncmp(cs, "fwdata64 ", 9) == 0) return handleFwDataLine(cs, true);
    if (strncmp(cs, "fwdata ", 7) == 0) return handleFwDataLine(cs, false);
#endif
    int sp = line.indexOf(' ');
    String verb = sp < 0 ? line : line.substring(0, sp);
    String rest = sp < 0 ? String("") : line.substring(sp + 1);
    rest.trim();
#ifdef BOARD_OUISPY_RECON
#ifdef CPZ_USB_BRIDGE
    if (verb=="cpzbridge" || verb=="cpzlink" || verb=="cpzdata" || verb=="cpzplot") {
        if (rbmesh_console_src()==RBM_SRC_USB) cpzUsbCommand(verb,rest);
        else Serial.println("ERR cpz USB only");
        return true;
    }
#endif
    if (verb == "cpz" || verb == "cpzcheck" || verb == "cpzver" || verb == "cpzstatus") {
#ifdef CPZ_USB_BRIDGE
        if (verb=="cpz" || verb=="cpzcheck") {
            Serial.println("ERR use cpzbridge v2"); return true;
        }
#endif
        if (rbmesh_console_src() == RBM_SRC_USB) cardputerUsb(verb, rest);
        else Serial.println("ERR cpz USB only");
        return true;
    }
#endif
    String arg[4];
    {
        String r = rest;
        for (int i = 0; i < 4; i++) {
            r.trim();
            int s2 = r.indexOf(' ');
            arg[i] = s2 < 0 ? r : r.substring(0, s2);
            r = s2 < 0 ? String("") : r.substring(s2 + 1);
        }
    }
    uint8_t t[3];
    bool all = false;
    char selfHex[7];
    meshSelfIdHex(selfHex);

    /* ---- provisioning (web flasher), any time ---- */
    if (verb == "mesh") {
        if (arg[2].length() == 0) { Serial.println("ERR usage: mesh <0|1> <home|remote> <ch>"); return true; }
        int ch = arg[2].toInt();
        rbmesh_set_config(arg[0].toInt() != 0, arg[1].equalsIgnoreCase("home"), (ch >= 1 && ch <= 11) ? ch : meshCfg.channel);
        Serial.printf("OK mesh %s %s ch%d (applies on restart: provisiondone, burnin or reboot%s)\n",
                      meshCfg.enabled ? "on" : "off", meshCfg.home ? "home" : "remote", meshCfg.channel,
                      meshCfg.enabled && !meshKeySet() ? "; it starts once a fleet key is set: meshkey <key>" : "");
        return true;
    }
    if (verb == "wifimac") {   /* this start's Wi-Fi address: a new random one every start (mesh.cpp) */
        uint8_t m[6];
        bool r = meshMacNow(m);
        Serial.printf("OK wifimac %02X:%02X:%02X:%02X:%02X:%02X %s\n", m[0], m[1], m[2], m[3], m[4], m[5], r ? "random" : "factory");
        return true;
    }
    if (verb == "meshkey") {
        if (rest == "-") { rbmesh_set_key(""); Serial.println("OK fleet key cleared: the mesh is off until a key is set (it never runs in the clear)"); return true; }
        if (!rbmesh_set_key(rest.c_str())) { Serial.println("ERR key must be 8-63 characters, no spaces (or - to clear)"); return true; }
        Serial.println("OK fleet key set — set the same key on every node");
        return true;
    }
    if (verb == "provisiondone" || verb == "burnin") {
#ifdef BOARD_OUISPY_XIAO
        Serial.printf("OK %s (saved; this node has no lock) — rebooting\n", verb.c_str());
#else
        Serial.printf("OK %s (saved; a Recon Blue node has no lock) — rebooting\n", verb.c_str());
#endif
        Serial.flush();
        flushAndRestart(verb.c_str());
        return true;
    }
    if (verb == "blue") {                 /* blue <mode id|->: the Unified Blue mode to run */
        if (!rest.length()) { Serial.println("ERR usage: blue <mode id> (- for none; `mode` shows the running one)"); return true; }
        {   /* the Recon switches live (app_blue.cpp): no restart */
            extern bool blue_switch_live(const char *id) __attribute__((weak));
            if (blue_switch_live) {
                if (!blue_switch_live(rest.c_str())) { Serial.printf("ERR blue: no mode %s\n", rest.c_str()); return true; }
                Serial.printf("OK blue %s (live)\n", rest == "-" ? "-" : rest.c_str());
                return true;
            }
        }
        saveBlueMode(rest == "-" ? String("") : rest);
        Serial.printf("OK blue %s — rebooting\n", rest.c_str());
        Serial.flush();
        flushAndRestart("blue mode changed");
        return true;
    }

    /* ---- the phone app's verbs ---- */
    if (verb == "mode") {                 /* read only: the running mode and the mesh state */
        Serial.printf("OK mode %s %s\n", s_mode.length() ? s_mode.c_str() : "none", rbmesh_state_text());
        return true;
    }
    if (verb == "touchlog") {             /* touchlog 0|1: every touch report and event on USB */
        extern void shell_touch_log(bool on) __attribute__((weak));
        if (!shell_touch_log) { Serial.println("ERR touchlog: no touch screen"); return true; }
        shell_touch_log(rest != "0");
        Serial.printf("OK touchlog %s\n", rest != "0" ? "on" : "off");
        return true;
    }
    {   /* alias, faa: the Recon screen's own verbs (recon_shell app_live.cpp, rid_faa.cpp) */
        extern bool recon_console(const String &verb, const String &rest) __attribute__((weak));
        if (recon_console && recon_console(verb, rest)) return true;
    }
    {   /* cap on|off|status|rate: the all-radio capture (recon_shell rb_capture.cpp) */
        extern bool rb_cap_console(const String &verb, const String &rest) __attribute__((weak));
        if (rb_cap_console && rb_cap_console(verb, rest)) return true;
    }
    if (verb == "phonestat") {            /* the phone app's own health line: USB only, never echoed */
        String o = "PHONESTAT " + rest + "\n";
        rb_out_usb_packet((const uint8_t *)o.c_str(), o.length());
        return true;
    }
    if (verb == "feed") {                 /* feed [always|mesh]: when the USB/BLE feed prints */
        if (rest == "always" || rest == "mesh") rbmesh_set_feed_always(rest == "always");
        else if (rest.length()) { Serial.println("ERR usage: feed always|mesh"); return true; }
        Serial.printf("OK feed %s (%s)\n", s_feedAlways ? "always" : "mesh", rbmesh_feed_on() ? "printing" : "quiet until the mesh is on");
        return true;
    }
    if (verb == "blename") {              /* blename [show|on|off]: the name in the adverts (rb_ble.h) */
        if (rest == "show") rb_ble_name_window();
        else if (rest == "on" || rest == "off") rb_ble_set_name_always(rest == "on");
        else if (rest.length()) { Serial.println("ERR usage: blename [show|on|off]"); return true; }
        uint32_t left = rb_ble_name_window_left();
        if (rb_ble_name_always()) Serial.printf("OK blename always \"%s\"\n", rb_ble_name());
        else if (left) Serial.printf("OK blename shown %lus \"%s\"\n", (unsigned long)((left + 999) / 1000), rb_ble_name());
        else Serial.printf("OK blename hidden \"%s\"\n", rb_ble_name());
        return true;
    }
    if (verb == "blepin") {               /* blepin [<6 digits>|-]: the PIN a phone types to pair (ble_pin_core.h) */
        if (rest.length()) {
            uint32_t v = rest == "-" ? 0 : ble_pin_parse(rest.c_str());
            if (!v && rest != "-") { Serial.println("ERR blepin: 6 digits, not starting with 0 (- for none of your own)"); return true; }
            if (!rb_ble_set_own_pin(v)) { Serial.println("ERR blepin: not saved"); return true; }
        }
        /* OK blepin <pin> own [held], or the board's: <pin> default (an OUI SPY), screen (a Recon's: a new
         * one each time, on its screen). Held: too many wrong tries, not asked for now. */
        uint32_t own = rb_ble_own_pin();
        if (own) Serial.printf("OK blepin %06lu own%s\n", (unsigned long)own, rb_ble_own_pin_held() ? " held" : "");
#ifdef BOARD_OUISPY_XIAO
        else Serial.println("OK blepin 123456 default");
#else
        else Serial.println("OK blepin screen");
#endif
        return true;
    }
    if (verb == "ble") {                  /* ble [0|1|drop|reset|forget]: the Bluetooth console */
        if (rest == "0" || rest == "1") {
            rb_ble_set_enabled(rest == "1");
            Serial.printf("OK ble %s (applies on restart)\n", rest == "1" ? "on" : "off");
        } else if (rest == "drop") {
            rb_ble_drop();
            Serial.println("OK ble links dropped (paired phones reconnect on their own)");
        } else if (rest == "reset") {
            rb_ble_reset("asked on the console");
            Serial.println("OK ble controller reset (links drop, paired phones reconnect on their own)");
        } else if (rest == "forget") {
            rb_ble_forget();
            Serial.println("OK ble bonds deleted (phones pair again with the PIN: blepin)");
        } else if (rest.length()) {
            Serial.println("ERR usage: ble 0|1|drop|reset|forget");
        } else {
            /* ... "connected" <phones> <links> [console peer] [second peer] */
            char p0[18], p1[18];   /* rb_ble_peer returns one static buffer */
            strlcpy(p0, rb_ble_peer(0), sizeof(p0));
            strlcpy(p1, rb_ble_peer(1), sizeof(p1));
            Serial.printf("OK ble %s %s \"%s\" phones %d links %d%s%s%s%s\n", rb_ble_enabled() ? "on" : "off",
                          rb_ble_state(), rb_ble_name(), rb_ble_phones(), rb_ble_links(),
                          *p0 ? " console " : "", p0, *p1 ? " second " : "", p1);
            Serial.println(rb_ble_diag());
        }
        return true;
    }
    if (verb == "fpv") return shell_fpv_command(rest.c_str());
    if (wdConsole(verb, rest)) return true;      /* wd [on|off|raw on|off|ch ...]: rb_wardrive.cpp */
    if (detlogConsole(verb, rest)) return true;  /* det since, det log: rb_detlog.cpp (the Detector's det verbs follow) */
    if (coscan_console && coscan_console(verb, rest)) return true;   /* bat [auto|fitted|none]: c5_coscan.cpp */
    if (gpsConsole(verb, rest)) return true;     /* gps [src ...|phone <lat> <lon> <acc> [<t>]]: rb_gps.cpp */
    if (map_console(verb, rest)) return true;   /* wifi, maphost, maphome, map, mapsd */
    {   /* the modes' controls with no AP: webui, fox, det, pcap, sniff, capfiles, capget (mode_ctl.cpp) */
        extern bool modectl_console(const String &verb, const String &rest) __attribute__((weak));
        if (modectl_console && modectl_console(verb, rest)) return true;
    }

    /* ---- this node ---- */
    if (verb == "status") {
        uint8_t d[STATUS_MAX];
        printStatusLine(selfHex, d, buildStatus(d));
        return true;
    }
    if (verb == "tlm") { emitTelemetry(true); return true; }
    if (verb == "diag") { emitDiag(); return true; }
    if (verb == "filters") { printOwnFilters(selfHex); return true; }
    if (verb == "audio") {
        if (!arg[0].length() || !arg[1].length()) { Serial.println("ERR usage: audio <0|1> <0|1>"); return true; }
        bool saved = rbmesh_set_buzzer(arg[0].toInt() != 0);
        bool ledSaved = rbmesh_set_led(arg[1].toInt() != 0);   /* every light (rb_led.h) */
        if (!saved) Serial.println("[MESH] WARNING: the buzzer switch could not be saved (NVS full?): it holds until a restart");
        if (!ledSaved) Serial.println("[MESH] WARNING: the LED switch could not be saved (NVS full?): it holds until a restart");
        Serial.printf("OK audio buzzer=%d led=%d\n", rb_buzz_on() ? 1 : 0, rb_led_on() ? 1 : 0);
        return true;
    }
    if (verb == "buzzvol") {
        if (arg[0].length()) {
            int v = constrain(arg[0].toInt(), 0, 100);
            if (!rb_buzz_set_vol((uint8_t)v)) Serial.println("[MESH] WARNING: buzzer volume could not be saved (NVS full?)");
            if (arg[1] == "pip" && rb_buzz_on() && v > 0) shell_beep(1700, 55);
            if (!rb_out_capturing()) emitTelemetry();
        }
        Serial.printf("OK buzzvol %u\n", (unsigned)rb_buzz_vol());
        return true;
    }
#if OUISPY_EXP_CUSTOM_ALERT_TONES
    if (verb == "buzzcfg") {
        String out = "BUZZCFG {\"v\":1,\"vol\":";
        out += (unsigned)rb_buzz_vol();
        out += ",\"on\":";
        out += rb_buzz_on() ? 1 : 0;
        out += ",\"mask\":";
        out += (unsigned long)rb_buzz_cat_mask();
        out += ",\"tones\":[";
        for (uint8_t i = 0; i < rb_buzz_tone_count(); ++i) {
            const RbToneDef *t = rb_buzz_tone_def(i);
            if (!t) continue;
            if (i > 0) out += ',';
            out += "{\"id\":\"";
            out += jsonEsc(String(t->id));
            out += "\",\"label\":\"";
            out += jsonEsc(String(t->label));
            out += "\"}";
        }
        out += "],\"cats\":[";
        for (uint8_t i = 0; i < rb_buzz_cat_count(); ++i) {
            const RbAlertCatDef *c = rb_buzz_cat_def(i);
            if (!c) continue;
            if (i > 0) out += ',';
            const RbToneDef *dt = rb_buzz_tone_def(c->default_tone);
            out += "{\"id\":\"";
            out += jsonEsc(String(c->key));
            out += "\",\"label\":\"";
            out += jsonEsc(String(c->label));
            out += "\",\"bit\":";
            out += (unsigned)c->id;
            out += ",\"on\":";
            out += ((rb_buzz_cat_mask() >> c->id) & 1u) ? 1 : 0;
            out += ",\"tone\":\"";
            out += jsonEsc(String(rb_buzz_cat_tone_name(c->id)));
            out += "\",\"default_tone\":\"";
            out += jsonEsc(String(dt ? dt->id : "off"));
            out += "\"}";
        }
        out += "]}";
        Serial.println(out);
        return true;
    }
    if (verb == "buzzcat") {
        if (arg[0] == "mask" && arg[1].length()) {
            unsigned long m = strtoul(arg[1].c_str(), nullptr, 0);
            if (!rb_buzz_set_cat_mask((uint32_t)m)) Serial.println("[MESH] WARNING: buzzer mask could not be saved (NVS full?)");
            if (!rb_out_capturing()) emitTelemetry();
        } else if (arg[0].length() && arg[1].length()) {
            int cat = rb_buzz_cat_from_name(arg[0].c_str());
            if (cat < 0) { Serial.println("ERR usage: buzzcat [<name> <0|1> | mask <hex>]"); return true; }
            if (!rb_buzz_set_cat((uint8_t)cat, arg[1].toInt() != 0)) Serial.println("[MESH] WARNING: buzzer category could not be saved");
            if (!rb_out_capturing()) emitTelemetry();
        } else if (arg[0].length()) {
            Serial.println("ERR usage: buzzcat [<name> <0|1> | mask <hex>]");
            return true;
        }
        String out;
        char hdr[32];
        snprintf(hdr, sizeof(hdr), "OK buzzcat mask=0x%02lX", (unsigned long)rb_buzz_cat_mask());
        out = hdr;
        for (uint8_t i = 0; i < rb_buzz_cat_count(); ++i) {
            const RbAlertCatDef *c = rb_buzz_cat_def(i);
            if (!c) continue;
            out += ' ';
            out += c->key;
            out += '=';
            out += ((rb_buzz_cat_mask() >> c->id) & 1u) ? '1' : '0';
        }
        Serial.println(out);
        return true;
    }
    if (verb == "buzztone") {
        if (arg[0] == "reset") {
            if (!rb_buzz_reset_cat_tones()) Serial.println("[MESH] WARNING: buzzer tones could not be reset");
            Serial.println("OK buzztone reset");
            return true;
        }
        if (arg[0].length() && arg[1].length()) {
            int cat = rb_buzz_cat_from_name(arg[0].c_str());
            if (cat < 0) { Serial.println("ERR usage: buzztone [<cat> <tone|default> | reset]"); return true; }
            int toneIdx = -1;
            if (arg[1] == "default") {
                const RbAlertCatDef *c = rb_buzz_cat_def((uint8_t)cat);
                toneIdx = c ? (int)c->default_tone : -1;
            } else {
                toneIdx = rb_buzz_tone_from_name(arg[1].c_str());
            }
            if (toneIdx < 0) { Serial.println("ERR usage: buzztone [<cat> <tone|default> | reset]"); return true; }
            if (!rb_buzz_set_cat_tone((uint8_t)cat, (uint8_t)toneIdx)) Serial.println("[MESH] WARNING: buzzer tone could not be saved");
            Serial.printf("OK buzztone %s %s\n", rb_buzz_cat_name((uint8_t)cat), rb_buzz_cat_tone_name((uint8_t)cat));
            return true;
        }
        if (arg[0].length()) {
            Serial.println("ERR usage: buzztone [<cat> <tone|default> | reset]");
            return true;
        }
        String out = "OK buzztone";
        for (uint8_t i = 0; i < rb_buzz_cat_count(); ++i) {
            const RbAlertCatDef *c = rb_buzz_cat_def(i);
            if (!c) continue;
            out += ' ';
            out += c->key;
            out += '=';
            out += rb_buzz_cat_tone_name(c->id);
        }
        Serial.println(out);
        return true;
    }
    if (verb == "buzztest") {
        if (!arg[0].length()) { Serial.println("ERR usage: buzztest <category|tone>"); return true; }
        int cat = rb_buzz_cat_from_name(arg[0].c_str());
        if (cat >= 0) {
            if (rb_buzz_on() && rb_buzz_vol() > 0) shell_sound_cat((uint8_t)cat);
            Serial.printf("OK buzztest %s\n", rb_buzz_cat_name((uint8_t)cat));
            return true;
        }
        int toneIdx = rb_buzz_tone_from_name(arg[0].c_str());
        if (toneIdx >= 0) {
            const RbToneDef *t = rb_buzz_tone_def((uint8_t)toneIdx);
            if (rb_buzz_on() && rb_buzz_vol() > 0) shell_sound_tone((uint8_t)toneIdx);
            Serial.printf("OK buzztest tone:%s\n", t ? t->id : arg[0].c_str());
            return true;
        }
        Serial.println("ERR usage: buzztest <category|tone>");
        return true;
    }
    if (verb == "buzzalert") {
        int cat = rb_buzz_cat_from_name(arg[0].c_str());
        if (cat < 0) { Serial.println("ERR usage: buzzalert <category>"); return true; }
        if (rb_buzz_cat_on((uint8_t)cat) && rb_buzz_vol() > 0) shell_sound_cat((uint8_t)cat);
        Serial.printf("OK buzzalert %s\n", rb_buzz_cat_name((uint8_t)cat));
        return true;
    }
    if (verb == "buzzplay") {
        RbNote notes[RB_SEQ_MAX_NOTES];
        int n = rb_buzz_parse_seq(rest.c_str(), notes, RB_SEQ_MAX_NOTES);
        if (n <= 0) {
            Serial.printf("ERR buzzplay invalid sequence (1-%u notes of hz:ms, hz 0 or %u-%u, ms %u-%u, total <=%lums)\n",
                          (unsigned)RB_SEQ_MAX_NOTES, (unsigned)RB_SEQ_MIN_HZ, (unsigned)RB_SEQ_MAX_HZ,
                          (unsigned)RB_SEQ_MIN_MS, (unsigned)RB_SEQ_MAX_MS, (unsigned long)RB_SEQ_MAX_TOTAL_MS);
            return true;
        }
        if (rb_buzz_on() && rb_buzz_vol() > 0) shell_sound_seq(notes, (uint8_t)n);
        Serial.printf("OK buzzplay %d\n", n);
        return true;
    }
#else
    if (verb == "buzzcat") {
        if (arg[0] == "mask" && arg[1].length()) {
            unsigned long m = strtoul(arg[1].c_str(), nullptr, 0);
            if (!rb_buzz_set_cat_mask((uint16_t)m)) Serial.println("[MESH] WARNING: buzzer mask could not be saved (NVS full?)");
            if (!rb_out_capturing()) emitTelemetry();
        } else if (arg[0].length() && arg[1].length()) {
            int cat = rb_buzz_cat_from_name(arg[0].c_str());
            if (cat < 0) { Serial.println("ERR usage: buzzcat [<name> <0|1> | mask <hex>]"); return true; }
            if (!rb_buzz_set_cat((uint8_t)cat, arg[1].toInt() != 0)) Serial.println("[MESH] WARNING: buzzer category could not be saved");
            if (!rb_out_capturing()) emitTelemetry();
        } else if (arg[0].length()) {
            Serial.println("ERR usage: buzzcat [<name> <0|1> | mask <hex>]");
            return true;
        }
        Serial.printf("OK buzzcat mask=0x%02X flock=%d police=%d glasses=%d tracker=%d drone=%d follow=%d hit=%d\n",
                      (unsigned)rb_buzz_cat_mask(),
                      ((rb_buzz_cat_mask() >> RB_CAT_FLOCK) & 1u) ? 1 : 0,
                      ((rb_buzz_cat_mask() >> RB_CAT_POLICE) & 1u) ? 1 : 0,
                      ((rb_buzz_cat_mask() >> RB_CAT_GLASSES) & 1u) ? 1 : 0,
                      ((rb_buzz_cat_mask() >> RB_CAT_TRACKER) & 1u) ? 1 : 0,
                      ((rb_buzz_cat_mask() >> RB_CAT_DRONE) & 1u) ? 1 : 0,
                      ((rb_buzz_cat_mask() >> RB_CAT_FOLLOW) & 1u) ? 1 : 0,
                      ((rb_buzz_cat_mask() >> RB_CAT_HIT) & 1u) ? 1 : 0);
        return true;
    }
    if (verb == "buzztest") {
        int cat = rb_buzz_cat_from_name(arg[0].c_str());
        if (cat < 0) { Serial.println("ERR usage: buzztest <flock|police|glasses|tracker|drone|follow|hit>"); return true; }
        if (rb_buzz_on() && rb_buzz_vol() > 0) shell_sound_cat((uint8_t)cat);
        Serial.printf("OK buzztest %s\n", rb_buzz_cat_name((uint8_t)cat));
        return true;
    }
    if (verb == "buzzalert") {
        int cat = rb_buzz_cat_from_name(arg[0].c_str());
        if (cat < 0) { Serial.println("ERR usage: buzzalert <flock|police|glasses|tracker|drone|follow|hit>"); return true; }
        if (rb_buzz_cat_on((uint8_t)cat) && rb_buzz_vol() > 0) shell_sound_cat((uint8_t)cat);
        Serial.printf("OK buzzalert %s\n", rb_buzz_cat_name((uint8_t)cat));
        return true;
    }
#endif
    if (verb == "rid") { Serial.printf("OK rid %s (with the USB feed or the mesh on, in Sky Spy)\n", rbmesh_feed_on() ? "on" : "off"); return true; }
    if (verb == "nodealias") {
        String a = rest == "-" ? String("") : rest;
        if (!rbmesh_set_alias(a)) { Serial.println("ERR nodealias: up to 32 plain ASCII characters, no quotes or backslashes"); return true; }
        Serial.printf("OK nodealias %s\n", a.length() ? a.c_str() : "(cleared)");
        return true;
    }
    if (verb == "meshcount") {            /* meshcount [clear]: the link counters (TLM tx, txf ...) and why frames were refused;
                                           * clear: all back to 0 from now, no restart (the app's Fleet card) */
        if (rest == "clear") meshCountClear();
        else if (rest.length()) { Serial.println("ERR usage: meshcount [clear]"); return true; }
        uint32_t rxAll, rxQ, rxDup, rxSelf, rxBad, txS, txF, txC, txD, txFu, txFm, cs;
        int32_t txE;
        meshStats(rxAll, rxQ, rxDup, rxSelf, rxBad, txS, txF, txC);
        meshTxWhy(txD, txFu, txFm, txE, cs);
        Serial.printf("OK meshcount%s sent %lu refused %lu (update %lu, no room %lu, other %lu; last 0x%lX) given up %lu "
                      "send-cb fail %lu rx %lu bad %lu, over %lus\n",
                      rest == "clear" ? " cleared" : "", (unsigned long)txS, (unsigned long)txF, (unsigned long)txFu,
                      (unsigned long)txFm, (unsigned long)(txF >= txFu + txFm ? txF - txFu - txFm : 0), (unsigned long)(uint32_t)txE,
                      (unsigned long)txD, (unsigned long)txC, (unsigned long)rxAll, (unsigned long)rxBad, (unsigned long)cs);
        /* the app's card at 0 now, not at the next TLM (loop context, as consoleTick); an MCP call
         * keeps its own reply (its print is captured): the next TLM comes in 5 s */
        if (rest == "clear" && !rb_out_capturing()) emitTelemetry();
        return true;
    }
    if (verb == "reboot") { Serial.println("OK reboot — rebooting"); flushAndRestart("reboot"); return true; }
    if (verb == "wipe") {
        if (arg[0] != "NOW") { Serial.println("ERR usage: wipe NOW  (erases everything; reflash over USB after)"); return true; }
        wipeNode("asked over USB");
        return true;
    }
    if (verb == "locate") {
        int mode = arg[0].length() ? arg[0].toInt() : 1;
        locateStart((uint8_t)constrain(mode, 0, 2));
        Serial.printf("OK locate %d\n", constrain(mode, 0, 2));
        return true;
    }
    if (verb == "ident") {
        int secs = arg[0].length() ? arg[0].toInt() : 10;
        s_identifyFlags = 3;
        s_identifyUntil = millis() + (uint32_t)constrain(secs, 1, 120) * 1000UL;
        s_identifyNextAt = 0;
        Serial.printf("OK identify %d s\n", constrain(secs, 1, 120));
        return true;
    }

    /* ---- fleet (home) ---- */
    if (verb == "meshrechan") {
        int ch = arg[0].toInt();
        if (ch < 1 || ch > 11) { Serial.println("ERR channel 1-11"); return true; }
        uint8_t p[1] = { (uint8_t)ch };
        if (s_state != RBM_UP || !meshQueueCommand(MESH_CMD_SETCHAN, meshNewCmdId(), p, 1)) { Serial.println("ERR mesh TX not running"); return true; }
        meshCfg.channel = (uint8_t)ch;
        mesh_saveConfig();
        Serial.printf("OK re-channeled fleet to %d — rebooting onto it\n", ch);
        flushAndRestart("fleet re-channeled");
        return true;
    }
    if (line == "meshmute" || line == "meshmute all" || line == "meshunmute") {
        if (s_state != RBM_UP) { Serial.println("ERR mesh is off on this node"); return true; }
        bool unmute = line == "meshunmute";
        uint8_t p[2] = { (uint8_t)(unmute ? 1 : 0), (uint8_t)((unmute || line == "meshmute") ? 1 : 0) };
        uint16_t id = meshNewCmdId();
        if (!meshQueueCommand(MESH_CMD_AUDIO, id, p, 2)) { Serial.println("ERR mesh TX busy or down, try again"); return true; }
        s_consoleCmdId = id;
        s_consoleCmdAt = millis();
        s_consoleCmdName = unmute ? "unmute" : (p[1] ? "mute (buzzer)" : "mute (buzzer + LED)");
        Serial.printf("OK %s flooded to the fleet — ack count in 4 s\n", s_consoleCmdName);
        return true;
    }
    if (verb == "meshpush") {             /* the running Detector's list to every node (as the detector's home) */
        uint8_t *buf = (uint8_t *)malloc(4096);
        if (!buf) { Serial.println("ERR out of memory"); return true; }
        const uint16_t room = 4076;          /* one signed transfer */
        int n = rb_det_filters_records(buf, room, true);
        if (n >= room - 60) n = rb_det_filters_records(buf, room, false);   /* without descriptions */
        uint8_t count = 0;
        if (n == -1) Serial.println("ERR meshpush: the Detector is not the running mode (blue detector)");
        else if (n <= 0) Serial.println("ERR no filters installed");
        else if (!filterRecordsValid(buf, (uint16_t)n, count)) Serial.println("ERR meshpush: filter list invalid");
        else if (sendMgmt("meshpush", t, true, MESH_CMD_FILTERS, buf, (uint16_t)n)) {
            s_consoleCmdId = s_lastCmd;
            s_consoleCmdAt = millis();
            s_consoleCmdName = "filter push";
            Serial.printf("OK filter push flooded to fleet (%u records) - ack count in 4 s\n", count);
        }
        free(buf);
        return true;
    }
    if (verb == "preset") {               /* the running Detector's list */
        int n = rb_det_preset(arg[0].c_str());
        if (n == -1) Serial.println("ERR preset: the Detector is not the running mode (blue detector)");
        else if (n == -2) Serial.printf("ERR preset: unknown preset \"%s\"\n", arg[0].c_str());
        else if (n == -3) Serial.printf("ERR preset %s: nothing a BLE detector can match (WiFi only)\n", arg[0].c_str());
        else if (n < 0) Serial.printf("ERR preset %s: the Detector's scan would not stop for it, nothing changed: try again\n", arg[0].c_str());
        else { Serial.printf("OK preset %s: %d new filter(s)\n", arg[0].c_str(), n); printOwnFilters(selfHex); }
        return true;
    }

    bool remote = verb == "rstatus" || verb == "raudio" || verb == "rreboot" || verb == "rident" || verb == "rpreset" ||
                  verb == "rfilters" || verb == "ralias" || verb == "rwd" || verb == "rlocate" || verb == "rwipe" || verb == "rdeny" ||
                  verb == "rblue";
    if (remote) {
        if (!parseTarget(arg[0], t, all)) { Serial.printf("ERR %s: target must be a node ID or all\n", verb.c_str()); return true; }
        if (verb == "rstatus") {
            sendMgmt("rstatus", t, all, MESH_CMD_STATUS, nullptr, 0);
        } else if (verb == "rfilters") {
            sendMgmt("rfilters", t, all, MESH_CMD_GETFILTERS, nullptr, 0);
            meshHoldRadio(15000);
        } else if (verb == "rreboot") {
            sendMgmt("rreboot", t, all, MESH_CMD_REBOOT, nullptr, 0);
        } else if (verb == "raudio") {
            if (!arg[1].length() || !arg[2].length()) { Serial.println("ERR usage: raudio <target> <0|1> <0|1>"); return true; }
            uint8_t p[2] = { (uint8_t)(arg[1].toInt() != 0), (uint8_t)(arg[2].toInt() != 0) };
            sendMgmt("raudio", t, all, MESH_CMD_AUDIO, p, 2);
        } else if (verb == "rident") {
            int secs = arg[1].length() ? arg[1].toInt() : 10;
            uint8_t p[2] = { (uint8_t)constrain(secs, 1, 120), (uint8_t)(arg[2].length() ? arg[2].toInt() : 3) };
            sendMgmt("rident", t, all, MESH_CMD_IDENTIFY, p, 2);
        } else if (verb == "rwipe") {
            if (arg[1] != "WIPE") { Serial.println("ERR usage: rwipe <node|all> WIPE"); return true; }
            sendMgmt("rwipe", t, all, MESH_CMD_WIPE, (const uint8_t *)"WIPE", 4);
        } else if (verb == "rdeny") {
            uint8_t ids[96];
            uint8_t n = 0;
            String lst = arg[1];
            if (lst != "-") {
                int st = 0;
                while (st < (int)lst.length() && n < 32) {
                    int c = lst.indexOf(',', st);
                    String id = c < 0 ? lst.substring(st) : lst.substring(st, c);
                    st = c < 0 ? lst.length() : c + 1;
                    if (id.length() != 6) { Serial.println("ERR rdeny: ids are 6 hex digits"); return true; }
                    for (int k = 0; k < 3; k++) ids[n * 3 + k] = (uint8_t)strtol(id.substring(k * 2, k * 2 + 2).c_str(), nullptr, 16);
                    n++;
                }
            }
            meshSetDeny(ids, n);
            sendMgmt("rdeny", t, all, MESH_CMD_DENY, ids, n * 3);
        } else if (verb == "rlocate") {
            uint8_t p[1] = { (uint8_t)constrain(arg[1].length() ? arg[1].toInt() : 1, 0, 2) };
            sendMgmt("rlocate", t, all, MESH_CMD_LOCATE, p, 1);
        } else if (verb == "rwd") {
            /* rwd <target> raw on|off | ch <plan>: payload per wardrive.h */
            uint8_t p[4] = { 255, 255, 0, 0 };
            if ((arg[1] == "on" || arg[1] == "off") && !arg[2].length()) {   /* Recon wardrive switch */
                p[0] = arg[1] == "on";
            } else if (arg[1] == "raw" && (arg[2] == "on" || arg[2] == "off")) {
                p[1] = arg[2] == "on";
            } else if (arg[1] == "ch" && arg[2].length()) {
                uint16_t mask = 0;
                String plan = arg[2];
                if (plan == "all") mask = 0x3FFE;
                else {
                    int st = 0;
                    while (st < (int)plan.length()) {
                        int c = plan.indexOf(',', st);
                        String part = c < 0 ? plan.substring(st) : plan.substring(st, c);
                        st = c < 0 ? plan.length() : c + 1;
                        int dash = part.indexOf('-');
                        int a = part.toInt(), b = dash < 0 ? a : part.substring(dash + 1).toInt();
                        if (a < 1 || b > 13 || a > b) { Serial.println("ERR usage: rwd <node|all> raw on|off | ch all|6|1-6|1,6,11"); return true; }
                        for (int k = a; k <= b; k++) mask |= 1u << k;
                    }
                }
                p[2] = mask & 0xFF;
                p[3] = mask >> 8;
            } else {
                Serial.println("ERR usage: rwd <node|all> raw on|off | ch all|6|1-6|1,6,11");
                return true;
            }
            sendMgmt("rwd", t, all, MESH_CMD_WARDRIVE, p, 4);
        } else if (verb == "ralias") {
            int s1 = rest.indexOf(' ');
            String a = s1 < 0 ? String("") : rest.substring(s1 + 1);
            a.trim();
            if (a == "-") a = "";
            if (!aliasValid(a)) { Serial.println("ERR ralias: up to 32 plain ASCII characters, no quotes or backslashes"); return true; }
            sendMgmt("ralias", t, all, MESH_CMD_ALIAS, (const uint8_t *)a.c_str(), (uint16_t)a.length());
        } else if (verb == "rblue") {
            /* rblue <target> <mode verb line>: e.g. rblue 49709C fox target aa:bb:cc:dd:ee:ff (a Recon runs it) */
            int s1 = rest.indexOf(' ');
            String l = s1 < 0 ? String("") : rest.substring(s1 + 1);
            l.trim();
            if (!l.length() || l.length() > 120) { Serial.println("ERR usage: rblue <node|all> <fox|det|pcap|sniff ...> (up to 120 characters)"); return true; }
            sendMgmt("rblue", t, all, MESH_CMD_BLUECTL, (const uint8_t *)l.c_str(), (uint16_t)l.length());
        } else if (verb == "rpreset") {
            static const char *names[] = { "axon", "meta", "ipro", "verkada" };
            String name = arg[1];
            name.toLowerCase();
            int idx = -1;
            for (int i = 0; i < 4; i++) if (name == names[i]) idx = i;
            if (idx < 0) { Serial.println("ERR unknown preset (axon|meta|ipro|verkada)"); return true; }
            uint8_t p[1] = { (uint8_t)idx };
            sendMgmt("rpreset", t, all, MESH_CMD_PRESET, p, 1);
        }
        return true;
    }

    /* ---- firmware over the mesh (home stages, then sends) ---- */
    if (verb == "fwbegin") {
        uint32_t size = (uint32_t)strtoul(arg[0].c_str(), nullptr, 10);
        uint8_t sha[32];
        if (arg[1].length() != 64) { Serial.println("ERR fwbegin: usage fwbegin <size> <sha256 hex>"); return true; }
        for (int i = 0; i < 32; i++) sha[i] = (uint8_t)strtol(arg[1].substring(i * 2, i * 2 + 2).c_str(), nullptr, 16);
        String err;
        if (!otaStageBegin(size, sha, err)) { Serial.printf("ERR fwbegin: %s\n", err.c_str()); return true; }
        Serial.println("OK fwbegin");
        return true;
    }
#if !OUISPY_EXP_FAST_USB_FLASH
    if (verb == "fwdata") {
        static uint8_t buf[1024];
        const String &hex = arg[1];
        if (hex.length() % 2 || hex.length() / 2 > sizeof(buf)) { Serial.println("ERR fwdata: bad hex"); return true; }
        uint16_t n = hex.length() / 2;
        for (uint16_t i = 0; i < n; i++) {
            char h[3] = { hex[i * 2], hex[i * 2 + 1], 0 };
            if (!isxdigit((unsigned char)h[0]) || !isxdigit((unsigned char)h[1])) { Serial.println("ERR fwdata: bad hex"); return true; }
            buf[i] = (uint8_t)strtol(h, nullptr, 16);
        }
        String err;
        uint32_t off = (uint32_t)strtoul(arg[0].c_str(), nullptr, 10);
        if (!otaStageData(off, buf, n, err)) { Serial.printf("ERR fwdata: %s\n", err.c_str()); Serial.flush(); return true; }
        Serial.printf("OK fwdata %u\n", off + n);
        Serial.flush();
        return true;
    }
#endif
    if (verb == "fwend") {
        String err;
        uint32_t size;
        if (!otaStageEnd(err)) { Serial.printf("ERR fwend: %s\n", err.c_str()); return true; }
        otaStaged(size);
        Serial.printf("OK fwend staged %u bytes\n", size);
        return true;
    }
    if (verb == "fwsend") {
        uint32_t size;
        if (!otaStaged(size)) { Serial.println("ERR fwsend: nothing staged (fwbegin/fwdata/fwend first)"); return true; }
        // A staged C5 image may go to another Recon (it relays it to its C5); plain nodes reject it.
        if (!parseTarget(arg[0], t, all) || all) { Serial.println("ERR fwsend: target must be one node ID"); return true; }
        if (meshOtaBusy()) { Serial.println("ERR fwsend: an update is already running"); return true; }
        uint8_t p[48];
        uint16_t n = otaOfferPayload(t, p);
        if (sendMgmt("fwsend", t, false, MESH_CMD_OTA_OFFER, p, n)) {
            otaSendBegin(t, (uint16_t)(p[0] | (p[1] << 8)));
            memcpy(reoffer, t, 3);
            reoffer[3] = MESH_CMD_OTA_OFFER;
            memcpy(reoffer + 4, p, n);
            reofferLen = n + 4;
            reofferAt = millis();
        }
        return true;
    }
    if (verb == "fwabort") { otaSendAbort(); Serial.println("OK fwabort"); return true; }
    if (verb == "fwstatus") { otaPrintStatus(); return true; }
    if (verb == "fwself" && otaStagedC5()) verb = "fwc5";   // a C5 image: this board's C5 takes it
    if (verb == "fwc5") {                 /* the staged C5 image to this board's C5 */
        String err;
        if (!otaStagedToC5(err)) { Serial.printf("ERR fwc5: %s\n", err.c_str()); return true; }
        Serial.println("OK fwc5 sending the staged firmware to the C5 (C5OTA lines follow)");
        return true;
    }
    if (verb == "c5") { c5OtaPrintStatus(); return true; }               /* what the C5 runs */
    if (verb == "c5abort") { c5OtaAbort(); Serial.println("OK c5abort"); return true; }
    if (verb == "c5boot") {               /* c5boot <0|1|2>: boot the image in that C5 slot */
        if (arg[0] != "0" && arg[0] != "1" && arg[0] != "2") { Serial.println("ERR c5boot: usage c5boot <0|1|2> (slots from the c5 verb)"); return true; }
        if (c5OtaBusy()) { Serial.println("ERR c5boot: a C5 update is running"); return true; }
        c5OtaBoot((uint8_t)arg[0].toInt());
        Serial.println("OK c5boot");
        return true;
    }
    if (verb == "fwself") {
        String err;
        if (!otaSelfInstall(err)) { Serial.printf("ERR fwself: %s\n", err.c_str()); return true; }
        Serial.println("OK installing the staged firmware on this node — rebooting");
        flushAndRestart("installing staged firmware");
        return true;
    }

    /* ---- staged filter pushes, forwarded to detector nodes ---- */
    if (verb == "mfbegin" || verb == "mfadd" || verb == "mfdel") {
        String a = arg[0];
        a.toUpperCase();
        mfSelf = (a == "SELF" || a == String(selfHex));
        if (!mfSelf && !parseTarget(arg[0], mfTarget, mfAll)) { Serial.println("ERR mfbegin: target must be a node ID, self or all"); return true; }
        mfOp = verb == "mfadd" ? 1 : verb == "mfdel" ? 2 : 0;
        if (!mfBuf) mfBuf = (uint8_t *)malloc(4096);
        if (!mfBuf) { Serial.println("ERR out of memory"); return true; }
        mfLen = 0;
        Serial.println("OK mfbegin");
        return true;
    }
    if (verb == "mfdata") {
        if (!mfBuf) { Serial.println("ERR mfdata: no mfbegin"); return true; }
        if (rest.length() % 2 || mfLen + rest.length() / 2 > 4000) { Serial.println("ERR mfdata: bad hex or too long"); return true; }
        for (unsigned i = 0; i < rest.length(); i += 2) {
            if (!isxdigit((unsigned char)rest[i]) || !isxdigit((unsigned char)rest[i + 1])) { Serial.println("ERR mfdata: bad hex"); return true; }
            mfBuf[mfLen++] = (uint8_t)strtol(rest.substring(i, i + 2).c_str(), nullptr, 16);
        }
        Serial.printf("OK mfdata %u\n", mfLen);
        return true;
    }
    if (verb == "mfend") {
        if (!mfBuf) { Serial.println("ERR mfend: no mfbegin"); return true; }
        uint8_t count = 0;
        if (!filterRecordsValid(mfBuf, mfLen, count) && !(mfSelf && mfOp == 0 && mfLen == 0)) {
            Serial.println("ERR mfend: filter list invalid");
        } else if (mfSelf) {
            static const uint8_t FOPS[] = { RB_FOP_SET, RB_FOP_ADD, RB_FOP_DEL };
            uint8_t skipped = 0;
            int n = rb_det_filters_apply(FOPS[mfOp], mfBuf, mfLen, skipped);
            if (n == -1) Serial.println("ERR mfend: the Detector is not the running mode (blue detector)");
            else if (n == -4) {                                       /* keep it for the retry */
                Serial.println("ERR mfend: the Detector's scan would not stop for it, nothing changed: mfend again");
                return true;
            }
            else if (n < 0) Serial.println("ERR mfend: filter list invalid");
            else {
                Serial.printf("OK mfend self: %d filter(s) %s", n, mfOp == 2 ? "removed" : mfOp == 1 ? "added" : "set");
                if (skipped) Serial.printf(", %u skipped (WiFi or newer types the Unified Blue Detector can't match)", skipped);
                Serial.println();
                printOwnFilters(selfHex);
            }
        } else {
            static const char *const OPS[] = { "filters", "fadd", "fdel" };
            static const uint8_t CMDS[] = { MESH_CMD_FILTERS, MESH_CMD_FILTER_ADD, MESH_CMD_FILTER_DEL };
            if (!sendMgmt(OPS[mfOp], mfTarget, mfAll, CMDS[mfOp], mfBuf, mfLen)) return true;   /* keep it for the retry */
        }
        free(mfBuf);
        mfBuf = nullptr;
        return true;
    }
    return false;
}

/* One console byte from a source; a whole line runs as a command, or goes
 * to the mode when the mesh layer does not claim it. */
#if OUISPY_EXP_FAST_USB_FLASH
struct ConsoleIn { char line[6000]; size_t n; };   /* fwdata64 carries 4 KB as base64 (~5.5 KB); allocated in PSRAM */
#else
struct ConsoleIn { char line[2200]; size_t n; };   /* fwdata carries 1 KB as hex */
#endif
static uint8_t s_lineSrc = RBM_SRC_LOCAL;          /* where the line being run came from */

static void consoleByte(ConsoleIn &in, int c)
{
    if (c == '\r') return;
    if (c != '\n') {
        if (in.n < sizeof(in.line) - 1) in.line[in.n++] = (char)c;
        return;
    }
    in.line[in.n] = 0;
#if OUISPY_EXP_FAST_USB_FLASH
    const char *p = in.line;
    while (*p == ' ' || *p == '\t') p++;
    if (strncmp(p, "fwdata64 ", 9) == 0) {
        otaConsoleHeard();
        handleFwDataLine(p, true);
        in.n = 0;
        return;
    }
    if (strncmp(p, "fwdata ", 7) == 0) {
        otaConsoleHeard();
        handleFwDataLine(p, false);
        in.n = 0;
        return;
    }
#endif
    String s(in.line);
    s.trim();
    /* an MCP message (JSON-RPC, one per line): answered on the link it came from */
    if (s.length() && s[0] == '{' && rbmesh_mcp && rbmesh_mcp(s.c_str(), s_lineSrc)) {
        in.n = 0;
        return;
    }
    bool ours = s.length() && consoleCommand(s);
    if (!ours) {                          /* the mode's own command */
        rb_serial.feed(in.line, in.n);
        rb_serial.feed("\n", 1);
    }
    in.n = 0;
}

static void consoleTick(void)
{
    if (s_consoleCmdId && millis() - s_consoleCmdAt > 4000) {
        Serial.printf("[MESH] %s confirmed by %u remote(s)\n", s_consoleCmdName, meshCmdAckCount(s_consoleCmdId));
        s_consoleCmdId = 0;
    }
    /* USB and the Bluetooth console, each with its own line: PSRAM, once (4.4 KB legacy / 12 KB fast
     * that sat in internal RAM, which Bluetooth and Wi-Fi need); only this loop touches them */
    static ConsoleIn *lines;
    if (!lines) {
        lines = (ConsoleIn *)heap_caps_calloc(2, sizeof(ConsoleIn), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!lines) lines = (ConsoleIn *)heap_caps_calloc(2, sizeof(ConsoleIn), MALLOC_CAP_8BIT);
        if (!lines) return;
    }
    ConsoleIn &usb = lines[0], &ble = lines[1];
#if OUISPY_EXP_FAST_USB_FLASH
    int budget = 8192;
#else
    int budget = 4096;
#endif
    s_lineSrc = RBM_SRC_USB;
    while (budget-- > 0 && ::Serial.available()) {
        int c = ::Serial.read();
        if (c < 0) break;
        consoleByte(usb, c);
    }
    budget = 4096;
    s_lineSrc = RBM_SRC_BLE;
    for (int c; budget-- > 0 && (c = rb_ble_read()) >= 0;) consoleByte(ble, c);
    s_lineSrc = RBM_SRC_LOCAL;                   /* rbmesh_console_line: the Recon's own */
}

uint8_t rbmesh_console_src(void) { return s_lineSrc; }

/* ------------------------------------------------------------------- TLM */
static unsigned nvsFreeEntries(void)
{
    nvs_stats_t st;
    return nvs_get_stats(NULL, &st) == ESP_OK ? (unsigned)st.free_entries : 0;
}

static void emitTelemetry(bool force)
{
    /* a phone paired on the Bluetooth console gets it with the mesh off too: the
     * app calls the link up on this line (a fresh unit sat on "connecting") */
    if (!isSerialConnected() || (!force && !(rbmesh_feed_on() || rb_ble_ready()))) return;
    bool up = s_state == RBM_UP;
    uint32_t rxAll = 0, rxQ = 0, rxDup = 0, rxSelf = 0, rxBad = 0, txS = 0, txF = 0, txC = 0;
    uint32_t txD = 0, txFu = 0, txFm = 0, cSince = 0;   /* why txf: meshTxWhy, for the app's Fleet card */
    int32_t txE = 0;
    uint32_t dSent = 0, dRetry = 0, dAck = 0, dLost = 0;
    uint8_t dPend = 0, park = 0, parkBle = 0;
    String stray = "[]", roster = "{\"nodes\":[]}";
    bool encOn = false;
    uint32_t eP = 0, eA = 0, eR = 0;
    if (up) {
        meshStats(rxAll, rxQ, rxDup, rxSelf, rxBad, txS, txF, txC);
        meshTxWhy(txD, txFu, txFm, txE, cSince);
        meshDeliveryStats(dSent, dRetry, dAck, dLost, dPend);
        meshDutyStats(park, parkBle);
        meshStraysJson(stray);
        meshEncStats(encOn, eP, eA, eR);
        meshNodesJson(roster);
    }
    char id[7], wdch[40], bat[48] = "";
    int bmv, bpct;
    if (coscan_battery && coscan_battery(&bmv, &bpct))     /* only with a cell to read: none, no fields */
        snprintf(bat, sizeof bat, ",\"bat_mv\":%d,\"bat_pct\":%d,\"chg\":%d", bmv, bpct,
                 coscan_battery_charging && coscan_battery_charging() ? 1 : 0);   /* on USB: charging or full */
    meshSelfIdHex(id);
    wdChannelsText(wdch, sizeof wdch);
    char gon[80];                                  /* the onboard receiver, fix or not (rb_gps.h) */
    gpsOnboardJson(gon, sizeof gon);
    String nodes = roster.substring(1, roster.length() - 1);
    Serial.printf("TLM {\"v\":1,\"id\":\"%s\",\"role\":\"%s\",\"mode\":\"scan\",\"mesh\":%d,"
                  "\"ch\":%d,\"up\":%lu,\"heap\":%lu,\"dev\":0,\"filters\":%u,\"n\":%d,"
                  "\"rx\":%lu,\"q\":%lu,\"dup\":%lu,\"self\":%lu,\"bad\":%lu,"
                  "\"tx\":%lu,\"txf\":%lu,\"txcb\":%lu,\"txd\":%lu,\"txfu\":%lu,\"txfm\":%lu,\"txe\":%ld,"
                  "\"csince\":%lu,\"pend\":%u,\"lrssi\":%d,"
                  "\"heal\":%d,\"mqtt\":0,\"dsent\":%lu,\"dretry\":%lu,\"dack\":%lu,"
                  "\"dlost\":%lu,\"dpend\":%u,\"park\":%u,\"pble\":%u,\"rate\":\"%s\",\"enc\":%d,\"eplain\":%lu,"
#if defined(RB_MESH_BRIDGE)
                  "\"eauth\":%lu,\"ereplay\":%lu,\"nvs\":%u,\"ktx\":%lu,\"kind\":\"meshdetect\",\"app\":\"%s\",\"mstate\":\"%s\","
#elif defined(BOARD_OUISPY_XIAO)
                  "\"eauth\":%lu,\"ereplay\":%lu,\"nvs\":%u,\"ktx\":%lu,\"kind\":\"ouispyblue\",\"app\":\"%s\",\"mstate\":\"%s\","
#else
                  "\"eauth\":%lu,\"ereplay\":%lu,\"nvs\":%u,\"ktx\":%lu,\"kind\":\"reconblue\",\"app\":\"%s\",\"mstate\":\"%s\","
#endif
                  "\"rid\":1,\"drones\":%u,\"wd\":[%lu,%lu],\"wdzb\":%lu,\"wdch\":\"%s\",\"wdon\":%d,\"wdboot\":\"%08lX\",\"wdseq\":%lu,"
                  "\"detboot\":\"%08lX\",\"detseq\":%lu,\"bvol\":%u,\"bmask\":%u,\"bon\":%d,\"lon\":%d%s,"
                  "\"gps\":\"%s\",\"gsrc\":\"%s\",\"gon\":%s,\"strays\":%s,%s}\n",
                  id, meshCfg.enabled ? (meshCfg.home ? "home" : "remote") : "solo", up ? 1 : 0, meshCfg.channel,
                  (unsigned long)(millis() / 1000), (unsigned long)ESP.getFreeHeap(), (unsigned)activeFilterCount(), up ? meshNodeCount() : 0,
                  (unsigned long)rxAll, (unsigned long)rxQ, (unsigned long)rxDup, (unsigned long)rxSelf,
                  (unsigned long)rxBad, (unsigned long)txS, (unsigned long)txF, (unsigned long)txC,
                  (unsigned long)txD, (unsigned long)txFu, (unsigned long)txFm, (long)txE, (unsigned long)cSince,
                  up ? meshTxPending() : 0, up ? (int)meshLinkRssi() : 0, (up && meshHealing()) ? 1 : 0,
                  (unsigned long)dSent, (unsigned long)dRetry, (unsigned long)dAck, (unsigned long)dLost,
                  (unsigned)dPend, (unsigned)park, (unsigned)parkBle, rbmesh_rate(), encOn ? 1 : 0,
                  (unsigned long)eP, (unsigned long)eA, (unsigned long)eR, nvsFreeEntries(), (unsigned long)meshKeyTxCtr(),
                  s_mode.c_str(), rbmesh_state_text(), (unsigned)ridActive(), (unsigned long)wdWifiCount(),
                  (unsigned long)wdBleCount(), (unsigned long)wdZbCount(), wdch, wdOn() ? 1 : 0, (unsigned long)wdBoot(),
                  (unsigned long)wdSeq(), (unsigned long)detlogBoot(), (unsigned long)detlogSeq(),
                  (unsigned)rb_buzz_vol(), (unsigned)rb_buzz_cat_mask(), rb_buzz_on() ? 1 : 0, rb_led_on() ? 1 : 0, bat,
                  gpsUseName(gpsUse()), gpsSrcName(gpsSrc()), gon, stray.c_str(), nodes.c_str());
}

static void emitDiag(void)
{
    if (!isSerialConnected()) return;
    esp_chip_info_t ci;
    esp_chip_info(&ci);
    const esp_partition_t *run = esp_ota_get_running_partition();
    esp_ota_img_states_t ost = ESP_OTA_IMG_UNDEFINED;
    if (run) esp_ota_get_state_partition(run, &ost);
    nvs_stats_t ns = {};
    nvs_get_stats(NULL, &ns);
    uint8_t scanPct = 0;
    bool scanPassive = false;
    if (rb_scan_cap) rb_scan_cap(&scanPct, &scanPassive);
    const char *lastCrash = rb_crash_last ? rb_crash_last() : nullptr;
    char id[7];
    meshSelfIdHex(id);
    const char *kind = FW_KIND + 12;
#if OUISPY_EXP_CUSTOM_ALERT_TONES
    Serial.printf("DIAG {\"v\":1,\"id\":\"%s\",\"kind\":\"%s\",\"fw\":\"%s\",\"chip_rev\":%u,\"cores\":%u,"
                  "\"mhz\":%lu,\"flash_mb\":%lu,\"part\":\"%s\",\"ota_pending\":%d,\"reset\":%d,\"crash\":\"%s\","
                  "\"up_s\":%lu,\"heap\":%lu,\"heap_min\":%lu,\"heap_big\":%lu,\"psram\":%lu,\"psram_big\":%lu,"
                  "\"nvs_free\":%u,\"nvs_used\":%u,\"nvs_tot\":%u,\"mode\":\"%s\",\"wd\":%d,\"filters\":%u,"
                  "\"bvol\":%u,\"bmask\":%lu,\"bcats\":%u,\"bon\":%d,\"lon\":%d,\"ble_pct\":%u,\"ble_passive\":%d}\n",
                  id, kind, FW_BUILD, (unsigned)ci.revision, (unsigned)ci.cores,
                  (unsigned long)ESP.getCpuFreqMHz(), (unsigned long)(ESP.getFlashChipSize() / (1024UL * 1024UL)),
                  run ? run->label : "", ost == ESP_OTA_IMG_PENDING_VERIFY ? 1 : 0, (int)esp_reset_reason(),
                  jsonEsc(String(lastCrash ? lastCrash : "")).c_str(), (unsigned long)(millis() / 1000),
                  (unsigned long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                  (unsigned long)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                  (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                  (unsigned long)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                  (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
                  (unsigned)ns.free_entries, (unsigned)ns.used_entries, (unsigned)ns.total_entries,
                  s_mode.c_str(), wdOn() ? 1 : 0, (unsigned)activeFilterCount(),
                  (unsigned)rb_buzz_vol(), (unsigned long)rb_buzz_cat_mask(), (unsigned)rb_buzz_cat_count(),
                  rb_buzz_on() ? 1 : 0, rb_led_on() ? 1 : 0,
                  (unsigned)scanPct, scanPassive ? 1 : 0);
#else
    Serial.printf("DIAG {\"v\":1,\"id\":\"%s\",\"kind\":\"%s\",\"fw\":\"%s\",\"chip_rev\":%u,\"cores\":%u,"
                  "\"mhz\":%lu,\"flash_mb\":%lu,\"part\":\"%s\",\"ota_pending\":%d,\"reset\":%d,\"crash\":\"%s\","
                  "\"up_s\":%lu,\"heap\":%lu,\"heap_min\":%lu,\"heap_big\":%lu,\"psram\":%lu,\"psram_big\":%lu,"
                  "\"nvs_free\":%u,\"nvs_used\":%u,\"nvs_tot\":%u,\"mode\":\"%s\",\"wd\":%d,\"filters\":%u,"
                  "\"bvol\":%u,\"bmask\":%u,\"bon\":%d,\"lon\":%d,\"ble_pct\":%u,\"ble_passive\":%d}\n",
                  id, kind, FW_BUILD, (unsigned)ci.revision, (unsigned)ci.cores,
                  (unsigned long)ESP.getCpuFreqMHz(), (unsigned long)(ESP.getFlashChipSize() / (1024UL * 1024UL)),
                  run ? run->label : "", ost == ESP_OTA_IMG_PENDING_VERIFY ? 1 : 0, (int)esp_reset_reason(),
                  jsonEsc(String(lastCrash ? lastCrash : "")).c_str(), (unsigned long)(millis() / 1000),
                  (unsigned long)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                  (unsigned long)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                  (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                  (unsigned long)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                  (unsigned long)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
                  (unsigned)ns.free_entries, (unsigned)ns.used_entries, (unsigned)ns.total_entries,
                  s_mode.c_str(), wdOn() ? 1 : 0, (unsigned)activeFilterCount(),
                  (unsigned)rb_buzz_vol(), (unsigned)rb_buzz_cat_mask(), rb_buzz_on() ? 1 : 0, rb_led_on() ? 1 : 0,
                  (unsigned)scanPct, scanPassive ? 1 : 0);
#endif
}

/* ----------------------------------------------------------- radio share */
/* ESP-NOW needs the STA interface on the mesh channel. The modes use the
 * radio three ways:
 *   - AP and/or BLE (Detector, Foxhunter, BLE Sniff, Mesh Node): the mesh
 *     parks on its channel for good; the mode's AP follows it there
 *     (one radio, one channel), as on the detector's home in portal mode.
 *   - promiscuous, hopping or fixed (Flock-You, AXEOFF, Sky Spy, and the OUI
 *     SPY's own sniffing): the capture's esp_wifi_set_channel goes through
 *     rb_wifi_set_channel. The mesh gets its channel whenever the capture's
 *     hop lands there, plus a visit every RS_EVERY_MS, and holds it while it
 *     has urgent work (a command, a reply owed, a fresh detection), capped at
 *     10 s, like the detector's sweep. The capture's own hop is applied when
 *     the visit ends.
 *   - PCAP: the C5 captures (C5 co-scan); the mesh runs as in any mode.
 * Promiscuous mode held by the mesh's own signal tap (mesh.cpp) is no
 * capture: the radio stays parked (radio_share.h has the rules and why).
 */
static rs_state_t s_rs = {1, false, 0, 0};
/* TALK (talk.cpp; weak: a build without it has none): its service every pass, and while it talks or
 * listens the radio stays on the mesh's channel past RS_URGENT_CAP_MS (an over can last a minute). */
void talk_service(void) __attribute__((weak));
bool talk_holds_radio(void) __attribute__((weak));
static bool s_lent;                       /* the radio lent: a Wi-Fi burst's, or the sound key's (radio_borrow) */
static bool s_lentPromisc;                /* sniffing was on before the lend: back on at the return */
static uint32_t s_wifiGoneAt;

esp_err_t rb_wifi_set_channel(uint8_t primary, wifi_second_chan_t second)
{
    bool apply = rs_mode_channel(&s_rs, primary);
    meshTapLetGo();                                       /* a capture asks for a channel: promiscuous mode is its */
    if (s_lent) return ESP_OK;                            /* a Wi-Fi burst holds the radio: applied at the return */
    if (s_state == RBM_UP && !apply) return ESP_OK;       /* applied when the visit ends */
    esp_err_t e = esp_wifi_set_channel(primary, second);
    if (s_state == RBM_UP) {
        meshNoteRadioChannel(primary);
        if (primary == meshCfg.channel) meshParkChannel();
        else meshUnparkChannel();
    }
    return e;
}

static bool promiscuous(void)
{
    bool on = false;
    return esp_wifi_get_promiscuous(&on) == ESP_OK && on;
}

static void arbiterTick(void)
{
    if (s_lent) return;                                  /* a Wi-Fi burst holds the radio */
    bool capture = promiscuous() && !meshTapHolds();     /* (the mesh's own tap is no capture) */
    uint32_t now = millis();
    switch (rs_tick(&s_rs, capture, meshIsParked(), meshCfg.channel, meshUrgent(), talk_holds_radio && talk_holds_radio(), now)) {
        case RS_TO_MESH:
            meshParkChannel();                           /* sets the mesh channel */
            meshNoteRadioChannel(meshCfg.channel);
            break;
        case RS_TO_MODE:
            esp_wifi_set_channel(s_rs.modeCh, WIFI_SECOND_CHAN_NONE);
            meshNoteRadioChannel(s_rs.modeCh);
            if (s_rs.modeCh == meshCfg.channel) meshParkChannel();
            else meshUnparkChannel();
            break;
        default:
            break;
    }
}

static bool wifiUp(void)
{
    wifi_mode_t m;
    return esp_wifi_get_mode(&m) == ESP_OK && m != WIFI_MODE_NULL;
}

static bool startMesh(void)
{
    /* the mesh never runs in the clear: with no fleet key it stays off (RBM_NOKEY) until one is set */
    if (!meshKeySet()) {
        if (s_state != RBM_NOKEY && isSerialConnected())
            Serial.println("[MESH] off: no fleet key (the mesh never runs in the clear): meshkey <key>, or MESH > SECURITY > NEW KEY");
        s_state = RBM_NOKEY;
        return false;
    }
    wifi_mode_t m = WIFI_MODE_NULL;
    if (esp_wifi_get_mode(&m) != ESP_OK) {
        WiFi.persistent(false);                           /* WiFi not initialised: bring up STA */
        WiFi.mode(WIFI_STA);
    } else if (m == WIFI_MODE_NULL) {
        esp_wifi_set_mode(WIFI_MODE_STA);                 /* a mode started the driver by hand (Flock-You) */
    } else if (m == WIFI_MODE_AP) {
        esp_wifi_set_mode(WIFI_MODE_APSTA);               /* ESP-NOW rides the STA side; the AP stays */
    }
    uint8_t prim = 1;
    wifi_second_chan_t sec;
    if (esp_wifi_get_channel(&prim, &sec) == ESP_OK && prim) s_rs.modeCh = prim;   /* (a capture's, if one runs) */
    if (!mesh_init()) {
        s_state = RBM_FAILED;
        return false;
    }
    s_state = RBM_UP;
    /* Channel heal sweeps the radio across channels: only on a node whose
     * radio is all the mesh's (no AP, no promiscuous capture). */
    wifi_mode_t now;
    esp_wifi_get_mode(&now);
    meshSetHealAllowed(now == WIFI_MODE_STA && !promiscuous());
    meshSetBlePhase(NimBLEDevice::getInitialized());
    if (promiscuous() && !meshTapHolds() && s_rs.modeCh != meshCfg.channel) {
        s_rs.visiting = true;                             /* hand the capture its channel back shortly */
        s_rs.visitAt = millis();
    }
    return true;
}

/* --------------------------------------------------- radio on loan */
static wifi_mode_t s_lentMode;          /* the mode before (an AP-only mode gets it back) */
enum : uint8_t { LEND_NET = 1, LEND_KEY = 2 };
static uint8_t s_lentTo;                /* who has it: the map's bursts (and the Wi-Fi update and FAA
                                         * lookups riding them) or the sound key */

static bool radio_borrow(uint8_t who)
{
    if (s_lent) return s_lentTo == who;   /* still theirs; another's: refused, one at a time */
    wifi_mode_t m = WIFI_MODE_NULL;
    bool init = esp_wifi_get_mode(&m) == ESP_OK;
    if (s_state == RBM_PAUSED) return false;
    /* sniffing (the mesh's Remote ID watch, the wardriver, a mode's monitor): it pauses for
     * the burst (a few seconds of map tiles or an FAA lookup) and comes back at the return.
     * Refusing here meant a Recon on the mesh never got online at all. */
    s_lentPromisc = promiscuous();
    if (s_lentPromisc) esp_wifi_set_promiscuous(false);
    if (init && (m == WIFI_MODE_AP || m == WIFI_MODE_APSTA)) {
        /* a mode's AP (the Detector's portal): it follows the STA to the
         * router's channel for the burst, so only while no one is on it */
        wifi_sta_list_t sl;
        if (esp_wifi_ap_get_sta_list(&sl) != ESP_OK || sl.num > 0) return false;
    }
    if (s_state == RBM_UP) meshSetHealAllowed(false);
    s_lentMode = init ? m : WIFI_MODE_NULL;
    s_lent = true;
    s_lentTo = who;
    return true;
}

static void radio_return(uint8_t who)
{
    if (!s_lent || s_lentTo != who) return;   /* (not theirs: a burst's end never ends the sound key's lend) */
    s_lent = false;
    s_lentTo = 0;
    if (s_lentMode == WIFI_MODE_AP) esp_wifi_set_mode(WIFI_MODE_AP);   /* the STA was only for the map */
    if (s_lentPromisc) {                                  /* sniffing back, on the channel it last asked for */
        esp_wifi_set_promiscuous(true);
        esp_wifi_set_channel(s_rs.modeCh, WIFI_SECOND_CHAN_NONE);
        s_lentPromisc = false;
    }
    if (s_state == RBM_UP) {
        meshParkChannel();                                /* back on the mesh channel */
        meshNoteRadioChannel(meshCfg.channel);
        wifi_mode_t m;
        meshSetHealAllowed(esp_wifi_get_mode(&m) == ESP_OK && m == WIFI_MODE_STA && !promiscuous());
    }
}

bool rbmesh_radio_borrow(void) { return radio_borrow(LEND_NET); }
void rbmesh_radio_return(void) { radio_return(LEND_NET); }
bool rbmesh_radio_borrow_key(void) { return radio_borrow(LEND_KEY); }
void rbmesh_radio_return_key(void) { radio_return(LEND_KEY); }
bool rbmesh_radio_lent(void) { return s_lent; }

RbMeshState rbmesh_state(void) { return s_state; }
const char *rbmesh_state_text(void)
{
    switch (s_state) {
        case RBM_OFF: return "off";
        case RBM_PAUSED: return "paused";
        case RBM_STARTING: return "starting";
        case RBM_UP: return "up";
        case RBM_FAILED: return "failed";
        case RBM_NOKEY: return "nokey";
    }
    return "?";
}
const char *rbmesh_state_word(void) { return s_state == RBM_NOKEY ? "no key" : rbmesh_state_text(); }

void rbmesh_begin(const char *modeId)
{
    s_mode = modeId ? modeId : "";
    pinMode(LED_PIN, OUTPUT);
    ledSet(false);
    loadLocal();
#ifdef CPZ_USB_BRIDGE
    cpzLoad();
#endif
    mesh_loadConfig();
    dash_begin();
    wdBegin(modeId);                          /* the wardrive switch, and whether the mode scans BLE */
    gpsBegin();                               /* the GPS source: auto, phone or onboard */
    rb_ble_begin();
    if (!meshCfg.enabled) { s_state = RBM_OFF; return; }
    /* PCAP used to pause the mesh (its capture owned the channel). On the
     * Recon the C5 captures for it (C5 co-scan), so the S3's radio is free
     * for the mesh in every mode. */
    s_state = RBM_STARTING;
    startMesh();
}

/* The running mode changed in place (app_blue.cpp live switch): the TLM's
 * app, and what the mesh may do with the radio now. */
void rbmesh_set_mode(const char *modeId)
{
    s_mode = modeId ? modeId : "";
    wdBegin(modeId);                          /* the wardriver's own BLE scan follows the mode */
    if (s_state == RBM_UP) {
        wifi_mode_t now = WIFI_MODE_NULL;
        esp_wifi_get_mode(&now);
        meshSetHealAllowed(now == WIFI_MODE_STA && !promiscuous());
        meshSetBlePhase(NimBLEDevice::getInitialized());
    }
    emitTelemetry();
}

void rbmesh_hurry(bool on) { meshTxLeave = on; }

void rbmesh_tick(void)
{
    if (talk_service) talk_service();                     /* TALK: its frames out before meshTick sends them */
    c5OtaTick();
    wdLoop();
    detlogTick();                                         /* a catch-up (det since) */
    rb_list_tick();                                       /* paced lists (alias, faa, dash list) */
    gpsTick();
    rb_ble_tick();
    consoleTick();
#if OUISPY_EXP_FAST_USB_FLASH
    otaStageTick();
#endif
#ifdef CPZ_USB_BRIDGE
    if (cpzEnabled && !cpzRemote()) cpzClear();
#endif
    audioSayTick();
    alertTick();                                          /* locate/ident/beep work with mesh off too */
    rb_led_hold();                                        /* the LED switch off: the board's LED let go again (rb_led.h) */
    dash_tick();
    bool lent = s_lent;                                   /* the map is fetching tiles */
    if (lent || s_state == RBM_OFF || s_state == RBM_PAUSED || s_state == RBM_FAILED || s_state == RBM_NOKEY) {
        if (!lent) otaRollbackTick(true);
        drainDetections();
        ridLoop();
        static uint32_t tlm;
        if (millis() - tlm >= 5000) { tlm = millis(); emitTelemetry(); }
        return;
    }
    uint32_t now = millis();
    /* A mode that shuts WiFi down (Detector leaving its portal) takes
     * ESP-NOW with it: bring STA back up and rejoin. */
    if (!wifiUp()) {
        if (s_state == RBM_UP) { mesh_deinit(); s_state = RBM_STARTING; }
        if (!s_wifiGoneAt) s_wifiGoneAt = now;
        if (now - s_wifiGoneAt < 1000) return;
    }
    s_wifiGoneAt = 0;
    if (s_state == RBM_STARTING) {
        static uint32_t retryAt;
        if ((int32_t)(now - retryAt) < 0) return;
        retryAt = now + 2000;
        if (!startMesh()) { if (s_state != RBM_NOKEY) s_state = RBM_STARTING; return; }
    }
    arbiterTick();
    meshOtaTick();
    reofferTick();
    otaRollbackTick(false);
    drainDetections();
    ridLoop();
#ifdef CPZ_HOME_REPLY
    cpzReplyTick();
#endif
    meshTick();
    mgmtTick();
    static uint32_t tlm;
    if (now - tlm >= 5000) { tlm = now; emitTelemetry(); }
}

/* --------------------------------------------------------------- the UI */
void rbmesh_stats(RbMeshStats &s)
{
    memset(&s, 0, sizeof(s));
    s.localDet = s_localDet;
    s.meshDet = s_meshDet;
    s.drones = ridActive();
    if (s_state != RBM_UP) return;
    s.peers = meshNodeCount();
    s.lrssi = meshLinkRssi();
    s.heal = meshHealing();
    uint32_t q, dup, self, bad, cb, retries, p, a, r;
    meshStats(s.rx, q, dup, self, bad, s.tx, s.txFail, cb);
    meshDeliveryStats(s.detSent, retries, s.detAcked, s.detLost, s.detPending);
    meshEncStats(s.enc, p, a, r);
    uint8_t pb;
    meshDutyStats(s.parkPct, pb);
}

int rbmesh_peers(RbMeshPeer *out, int max)
{
    if (s_state != RBM_UP) return 0;
    String js;
    meshNodesJson(js);
    int n = 0, at = 0;
    while (n < max) {
        int i = js.indexOf("\"id\":\"", at);
        if (i < 0) break;
        RbMeshPeer &p = out[n];
        memset(&p, 0, sizeof(p));
        strlcpy(p.id, js.c_str() + i + 6, 7);
        int obj = js.indexOf('}', i);
        String o = js.substring(i, obj < 0 ? js.length() : obj);
        int r = o.indexOf("\"role\":\"");
        if (r >= 0) {
            int e = o.indexOf('"', r + 8);
            strlcpy(p.role, o.substring(r + 8, e).c_str(), sizeof(p.role));
        } else {
            strlcpy(p.role, "?", sizeof(p.role));
        }
        int l = o.indexOf("\"last\":");
        if (l >= 0) p.last = (uint16_t)o.substring(l + 7).toInt();
        int rs = o.indexOf("\"rssi\":");
        if (rs >= 0) p.rssi = (int8_t)o.substring(rs + 7).toInt();
        n++;
        at = obj < 0 ? js.length() : obj;
    }
    return n;
}

bool rbmesh_fleet_status(void)
{
    uint8_t t[3] = { 0, 0, 0 };
    return sendMgmt("rstatus", t, true, MESH_CMD_STATUS, nullptr, 0);
}
bool rbmesh_fleet_audio(bool buzzer, bool led)
{
    uint8_t t[3] = { 0, 0, 0 };
    uint8_t p[2] = { (uint8_t)buzzer, (uint8_t)led };
    return sendMgmt("raudio", t, true, MESH_CMD_AUDIO, p, 2);
}
bool rbmesh_fleet_identify(void)
{
    uint8_t t[3] = { 0, 0, 0 };
    uint8_t p[2] = { 10, 3 };
    return sendMgmt("rident", t, true, MESH_CMD_IDENTIFY, p, 2);
}
bool rbmesh_node_cmd(const char *id, RbNodeOp op, int arg, const char *text)
{
    uint8_t t[3];
    bool all;
    if (!id || !parseTarget(String(id), t, all) || all) return false;
    switch (op) {
        case RBN_STATUS: return sendMgmt("rstatus", t, false, MESH_CMD_STATUS, nullptr, 0);
        case RBN_IDENTIFY: { uint8_t p[2] = { 10, 3 }; return sendMgmt("rident", t, false, MESH_CMD_IDENTIFY, p, 2); }
        case RBN_LOCATE: { uint8_t p[1] = { (uint8_t)constrain(arg, 0, 2) }; return sendMgmt("rlocate", t, false, MESH_CMD_LOCATE, p, 1); }
        case RBN_MUTE: { uint8_t p[2] = { 0, 0 }; return sendMgmt("raudio", t, false, MESH_CMD_AUDIO, p, 2); }
        case RBN_UNMUTE: { uint8_t p[2] = { 1, 1 }; return sendMgmt("raudio", t, false, MESH_CMD_AUDIO, p, 2); }
        case RBN_REBOOT: return sendMgmt("rreboot", t, false, MESH_CMD_REBOOT, nullptr, 0);
        case RBN_ALIAS: {
            String a = text ? text : "";
            if (!aliasValid(a)) return false;
            return sendMgmt("ralias", t, false, MESH_CMD_ALIAS, (const uint8_t *)a.c_str(), (uint16_t)a.length());
        }
    }
    return false;
}
uint16_t rbmesh_last_cmd(void) { return s_lastCmd; }
uint8_t rbmesh_ack_count(uint16_t id) { return s_state == RBM_UP ? meshCmdAckCount(id) : 0; }

/* A console line from the Recon's own screen (SETTINGS): the same code path
 * as the phone and USB, so both stay in step. Replies go out as usual. */
bool rbmesh_console_line(const char *line) { return consoleCommand(String(line)); }
