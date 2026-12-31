/*
 * rb_wardrive.cpp - wardriving on the Recon. See rb_wardrive.h.
 *
 * Ported from ouispy-detector src/wardrive.cpp (dev, November 2026): the same
 * ring from the radio callbacks to the loop, the same de-duplication (a device
 * when first heard, then every 10 s or when 8 dB stronger), the same lines and
 * the same MESH_T_WD wire body. Recon changes: a switch (NVS) instead of a
 * build, PSRAM buffers, Wi-Fi from the C5 (both bands, "band" on the line),
 * 802.15.4 devices, the C5's GPS for positions, a BLE scan of its own when
 * the running mode has none, and a log of every line for the phone app to catch
 * up from after its link was down (`wd since`).
 */
#include "rb_wardrive.h"
#include "rb_gps.h"

#include <NimBLEDevice.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <stdarg.h>

#include "devinfo.h"
#include "mesh.h"
#include "rb_ble.h"
#include "rb_mesh.h"
#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console */

void coscan_summary(char *value, size_t n, uint16_t *col) __attribute__((weak));

#define WD_RING        96
#define WD_RAW_RING    24
#define WD_TABLE       2048       /* devices remembered (oldest replaced when full) */
#define WD_HOLD_MS     2000       /* callback-side: ignore the same device this soon */
#define WD_REPEAT_MS   10000      /* re-print a device still around this often */
#define WD_STRONGER_DB 8          /* ...or right away when this much stronger */

enum : uint8_t { WD_WIFI = 1, WD_BLE = 2, WD_154 = 3 };

struct WdObs {
    uint8_t kind;
    uint8_t mac[6];
    int8_t rssi;
    uint8_t ch;
    uint8_t sec;       /* Wi-Fi: DI_SEC value, 255 unknown */
    uint8_t wcap;
    uint8_t rnd;
    bool hasMfr;
    uint16_t mfr;
    uint16_t appear;
    char txt[33];      /* SSID, BLE name, 802.15.4 EUI-64 text */
    uint16_t uuid[6];
    uint8_t nuuid;
    int8_t txp;
    uint8_t adFlags;
    uint8_t vend[9];
    uint8_t nvend;
    char cc[3];
    uint8_t rate;
};

struct WdRaw {
    uint8_t kind, sub, ch;
    int8_t rssi;
    uint8_t rnd;
    uint8_t mac[6];
    uint16_t len;
    uint8_t n;
    uint8_t data[112];
};

struct WdSeen { uint32_t key; uint32_t lastMs; int8_t lastRssi; uint32_t meshMs; };

/* PSRAM, allocated when the wardriver first turns on. */
static WdObs *ring;
static WdRaw *rawRing;
static uint32_t *holdKey, *holdMs;
static WdSeen *seen;
static volatile uint16_t rHead, rTail, qHead, qTail;
static portMUX_TYPE wdMux = portMUX_INITIALIZER_UNLOCKED;
static volatile uint32_t dropped, rawDropped;
static volatile bool rawOn;
static volatile bool s_on;
static bool s_ready;               /* buffers allocated */
static uint32_t nWifi, nBle, nZb;

/* GPS: the onboard receiver or the phone (rb_gps.cpp) */

bool wdOn() { return s_on && s_ready; }

/* ------------------------------------------------------------------- the log */
/* Every WD line the Recon makes is kept, packed, in a PSRAM ring: about 40 bytes a line, so
 * 2 MB holds some 50,000, over an hour of the busiest driving. Lines are numbered from 1
 * each boot, under a boot id drawn at random each boot. Whatever the phone app missed while
 * its link was down (a drop, the app killed, out of range) it asks for again with
 * `wd since`, and places each line where the phone was when the Recon heard it; live lines
 * carry the same numbers, so it never takes one twice. Lines too old for the log are
 * counted for the app, never skipped without a word. Internal RAM holds only the counters.
 *
 * A record: len(1) flags(1) ms(4) mac(6) rssi(1) ch(1), then
 *   Wi-Fi     sec(1) wcap(1) rate(1) cc(2) nvend(1) vend(3 each)
 *   BLE       [mfr(2)] [appearance(2)] tx(1) adflags(1) nsvc(1) svc(2 each)
 *   802.15.4  pan(2) lqi(1)
 * then textlen(1) text, and lat(i32, 1e-7 deg) lon(i32) acc(u16, dm) when it had a fix.
 * The live line is printed from the record too, so a replayed one reads exactly the same. */
#define WD_LOG_BYTES    (2 * 1024 * 1024)
#define WD_LOG_BLOCK    64              /* the index notes where every 64th line starts */
#define WD_REC_MIN      18              /* the shortest record: BLE or 802.15.4, no text, no fix */
#define WD_REC_MAX      96              /* the longest is 76 */
#define WD_LOG_NIDX     (WD_LOG_BYTES / WD_REC_MIN / WD_LOG_BLOCK + 2)   /* more blocks than the log can hold */
#if defined(RB_QUAKE) && RB_QUAKE
static uint32_t s_size = WD_LOG_BYTES;       /* less while a game has the empty part (wdLogLend) */
#define LOG_NOW s_size
#else
#define LOG_NOW WD_LOG_BYTES
#endif
#define WD_LINE_MAX     640             /* the longest WD or WDR line is under 580 */
#define WD_LOG_RETRY_MS 60000UL

enum : uint8_t { RF_KIND = 3, RF_NEW = 4, RF_RND = 8, RF_MFR = 16, RF_POS = 32, RF_PHONE = 64, RF_APP = 128 };

struct WdRec {
    WdObs o;
    bool isNew, hasPos, phonePos;
    int32_t lat, lon;                   /* 1e-7 degrees */
    uint16_t acc;                       /* decimetres */
    uint32_t ms;                        /* when the line was made */
};

static uint8_t *s_log;                  /* PSRAM: the records */
static uint32_t *s_logIdx;              /* PSRAM: where every 64th line starts */
static char *s_line;                    /* PSRAM: the line being printed */
static uint32_t s_logHead, s_logTail, s_logUsed;
static uint32_t s_seq;                  /* the newest line's number, 0 before the first */
static uint32_t s_logOld = 1;           /* the oldest line still kept (s_seq + 1: none) */
static uint32_t s_boot, s_logRetryAt;

uint32_t wdBoot()
{
    while (!s_boot) s_boot = esp_random();
    return s_boot;
}

uint32_t wdSeq() { return s_seq; }

