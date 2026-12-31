/*
 * OUI SPY mesh sensor node (platformio.ini): a sensor as a node of the OUI-SPY Mesh.
 *
 * The first is Seeed's XIAO 60 GHz mmWave kit: the MR60BHA2 radar, a BH1750 light sensor and one
 * WS2812 LED on a carrier with a XIAO ESP32-C6. What it reports, over the mesh to every board (the
 * Recon and the OUI SPY boards print it for their USB and the phone app):
 *
 *   SENSE frames (sense_core.h): someone there, heart rate, breathing rate, distance, how many people
 *     and where each is in the cone (metres across and out from its face, speed), the room's light,
 *     the cone itself (120 deg, 6 m; vitals within 1.5 m). Once a second while someone is there, every
 *     15 s while nobody is, at once when someone comes or goes.
 *   A detection (type SENSE, match "radar", desc "PRESENCE 0.8m HR72 BR14") when someone appears after
 *     the room was empty five minutes or more, then an update every 10 s while they stay: acked by the
 *     home, kept in the Recon's catch log, alerted and mapped like any detection. Its MAC is the
 *     node's own (sense_mac: 02:53:4E + its id).
 *
 * It is always a remote (the user, 2026-11-30: "these sensors are always remote nodes"): `mesh ...
 * home` is refused and the role is remote at every start. Everything else is a remote node's: the
 * fleet key, the fleet's commands (STATUS, IDENTIFY,
 * LOCATE, ALIAS, AUDIO = its LED, REBOOT, SETCHAN, WIPE, DENY), firmware over the mesh (into the
 * spare slot; a new image proves itself by hearing a node of its fleet within 3 min or rolls back), STATUS
 * packets with a build stamp ending in N (the apps' "sensor" kind). On USB: the provisioning verbs
 * (mesh, meshkey, nodealias, audio, provisiondone/burnin), TLM every 5 s, its own SENSE lines.
 */
#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <Wire.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_task_wdt.h>
#include <esp_wifi.h>
#include <mbedtls/sha256.h>
#include <nvs_flash.h>

#include "mesh.h"
#include "mesh_ota.h"
#include "mr60_core.h"
#include "rb_build_stamp.h"
#include "sense_core.h"

/* ------------------------------------------------------------------ the image */
/* Its kind, read by the apps' firmware library (firmware.dart) to keep images on their own boards. */
extern "C" const char FW_KIND[] = "OUISPY-KIND=sensor";
extern "C" const char FW_BUILD[] = RB_BUILD;
#ifndef RB_BUILD_UNIX
#define RB_BUILD_UNIX 0
#endif
extern "C" const uint32_t FW_BUILD_UNIX = RB_BUILD_UNIX;   /* the fleet key's counter floor (mesh_txctr.h) */

/* ------------------------------------------------------------------ the kit */
#define RADAR_RX     17     /* D7: the MR60BHA2's TX */
#define RADAR_TX     16     /* D6: the MR60BHA2's RX */
#define I2C_SDA      22     /* D4: the BH1750's, by hand (luxCmd) */
#define I2C_SCL      23     /* D5 */
#define BH1750_ADDR  0x23
#define GROVE_SDA    18     /* D10: the kit's Grove connector, white */
#define GROVE_SCL    0      /* D0: yellow (Seeed's Grove I2C: SCL on yellow, SDA on white) */
#define LED_PIN      1      /* the kit's WS2812 */

#define NODE_NVS     "sensor-node"   /* this layer's keys: alias, led, ant */
#define ALIAS_MAX    32
#define STATUS_FMT   1
#define STATUS_LEN   56
#define STATUS_MAX   (STATUS_LEN + 1 + 8 * 5 + 1 + ALIAS_MAX)

#define SENSE_LIVE_MS   1000    /* a SENSE frame this often while someone is there */
#define SENSE_IDLE_MS   15000   /* and this often while nobody is */
#define DET_UPDATE_MS   10000   /* a detection's update while they stay */
/* empty this long: the next one in is a new detection. The boards' rule for any device they catch
 * (rb_mesh.cpp seenClass: unheard 5 min, new again; else an update every 10 s), and the apps' Live
 * (5 min): the user, "live on detect for presence has to hold the same rule as any other device" */
#define DET_NEW_GAP_MS  300000

static mr60_t s_radar;
static int s_lux = -1;              /* the BH1750's lux, -1 none */
static bool s_luxOk;
static char s_alias[ALIAS_MAX + 1];
static bool s_ledOn = true, s_antExt;
static bool s_meshUp;
static uint32_t s_meshTryAt;

static uint16_t s_senseSeq;
static uint32_t s_senseAt;
static int s_sentPres = -1;         /* presence in the last SENSE frame out */
static int s_detPres;               /* presence the detections last saw */
static uint32_t s_goneAt, s_detUpdAt;
static uint32_t s_senseSent, s_senseDropped, s_detSent, s_detCancelled;

/* Its people in TRACK frames as fast as the radar places them (mr60_core.h MR60_TRACK_MIN_MS, sense_core.h):
 * the last one out, when, its own count; sent and held back (no room in the queue) for the console. */
static sense_track_t s_trackLast;
static bool s_trackAny;
static uint32_t s_trackAt;
static uint16_t s_trackSeq;
static uint32_t s_trackSent, s_trackHeld;
/* the console's rates: what was counted at its last `sense` */
static uint32_t s_rateAt, s_rateKinds[MR60_KINDS], s_rateTrack;

/* Where it stands and which way it faces, kept here (NVS) so every app shows the same cone: set from
 * any app over the mesh (rblue <id> place ..., MESH_CMD_BLUECTL) or on the console (place, aim), sent in
 * a cfg SENSE frame (sense_core.h sense_cfg_text) once a minute, at once when they change, and soon
 * after it starts. */
#define CFG_EVERY_MS    60000
static uint8_t s_placeState;        /* SENSE_PLACE_NEVER / SET / OFF */
static double s_lat, s_lon;
static float s_aim = NAN;           /* degrees from true north, NAN not aimed */
static uint32_t s_cfgAt, s_cfgDue;  /* the last cfg frame out; the next one due (0: on the minute) */

/* Its transmit power at the C6's most (the user: "Fix tx power", "Max tx"): both kits were heard 15 to
 * 23 dB weaker than they heard, the S3 pairs even. Set here, on the sensor only: mesh.cpp leaves it alone
 * (on the S3's Arduino 2.0 / IDF 4.4 esp_wifi_set_max_tx_power bootlooped). Read back as the radio has
 * it, checked again with each cfg frame, and said there with the ESP-NOW rate and why it last restarted. */
#define TX_MAX_QDBM     84          /* the API's top, 21 dBm: the chip takes the most it can */
static float s_txDbm = NAN;         /* as the radio has it, dBm */
/* The gate on someone there (mr60_core.h): kept here, set from the apps over the mesh (rblue <id> gate
 * <m> <s>) or the console (gate), said in the cfg frame (gm, gs). */
static float s_gateM = MR60_GATE_RANGE_M;
static uint32_t s_gateMs = MR60_GATE_CONFIRM_MS;
static esp_reset_reason_t s_rst;
static uint32_t s_identifyUntil;
static uint8_t s_locateMode;
static uint32_t s_locateUntil;
static uint32_t s_statusDueAt;
static uint8_t s_statusCopies;
static uint32_t s_filtersDueAt;

/* ------------------------------------------------------------------ output */
/* The USB console. Serial is the C6's USB Serial/JTAG: with setTxTimeoutMs(0) a host that does not
 * read loses lines rather than stalling the node (a blocked print held a home node 2 s a line). */
bool isSerialConnected() { return (bool)Serial; }

static void say(const char *line)
{
    if (isSerialConnected()) Serial.println(line);
}

/* ------------------------------------------------------------------ settings */
static void loadSettings(void)
{
    Preferences p;
    p.begin(NODE_NVS, true);
    String a = p.getString("alias", "");
    strlcpy(s_alias, a.c_str(), sizeof s_alias);
    s_ledOn = p.getBool("led", true);
    s_antExt = p.getBool("ant", false);
    s_placeState = p.getUChar("plc", SENSE_PLACE_NEVER);
    s_lat = p.getDouble("lat", 0);
    s_lon = p.getDouble("lon", 0);
    s_aim = p.getFloat("aim", NAN);
    s_gateM = p.getFloat("gm", MR60_GATE_RANGE_M);
    s_gateMs = p.getUInt("gs", MR60_GATE_CONFIRM_MS);
    p.end();
}