static bool logAlloc()
{
    static bool said;
    if (s_log) return true;
    if (s_logRetryAt && (int32_t)(millis() - s_logRetryAt) < 0) return false;
    s_log = (uint8_t *)heap_caps_malloc(WD_LOG_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_logIdx = (uint32_t *)heap_caps_malloc(WD_LOG_NIDX * sizeof(uint32_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_log || !s_logIdx) {
        heap_caps_free(s_log);
        heap_caps_free(s_logIdx);
        s_log = nullptr;
        s_logIdx = nullptr;
        s_logRetryAt = (millis() + WD_LOG_RETRY_MS) | 1;
        if (!said) Serial.println("[WD] no PSRAM for the log: lines go out live only (tried again each minute)");
        said = true;
        return false;
    }
    said = false;
    s_logHead = s_logTail = s_logUsed = 0;
#if defined(RB_QUAKE) && RB_QUAKE
    s_size = WD_LOG_BYTES;
#endif
    s_logOld = s_seq + 1;
    return true;
}

/* A firmware update needs its whole image in PSRAM and found no room (mesh_ota.cpp): the
 * log gives its 2 MB back. The update restarts the Recon, which ends the log anyway; if the
 * update fails instead, the log comes back a minute later, empty, and the lines it held are
 * counted lost to the app. */
void wdLogRelease()
{
    if (!s_log) return;
    heap_caps_free(s_log);
    heap_caps_free(s_logIdx);
    s_log = nullptr;
    s_logIdx = nullptr;
    s_logHead = s_logTail = s_logUsed = 0;
    s_logOld = s_seq + 1;
    s_logRetryAt = (millis() + WD_LOG_RETRY_MS) | 1;
    Serial.println("[WD] log freed for a firmware update: the lines it held can no longer be replayed");
}

static void logPut(uint32_t at, const uint8_t *b, uint32_t n)
{
    uint32_t k = n < LOG_NOW - at ? n : LOG_NOW - at;
    memcpy(s_log + at, b, k);
    if (n > k) memcpy(s_log, b + k, n - k);
}

static void logGet(uint32_t at, uint8_t *b, uint32_t n)
{
    uint32_t k = n < LOG_NOW - at ? n : LOG_NOW - at;
    memcpy(b, s_log + at, k);
    if (n > k) memcpy(b + k, s_log, n - k);
}

static uint32_t logNext(uint32_t at) { return (at + s_log[at]) % LOG_NOW; }

/* The next line's number, its record kept when there is a log (the oldest go when full). */
static uint32_t logAdd(const uint8_t *rec, uint8_t n)
{
    if (!s_log) logAlloc();
    uint32_t seq = ++s_seq;
    if (!s_log) {
        s_logOld = seq + 1;
        return seq;
    }
    while (s_logUsed + n > LOG_NOW) {
        uint8_t l = s_log[s_logTail];
        s_logTail = (s_logTail + l) % LOG_NOW;
        s_logUsed -= l;
        s_logOld++;
    }
    if (seq % WD_LOG_BLOCK == 0) s_logIdx[(seq / WD_LOG_BLOCK) % WD_LOG_NIDX] = s_logHead;
    logPut(s_logHead, rec, n);
    s_logHead = (s_logHead + n) % LOG_NOW;
    s_logUsed += n;
    return seq;
}

/* Where kept line seq (s_logOld <= seq <= s_seq) starts: from the index, then at most 63
 * records on. An index entry is good while its line is kept: the log never holds as many
 * lines as the index has blocks, so no newer block can have taken its place. */
static uint32_t logFind(uint32_t seq)
{
    uint32_t b = seq - seq % WD_LOG_BLOCK, at, cur;
    if (b && b >= s_logOld) {
        at = s_logIdx[(b / WD_LOG_BLOCK) % WD_LOG_NIDX];
        cur = b;
    } else {
        at = s_logTail;
        cur = s_logOld;
    }
    for (; cur < seq; cur++) at = logNext(at);
    return at;
}

/* The age of the oldest kept line, in seconds (WDST). */
static uint32_t logSpanS()
{
    if (!s_log || s_seq < s_logOld) return 0;
    uint32_t ms;
    logGet((s_logTail + 2) % LOG_NOW, (uint8_t *)&ms, 4);
    return (millis() - ms) / 1000;
}

static bool alloc_buffers(void)
{
    if (s_ready) return true;
    auto ps = [](size_t n) { return heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); };
    ring = (WdObs *)ps(sizeof(WdObs) * WD_RING);
    rawRing = (WdRaw *)ps(sizeof(WdRaw) * WD_RAW_RING);
    holdKey = (uint32_t *)ps(512 * 4);
    holdMs = (uint32_t *)ps(512 * 4);
    seen = (WdSeen *)ps(sizeof(WdSeen) * WD_TABLE);
    if (!s_line) s_line = (char *)ps(WD_LINE_MAX);   /* a relayed line may have made it already */
    s_ready = ring && rawRing && holdKey && holdMs && seen && s_line;
    if (!s_ready) Serial.println("[WD] no PSRAM for the wardriver");
    else logAlloc();
    return s_ready;
}

static uint32_t macKey(uint8_t kind, const uint8_t *m)
{
    uint32_t h = 2166136261u ^ kind;
    for (int i = 0; i < 6; i++) h = (h ^ m[i]) * 16777619u;
    return h ? h : 1;
}

static bool held(uint8_t kind, const uint8_t *mac)
{
    uint32_t k = macKey(kind, mac), now = millis();
    uint16_t s = k & 511;
    if (holdKey[s] == k && now - holdMs[s] < WD_HOLD_MS) return true;
    holdKey[s] = k;
    holdMs[s] = now;
    return false;
}

static void push(const WdObs &o)
{
    portENTER_CRITICAL_SAFE(&wdMux);
    uint16_t next = (rHead + 1) % WD_RING;
    if (next == rTail) dropped++;
    else ring[rHead] = o, rHead = next;
    portEXIT_CRITICAL_SAFE(&wdMux);
}

static void pushRaw(const WdRaw &r)
{
    portENTER_CRITICAL_SAFE(&wdMux);
    uint16_t next = (qHead + 1) % WD_RAW_RING;
    if (next == qTail) rawDropped++;
    else rawRing[qHead] = r, qHead = next;
    portEXIT_CRITICAL_SAFE(&wdMux);
}

/* ------------------------------------------------------------- producers */
void wdWifiFrame(const uint8_t *f, int len, uint8_t subtype, int8_t rssi, uint8_t rxChan)
{
    if (len < 24 || !wdOn()) return;
    if (rawOn) {
        WdRaw r = {};
        r.kind = WD_WIFI, r.sub = subtype, r.ch = rxChan, r.rssi = rssi, r.len = len;
        r.n = len > (int)sizeof r.data ? sizeof r.data : len;
        memcpy(r.data, f, r.n);
        pushRaw(r);
    }
    if (subtype != 0x08 && subtype != 0x05) return;     /* access points: beacons, probe responses */
    if (held(WD_WIFI, f + 10)) return;
    DevInfo di;
    devinfoFromWifi(di, f, len, subtype, rxChan);
    WdObs o = {};
    o.kind = WD_WIFI;
    memcpy(o.mac, f + 10, 6);
    o.rssi = rssi;
    o.ch = rxChan;
    o.sec = 255;
    for (uint8_t i = 0; i + 2 <= di.n; i += 2 + di.b[i + 1]) {
        uint8_t t = di.b[i], l = di.b[i + 1];
        const uint8_t *v = di.b + i + 2;
        if (t == DI_SSID) { uint8_t k = l > 32 ? 32 : l; memcpy(o.txt, v, k); o.txt[k] = 0; }
        else if (t == DI_CHAN && l) o.ch = v[0];
        else if (t == DI_SEC && l) o.sec = v[0];
        else if (t == DI_WCAP && l) o.wcap = v[0];
        else if (t == DI_RATE && l) o.rate = v[0];
        else if (t == DI_COUNTRY && l >= 2) o.cc[0] = v[0], o.cc[1] = v[1], o.cc[2] = 0;
        else if (t == DI_VENDOR) { o.nvend = l / 3 > 3 ? 3 : l / 3; memcpy(o.vend, v, o.nvend * 3); }
    }
    push(o);
}

/* The capture (recon_shell rb_capture.cpp) takes its Bluetooth from the radio's own reports
 * (recon_link rb_scan.cpp); while it is on, a scan is to run for it when the mode has none. */
bool rb_cap_on(void) __attribute__((weak));
bool wdCapturing() { return rb_cap_on && rb_cap_on(); }

void wdBleAdvert(const uint8_t mac[6], bool randomAddr, int8_t rssi, const char *name, bool hasMfr, uint16_t mfr,
                 uint16_t appearance, const uint8_t *adv, int advLen)
{
    if (!wdOn()) return;
    if (rawOn) {
        WdRaw r = {};
        r.kind = WD_BLE, r.rssi = rssi, r.rnd = randomAddr, r.len = advLen;
        memcpy(r.mac, mac, 6);
        r.n = advLen > (int)sizeof r.data ? sizeof r.data : (advLen < 0 ? 0 : advLen);
        if (adv && r.n) memcpy(r.data, adv, r.n);
        pushRaw(r);
    }
    if (held(WD_BLE, mac)) return;
    WdObs o = {};
    o.kind = WD_BLE;
    memcpy(o.mac, mac, 6);
    o.rssi = rssi;
    o.rnd = randomAddr;
    o.hasMfr = hasMfr;
    o.mfr = mfr;
    o.appear = appearance;
    o.txp = 127;
    if (name) strlcpy(o.txt, name, sizeof o.txt);
    for (int i = 0; adv && i + 1 < advLen;) {
        uint8_t l = adv[i];
        if (!l || i + 1 + l > advLen) break;
        uint8_t t = adv[i + 1];
        const uint8_t *v = adv + i + 2;
        int vl = l - 1;
        if (t == 0x01 && vl >= 1) o.adFlags = v[0];
        else if (t == 0x0A && vl >= 1) o.txp = (int8_t)v[0];
        else if ((t == 0x02 || t == 0x03) && vl >= 2)
            for (int k = 0; k + 1 < vl && o.nuuid < 6; k += 2) o.uuid[o.nuuid++] = v[k] | (v[k + 1] << 8);
        else if (t == 0x16 && vl >= 2 && o.nuuid < 6) o.uuid[o.nuuid++] = v[0] | (v[1] << 8);
        i += 1 + l;
    }
    push(o);
}

/* An access point a C5 survey line reported (an older scanner sends no
 * WDFRAME): what it carries, without the security or the IEs. */
void wdWifiSeen(const char *macs, const char *ssid, uint8_t ch, int8_t rssi)
{
    if (!wdOn()) return;
    WdObs o = {};
    o.kind = WD_WIFI;
    if (sscanf(macs, "%hhx:%hhx:%hhx:%hhx:%hhx:%hhx", &o.mac[0], &o.mac[1], &o.mac[2], &o.mac[3], &o.mac[4], &o.mac[5]) != 6)
        return;
    if (held(WD_WIFI, o.mac)) return;
    o.rssi = rssi;
    o.ch = ch;
    o.sec = 255;
    strlcpy(o.txt, ssid ? ssid : "", sizeof o.txt);
    push(o);
}

void wd154(const char *mac6, const char *eui, int8_t rssi, uint8_t ch, uint16_t pan, uint8_t lqi)
{
    if (!wdOn()) return;
    WdObs o = {};
    o.kind = WD_154;
    if (sscanf(mac6, "%hhx:%hhx:%hhx:%hhx:%hhx:%hhx", &o.mac[0], &o.mac[1], &o.mac[2], &o.mac[3], &o.mac[4], &o.mac[5]) != 6)
        return;
    if (held(WD_154, o.mac)) return;
    o.rssi = rssi;
    o.ch = ch;
    o.mfr = pan;                    /* 802.15.4: the PAN ID and the LQI ride in the BLE fields */
    o.appear = lqi;
    strlcpy(o.txt, eui ? eui : "", sizeof o.txt);
    push(o);
}

bool wdGpsFix(double &lat, double &lon, float &acc) { return gpsFixNow(lat, lon, acc); }

/* ------------------------------------------------------------ loop side */
static WdSeen *lookup(uint32_t key, bool &isNew)
{
    uint32_t s = key % WD_TABLE, oldest = s;
    for (int i = 0; i < 24; i++, s = (s + 1) % WD_TABLE) {
        if (seen[s].key == key) { isNew = false; return &seen[s]; }
        if (!seen[s].key) { isNew = true; seen[s].key = key; return &seen[s]; }
        if ((int32_t)(seen[oldest].lastMs - seen[s].lastMs) > 0) oldest = s;
    }
    isNew = true;
    seen[oldest] = { key, 0, 0, 0 };
    return &seen[oldest];
}

static void jsonStr(char *out, size_t cap, const char *s)
{
    size_t n = 0;
    for (; *s && n + 7 < cap; s++) {
        uint8_t c = (uint8_t)*s;
        if (c == '"' || c == '\\') out[n++] = '\\', out[n++] = c;
        else if (c < 0x20) n += snprintf(out + n, cap - n, "\\u%04x", c);
        else out[n++] = c;
    }
    out[n] = 0;
}

static const char *secName(uint8_t s)
{
    switch (s) {
    case 0: return "open";
    case 1: return "WEP";
    case 2: return "WPA";
    case 3: return "WPA2";
    case 4: return "WPA3";
    case 5: return "WPA2/WPA3";
    default: return "";
    }
}

static uint8_t packRec(const WdRec &r, uint8_t *b)
{
    const WdObs &o = r.o;
    uint8_t n = 14;
    b[1] = (o.kind & RF_KIND) | (r.isNew ? RF_NEW : 0) | (o.rnd ? RF_RND : 0) | (r.hasPos ? RF_POS : 0) |
           (r.phonePos ? RF_PHONE : 0);
    memcpy(b + 2, &r.ms, 4);
    memcpy(b + 6, o.mac, 6);
    b[12] = (uint8_t)o.rssi;
    b[13] = o.ch;
    if (o.kind == WD_WIFI) {
        uint8_t nv = o.nvend > 3 ? 3 : o.nvend;
        b[n++] = o.sec;
        b[n++] = o.wcap;
        b[n++] = o.rate;
        b[n++] = o.cc[0];
        b[n++] = o.cc[1];
        b[n++] = nv;
        memcpy(b + n, o.vend, nv * 3);
        n += nv * 3;
    } else if (o.kind == WD_BLE) {
        uint8_t nu = o.nuuid > 6 ? 6 : o.nuuid;
        if (o.hasMfr) {
            b[1] |= RF_MFR;
            memcpy(b + n, &o.mfr, 2);
            n += 2;
        }
        if (o.appear) {
            b[1] |= RF_APP;
            memcpy(b + n, &o.appear, 2);
            n += 2;
        }
        b[n++] = (uint8_t)o.txp;
        b[n++] = o.adFlags;
        b[n++] = nu;
        memcpy(b + n, o.uuid, nu * 2);
        n += nu * 2;
    } else {                                    /* 802.15.4: the PAN ID and the LQI */
        memcpy(b + n, &o.mfr, 2);
        n += 2;
        b[n++] = (uint8_t)o.appear;
    }
    uint8_t tl = (uint8_t)strnlen(o.txt, 32);
    b[n++] = tl;
    memcpy(b + n, o.txt, tl);
    n += tl;
    if (r.hasPos) {
        memcpy(b + n, &r.lat, 4);
        memcpy(b + n + 4, &r.lon, 4);
        memcpy(b + n + 8, &r.acc, 2);
        n += 10;
    }
    b[0] = n;
    return n;
}

static void unpackRec(const uint8_t *b, WdRec &r)
{
    memset(&r, 0, sizeof r);
    WdObs &o = r.o;
    uint8_t f = b[1], n = 14;
    o.kind = f & RF_KIND;
    r.isNew = f & RF_NEW;
    o.rnd = (f & RF_RND) ? 1 : 0;
    r.hasPos = f & RF_POS;
    r.phonePos = f & RF_PHONE;
    memcpy(&r.ms, b + 2, 4);
    memcpy(o.mac, b + 6, 6);
    o.rssi = (int8_t)b[12];
    o.ch = b[13];
    o.txp = 127;
    if (o.kind == WD_WIFI) {
        o.sec = b[n++];
        o.wcap = b[n++];
        o.rate = b[n++];
        o.cc[0] = b[n++];
        o.cc[1] = b[n++];
        o.nvend = b[n++];
        if (o.nvend > 3) o.nvend = 3;
        memcpy(o.vend, b + n, o.nvend * 3);
        n += o.nvend * 3;
    } else if (o.kind == WD_BLE) {
        o.hasMfr = f & RF_MFR;
        if (o.hasMfr) {
            memcpy(&o.mfr, b + n, 2);
            n += 2;
        }
        if (f & RF_APP) {
            memcpy(&o.appear, b + n, 2);
            n += 2;
        }
        o.txp = (int8_t)b[n++];
        o.adFlags = b[n++];
        o.nuuid = b[n++];
        if (o.nuuid > 6) o.nuuid = 6;
        memcpy(o.uuid, b + n, o.nuuid * 2);
        n += o.nuuid * 2;
    } else {
        memcpy(&o.mfr, b + n, 2);
        n += 2;
        o.appear = b[n++];
    }
    uint8_t tl = b[n++];
    if (tl > 32) tl = 32;
    memcpy(o.txt, b + n, tl);
    o.txt[tl] = 0;
    n += tl;
    if (r.hasPos) {
        memcpy(&r.lat, b + n, 4);
        memcpy(&r.lon, b + n + 4, 4);
        memcpy(&r.acc, b + n + 8, 2);
    }
}

/* Appends to a line being built; n past cap once it no longer fits. */
static void cat(char *out, size_t cap, size_t &n, const char *fmt, ...) __attribute__((format(printf, 4, 5)));
static void cat(char *out, size_t cap, size_t &n, const char *fmt, ...)
{
    if (n >= cap) return;
    va_list a;
    va_start(a, fmt);
    int k = vsnprintf(out + n, cap - n, fmt, a);
    va_end(a);
    n = k < 0 ? cap : n + (size_t)k;
}

/* One line from a record: live "WD {...}", or replayed "WDR {...}" with "age", the ms since
 * the Recon heard it. Every line ends with its boot id and number. Built in place, field by
 * field (the fields and their order as the wardriver always printed them), so the loop's
 * stack holds only the escaped name; 0 when it does not fit. */
static int fmtRec(char *out, size_t cap, const WdRec &r, uint32_t seq, bool replay, uint32_t ageMs)
{
    const WdObs &o = r.o;
    char mac[18], txt[200];
    const char *pre = replay ? "WDR" : "WD";
    size_t n = 0;
    snprintf(mac, sizeof mac, "%02X:%02X:%02X:%02X:%02X:%02X", o.mac[0], o.mac[1], o.mac[2], o.mac[3], o.mac[4], o.mac[5]);
    jsonStr(txt, sizeof txt, o.txt);
    if (o.kind == WD_WIFI) {
        const char *std = (o.wcap & 4) ? "ax" : (o.wcap & 2) ? "ac" : (o.wcap & 1) ? "n" : "";
        cat(out, cap, n,
            "%s {\"t\":\"wifi\",\"mac\":\"%s\",\"ssid\":\"%s\",\"ch\":%u,\"band\":\"%s\",\"rssi\":%d,\"sec\":\"%s\","
            "\"hidden\":%d,\"wps\":%d",
            pre, mac, txt, o.ch, o.ch > 14 ? "5g" : "2g", o.rssi, secName(o.sec), (o.wcap & 16) ? 1 : 0, (o.wcap & 8) ? 1 : 0);
        if (*std) cat(out, cap, n, ",\"std\":\"%s\"", std);
        if (o.rate) cat(out, cap, n, ",\"rate\":%u", o.rate / 2);
        if (o.cc[0] >= 'A' && o.cc[0] <= 'Z') cat(out, cap, n, ",\"cc\":\"%c%c\"", o.cc[0], o.cc[1]);
        if (o.nvend) {
            cat(out, cap, n, ",\"vend\":[");
            for (int v = 0; v < o.nvend; v++)
                cat(out, cap, n, "%s\"%02X%02X%02X\"", v ? "," : "", o.vend[3 * v], o.vend[3 * v + 1], o.vend[3 * v + 2]);
            cat(out, cap, n, "]");
        }
    } else if (o.kind == WD_154) {
        cat(out, cap, n, "%s {\"t\":\"154\",\"mac\":\"%s\",\"eui\":\"%s\",\"pan\":\"%04X\",\"ch\":%u,\"band\":\"154\",\"rssi\":%d,\"lqi\":%u",
            pre, mac, txt, o.mfr, o.ch, o.rssi, o.appear);
    } else {
        cat(out, cap, n, "%s {\"t\":\"ble\",\"mac\":\"%s\",\"name\":\"%s\",\"band\":\"ble\",\"rssi\":%d,\"rnd\":%d", pre, mac, txt,
            o.rssi, o.rnd);
        if (o.hasMfr) cat(out, cap, n, ",\"mfr\":%u", o.mfr);
        if (o.appear) cat(out, cap, n, ",\"app\":%u", o.appear);
        if (o.txp != 127) cat(out, cap, n, ",\"tx\":%d", o.txp);
        if (o.adFlags) cat(out, cap, n, ",\"fl\":%u", o.adFlags);
        if (o.nuuid) {
            cat(out, cap, n, ",\"svc\":[");
            for (int v = 0; v < o.nuuid; v++) cat(out, cap, n, "%s\"%04X\"", v ? "," : "", o.uuid[v]);
            cat(out, cap, n, "]");
        }
    }
    if (r.hasPos)
        cat(out, cap, n, ",\"lat\":%.7f,\"lon\":%.7f,\"acc\":%.1f,\"gsrc\":\"%s\"", r.lat / 1e7, r.lon / 1e7, r.acc / 10.0,
            r.phonePos ? "phone" : "onboard");
    cat(out, cap, n, ",\"new\":%d,\"boot\":\"%08lX\",\"seq\":%lu", r.isNew ? 1 : 0, (unsigned long)wdBoot(), (unsigned long)seq);
    if (replay) cat(out, cap, n, ",\"age\":%lu", (unsigned long)ageMs);
    cat(out, cap, n, "}\n");
    return n < cap ? (int)n : 0;
}

/* A sighting that passed the de-duplication: numbered, kept in the log, and printed live to
 * whoever listens (USB takes a line whole or not at all, rb_out.cpp, and so does the phone's
 * queue; one that missed it has it from the log). Before, a line went out only while USB had
 * room, so a computer on the port that was not reading kept every line from the phone too. */
static void wdKeep(const WdObs &o, bool isNew, uint32_t now)
{
    WdRec r;
    r.o = o;
    r.isNew = isNew;
    r.ms = now;
    double la, lo;
    float acc;
    GpsUse gu;
    r.hasPos = gpsFixNow(la, lo, acc, &gu);   /* where we are as it is heard, not at the last fix */
    r.phonePos = r.hasPos && gu == GPS_USE_PHONE;
    r.lat = r.hasPos ? (int32_t)lround(la * 1e7) : 0;
    r.lon = r.hasPos ? (int32_t)lround(lo * 1e7) : 0;
    r.acc = !r.hasPos || acc <= 0 ? 0 : acc >= 6553.0f ? 65530 : (uint16_t)lroundf(acc * 10);
    uint8_t b[WD_REC_MAX];
    uint32_t seq = logAdd(b, packRec(r, b));
    bool card = sdlog_wd != nullptr;              /* the card log takes every line */
    if (!Serial && !card) return;
    int n = fmtRec(s_line, WD_LINE_MAX, r, seq, false, 0);
    if (n && Serial) Serial.write((const uint8_t *)s_line, n);
    if (!card) return;
    WdSight s = { o.kind, o.mac, o.txt, o.ch, o.sec, o.wcap, o.rssi, o.rnd != 0, r.hasPos, r.lat / 1e7, r.lon / 1e7,
                  r.acc / 10.0f, (uint16_t)(o.kind == 2 && o.hasMfr ? o.mfr : 0) };
    sdlog_wd(s, n ? s_line : nullptr, n);
}

static void printRaw(const WdRaw &r)
{
    static const char *hx = "0123456789abcdef";
    char hex[sizeof r.data * 2 + 1];
    for (int i = 0; i < r.n; i++) hex[2 * i] = hx[r.data[i] >> 4], hex[2 * i + 1] = hx[r.data[i] & 15];
    hex[2 * r.n] = 0;
    auto m = [](char *o, const uint8_t *a) { snprintf(o, 18, "%02X:%02X:%02X:%02X:%02X:%02X", a[0], a[1], a[2], a[3], a[4], a[5]); };
    if (r.kind == WD_WIFI) {
        char a1[18], a2[18], a3[18];
        m(a1, r.data + 4), m(a2, r.data + 10), m(a3, r.data + 16);
        Serial.printf("RAW {\"t\":\"wifi\",\"st\":%u,\"ch\":%u,\"rssi\":%d,\"a1\":\"%s\",\"a2\":\"%s\",\"a3\":\"%s\","
                      "\"len\":%u,\"hex\":\"%s\"}\n", r.sub, r.ch, r.rssi, a1, a2, a3, r.len, hex);
    } else {
        char a[18];
        m(a, r.mac);
        Serial.printf("RAW {\"t\":\"ble\",\"mac\":\"%s\",\"rssi\":%d,\"rnd\":%u,\"len\":%u,\"hex\":\"%s\"}\n", a, r.rssi, r.rnd,
                      r.len, hex);
    }
}

/* ----------------------------------------------------------- over the mesh */
/* MESH_T_WD body, as ouispy-detector's: id(3) flags(1: bit0 position follows)
 * [lat i32 x1e7, lon i32 x1e7, acc u16 dm] count(1), then per sighting:
 * kind(1) mac(6) rssi(i8) ch(1) sec(1) bits(1) mfr(u16) len(1) text[len].
 * 802.15.4 sightings stay local (an older reader would print them as BLE). */
#define WD_MESH_BATCH_MS 500
#define WD_MESH_HOLD_MS  4000
#define WD_MESH_BODY_MAX 200

static uint8_t mb[WD_MESH_BODY_MAX];
static uint8_t mbLen, mbCount;
static uint32_t mbFirst, wdMeshSent, wdMeshDropped;

static void meshWdStart()
{
    meshSelfId(mb);
    double la, lo;
    float acc;
    mbLen = 4;
    mb[3] = 0;
    if (wdGpsFix(la, lo, acc)) {
        int32_t a = (int32_t)lround(la * 1e7), b = (int32_t)lround(lo * 1e7);
        uint16_t d = (uint16_t)min(65535.0f, acc * 10);
        memcpy(mb + 4, &a, 4);
        memcpy(mb + 8, &b, 4);
        memcpy(mb + 12, &d, 2);
        mb[3] = 1;
        mbLen = 14;
    }
    mbCount = 0;
    mb[mbLen++] = 0;
    mbFirst = millis();
}

static void meshWdFlush(bool force)
{
    if (!mbCount) return;
    uint32_t age = millis() - mbFirst;
    if (!force && age < WD_MESH_BATCH_MS) return;
    mb[(mb[3] & 1) ? 14 : 4] = mbCount;
    if (meshSendWd(mb, mbLen)) {
        wdMeshSent++;
    } else if (age < WD_MESH_HOLD_MS) {
        return;
    } else {
        wdMeshDropped += mbCount;
    }
    mbCount = 0;
    mbLen = 0;
}

static bool meshWdAdd(const WdObs &o, bool isNew)
{
    if (o.kind == WD_154 || !meshCfg.enabled) return false;
    uint8_t tl = (uint8_t)strnlen(o.txt, 32);
    uint8_t need = 15 + tl;
    if (mbCount && mbLen + need > WD_MESH_BODY_MAX) {
        meshWdFlush(true);
        if (mbCount) { wdMeshDropped++; return false; }
    }
    if (!mbCount) meshWdStart();
    uint8_t *r = mb + mbLen;
    r[0] = o.kind;
    memcpy(r + 1, o.mac, 6);
    r[7] = (uint8_t)o.rssi;
    r[8] = o.ch;
    r[9] = o.sec;
    r[10] = (isNew ? 1 : 0) | (o.rnd ? 2 : 0) | ((o.wcap & 16) ? 4 : 0) | ((o.wcap & 8) ? 8 : 0);
    uint16_t mf = o.hasMfr ? o.mfr : 0;
    memcpy(r + 11, &mf, 2);
    r[13] = tl;
    memcpy(r + 14, o.txt, tl);
    mbLen += 14 + tl;
    mbCount++;
    return true;
}

extern void wd_live_mesh(uint8_t kind, const uint8_t *mac, const char *txt, uint8_t ch, int8_t rssi, bool isNew, uint8_t sec,
                         const char *node, bool hasPos, double lat, double lon) __attribute__((weak));

/* Another wardriver's batch over the mesh: into the Recon's own lists (LIVE, WARDRIVE,
 * MAP, marked with that node) and out as WD lines (USB and the phone over Bluetooth). */
void wdFromMesh(const uint8_t *body, int len)
{
    if (len < 5) return;
    char node[7];
    snprintf(node, sizeof node, "%02X%02X%02X", body[0], body[1], body[2]);
    char loc[64] = "";
    int off = 4;
    bool hasPos = false;
    double plat = 0, plon = 0;
    if (body[3] & 1) {
        if (len < 15) return;
        int32_t a, b;
        uint16_t d;
        memcpy(&a, body + 4, 4);
        memcpy(&b, body + 8, 4);
        memcpy(&d, body + 12, 2);
        snprintf(loc, sizeof loc, ",\"lat\":%.7f,\"lon\":%.7f,\"acc\":%.1f", a / 1e7, b / 1e7, d / 10.0);
        hasPos = true;
        plat = a / 1e7;
        plon = b / 1e7;
        off = 14;
    }
    uint8_t count = body[off++];
    for (uint8_t i = 0; i < count && off + 14 <= len; i++) {
        const uint8_t *r = body + off;
        uint8_t tl = r[13];
        if (tl > 32 || off + 14 + tl > len) return;
        off += 14 + tl;
        char raw[33], txt[200], mac[18];
        memcpy(raw, r + 14, tl);
        raw[tl] = 0;
        if (wd_live_mesh && (r[0] == WD_WIFI || r[0] == WD_BLE))
            wd_live_mesh(r[0] == WD_WIFI ? 1 : 2, r + 1, raw, r[0] == WD_WIFI ? r[8] : 0, (int8_t)r[7], r[10] & 1,
                         r[0] == WD_WIFI ? r[9] : 255, node, hasPos, plat, plon);
        /* USB and the phone: the output tee (rb_out) takes care of a USB host not reading;
         * the old check of USB's room alone dropped every line for the phone. The card
         * log keeps them too. */
        if (!Serial && !sdlog_wd_mesh) continue;
        /* the line is built in the PSRAM line buffer (the wardriver's own, made now if it never ran) */
        if (!s_line) s_line = (char *)heap_caps_calloc(1, WD_LINE_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_line) continue;
        char *l = s_line;
        const size_t lcap = WD_LINE_MAX;
        jsonStr(txt, sizeof txt, raw);
        snprintf(mac, sizeof mac, "%02X:%02X:%02X:%02X:%02X:%02X", r[1], r[2], r[3], r[4], r[5], r[6]);
        int rssi = (int8_t)r[7];
        uint8_t bits = r[10];
        uint16_t mf;
        memcpy(&mf, r + 11, 2);
        int n = 0;
        if (r[0] == WD_WIFI) {
            n = snprintf(l, lcap,
                         "WD {\"t\":\"wifi\",\"mac\":\"%s\",\"ssid\":\"%s\",\"ch\":%u,\"rssi\":%d,\"sec\":\"%s\","
                         "\"hidden\":%d,\"wps\":%d%s,\"new\":%d,\"node\":\"%s\"}\n",
                         mac, txt, r[8], rssi, secName(r[9]), (bits & 4) ? 1 : 0, (bits & 8) ? 1 : 0, loc, bits & 1, node);
        } else if (r[0] == WD_BLE) {
            char mfr[16] = "";
            if (mf) snprintf(mfr, sizeof mfr, ",\"mfr\":%u", mf);
            n = snprintf(l, lcap,
                         "WD {\"t\":\"ble\",\"mac\":\"%s\",\"name\":\"%s\",\"rssi\":%d,\"rnd\":%d%s%s,\"new\":%d,\"node\":\"%s\"}\n",
                         mac, txt, rssi, (bits & 2) ? 1 : 0, mfr, loc, bits & 1, node);
        }
        if (n <= 0 || n >= (int)lcap) continue;
        if (Serial) Serial.write((const uint8_t *)l, (size_t)n);
        if (sdlog_wd_mesh) sdlog_wd_mesh(l, n);
    }
}

/* ------------------------------------------------------------ own BLE scan */
/* Only when the running mode scans no BLE (no mode, PCAP, MESH NODE): the
 * other modes feed rb_wd_nimble() from their own scans. */
static bool s_modeScansBle, s_ownScan;

/* The mesh detect (meshbridge/, md_bridge.cpp; weak: absent in every other image): its Bluetooth
 * Remote ID scan is this one, run whenever the mode scans no Bluetooth of its own, wardriver on or off. */
extern bool md_ble_rid(void) __attribute__((weak));
static bool mdScan(void) { return md_ble_rid && md_ble_rid(); }

class WdScanCb : public NimBLEAdvertisedDeviceCallbacks {
    void onResult(NimBLEAdvertisedDevice *d) override
    {
        /* a copy: getAddress() returns a temporary and getNative() points into it, so a pointer
         * kept past this line reads a dead stack slot (the mac below took it: a mirrored half) */
        const NimBLEAddress a = d->getAddress();
        const uint8_t *n = a.getNative();                 /* least significant byte first */
        uint8_t mac[6] = { n[5], n[4], n[3], n[2], n[1], n[0] };
        if (mdScan()) {                                   /* the mesh detect: every advert to the Remote ID decoder */
            uint8_t *pl = d->getPayload();
            if (pl) rb_rid_ble(pl, (int)d->getPayloadLength(), mac, (int8_t)d->getRSSI(), nullptr);
        }
        if (!wdOn()) return;                              /* running for the capture or the decoder alone */
        uint16_t mfr = 0;
        bool hasMfr = false;
        if (d->haveManufacturerData()) {
            std::string m = d->getManufacturerData();
            if (m.size() >= 2) hasMfr = true, mfr = (uint8_t)m[0] | ((uint8_t)m[1] << 8);
        }
        std::string name = d->haveName() ? d->getName() : std::string();
        wdBleAdvert(mac, d->getAddressType() == BLE_ADDR_RANDOM, (int8_t)d->getRSSI(), name.c_str(), hasMfr, mfr,
                    d->haveAppearance() ? d->getAppearance() : 0, d->getPayload(), (int)d->getPayloadLength());
    }
};
static WdScanCb s_scanCb;

static void ownScan(bool on)
{
    if (on == s_ownScan || !NimBLEDevice::getInitialized()) return;
    NimBLEScan *sc = NimBLEDevice::getScan();
    if (on) {
        sc->setAdvertisedDeviceCallbacks(&s_scanCb, true);
        sc->setActiveScan(true);           /* scan responses carry most names */
        sc->setInterval(100);
        /* 30 %: the S3's one 2.4 GHz radio is shared with the mesh (ESP-NOW) and the phone
         * link. At 90 % the mesh heard so little that its nodes kept timing out (offline,
         * joined, offline...) and their sightings trickled in. Devices advertise several
         * times a second, so a third of the air still catches them. */
        sc->setWindow(30);
        sc->setMaxResults(0);
        s_ownScan = sc->start(0, nullptr, false);
    } else {
        sc->stop();
        s_ownScan = false;
    }
}

/* ------------------------------------------------------------------ switch */
/* The Recon and the regular OUI SPY app build supply the Feed on first boot.
 * Other XIAO builds keep their own opt-in behavior. This fallback only applies
 * when there is no stored preference, including after a factory erase. */
#if defined(BOARD_OUISPY_XIAO) && !defined(RB_APP_FEED_DEFAULT)
#define WD_DEFAULT_ON false
#else
#define WD_DEFAULT_ON true
#endif

void wdBegin(const char *modeId)
{
    const char *id = modeId ? modeId : "";
    s_modeScansBle = !(id[0] == 0 || !strcmp(id, "pcap") || !strcmp(id, "mesh"));
    /* A mode change (live switch) hands the scan over: a mode that scans
     * sets its own callback, a stopping mode clears it. Forget ours, so we
     * never stop the mode's scan and re-arm our callback when we need it. */
    s_ownScan = false;
    bool on = wdSaved();
    if (on) alloc_buffers();
    s_on = on;
}

bool wdSaved()
{
    Preferences p;
    p.begin("wd", true);
    bool on = p.getBool("on", WD_DEFAULT_ON);
    p.end();
    return on;
}

void wdSet(bool on)
{
    if (on && !alloc_buffers()) on = false;
    s_on = on;
    Preferences p;
    p.begin("wd", false);
    p.putBool("on", on);
    p.end();
}

/* The Recon screen's wardrive list (blue_modes rb_live.cpp; weak: absent in other images). */
extern void wd_live_obs(uint8_t kind, const uint8_t *mac, const char *txt, uint8_t ch, int8_t rssi, bool isNew, uint8_t sec)
    __attribute__((weak));

static uint32_t s_lastStatusMs;

/* ------------------------------------------------------------- catching up */
/* `wd since`: the lines a phone missed, from the log, to the link that asked and no other
 * (a dashboard reading USB never asked for them), in slices from the loop: only while less
 * than 8 KB wait for the phone (16 KB free on USB) and at most 4 KB a pass, so live lines,
 * FPV frames and everything else the phone gets always go first. A link that goes ends it;
 * the app asks again once it is back. */
#define WD_RP_BLE_QUEUED (8 * 1024)
#define WD_RP_USB_FREE   (16 * 1024)
#define WD_RP_PASS       4096

static struct {
    uint8_t to;                         /* RBM_SRC_USB or RBM_SRC_BLE: who asked; 0: none */
    uint32_t next, last, at;            /* the next line to send, the last, where next starts */
    uint32_t from, sent, lost;
} s_rp;

static bool rpLinkUp() { return s_rp.to == RBM_SRC_BLE ? rb_ble_ready() : Serial.usb(); }

static bool rpRoom(size_t n)
{
    if (s_rp.to == RBM_SRC_BLE) return rb_ble_queued() < WD_RP_BLE_QUEUED && rb_ble_room() > n;
    return rb_out_usb_room() >= WD_RP_USB_FREE + n;
}

static void rpSend(const char *s, int n)
{
    if (n <= 0) return;
    if (s_rp.to == RBM_SRC_BLE) rb_ble_text((const uint8_t *)s, n);
    else rb_out_usb_packet((const uint8_t *)s, n);
}

#if defined(RB_QUAKE) && RB_QUAKE
/* The log in a ring of `size` bytes, its oldest record first. The loop only, as all that touches it. */
static bool logResize(uint32_t size)
{
    if (s_logUsed > size) return false;
    if (!s_logTail) {                         /* (in a row already: it stays where it is, or goes whole) */
        uint8_t *p = (uint8_t *)heap_caps_realloc(s_log, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!p) return false;
        s_log = p;
    } else {
        uint8_t *p = (uint8_t *)heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!p) return false;
        logGet(s_logTail, p, s_logUsed);
        for (uint32_t i = 0; i < WD_LOG_NIDX; i++) s_logIdx[i] = (s_logIdx[i] % s_size + s_size - s_logTail) % s_size;
        if (s_rp.to) s_rp.at = (s_rp.at + s_size - s_logTail) % s_size;
        heap_caps_free(s_log);
        s_log = p;
        s_logTail = 0;
    }
    s_logHead = s_logUsed % size;
    s_size = size;
    return true;
}