static void saveSettings(void)
{
    Preferences p;
    p.begin(NODE_NVS, false);
    p.putString("alias", s_alias);
    p.putBool("led", s_ledOn);
    p.putBool("ant", s_antExt);
    p.putUChar("plc", s_placeState);
    p.putDouble("lat", s_lat);
    p.putDouble("lon", s_lon);
    p.putFloat("aim", s_aim);
    p.putFloat("gm", s_gateM);
    p.putUInt("gs", s_gateMs);
    p.end();
}

/* A gate line (mr60_core.h mr60_gate_verb), from the console or over the mesh: kept, at work at once, and
 * a cfg frame out. 1 taken, 0 not a gate line, -1 one that does not parse. */
static int gateLine(const char *line)
{
    float m = s_gateM;
    uint32_t ms = s_gateMs;
    int r = mr60_gate_verb(line, &m, &ms);
    if (r != 1) return r;
    s_gateM = m;
    s_gateMs = ms;
    mr60_set_gate(&s_radar, s_gateM, s_gateMs);
    saveSettings();
    s_cfgDue = millis() | 1;
    return 1;
}

/* A place or aim line (sense_core.h sense_place_verb), from the console or over the mesh: kept, and a
 * cfg frame out at once. 1 taken, 0 not a place or aim line, -1 one that does not parse. */
static int placeLine(const char *line)
{
    uint8_t st = s_placeState;
    double la = s_lat, lo = s_lon;
    float a = s_aim;
    int r = sense_place_verb(line, &st, &la, &lo, &a);
    if (r != 1) return r;
    s_placeState = st;
    s_lat = la;
    s_lon = lo;
    s_aim = a;
    saveSettings();
    s_cfgDue = millis() | 1;
    return 1;
}

/* Why it last restarted, in a word. */
static const char *rstName(esp_reset_reason_t r)
{
    switch (r) {
    case ESP_RST_POWERON: return "power-on";
    case ESP_RST_EXT: return "pin";
    case ESP_RST_SW: return "restart";
    case ESP_RST_PANIC: return "crash";
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT: return "watchdog";
    case ESP_RST_DEEPSLEEP: return "sleep";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_USB: return "usb";
    default: return "other";
    }
}

/* The radio at its most, read back; again whenever it reads lower. */
static void txMax(bool say)
{
    int8_t q = 0;
    esp_err_t e = ESP_OK;
    if (esp_wifi_get_max_tx_power(&q) != ESP_OK || q < TX_MAX_QDBM) {
        e = esp_wifi_set_max_tx_power(TX_MAX_QDBM);
        if (esp_wifi_get_max_tx_power(&q) != ESP_OK) q = 0;
    }
    s_txDbm = q ? q / 4.0f : NAN;
    if (say && isSerialConnected())
        Serial.printf("[SENSOR] transmit power %.2f dBm (%s), ESP-NOW rate %s, last restart %s\n", (double)s_txDbm,
                      esp_err_to_name(e), meshTxRateName(), rstName(s_rst));
}

static void sayPlace(void)
{
    if (!isSerialConnected()) return;
    if (s_placeState == SENSE_PLACE_SET) {
        if (isnan(s_aim)) Serial.printf("OK place %.7f %.7f aim -\n", s_lat, s_lon);
        else Serial.printf("OK place %.7f %.7f aim %.1f\n", s_lat, s_lon, (double)s_aim);
    } else {
        Serial.printf("OK place %s\n", s_placeState == SENSE_PLACE_OFF ? "off the map" : "never set");
    }
}

static bool aliasOk(const String &a)
{
    if (a.length() > ALIAS_MAX) return false;
    for (size_t i = 0; i < a.length(); i++) {
        char c = a[i];
        if (c < 0x20 || c > 0x7e || c == '"' || c == '\\') return false;
    }
    return true;
}

/* ------------------------------------------------------------------ light */
/* The BH1750 on its own two pins by hand, I2C at about 100 kHz: the C6's one I2C controller answers on the
 * Grove port (groveStart). The kit's 4.7k pull-ups hold the lines high; a line let go (input) is a 1,
 * pulled low (output low) a 0. A command or a read is a few hundred microseconds, once a second. */
static inline void bbRel(int pin) { pinMode(pin, INPUT); }
static inline void bbLow(int pin)
{
    digitalWrite(pin, LOW);
    pinMode(pin, OUTPUT);
}
static inline void bbWait(void) { delayMicroseconds(5); }

static void bbStart(void)
{
    bbRel(I2C_SDA);
    bbRel(I2C_SCL);
    bbWait();
    bbLow(I2C_SDA);
    bbWait();
    bbLow(I2C_SCL);
    bbWait();
}

static void bbStop(void)
{
    bbLow(I2C_SDA);
    bbWait();
    bbRel(I2C_SCL);
    bbWait();
    bbRel(I2C_SDA);
    bbWait();
}

static bool bbWrite(uint8_t b)
{
    for (int i = 7; i >= 0; i--) {
        if (b >> i & 1) bbRel(I2C_SDA);
        else bbLow(I2C_SDA);
        bbWait();
        bbRel(I2C_SCL);
        bbWait();
        bbLow(I2C_SCL);
    }
    bbRel(I2C_SDA);
    bbWait();
    bbRel(I2C_SCL);
    bbWait();
    bool ack = digitalRead(I2C_SDA) == LOW;
    bbLow(I2C_SCL);
    bbWait();
    return ack;
}

static uint8_t bbRead(bool more)
{
    uint8_t b = 0;
    bbRel(I2C_SDA);
    for (int i = 0; i < 8; i++) {
        bbWait();
        bbRel(I2C_SCL);
        bbWait();
        b = (uint8_t)(b << 1 | (digitalRead(I2C_SDA) ? 1 : 0));
        bbLow(I2C_SCL);
    }
    if (more) bbLow(I2C_SDA);   /* ACK: another byte wanted */
    else bbRel(I2C_SDA);
    bbWait();
    bbRel(I2C_SCL);
    bbWait();
    bbLow(I2C_SCL);
    bbRel(I2C_SDA);
    return b;
}

static bool luxCmd(uint8_t c)
{
    bbStart();
    bool ok = bbWrite(BH1750_ADDR << 1) && bbWrite(c);
    bbStop();
    return ok;
}

static bool luxRead(uint16_t *raw)
{
    bbStart();
    bool ok = bbWrite((uint8_t)(BH1750_ADDR << 1 | 1));
    if (ok) {
        uint8_t hi = bbRead(true), lo = bbRead(false);
        *raw = (uint16_t)(hi << 8 | lo);
    }
    bbStop();
    return ok;
}

static void luxStart(void)
{
    bool on = luxCmd(0x01) && luxCmd(0x10);   /* power on; continuous, 1 lx, 120 ms a reading */
    s_luxOk = on;
    if (!on) s_lux = -1;
}

static void luxTick(uint32_t now)
{
    static uint32_t at, retryAt;
    static uint8_t misses;
    if (!s_luxOk) {
        if ((int32_t)(now - retryAt) >= 0) {
            retryAt = now + 30000;
            luxStart();
        }
        return;
    }
    if (now - at < 1000) return;
    at = now;
    uint16_t raw;
    if (luxRead(&raw)) {
        s_lux = (int)(raw / 1.2f + 0.5f);
        misses = 0;
    } else if (++misses >= 3) {
        s_luxOk = false;
        s_lux = -1;
        retryAt = now + 30000;
    }
}

/* ------------------------------------------------------------------ the radar */
static void radarTick(uint32_t now)
{
    for (int budget = 1024; budget > 0 && Serial0.available() > 0; budget--) {
        int b = Serial0.read();
        if (b < 0) break;
        mr60_feed(&s_radar, (uint8_t)b, now);
    }
}

/* ------------------------------------------------------------------ the Grove port */
/* On a Recon's Grove port (lib/oui_mesh/src/grove_radar.h) the kit answers as an I2C unit at
 * GROVE_RADAR_ADDR, and any read gets its newest block: the Recon's C5 finds it as it finds any Grove unit.
 * A three-wire cable, the red wire out: the kit's Grove red is its 5 V rail, the Recon's its 3.3 V. The
 * block is made again every GROVE_PACK_MS, so a read gets what the radar placed within that (the user:
 * the motion tracker "has to be realtime"); its sequence goes up whenever what it says changes. */
#define GROVE_PACK_MS 50
static uint8_t s_grove[GROVE_RADAR_LEN], s_groveOut[GROVE_RADAR_LEN];
static portMUX_TYPE s_groveMux = portMUX_INITIALIZER_UNLOCKED;
static uint16_t s_groveSeq;
static volatile uint32_t s_groveReads;
static bool s_groveOn;

static void groveRequest(void)   /* a read: the newest block (the I2C slave's task) */
{
    uint8_t b[GROVE_RADAR_LEN];
    portENTER_CRITICAL(&s_groveMux);
    memcpy(b, s_groveOut, sizeof b);
    portEXIT_CRITICAL(&s_groveMux);
    Wire.write(b, sizeof b);
    s_groveReads++;
}

static void groveReceive(int n)   /* nothing on it is set by writing: what comes is let go */
{
    while (n-- > 0 && Wire.available()) Wire.read();
}

static void grovePack(uint32_t now, uint8_t out[GROVE_RADAR_LEN], uint16_t seq)
{
    grove_radar_t g;
    memset(&g, 0, sizeof g);
    mr60_grove(&s_radar, now, s_lux, &g);
    meshSelfId(g.id);
    g.seq = seq;
    grove_radar_pack(&g, out);
}

static void groveTick(uint32_t now)
{
    static uint32_t at;
    if (!s_groveOn || now - at < GROVE_PACK_MS) return;
    at = now;
    uint8_t b[GROVE_RADAR_LEN];
    grovePack(now, b, s_groveSeq);
    /* all but the sequence (8, 9) and the CRC (the last) the same: nothing new */
    if (!memcmp(b, s_grove, 8) && !memcmp(b + 10, s_grove + 10, GROVE_RADAR_LEN - 11)) return;
    grovePack(now, b, ++s_groveSeq);
    memcpy(s_grove, b, sizeof b);
    portENTER_CRITICAL(&s_groveMux);
    memcpy(s_groveOut, b, sizeof b);
    portEXIT_CRITICAL(&s_groveMux);
}

static void groveStart(void)
{
    grovePack(millis(), s_grove, s_groveSeq);
    memcpy(s_groveOut, s_grove, sizeof s_grove);
    Wire.onRequest(groveRequest);
    Wire.onReceive(groveReceive);
    s_groveOn = Wire.begin((uint8_t)GROVE_RADAR_ADDR, GROVE_SDA, GROVE_SCL, 100000);
}

/* ------------------------------------------------------------------ the LED */
/* On the mesh, for the LED: any node of its fleet heard (meshLinkFresh: a frame within 4.5 s; every
 * node announces each 1.5 s), held a few seconds past it so a frame or two missed is no amber blink.
 * The user (2026-11-30): "blue means its connected to mesh", a home or not. */
#define LED_LINK_HOLD_MS 6000
static uint32_t s_linkAt;

static void ledTick(uint32_t now)
{
    static uint32_t last = 0xffffffff;
    uint8_t r = 0, g = 0, b = 0;
    if (s_meshUp && meshLinkFresh()) s_linkAt = now ? now : 1;
    const bool onMesh = s_linkAt && now - s_linkAt < LED_LINK_HOLD_MS;
    if ((int32_t)(s_identifyUntil - now) > 0) {
        if ((now / 125) & 1) r = g = b = 90;                       /* identify: white, 4 flashes a second */
    } else if (s_locateMode) {
        uint32_t ph = now % 1500;                                  /* locate: three quick amber flashes */
        if (ph < 600 && (ph / 100) % 2 == 0) { r = 120; g = 50; }
    } else if (s_ledOn) {
        if (mr60_present(&s_radar, now)) { r = 34; b = 64; }       /* someone there: purple */
        else if (onMesh) { b = 14; }                               /* on the mesh: a dim blue */
        else if ((now / 1000) & 1) { r = 24; g = 10; }             /* no node heard: slow amber */
    }
    uint32_t c = (uint32_t)r << 16 | (uint32_t)g << 8 | b;
    if (c == last) return;
    last = c;
    rgbLedWrite(LED_PIN, r, g, b);
}

/* ------------------------------------------------------------------ status */
static void put16(uint8_t *d, uint8_t &n, uint16_t v) { memcpy(d + n, &v, 2); n += 2; }
static void put32(uint8_t *d, uint8_t &n, uint32_t v) { memcpy(d + n, &v, 4); n += 4; }
static uint16_t get16(const uint8_t *d) { uint16_t v; memcpy(&v, d, 2); return v; }
static uint32_t get32(const uint8_t *d) { uint32_t v; memcpy(&v, d, 4); return v; }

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

/* "Nov 30 2026 14:02:11" -> "Nov30 14:02:11N": N, a mesh sensor node. */
static void fwStamp(char o[16])
{
    const char *b = FW_BUILD;
    memset(o, 0, 16);
    o[0] = b[0]; o[1] = b[1]; o[2] = b[2];
    o[3] = b[4] == ' ' ? '0' : b[4]; o[4] = b[5];
    o[5] = ' ';
    memcpy(o + 6, b + 12, 8);
    o[14] = 'N';
}

/* The layout every node uses (rb_mesh.cpp buildStatus, ouispy-detector's): no filters, no buzzer. */
static uint8_t buildStatus(uint8_t *d)
{
    uint32_t sent = 0, retries = 0, acked = 0, expired = 0;
    uint8_t pend = 0;
    if (s_meshUp) meshDeliveryStats(sent, retries, acked, expired, pend);
    uint8_t n = 0;
    d[n++] = STATUS_FMT;
    d[n++] = meshCfg.home ? 1 : 0;
    d[n++] = 1;                                   /* sensing */
    d[n++] = meshCfg.channel;
    d[n++] = (s_ledOn ? 2 : 0) | (meshKeySet() ? 4 : 0) | ((s_meshUp && meshHealing()) ? 32 : 0);
    d[n++] = s_meshUp ? meshNodeCount() : 0;
    d[n++] = (uint8_t)(s_meshUp ? meshLinkRssi() : 0);
    d[n++] = 0;
    put16(d, n, 0);
    put32(d, n, 0);
    put32(d, n, millis() / 1000);
    put32(d, n, ESP.getFreeHeap());
    put16(d, n, 0);
    put32(d, n, sent);
    put32(d, n, acked);
    put32(d, n, expired);
    fwStamp((char *)d + n);
    n += 16;
    keyFingerprint(d + n);
    n += 4;
    uint8_t cnt = s_meshUp ? meshNeighbors(d + n + 1, 8) : 0;
    d[n] = cnt;
    n += 1 + cnt * 5;
    uint8_t al = (uint8_t)strlen(s_alias);
    d[n++] = al;
    memcpy(d + n, s_alias, al);
    n += al;
    return n;
}