/* A big game needs the memory, and the log is mostly empty: it keeps all it holds and room for half a megabyte more
 * (some 12,000 lines), and has its full size again after the game. Said again and again: false is done once. */
void wdLogLend(bool lend)
{
    static uint32_t tried;
    if (!s_log) return;
    if (lend) {
        const uint32_t size = (s_logUsed + 512 * 1024 + 4095) & ~4095u;
        if (size + 64 * 1024 <= s_size) logResize(size);
    } else if (s_size < WD_LOG_BYTES && (!tried || millis() - tried > 5000)) tried = logResize(WD_LOG_BYTES) ? 0 : (millis() - 1) | 1;
}
#endif

static void rpTick()
{
    if (!s_rp.to) return;
    if (!rpLinkUp()) {
        s_rp.to = 0;
        return;
    }
    uint32_t budget = WD_RP_PASS;
    while (s_rp.next <= s_rp.last) {
        if (!s_log || s_rp.next < s_logOld) {          /* the log let them go meanwhile: counted */
            uint32_t keep = s_log && s_logOld <= s_rp.last ? s_logOld : s_rp.last + 1;
            s_rp.lost += keep - s_rp.next;
            s_rp.next = keep;
            s_rp.at = s_logTail;
            continue;
        }
        uint8_t len = s_log[s_rp.at];
        if (len < WD_REC_MIN || len > WD_REC_MAX) {       /* never written so: stop rather than send junk */
            s_rp.lost += s_rp.last + 1 - s_rp.next;
            s_rp.next = s_rp.last + 1;
            break;
        }
        if (!rpRoom(WD_LINE_MAX)) return;
        uint8_t b[WD_REC_MAX];
        WdRec r;
        logGet(s_rp.at, b, len);
        unpackRec(b, r);
        int n = fmtRec(s_line, WD_LINE_MAX, r, s_rp.next, true, millis() - r.ms);
        rpSend(s_line, n);
        s_rp.at = logNext(s_rp.at);
        s_rp.next++;
        s_rp.sent++;
        if ((uint32_t)n >= budget) return;
        budget -= n;
    }
    char d[160];
    if (!rpRoom(sizeof d)) return;                       /* the done line goes whole */
    int n = snprintf(d, sizeof d, "WDDONE {\"boot\":\"%08lX\",\"from\":%lu,\"to\":%lu,\"sent\":%lu,\"lost\":%lu}\n",
                     (unsigned long)wdBoot(), (unsigned long)s_rp.from, (unsigned long)s_rp.last, (unsigned long)s_rp.sent,
                     (unsigned long)s_rp.lost);
    rpSend(d, n);
    s_rp.to = 0;
}