/* RST for this node or another (the line every board prints, rb_mesh.cpp printStatusLine). */
static void printStatusLine(const char *id, const uint8_t *d, uint8_t len)
{
    if (!isSerialConnected()) return;
    if (len < 52 || d[0] != STATUS_FMT) {
        Serial.printf("RST {\"node\":\"%s\",\"fmt\":%u}\n", id, len ? d[0] : 0);
        return;
    }
    uint8_t f = d[4];
    char fw[17];
    memcpy(fw, d + 36, 16);
    fw[16] = 0;
    for (int i = 0; fw[i]; i++) if (fw[i] == '"' || fw[i] == '\\' || fw[i] < 0x20) fw[i] = ' ';
    char kfp[24] = "";
    if (len >= STATUS_LEN) snprintf(kfp, sizeof kfp, ",\"kfp\":\"%02X%02X%02X%02X\"", d[52], d[53], d[54], d[55]);
    char alias[ALIAS_MAX + 16] = "";
    if (len > STATUS_LEN && d[STATUS_LEN] <= 8) {
        uint16_t at = STATUS_LEN + 1 + d[STATUS_LEN] * 5;
        if (at < len && d[at] <= ALIAS_MAX && at + 1 + d[at] <= len) {
            char tmp[ALIAS_MAX + 1];
            memcpy(tmp, d + at + 1, d[at]);
            tmp[d[at]] = 0;
            bool clean = true;
            for (int i = 0; tmp[i]; i++) if (tmp[i] == '"' || tmp[i] == '\\' || tmp[i] < 0x20 || tmp[i] > 0x7e) clean = false;
            if (clean) snprintf(alias, sizeof alias, ",\"alias\":\"%s\"", tmp);
        }
    }
    Serial.printf("RST {\"node\":\"%s\",\"role\":\"%s\",\"mode\":\"%s\",\"ch\":%u,"
                  "\"buzzer\":%d,\"led\":%d,\"key\":%d,\"locked\":%d,\"mqtt\":%d,\"heal\":%d,"
                  "\"peers\":%u,\"lrssi\":%d,\"filters\":%u,\"fcrc\":\"%08lX\",\"up\":%lu,"
                  "\"heap\":%lu,\"dev\":%u,\"dsent\":%lu,\"dacked\":%lu,\"dexp\":%lu,\"fw\":\"%s\"%s%s}\n",
                  id, d[1] ? "home" : "remote", d[2] ? "scan" : "config", d[3],
                  (f & 1) ? 1 : 0, (f & 2) ? 1 : 0, (f & 4) ? 1 : 0, (f & 8) ? 1 : 0,
                  (f & 16) ? 1 : 0, (f & 32) ? 1 : 0, d[5], (int)(int8_t)d[6],
                  get16(d + 8), (unsigned long)get32(d + 10), (unsigned long)get32(d + 14),
                  (unsigned long)get32(d + 18), get16(d + 22), (unsigned long)get32(d + 24),
                  (unsigned long)get32(d + 28), (unsigned long)get32(d + 32), fw, kfp, alias);
}

/* ------------------------------------------------------------------ the mesh's calls */
void meshOnStatus(const uint8_t *nodeId, const uint8_t *data, uint8_t len)
{
    char hex[7];
    snprintf(hex, sizeof hex, "%02X%02X%02X", nodeId[0], nodeId[1], nodeId[2]);
    printStatusLine(hex, data, len);
}

void meshOnAck(const uint8_t *nodeId, uint8_t cmd, uint16_t cmdId, uint8_t status, uint8_t count)
{
    if (!isSerialConnected()) return;
    Serial.printf("ACK {\"node\":\"%02X%02X%02X\",\"cmd\":%u,\"id\":%u,\"st\":%u,\"n\":%u}\n",
                  nodeId[0], nodeId[1], nodeId[2], cmd, cmdId, status, count);
}

void meshOnPos(const uint8_t *, double, double, float, uint8_t) {}   /* no map here */
void wdFromMesh(const uint8_t *, int) {}                               /* nor a wardrive */
void ridFromMesh(const uint8_t *, int) {}                              /* drones: carried on, not printed */

/* Another node's detection: printed as every node prints one. */
void meshReport(const char *mac, const char *ident, const char *desc, int rssi, uint8_t dtype, bool wifi,
                bool update, const uint8_t *, uint8_t)
{
    if (!isSerialConnected()) return;
    static const char *const k[] = {"OUI", "MAC", "CID", "SVC", "NAME", "META", "PROBE", "BEACON",
                                    "UUID", "MFR", "PFX", "PAT", "SENSE"};
    const char *type = dtype < sizeof k / sizeof k[0] ? k[dtype] : "OUI";
    String node;
    const char *tag = strstr(desc, "[mesh ");
    if (tag && strlen(tag) >= 13) node = String(tag + 6).substring(0, 6);
    String d = desc;
    int cut = d.indexOf(" [mesh ");
    if (cut >= 0) d = d.substring(0, cut);
    auto clean = [](String s) {
        for (size_t i = 0; i < s.length(); i++)
            if (s[i] == '"' || s[i] == '\\' || s[i] < 0x20) s.setCharAt(i, ' ');
        return s;
    };
    Serial.printf("{\"mac\":\"%s\",\"alias\":\"\",\"rssi\":%d,\"type\":\"%s\",\"match\":\"%s\",\"desc\":\"%s\",\"node\":\"%s\","
                  "\"dom\":\"%s\"%s}\n",
                  clean(mac).c_str(), rssi, type, clean(ident).c_str(), clean(d).c_str(), node.c_str(),
                  wifi ? "wifi" : "ble", update ? ",\"upd\":1" : "");
}

/* A sensor's readings heard from another node: its SENSE line too (a sensor node on a desk's USB
 * hears the others). */
void meshOnSense(const uint8_t *, const uint8_t *body, uint8_t len)
{
    if (!isSerialConnected()) return;
    char line[SENSE_LINE_MAX];
    if (sense_line(line, sizeof line, body, len) > 0) say(line);
}

/* The C5's updates (c5_ota.cpp, not built here): nothing is ever a C5 image to this board. */
bool c5OtaIsC5Image(const uint8_t *, uint32_t) { return false; }
bool c5OtaStart(uint8_t *, uint32_t, const uint8_t[32], String &err)
{
    err = "no C5 on this board";
    return false;
}
bool c5OtaBusy() { return false; }
bool c5OtaWouldTake(const uint8_t *, uint32_t, String &err)
{
    err = "no C5 on this board";
    return false;
}

/* ------------------------------------------------------------------ restarts, wipe */
static void flushAndRestart(const char *why)
{
    for (int i = 0; i < 30 && s_meshUp && meshTxPending() > 0; i++) { meshFlushTxNow(); delay(100); }
    if (isSerialConnected()) { Serial.printf("[MESH] %s, restarting\n", why); Serial.flush(); }
    if (s_meshUp) mesh_deinit();
    delay(200);
    ESP.restart();
}

/* Erase settings, keys and the firmware (as every node does): a lost node can't be read or rejoin
 * until reflashed over USB. */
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

/* ------------------------------------------------------------------ the fleet's commands */
void meshApplyCommand(uint8_t cmd, uint16_t cmdId, const uint8_t *payload, uint16_t len)
{
    switch (cmd) {
    case MESH_CMD_AUDIO:   /* buzzer (none here), LED */
        if (len < 2) { meshSendAck(cmd, cmdId, 1, 0); return; }
        s_ledOn = payload[1] != 0;
        saveSettings();
        meshSendAck(cmd, cmdId, 0, 0);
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
        meshSelfId(me);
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
        s_identifyUntil = millis() + secs * 1000UL;
        meshSendAck(cmd, cmdId, 0, secs);
        break;
    }
    case MESH_CMD_LOCATE: {
        uint8_t mode = len >= 1 ? payload[0] : 1;
        s_locateMode = mode > 2 ? 2 : mode;
        s_locateUntil = millis() + (s_locateMode == 1 ? 4500UL : 30UL * 60 * 1000);
        meshSendAck(cmd, cmdId, 0, mode);
        break;
    }
    case MESH_CMD_ALIAS: {
        String a;
        for (uint16_t i = 0; i < len && i < ALIAS_MAX; i++) a += (char)payload[i];
        if (!aliasOk(a)) { meshSendAck(cmd, cmdId, 1, 0); return; }
        strlcpy(s_alias, a.c_str(), sizeof s_alias);
        saveSettings();
        meshSendAck(cmd, cmdId, 0, 0);
        break;
    }
    case MESH_CMD_BLUECTL: {   /* a mode verb line: a sensor takes its place and its facing (place, aim) */
        char l[121];
        uint16_t n = len < sizeof l - 1 ? len : (uint16_t)(sizeof l - 1);
        memcpy(l, payload, n);
        l[n] = 0;
        int r = placeLine(l);
        if (r == 0) r = gateLine(l);   /* someone there's gate */
        meshSendAck(cmd, cmdId, r == 1 ? 0 : 1, 0);
        break;
    }
    case MESH_CMD_GETFILTERS:   /* no filters: an empty list */
        meshHoldRadio(4000);
        s_filtersDueAt = millis() + random(200, 3000);
        if (!s_filtersDueAt) s_filtersDueAt = 1;
        break;
    case MESH_CMD_OTA_OFFER: {
        bool ok = meshOtaOffer(payload, len);
        meshSendAck(cmd, cmdId, ok ? 0 : 1, 0);
        break;
    }
    case MESH_CMD_FILTERS_REPORT:   /* another node's, for a home: nothing to show here */
        break;
    default:   /* filters, presets, wardrive, mode verbs: a sensor has none */
        meshSendAck(cmd, cmdId, 1, 0);
        break;
    }
}

static void mgmtTick(uint32_t now)
{
    static uint32_t topoAt = 15000;
    if (!meshOtaBusy() && (int32_t)(now - topoAt) >= 0) {
        topoAt = now + 20000 + random(0, 5000);
        if (!s_statusDueAt) { s_statusDueAt = now; s_statusCopies = 0; }
    }
    if (s_statusDueAt && (int32_t)(now - s_statusDueAt) >= 0) {
        uint8_t d[STATUS_MAX];
        meshSendStatus(d, buildStatus(d));
        s_statusDueAt = s_statusCopies > 1 ? now + 600 + random(0, 400) : 0;
        if (s_statusCopies) s_statusCopies--;
    }
    if (s_filtersDueAt && (int32_t)(now - s_filtersDueAt) >= 0) {
        uint8_t b[3];
        meshSelfId(b);
        static uint8_t tries;
        if (meshQueueCommand(MESH_CMD_FILTERS_REPORT, meshNewCmdId(), b, 3) || ++tries >= 30) {
            s_filtersDueAt = 0;
            tries = 0;
        } else {
            s_filtersDueAt = now + 1000;
        }
    }
    if (s_locateMode && (int32_t)(now - s_locateUntil) >= 0) s_locateMode = 0;
}

/* ------------------------------------------------------------------ what it senses, out */
/* "PRESENCE 0.8m HR72 BR14 x2": what the detection's desc says (40 characters at most): presence, not a
 * person (the user: "presence detected instead of person detected across the board"; "PERSON" before
 * 2026-12-01), how far, heart rate, breathing, how many when more than one. Never the room's light:
 * the alerts and notifications are made from it (the user: "Also shouldnt show lx in notifications");
 * its readings carry the light. */
static void presenceDesc(char *out, size_t cap, uint32_t now)
{
    size_t w = 0;
#define DESC(...)                                                         \
    do {                                                                  \
        if (w < cap) {                                                    \
            int k = snprintf(out + w, cap - w, __VA_ARGS__);              \
            if (k > 0) w = w + (size_t)k < cap ? w + (size_t)k : cap - 1; \
        }                                                                 \
    } while (0)
    DESC("PRESENCE");
    /* what its frames say: the people that agree (mr60_core.h), never a fan's distance or count */
    grove_radar_t g;
    memset(&g, 0, sizeof g);
    mr60_grove(&s_radar, now, -1, &g);
    if (!isnan(g.dist)) DESC(" %.1fm", (double)g.dist);
    if (!isnan(g.hr)) DESC(" HR%d", (int)(g.hr + 0.5f));
    if (!isnan(g.br)) DESC(" BR%d", (int)(g.br + 0.5f));
    if (g.n > 1) DESC(" x%d", g.n);
#undef DESC
}

static void detTick(int pres, uint32_t now)
{
    if (!pres) {
        if (s_detPres) {
            s_goneAt = now ? now : 1;
            /* gone before a home acked their detection (its link down a while): given up, so it never
             * arrives after they left (mesh.cpp retries for 30 s) */
            if (s_meshUp) {
                uint8_t id[3];
                char mac[18];
                meshSelfId(id);
                sense_mac(mac, id);
                s_detCancelled += (uint32_t)meshCancelDetections(mac);
            }
        }
        s_detPres = 0;
        return;
    }
    if (!s_meshUp) return;   /* someone there goes out once the mesh is up: new, if it is */
    bool fresh = !s_detPres && (!s_goneAt || now - s_goneAt >= DET_NEW_GAP_MS);
    if (s_detPres && now - s_detUpdAt < DET_UPDATE_MS) return;
    uint8_t id[3];
    meshSelfId(id);
    char mac[18], desc[41];
    sense_mac(mac, id);
    presenceDesc(desc, sizeof desc, now);
    meshQueueDetection(mac, "radar", desc, 0, SENSE_DTYPE, false, !fresh);
    s_detSent++;
    s_detPres = 1;
    s_detUpdAt = now ? now : 1;
    if (isSerialConnected()) {
        char self[7];
        meshSelfIdHex(self);
        Serial.printf("{\"mac\":\"%s\",\"alias\":\"\",\"rssi\":0,\"type\":\"SENSE\",\"match\":\"radar\",\"desc\":\"%s\","
                      "\"node\":\"%s\",\"dom\":\"ble\"%s}\n", mac, desc, self, fresh ? "" : ",\"upd\":1");
    }
}

/* After someone comes or goes, a frame a second for a while: the change gets through to the apps at
 * once however many frames the mesh loses (best effort, no acks), and nobody lingers on their screens. */
#define SENSE_FAST_MS   5000
static uint32_t s_fastUntil;

/* Each SENSE frame out four times, the same packet (mesh.cpp meshResendSense: every node takes it
 * once, as its acks go out three times): no acks for them, and a Recon on the mesh channel shares it
 * with its own Bluetooth scan all the time (its TLM pble 100; coexistence gives the scan about two
 * thirds of the air), so it heard about a quarter of single frames on the bench (seq 184 to 221: 10 of
 * 38), and with three copies 57%. The copies spread over most of a second, so one falls outside the
 * scan's windows; 4 x a small frame a second is about 3% of the air. */
static uint32_t s_copyAt[3];

static void senseCopies(uint32_t now)
{
    s_copyAt[0] = (now + 180 + (uint32_t)random(0, 40)) | 1;
    s_copyAt[1] = (now + 430 + (uint32_t)random(0, 40)) | 1;
    s_copyAt[2] = (now + 700 + (uint32_t)random(0, 40)) | 1;
}

static void copyTick(uint32_t now)
{
    for (auto &at : s_copyAt)
        if (at && (int32_t)(now - at) >= 0) {
            if (s_meshUp) meshResendSense();
            at = 0;
        }
}

static void senseTick(uint32_t now)
{
    int pres = mr60_present(&s_radar, now);
    detTick(pres, now);
    bool change = pres != s_sentPres;
    if (change) s_fastUntil = now + SENSE_FAST_MS;
    bool fast = pres || (int32_t)(s_fastUntil - now) > 0;
    if (!change && now - s_senseAt < (fast ? SENSE_LIVE_MS : SENSE_IDLE_MS)) return;
    char text[SENSE_TEXT_MAX + 1];
    size_t n = mr60_text(&s_radar, now, s_lux, text, sizeof text);
    if (!n) return;
    uint8_t id[3];
    meshSelfId(id);
    uint8_t body[SENSE_HDR + SENSE_TEXT_MAX];
    size_t bl = sense_pack(body, sizeof body, id, (uint16_t)(s_senseSeq + 1), change ? SENSE_EV : 0, text, n);
    if (!bl) return;
    if (s_meshUp && !meshSendSense(body, (uint8_t)bl)) {   /* no room now: next pass */
        s_senseDropped++;
        return;
    }
    s_senseSeq++;
    s_senseSent++;
    s_senseAt = now;
    s_sentPres = pres;
    senseCopies(now);
    char line[SENSE_LINE_MAX];
    if (isSerialConnected() && sense_line(line, sizeof line, body, bl) > 0) say(line);
}

/* Its people as TRACK frames (sense_core.h), as fast as the radar places them (mr60_track_due): each the
 * newest, no copies, none relayed, so a lost one is mended by the next a tenth of a second on. Only
 * someone coming or going goes twice more, 40 and 120 ms on (the same packet: a board takes one), so
 * the trackers put them up or take them down at once. Its USB console gets each as a TRACK line too:
 * on the bench, against the line a board prints for it, the time it takes. */
static uint32_t s_trackCopyAt[2];

static void trackTick(uint32_t now)
{
    for (auto &at : s_trackCopyAt)
        if (at && (int32_t)(now - at) >= 0) {
            if (s_meshUp) meshResendTrack();
            at = 0;
        }
    if (!s_meshUp || meshOtaBusy()) return;
    sense_track_t t;
    memset(&t, 0, sizeof t);
    mr60_track(&s_radar, now, &t);
    if (!mr60_track_due(&t, s_trackAny ? &s_trackLast : nullptr, s_trackAt, now)) return;
    meshSelfId(t.id);
    t.seq = (uint16_t)(s_trackSeq + 1);
    uint8_t body[SENSE_TRACK_MAX];
    size_t bl = sense_track_pack(body, sizeof body, &t);
    if (!bl) return;
    if (!meshSendTrack(body, (uint8_t)bl)) {   /* no room now: the next pass */
        s_trackHeld++;
        return;
    }
    bool change = !s_trackAny || t.pres != s_trackLast.pres;
    s_trackSeq = t.seq;
    s_trackSent++;
    s_trackLast = t;
    s_trackAny = true;
    s_trackAt = now ? now : 1;
    if (change) {
        s_trackCopyAt[0] = (now + 40) | 1;
        s_trackCopyAt[1] = (now + 120) | 1;
    }
    char line[SENSE_TRACK_LINE_MAX];
    if (isSerialConnected() && sense_track_line(line, sizeof line, body, bl) > 0) say(line);
}