/* wd since <boot|-> <seq> [<to>]: every kept line after seq (up to to), when boot is this
 * boot's id; every kept line of this boot when it is not (the Recon restarted since, or the
 * app never had one). The answer goes to the asking link alone:
 *   WDSINCE {"boot","from","to","n","lost","same"}   at once: what follows, and how many of
 *            the lines asked for the log no longer has (they are older than its oldest)
 *   WDR {...the WD line's fields...,"boot","seq","age"}   n of them, age = ms since heard
 *   WDDONE {"boot","from","to","sent","lost"}   after the last (lost counts any the log let
 *            go while the replay ran too)
 * A new `wd since` replaces one still running. */
static uint32_t lineNum(const char *s, bool &bad)       /* decimal, 0 to 4294967295 */
{
    char *e;
    unsigned long long v = strtoull(s, &e, 10);
    if (!isdigit((unsigned char)s[0]) || *e || v > 0xFFFFFFFFull) bad = true;
    return (uint32_t)v;
}

static void wdSince(const String &args)
{
    uint8_t src = rbmesh_console_src();
    if (src != RBM_SRC_USB && src != RBM_SRC_BLE) {
        Serial.println("ERR wd since: asked over USB or Bluetooth only");
        return;
    }
    char tb[12] = "", ts[12] = "", tt[12] = "";
    int k = sscanf(args.c_str(), " %11s %11s %11s", tb, ts, tt);
    bool anyBoot = !strcmp(tb, "-");
    char *e = nullptr;
    uint32_t boot = anyBoot ? 0 : strtoul(tb, &e, 16);
    bool bad = k < 2 || (!anyBoot && (!*tb || *e || strlen(tb) > 8));
    uint32_t seq = lineNum(ts, bad), hi = s_seq;
    if (k > 2) {
        uint32_t to = lineNum(tt, bad);
        if (to < hi) hi = to;
    }
    if (bad) {
        Serial.println("ERR wd since: wd since <boot|-> <seq> [<to>]");
        return;
    }
    bool same = !anyBoot && boot == wdBoot();
    uint64_t want = same ? (uint64_t)seq + 1 : 1;
    uint64_t from = want > s_logOld ? want : s_logOld;
    if (from > (uint64_t)hi + 1) from = (uint64_t)hi + 1;
    uint32_t lost = from > want ? (uint32_t)(from - want) : 0;
    uint32_t n = hi >= from ? (uint32_t)(hi - from + 1) : 0;
    s_rp = {};
    s_rp.to = src;
    s_rp.from = s_rp.next = (uint32_t)from;
    s_rp.last = hi;
    s_rp.lost = lost;
    if (n) s_rp.at = logFind(s_rp.next);
    char l[200];
    int len = snprintf(l, sizeof l, "WDSINCE {\"boot\":\"%08lX\",\"from\":%lu,\"to\":%lu,\"n\":%lu,\"lost\":%lu,\"same\":%d}\n",
                       (unsigned long)wdBoot(), (unsigned long)s_rp.from, (unsigned long)hi, (unsigned long)n,
                       (unsigned long)lost, same ? 1 : 0);
    rpSend(l, len);
}