/* Its place, facing and cone in a cfg frame of their own (sense_core.h): on the minute, at once after a
 * change, soon after it starts. The readings' frames go on as they were. */
static void cfgTick(uint32_t now)
{
    if (!s_meshUp || meshOtaBusy()) return;
    bool due = s_cfgDue ? (int32_t)(now - s_cfgDue) >= 0 : now - s_cfgAt >= CFG_EVERY_MS;
    if (!due) return;
    txMax(false);   /* still at its most */
    char radio[96];
    snprintf(radio, sizeof radio, "\"txp\":%.1f,\"rate\":\"%s\",\"rst\":\"%s\",\"gm\":%.1f,\"gs\":%.1f",
             isnan(s_txDbm) ? 0.0 : (double)s_txDbm, meshTxRateName(), rstName(s_rst), (double)s_gateM, s_gateMs / 1000.0);
    char text[SENSE_TEXT_MAX + 1];
    size_t n = sense_cfg_text(text, sizeof text, "radar", mr60_present(&s_radar, now), s_placeState, s_lat, s_lon, s_aim,
                              MR60_FOV_DEG, MR60_RANGE_M, MR60_VITALS_M, radio);
    if (!n) { s_cfgDue = 0; s_cfgAt = now; return; }
    uint8_t id[3];
    meshSelfId(id);
    uint8_t body[SENSE_HDR + SENSE_TEXT_MAX];
    size_t bl = sense_pack(body, sizeof body, id, (uint16_t)(s_senseSeq + 1), 0, text, n);
    if (!bl || !meshSendSense(body, (uint8_t)bl)) return;   /* no room now: next pass */
    s_senseSeq++;
    s_cfgAt = now;
    s_cfgDue = 0;
    senseCopies(now);
    char line[SENSE_LINE_MAX];
    if (isSerialConnected() && sense_line(line, sizeof line, body, bl) > 0) say(line);
}

/* ------------------------------------------------------------------ telemetry */
static void tlmTick(uint32_t now)
{
    static uint32_t at;
    if (now - at < 5000 || !isSerialConnected()) return;
    at = now;
    char self[7], fw[16];
    meshSelfIdHex(self);
    fwStamp(fw);
    uint32_t rxAll = 0, rxQ = 0, rxDup = 0, rxSelf = 0, rxBad = 0, txS = 0, txF = 0, txC = 0;
    if (s_meshUp) meshStats(rxAll, rxQ, rxDup, rxSelf, rxBad, txS, txF, txC);
    Serial.printf("TLM {\"node\":\"%s\",\"kind\":\"sensor\",\"sensor\":\"radar\",\"fw\":\"%s\",\"alias\":\"%s\","
                  "\"mesh\":\"%s\",\"role\":\"%s\",\"ch\":%u,\"key\":%d,\"peers\":%u,\"home\":%d,\"up\":%lu,\"heap\":%lu,"
                  "\"rx\":%lu,\"tx\":%lu,\"txfail\":%lu,\"led\":%d,\"ant\":\"%s\","
                  "\"radar\":{\"frames\":%lu,\"bad\":%lu,\"skipped\":%lu,\"last\":\"%04X\",\"fw\":\"%08lX\",\"age\":%ld,"
                  "\"pon\":%lu,\"poff\":%lu},"
                  "\"lux\":%d,\"sense\":{\"sent\":%lu,\"held\":%lu,\"dets\":%lu},\"track\":{\"sent\":%lu,\"held\":%lu,\"tgf\":%lu},"
                  "\"txp\":%.1f,\"rate\":\"%s\",\"rst\":\"%s\","
                  "\"grove\":{\"on\":%d,\"reads\":%lu,\"seq\":%u}}\n",
                  self, fw, s_alias, !meshCfg.enabled ? "off" : s_meshUp ? "up" : "starting",
                  meshCfg.home ? "home" : "remote", meshCfg.channel, meshKeySet() ? 1 : 0,
                  s_meshUp ? meshNodeCount() : 0, s_meshUp && meshHomeHeard() ? 1 : 0,
                  (unsigned long)(now / 1000), (unsigned long)ESP.getFreeHeap(),
                  (unsigned long)rxQ, (unsigned long)txS, (unsigned long)(txF + txC), s_ledOn ? 1 : 0,
                  s_antExt ? "ext" : "int", (unsigned long)s_radar.frames, (unsigned long)s_radar.bad,
                  (unsigned long)s_radar.skipped, s_radar.last_type, (unsigned long)s_radar.fw,
                  s_radar.t_any ? (long)((now - s_radar.t_any) / 1000) : -1L, (unsigned long)s_radar.pres_on,
                  (unsigned long)s_radar.pres_off, s_lux,
                  (unsigned long)s_senseSent, (unsigned long)s_senseDropped, (unsigned long)s_detSent,
                  (unsigned long)s_trackSent, (unsigned long)s_trackHeld, (unsigned long)s_radar.by_kind[mr60_kind(MR60_T_TARGETS)],
                  isnan(s_txDbm) ? 0.0 : (double)s_txDbm, s_meshUp ? meshTxRateName() : "off", rstName(s_rst),
                  s_groveOn ? 1 : 0, (unsigned long)s_groveReads, (unsigned)s_groveSeq);
}

/* ------------------------------------------------------------------ the mesh up */
static bool startMesh(void)
{
    if (!meshCfg.enabled) return false;
    if (!mesh_init()) return false;
    meshSetHealAllowed(true);   /* the radio is all the mesh's: sweep for a lost fleet */
    txMax(true);
    s_meshUp = true;
    s_cfgDue = (millis() + 8000) | 1;   /* its place and cone out soon after it joins */
    return true;
}