void wdLoop()
{
    /* the own BLE scan follows the switch (retried: NimBLE may come up late) */
    static uint32_t s_scanMs;
    if (millis() - s_scanMs > 2000) {
        s_scanMs = millis();
        ownScan((wdOn() || wdCapturing() || mdScan()) && !s_modeScansBle);
    }
    rpTick();                            /* a catch-up runs with the wardriver off too */
    if (!s_ready) return;
    for (int i = 0; i < 12; i++) {
        WdObs o;
        portENTER_CRITICAL(&wdMux);
        bool any = rTail != rHead;
        if (any) o = ring[rTail], rTail = (rTail + 1) % WD_RING;
        portEXIT_CRITICAL(&wdMux);
        if (!any) break;
        bool isNew;
        WdSeen *s = lookup(macKey(o.kind, o.mac), isNew);
        uint32_t now = millis();
        if (isNew) (o.kind == WD_WIFI ? nWifi : o.kind == WD_BLE ? nBle : nZb)++;
        if (!isNew && now - s->lastMs < WD_REPEAT_MS && o.rssi < s->lastRssi + WD_STRONGER_DB) continue;
        s->lastMs = now;
        s->lastRssi = o.rssi;
        wdKeep(o, isNew, now);                           /* numbered, kept for a catch-up, printed live */
        if (wd_live_obs) wd_live_obs(o.kind, o.mac, o.txt, o.ch, o.rssi, isNew, o.sec);   /* the Recon screen's live list */
        if (isNew || now - s->meshMs >= WD_REPEAT_MS)
            if (meshWdAdd(o, isNew)) s->meshMs = now;
    }
    meshWdFlush(false);
    for (int i = 0; i < 6; i++) {
        WdRaw r;
        portENTER_CRITICAL(&wdMux);
        bool any = qTail != qHead;
        if (any) r = rawRing[qTail], qTail = (qTail + 1) % WD_RAW_RING;
        portEXIT_CRITICAL(&wdMux);
        if (!any) break;
        if (Serial && Serial.availableForWrite() > 300) printRaw(r);
    }
    (void)s_lastStatusMs;
}