/* ------------------------------------------------------------------ the USB console */
#ifdef CARDPUTER_BRIDGE
#include "cpz.h"
static void cpzReport(const String& rest) {
    static uint32_t last;
    char text[SENSE_TEXT_MAX+1];
    if (!cpzFormat(rest.c_str(), text, sizeof text)) return say("ERR cpz format");
    if (!s_meshUp || !meshKeySet() || !meshLinkFresh() || !meshHomeHeard() || meshOtaBusy())
        return say("ERR cpz offline");
    uint32_t now = millis();
    if (last && now-last < 5000) return say("ERR cpz busy");
    uint8_t id[3], body[SENSE_HDR + SENSE_TEXT_MAX];
    meshSelfId(id);
    size_t len = sense_pack(body, sizeof body, id, s_senseSeq+1, 0, text, strlen(text));
    if (!len || !meshSendSense(body, (uint8_t)len)) return say("ERR cpz busy");
    last = now ? now : 1;
    ++s_senseSeq;
    say("OK cpz queued");
}
#endif
static void consoleLine(String line)
{
    line.trim();
    if (!line.length()) return;
    otaConsoleHeard();
    int sp = line.indexOf(' ');
    String verb = sp < 0 ? line : line.substring(0, sp);
    String rest = sp < 0 ? String("") : line.substring(sp + 1);
    rest.trim();
#ifdef CARDPUTER_BRIDGE
    if (verb == "cpz") return cpzReport(rest);
    if (verb == "cpzver") return say("OK cpzver 1");
    if (verb == "cpzstatus") {
        Serial.printf("OK cpzstatus rate=%s ch=%u encrypted=%d home=%d\n",
                      s_meshUp ? meshTxRateName() : "off", meshCfg.channel, meshKeySet(),
                      s_meshUp && meshHomeHeard() && meshLinkFresh());
        return;
    }
    if (verb == "sense" || verb == "ver" || verb == "version")
        return say("OK sensor=cardputer board=xiao-esp32c6");
#endif
    String arg[3];
    {
        String r = rest;
        for (int i = 0; i < 3; i++) {
            r.trim();
            int s2 = r.indexOf(' ');
            arg[i] = s2 < 0 ? r : r.substring(0, s2);
            r = s2 < 0 ? String("") : r.substring(s2 + 1);
        }
    }
    char self[7];
    meshSelfIdHex(self);

    if (verb == "mesh") {
        if (!arg[2].length()) { say("ERR usage: mesh <0|1> remote <ch>"); return; }
        /* a sensor node is always a remote: the fleet's home is the Recon (or a home node) */
        if (arg[1].equalsIgnoreCase("home")) { say("ERR a sensor node is always a remote: mesh <0|1> remote <ch>"); return; }
        int ch = arg[2].toInt();
        meshCfg.enabled = arg[0].toInt() != 0;
        meshCfg.home = false;
        if (ch >= 1 && ch <= 11) meshCfg.channel = (uint8_t)ch;
        mesh_saveConfig();
        Serial.printf("OK mesh %s remote ch%d (applies on restart: provisiondone, burnin or reboot)\n",
                      meshCfg.enabled ? "on" : "off", meshCfg.channel);
        return;
    }
    if (verb == "meshkey") {
        if (rest == "-") {
            if (s_meshUp) {   /* no key, no mesh: it stops before the key goes */
                mesh_deinit();
                s_meshUp = false;
            }
            meshSetKey("");
            say("OK fleet key cleared: the mesh is off until a key is set and the node restarts (it never runs in the clear)");
            return;
        }
        if (rest.length() < 8 || rest.length() > 63 || rest.indexOf(' ') >= 0) {
            say("ERR key must be 8-63 characters, no spaces (or - to clear)");
            return;
        }
        meshSetKey(rest.c_str());
        say("OK fleet key set — set the same key on every node");
        return;
    }
    if (verb == "provisiondone" || verb == "burnin") {
        Serial.printf("OK %s (saved; a sensor node has no lock) — rebooting\n", verb.c_str());
        flushAndRestart(verb.c_str());
        return;
    }
    if (verb == "status") {
        uint8_t d[STATUS_MAX];
        printStatusLine(self, d, buildStatus(d));
        return;
    }
    if (verb == "audio") {
        if (!arg[1].length()) { say("ERR usage: audio <0|1> <0|1>  (this node has no buzzer: the second is its LED)"); return; }
        s_ledOn = arg[1].toInt() != 0;
        saveSettings();
        Serial.printf("OK audio buzzer=0 led=%d\n", s_ledOn ? 1 : 0);
        return;
    }
    if (verb == "led") {
        if (arg[0].length()) { s_ledOn = arg[0].toInt() != 0; saveSettings(); }
        Serial.printf("OK led %d\n", s_ledOn ? 1 : 0);
        return;
    }
    if (verb == "ant") {
        if (arg[0] == "ext" || arg[0] == "int") {
            s_antExt = arg[0] == "ext";
            saveSettings();
            digitalWrite(WIFI_ANT_CONFIG, s_antExt ? HIGH : LOW);
        } else if (arg[0].length()) {
            say("ERR usage: ant [int|ext]  (the XIAO's own antenna, or one on its U.FL)");
            return;
        }
        Serial.printf("OK ant %s\n", s_antExt ? "ext" : "int");
        return;
    }
    if (verb == "nodealias") {
        String a = rest == "-" ? String("") : rest;
        if (!aliasOk(a)) { say("ERR nodealias: up to 32 plain ASCII characters, no quotes or backslashes"); return; }
        strlcpy(s_alias, a.c_str(), sizeof s_alias);
        saveSettings();
        Serial.printf("OK nodealias %s\n", a.length() ? a.c_str() : "(cleared)");
        return;
    }
    if (verb == "sense") {   /* what it would send now, and the radar's own counters */
        uint32_t now = millis();
        char text[SENSE_TEXT_MAX + 1];
        uint8_t id[3];
        meshSelfId(id);
        size_t n = mr60_text(&s_radar, now, s_lux, text, sizeof text);
        uint8_t body[SENSE_HDR + SENSE_TEXT_MAX];
        size_t bl = n ? sense_pack(body, sizeof body, id, s_senseSeq, 0, text, n) : 0;
        char out[SENSE_LINE_MAX];
        if (bl && sense_line(out, sizeof out, body, bl) > 0) say(out);
        Serial.printf("OK sense radar frames=%lu bad=%lu skipped=%lu last=%04X fw=%08lX presence=%04X (someone %lu, nobody %lu) "
                      "lux=%d sent=%lu held=%lu dets=%lu\n",
                      (unsigned long)s_radar.frames, (unsigned long)s_radar.bad, (unsigned long)s_radar.skipped,
                      s_radar.last_type, (unsigned long)s_radar.fw, s_radar.pres_raw, (unsigned long)s_radar.pres_on,
                      (unsigned long)s_radar.pres_off, s_lux, (unsigned long)s_senseSent, (unsigned long)s_senseDropped,
                      (unsigned long)s_detSent);
        /* how fast it all comes, since the last `sense` (the bench's: the radar's own rate of each kind of
         * frame, the gaps between its people frames, the TRACK frames out) */
        uint32_t secs_ms = s_rateAt ? now - s_rateAt : 0;
        char rates[200];
        size_t w = 0;
        for (int k = 0; k < MR60_KINDS && w < sizeof rates; k++) {
            uint32_t c = s_radar.by_kind[k] - s_rateKinds[k];
            int r = snprintf(rates + w, sizeof rates - w, "%s%s=%.1f", k ? " " : "", mr60_kind_name(k),
                             secs_ms ? c * 1000.0 / secs_ms : 0.0);
            if (r < 0) break;
            w += (size_t)r;
            s_rateKinds[k] = s_radar.by_kind[k];
        }
        uint32_t gmean, gmax, gn;
        mr60_gaps(&s_radar, &gmean, &gmax, &gn);
        double trk = secs_ms ? (s_trackSent - s_rateTrack) * 1000.0 / secs_ms : 0.0;
        Serial.printf("OK sense rates over %.1f s, a second: %s; people frames %lu apart on average, %lu at most (%lu); "
                      "track %.1f a second (sent %lu, held %lu)\n",
                      secs_ms / 1000.0, rates, (unsigned long)gmean, (unsigned long)gmax, (unsigned long)gn, trk,
                      (unsigned long)s_trackSent, (unsigned long)s_trackHeld);
        s_rateTrack = s_trackSent;
        s_rateAt = now ? now : 1;
        /* how old its last word of each is (ms, -1 never), and how long its people and distance hold at its
         * pace: walked away and still "someone" a while = the radar's own presence held on; still people
         * placed = the radar still sees something there */
        auto age = [now](uint32_t at) { return at ? (long)(now - at) : -1L; };
        Serial.printf("OK sense ages: radar %ld ms, someone said %ld ms (now %s), people %ld ms (%u placed of %u), "
                      "distance %ld ms; its pace: people every %lu ms (held %lu), distance every %lu ms (held %lu); "
                      "someone there %d\n",
                      age(s_radar.t_any), age(s_radar.t_pres_on), s_radar.pres == 1 ? "someone" : s_radar.pres == 0 ? "nobody" : "unsaid",
                      age(s_radar.t_tg), (unsigned)s_radar.kept, (unsigned)s_radar.n, age(s_radar.t_dist),
                      (unsigned long)s_radar.tg_every, (unsigned long)mr60_fresh_tg_ms(&s_radar), (unsigned long)s_radar.dist_every,
                      (unsigned long)mr60_fresh_dist_ms(&s_radar), mr60_present(&s_radar, now));
        /* the agreement (mr60_core.h): its first seconds, this run, how each run agreed, the runs that
         * never did (a fan, a curtain, its own start: no detection), the people that agree now */
        static const char *const how[] = {"not yet", "moved", "vitals", "same place"};
        const mr60_t &r = s_radar;
        Serial.printf("OK sense agree: warm %d, run %ld ms (%s), agreed moved %lu vitals %lu same %lu, never agreed %lu, "
                      "silent and warmed again %lu, fans %lu, let go unplaced %lu, people %d, detections given up %lu\n",
                      r.t_up && now - r.t_up < MR60_WARM_MS ? 1 : 0, r.t_run ? (long)(now - r.t_run) : -1L,
                      r.t_ok ? how[r.ok_how < 4 ? r.ok_how : 0] : "not yet", (unsigned long)r.n_ok[MR60_OK_MOVED],
                      (unsigned long)r.n_ok[MR60_OK_VITALS], (unsigned long)r.n_ok[MR60_OK_SAME], (unsigned long)r.n_unagreed,
                      (unsigned long)r.n_lost, (unsigned long)r.n_fan, (unsigned long)r.n_lose,
                      mr60_people(&s_radar, now, nullptr, MR60_TRK_MAX), (unsigned long)s_detCancelled);
        return;
    }
    if (verb == "gate") {   /* gate [<metres> <seconds>]: someone there counts within that range, after that long */
        if (rest.length() && gateLine(line.c_str()) != 1) {
            say("ERR usage: gate <metres 0.5-6, 6 anywhere it sees> <seconds 0-30>");
            return;
        }
        Serial.printf("OK gate %.1f m %.1f s\n", (double)s_gateM, s_gateMs / 1000.0);
        return;
    }
    if (verb == "place" || verb == "aim") {   /* place <lat> <lon> [aim|-] | place - | aim <deg>|- ; place alone: what it has */
        if (verb == "place" && !rest.length()) { sayPlace(); return; }
        if (placeLine(line.c_str()) != 1) { say("ERR usage: place <lat> <lon> [aim|-] | place - | aim <deg>|-"); return; }
        sayPlace();
        return;
    }
    if (verb == "nodes") {
        String out;
        if (s_meshUp) meshNodesJson(out);
        Serial.printf("NODES %s\n", out.length() ? out.c_str() : "{\"nodes\":[]}");
        return;
    }
    if (verb == "reboot") { say("OK reboot — rebooting"); flushAndRestart("reboot"); return; }
    if (verb == "wipe") {
        if (arg[0] != "NOW") { say("ERR usage: wipe NOW  (erases everything; reflash over USB after)"); return; }
        wipeNode("asked over USB");
        return;
    }
    if (verb == "locate") {
        int mode = arg[0].length() ? arg[0].toInt() : 1;
        s_locateMode = (uint8_t)constrain(mode, 0, 2);
        s_locateUntil = millis() + (s_locateMode == 1 ? 4500UL : 30UL * 60 * 1000);
        Serial.printf("OK locate %d\n", s_locateMode);
        return;
    }
    if (verb == "ident") {
        int secs = arg[0].length() ? arg[0].toInt() : 10;
        s_identifyUntil = millis() + (uint32_t)constrain(secs, 1, 120) * 1000UL;
        Serial.printf("OK identify %d s\n", constrain(secs, 1, 120));
        return;
    }
    if (verb == "fwstatus") { otaPrintStatus(); return; }
    if (verb == "radio") {   /* its transmit power as the radio has it, its ESP-NOW rate, why it last restarted */
        if (s_meshUp) txMax(false);
        Serial.printf("OK radio txp=%.2f dBm rate=%s rst=%s ant=%s ch=%u\n", isnan(s_txDbm) ? 0.0 : (double)s_txDbm,
                      s_meshUp ? meshTxRateName() : "off", rstName(s_rst), s_antExt ? "ext" : "int", meshCfg.channel);
        return;
    }
    if (verb == "ver" || verb == "version") {
        char fw[16];
        fwStamp(fw);
        Serial.printf("OK ver %s kind=sensor sensor=radar board=xiao-esp32c6\n", fw);
        return;
    }
    if (verb == "help") {
        say("OK verbs: status sense nodes ver led [0|1] ant [int|ext] ident [s] locate [0|1|2] nodealias <name|->"
            " place [<lat> <lon> [aim|-] | -] aim <deg|-> radio gate [<m> <s>]"
            " mesh <0|1> <home|remote> <ch> meshkey <key|-> audio <b> <l> provisiondone reboot fwstatus wipe NOW");
        return;
    }
    Serial.printf("ERR unknown command: %s (help lists them)\n", verb.c_str());
}