/* ------------------------------------------------------------ channel plan */
static uint16_t chMask;   /* bit n = channel n (1..13); 0 = not loaded */
static const uint16_t CH_ALL = 0x3FFE, CH_DEFAULT = 0x3FFE;   /* the Recon hops 1-13 */

static uint16_t mask()
{
    if (!chMask) {
        Preferences p;
        p.begin("wd", true);
        chMask = p.getUShort("ch", CH_DEFAULT) & CH_ALL;
        p.end();
        if (!chMask) chMask = CH_DEFAULT;
    }
    return chMask;
}

uint16_t wdMask2g() { return mask() >> 1; }

void wdChannelsText(char *out, size_t cap)
{
    size_t n = 0;
    out[0] = 0;
    uint16_t m = mask();
    for (int c = 1; c <= 13; c++) {
        if (!(m & (1 << c))) continue;
        int e = c;
        while (e < 13 && (m & (1 << (e + 1)))) e++;
        n += snprintf(out + n, cap > n ? cap - n : 0, "%s%d", n ? "," : "", c);
        if (e > c) n += snprintf(out + n, cap > n ? cap - n : 0, "%s%d", e > c + 1 ? "-" : ",", e);
        c = e;
    }
}

static uint16_t parseChannels(String s)
{
    s.trim();
    if (s == "all") return CH_ALL;
    uint16_t m = 0;
    while (s.length()) {
        int comma = s.indexOf(',');
        String part = comma < 0 ? s : s.substring(0, comma);
        s = comma < 0 ? String("") : s.substring(comma + 1);
        part.trim();
        int dash = part.indexOf('-');
        int a = (dash < 0 ? part : part.substring(0, dash)).toInt();
        int b = dash < 0 ? a : part.substring(dash + 1).toInt();
        if (a < 1 || b > 13 || a > b) return 0;
        for (int c = a; c <= b; c++) m |= 1 << c;
    }
    return m;
}

static void saveMask(uint16_t m)
{
    chMask = m;
    Preferences p;
    p.begin("wd", false);
    p.putUShort("ch", m);
    p.end();
}

/* MESH_CMD_WARDRIVE payload: u8 switch (Recon: 1 on, 0 off, 255 keep), u8 raw
 * (255 keep), u16 le channel mask (0 keep). */
bool wdMeshPayload(const String &words, uint8_t out[4])
{
    out[0] = out[1] = 255, out[2] = out[3] = 0;
    String w = words;
    w.trim();
    if (w == "on" || w == "off") out[0] = w == "on";
    else if (w == "raw on" || w == "raw off") out[1] = w == "raw on";
    else if (w.startsWith("ch ")) {
        uint16_t m = parseChannels(w.substring(3));
        if (!m) return false;
        out[2] = m & 0xFF, out[3] = m >> 8;
    } else return false;
    return true;
}

bool wdApplyMesh(const uint8_t *p, uint16_t len)
{
    if (len < 4) return false;
    uint16_t m = p[2] | (p[3] << 8);
    if (m & ~CH_ALL) return false;
    if (p[0] == 0 || p[0] == 1) wdSet(p[0] == 1);
    if (m) saveMask(m);
    if (p[1] != 255) rawOn = p[1] == 1;
    return true;
}