static void consoleTick(void)
{
    static char buf[200];
    static size_t n;
    static bool over;
    for (int budget = 256; budget > 0 && Serial.available() > 0; budget--) {
        int c = Serial.read();
        if (c < 0) break;
        if (c == '\r') continue;
        if (c == '\n') {
            buf[n] = 0;
            if (!over) consoleLine(String(buf));
            else say("ERR line too long");
            n = 0;
            over = false;
            continue;
        }
        if (n < sizeof buf - 1) buf[n++] = (char)c;
        else over = true;
    }
}

/* ------------------------------------------------------------------ setup, loop */
void setup()
{
    /* room for a TLM and a few SENSE lines at once: the 256-byte default cut long lines in the
     * middle when they came together (with no wait on a full buffer, the rest was dropped) */
    Serial.setTxBufferSize(4096);
    Serial.begin(115200);
    Serial.setTxTimeoutMs(0);   /* a host that does not read loses lines, never stalls the node */
    meshMacPrivacyBoot();       /* this start's own random Wi-Fi address, before the radio reads it (mesh.cpp) */
    rgbLedWrite(LED_PIN, 0, 0, 0);
    s_rst = esp_reset_reason();
    loadSettings();
    if (s_antExt) digitalWrite(WIFI_ANT_CONFIG, HIGH);

    mr60_init(&s_radar);
    mr60_set_gate(&s_radar, s_gateM, s_gateMs);   /* as kept (loadSettings ran before the radar was set up) */
#ifndef CARDPUTER_BRIDGE
    Serial0.setRxBufferSize(2048);
    Serial0.begin(115200, SERIAL_8N1, RADAR_RX, RADAR_TX);
    luxStart();     /* the BH1750, by hand on its own pins */
    groveStart();   /* the Grove port: an I2C unit for a Recon's C5 (grove_radar.h) */

#endif
    /* the mesh mirrors its boot counter on SPIFFS when it is there; this board's is unformatted
     * (NVS keeps the counter alone), and IDF says so at every boot */
    esp_log_level_set("SPIFFS", ESP_LOG_NONE);
    mesh_loadConfig();
    {   /* a node never set up joins the fleet: the mesh on, healing to the home's channel */
        Preferences p;
        p.begin("ouispy-mesh", true);
        bool set = p.isKey("mesh_en");
        p.end();
        if (!set) meshCfg.enabled = true;
    }
    meshCfg.home = false;   /* a sensor node is always a remote, whatever was saved */
    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    startMesh();

    /* the loop on the task watchdog, generous enough for erasing an update's slot */
    esp_task_wdt_config_t wdt = {};
    wdt.timeout_ms = 30000;
    wdt.idle_core_mask = (1u << portNUM_PROCESSORS) - 1;   /* idle stays watched, as by default */
    wdt.trigger_panic = true;
    esp_task_wdt_reconfigure(&wdt);
    esp_task_wdt_add(NULL);

    char self[7], fw[16];
    meshSelfIdHex(self);
    fwStamp(fw);
    if (isSerialConnected())
        Serial.printf("[SENSOR] OUI SPY sensor node %s, build %s: MR60BHA2 radar, light %s, mesh %s ch%u %s, fleet key %s\n",
                      self, fw, s_luxOk ? "BH1750" : "none", meshCfg.enabled ? (s_meshUp ? "up" : "FAILED") : "off",
                      meshCfg.channel, meshCfg.home ? "home" : "remote", meshKeySet() ? "set" : "OFF");
}

void loop()
{
    esp_task_wdt_reset();
    uint32_t now = millis();
#ifndef CARDPUTER_BRIDGE
    radarTick(now);
    luxTick(now);
    groveTick(now);
#endif
    consoleTick();
    if (s_meshUp) {
        meshOtaTick();
        /* a fresh image proves itself by hearing any node of its fleet: a sensor needs no home,
         * and its updates come from whichever board is on its fleet (mesh_ota.h) */
        if (meshLinkFresh()) otaFleetHeard();
        otaRollbackTick(false);
        meshTick();
        mgmtTick(now);
    } else {
        otaRollbackTick(true);
        if (meshCfg.enabled && (int32_t)(now - s_meshTryAt) >= 0) {
            s_meshTryAt = now + 5000;
            startMesh();
        }
    }
#ifndef CARDPUTER_BRIDGE
    trackTick(now);
    senseTick(now);
    cfgTick(now);
    copyTick(now);
#endif
    ledTick(now);
#ifndef CARDPUTER_BRIDGE
    tlmTick(now);
#endif
    delay(1);   /* one core: the Wi-Fi task and idle get their turn */
}