static void printStatus(void)
{
    char c5[16] = "none", ch[40];
    uint16_t col;
    if (coscan_summary) {
        coscan_summary(c5, sizeof c5, &col);
        const char *v = !strcmp(c5, "FPV") || !strcmp(c5, "TO SCAN") ? "fpv" : !strcmp(c5, "NO LINK") ? "none" : "scan";
        strlcpy(c5, v, sizeof c5);
    }
    wdChannelsText(ch, sizeof ch);
    /* the log: this boot's id, the newest line's number, how many lines it keeps and how far
     * back they go, its size, and the lines a catch-up still has to send */
    uint32_t kept = s_seq >= s_logOld ? s_seq - s_logOld + 1 : 0;
    uint32_t left = s_rp.to && s_rp.next <= s_rp.last ? s_rp.last - s_rp.next + 1 : 0;
    Serial.printf("WDST {\"on\":%s,\"wifi\":%lu,\"ble\":%lu,\"zb\":%lu,\"gps\":%s,\"fix\":%s,\"sats\":%d,\"gsrc\":\"%s\",\"c5\":\"%s\","
                  "\"ch\":\"%s\",\"raw\":%s,\"mesh_sent\":%lu,\"mesh_dropped\":%lu,\"dropped\":%lu,"
                  "\"boot\":\"%08lX\",\"seq\":%lu,\"kept\":%lu,\"span_s\":%lu,\"log_kb\":%lu,\"replay\":%lu}\n",
                  wdOn() ? "true" : "false", (unsigned long)nWifi, (unsigned long)nBle, (unsigned long)nZb,
                  gpsOnboardPresent() ? "true" : "false", gpsUse() != GPS_USE_NONE ? "true" : "false", gpsSats(),
                  gpsUseName(gpsUse()), c5, ch, rawOn ? "true" : "false",
                  (unsigned long)wdMeshSent, (unsigned long)wdMeshDropped, (unsigned long)dropped,
                  (unsigned long)wdBoot(), (unsigned long)s_seq, (unsigned long)kept, (unsigned long)logSpanS(),
                  (unsigned long)(s_log ? s_logUsed / 1024 : 0), (unsigned long)left);
}

bool wdConsole(const String &verb, const String &arg)
{
    if (verb != "wd") return false;
    if (arg == "since" || arg.startsWith("since ")) {
        wdSince(arg.substring(5));                       /* its own lines, to the asker: no WDST */
        return true;
    }
    if (arg == "on" || arg == "off") {
        wdSet(arg == "on");
        Serial.printf("OK wd %s\n", wdOn() ? "on" : "off");
    } else if (arg.startsWith("ch")) {
        String spec = arg.substring(2);
        spec.trim();
        if (spec.length()) {
            uint16_t m = parseChannels(spec);
            if (!m) {
                Serial.println("ERR usage: wd ch all | 6 | 1-6 | 1,6,11");
                return true;
            }
            saveMask(m);
        }
        char t[40];
        wdChannelsText(t, sizeof t);
        Serial.printf("OK wd ch %s\n", t);
    } else if (arg == "raw on" || arg == "raw off") {
        rawOn = arg == "raw on";
        Serial.printf("OK wd raw %s\n", rawOn ? "on" : "off");
    } else if (arg.length()) {
        Serial.println("ERR usage: wd [on|off|raw on|off|ch all|6|1-6|1,6,11|since <boot> <seq> [<to>]]");
        return true;
    }
    printStatus();
    return true;
}

uint32_t wdWifiCount() { return nWifi; }
uint32_t wdBleCount() { return nBle; }
uint32_t wdZbCount() { return nZb; }
