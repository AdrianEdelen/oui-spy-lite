/*
 * rb_detlog.cpp - the catch log and `det since`. See rb_detlog.h.
 *
 * The ring, its index and the catch-up are the wardrive's (rb_wardrive.cpp), for catches:
 * the records are packed in a PSRAM byte ring, every 64th one's place noted in an index, and
 * the live line is printed from the record, so a replayed one reads exactly the same.
 */
#include "rb_detlog.h"

#include <esp_heap_caps.h>
#include <stdarg.h>
#include <string.h>

#include "rb_ble.h"
#include "rb_gps.h"
#include "rb_mesh.h"
#include "rb_pace.h"
#include "rb_wardrive.h"
#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console */

#define DL_LOG_BYTES  (512 * 1024)
#define DL_BLOCK      64              /* the index notes where every 64th catch starts */
#define DL_REC_MIN    14              /* the shortest record: a detection with an empty MAC, no match, desc or fix */
#define DL_REC_MAX    160             /* the longest: a drone report with its extension, 159 */
#define DL_NIDX       (DL_LOG_BYTES / DL_REC_MIN / DL_BLOCK + 2)   /* more blocks than the log can hold */
#if defined(RB_QUAKE) && RB_QUAKE
static uint32_t s_size = DL_LOG_BYTES;       /* less while a game has the empty part (detlogLend) */
#define LOG_NOW s_size
#else
#define LOG_NOW DL_LOG_BYTES
#endif
#define DL_RETRY_MS   60000UL
#define DL_RID_BODY   109             /* rid.h RID_BODY_LEN */
#define DL_RID_WIRE   153             /* rid.h RID_WIRE_LEN: with the extension */
#define DL_RID_EVERY  5000UL          /* a drone that sits still: one report kept this often */
#define DL_RID_MOVING 800UL           /* one that moves: each fix of one sending once a second (its path
                                         after the link was down, a fix's arrival a little early or late);
                                         about one in eight of a faster one's lines (ten a second) */
#define DL_RID_SEEN   16              /* drones the thinning remembers */

/* record byte 1: what it is, and a detection's flags */
enum : uint8_t { K_DET = 1, K_RID = 2, K_MASK = 3, F_WIFI = 4, F_POS = 8, F_PHONE = 16, F_MACTXT = 32 };
/* a drone report's "has" bits (rid.cpp H_*) */
enum : uint8_t { H_BASIC = 1, H_LOC = 2, H_SYS = 4, H_OP = 8, H_SELF = 16 };

/* A detection as kept. A record:
 *   len(1) kind|flags(1) ms(4), then
 *   mac(6) (or, with F_MACTXT, len(1) and the text as reported) node(3) type(1) rssi(1)
 *   [lat(i32, 1e-7 deg) lon(i32) acc(u16, dm)] with F_POS
 *   matchlen(1) match desclen(1) desc
 * A drone report: len(1) kind(1) ms(4), then its wire body (109, or 153 with the extension). */
struct Det {
    char mac[18];
    char node[7];
    char match[19];
    char desc[64];
    int8_t rssi;
    uint8_t type;
    bool wifi, hasPos, phonePos;
    int32_t lat, lon;                 /* 1e-7 degrees */
    uint16_t acc;                     /* decimetres */
};

static uint8_t *s_log;                /* PSRAM: the records */
static uint32_t *s_idx;               /* PSRAM: where every 64th catch starts */
static char *s_line;                  /* a line being printed (PSRAM, else the heap) */
static uint32_t s_head, s_tail, s_used;
static uint32_t s_seq;                /* the newest catch's number, 0 before the first */
static uint32_t s_old = 1;            /* the oldest catch still kept (s_seq + 1: none) */
static uint32_t s_retryAt;

uint32_t detlogBoot(void) { return wdBoot(); }
uint32_t detlogSeq(void) { return s_seq; }

const char *detlogTypeCode(uint8_t t)
{
    /* 12, SENSE: a mesh sensor's detection (sense_core.h SENSE_DTYPE: someone the radar sees) */
    static const char *k[] = {"OUI", "MAC", "CID", "SVC", "NAME", "META", "PROBE", "BEACON", "UUID", "MFR", "PFX", "PAT", "SENSE"};
    return t < sizeof(k) / sizeof(k[0]) ? k[t] : "OUI";
}

static char *lineBuf(void)
{
    if (!s_line) s_line = (char *)heap_caps_malloc(DL_LINE_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_line) s_line = (char *)malloc(DL_LINE_MAX);
    return s_line;
}

static bool logAlloc(void)
{
    static bool said;
    if (s_log) return true;
    if (s_retryAt && (int32_t)(millis() - s_retryAt) < 0) return false;
    s_log = (uint8_t *)heap_caps_malloc(DL_LOG_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_idx = (uint32_t *)heap_caps_malloc(DL_NIDX * sizeof(uint32_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_log || !s_idx) {
        heap_caps_free(s_log);
        heap_caps_free(s_idx);
        s_log = nullptr;
        s_idx = nullptr;
        s_retryAt = (millis() + DL_RETRY_MS) | 1;
        if (!said) Serial.println("[DET] no PSRAM for the catch log: catches go out live only (tried again each minute)");
        said = true;
        return false;
    }
    said = false;
    s_head = s_tail = s_used = 0;
#if defined(RB_QUAKE) && RB_QUAKE
    s_size = DL_LOG_BYTES;
#endif
    s_old = s_seq + 1;
    return true;
}

void detlogRelease(void)
{
    if (!s_log) return;
    heap_caps_free(s_log);
    heap_caps_free(s_idx);
    s_log = nullptr;
    s_idx = nullptr;
    s_head = s_tail = s_used = 0;
    s_old = s_seq + 1;
    s_retryAt = (millis() + DL_RETRY_MS) | 1;
    Serial.println("[DET] catch log freed for a firmware update: the catches it held can no longer be replayed");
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

/* The next catch's number, its record kept when there is a log (the oldest go when full). */
static uint32_t logAdd(const uint8_t *rec, uint8_t n)
{
    if (!s_log) logAlloc();
    uint32_t seq = ++s_seq;
    if (!s_log) {
        s_old = seq + 1;
        return seq;
    }
    while (s_used + n > LOG_NOW) {
        uint8_t l = s_log[s_tail];
        s_tail = (s_tail + l) % LOG_NOW;
        s_used -= l;
        s_old++;
    }
    if (seq % DL_BLOCK == 0) s_idx[(seq / DL_BLOCK) % DL_NIDX] = s_head;
    logPut(s_head, rec, n);
    s_head = (s_head + n) % LOG_NOW;
    s_used += n;
    return seq;
}

/* Where kept catch seq (s_old <= seq <= s_seq) starts: from the index, then at most 63
 * records on (the log never holds as many catches as the index has blocks). */
static uint32_t logFind(uint32_t seq)
{
    uint32_t b = seq - seq % DL_BLOCK, at, cur;
    if (b && b >= s_old) {
        at = s_idx[(b / DL_BLOCK) % DL_NIDX];
        cur = b;
    } else {
        at = s_tail;
        cur = s_old;
    }
    for (; cur < seq; cur++) at = logNext(at);
    return at;
}

static uint32_t logSpanS(void)
{
    if (!s_log || s_seq < s_old) return 0;
    uint32_t ms;
    logGet((s_tail + 2) % LOG_NOW, (uint8_t *)&ms, 4);
    return (millis() - ms) / 1000;
}

/* --------------------------------------------------------------------- records */
static void put32(uint8_t *&p, uint32_t v) { memcpy(p, &v, 4); p += 4; }
static uint32_t get32(const uint8_t *&p) { uint32_t v; memcpy(&v, p, 4); p += 4; return v; }

static int hexv(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* "AA:BB:CC:DD:EE:FF" (any case) into 6 bytes; false when it is not one. */
static bool macBytes(const char *s, uint8_t out[6])
{
    for (int i = 0; i < 6; i++) {
        int a = hexv(s[3 * i]), b = a < 0 ? -1 : hexv(s[3 * i + 1]);
        if (b < 0 || (i < 5 && s[3 * i + 2] != ':')) return false;
        out[i] = (uint8_t)(a << 4 | b);
    }
    return s[17] == 0;
}

static uint8_t packDet(uint8_t *r, const Det &d, uint32_t ms)
{
    uint8_t *p = r + 2;
    uint8_t flags = K_DET | (d.wifi ? F_WIFI : 0) | (d.hasPos ? F_POS : 0) | (d.phonePos ? F_PHONE : 0);
    put32(p, ms);
    uint8_t mac[6];
    if (macBytes(d.mac, mac)) {
        memcpy(p, mac, 6);
        p += 6;
    } else {
        flags |= F_MACTXT;
        uint8_t n = (uint8_t)strnlen(d.mac, 17);
        *p++ = n;
        memcpy(p, d.mac, n);
        p += n;
    }
    for (int i = 0; i < 3; i++) {
        int a = hexv(d.node[2 * i]), b = a < 0 ? -1 : hexv(d.node[2 * i + 1]);
        *p++ = b < 0 ? 0 : (uint8_t)(a << 4 | b);
    }
    *p++ = d.type;
    *p++ = (uint8_t)d.rssi;
    if (d.hasPos) {
        put32(p, (uint32_t)d.lat);
        put32(p, (uint32_t)d.lon);
        memcpy(p, &d.acc, 2);
        p += 2;
    }
    uint8_t ml = (uint8_t)strnlen(d.match, 18), dl = (uint8_t)strnlen(d.desc, 63);
    *p++ = ml;
    memcpy(p, d.match, ml);
    p += ml;
    *p++ = dl;
    memcpy(p, d.desc, dl);
    p += dl;
    r[0] = (uint8_t)(p - r);
    r[1] = flags;
    return r[0];
}

static void unpackDet(const uint8_t *r, Det &d, uint32_t &ms)
{
    memset(&d, 0, sizeof d);
    uint8_t flags = r[1];
    const uint8_t *p = r + 2;
    ms = get32(p);
    if (flags & F_MACTXT) {
        uint8_t n = *p++;
        if (n > 17) n = 17;
        memcpy(d.mac, p, n);
        p += n;
    } else {
        snprintf(d.mac, sizeof d.mac, "%02X:%02X:%02X:%02X:%02X:%02X", p[0], p[1], p[2], p[3], p[4], p[5]);
        p += 6;
    }
    snprintf(d.node, sizeof d.node, "%02X%02X%02X", p[0], p[1], p[2]);
    p += 3;
    d.type = *p++;
    d.rssi = (int8_t)*p++;
    d.wifi = flags & F_WIFI;
    d.hasPos = flags & F_POS;
    d.phonePos = flags & F_PHONE;
    if (d.hasPos) {
        d.lat = (int32_t)get32(p);
        d.lon = (int32_t)get32(p);
        memcpy(&d.acc, p, 2);
        p += 2;
    }
    uint8_t ml = *p++;
    if (ml > 18) ml = 18;
    memcpy(d.match, p, ml);
    p += ml;
    uint8_t dl = *p++;
    if (dl > 63) dl = 63;
    memcpy(d.desc, p, dl);
}

/* ----------------------------------------------------------------------- lines */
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

/* A detection's text as its line always had it (rb_mesh.cpp jsonEsc): '"' and '\' escaped,
 * a control byte a space. */
static void detEsc(char *out, size_t cap, const char *s)
{
    size_t n = 0;
    for (; *s && n + 3 < cap; s++) {
        char c = *s;
        if (c == '"' || c == '\\') out[n++] = '\\', out[n++] = c;
        else if ((uint8_t)c < 0x20) out[n++] = ' ';
        else out[n++] = c;
    }
    out[n] = 0;
}

/* A drone's text as its RID line always had it (rid.cpp jsonStr): '"' and '\' escaped, any
 * byte outside printable ASCII a '?', at most max of them. */
static void ridEsc(char *out, size_t cap, const uint8_t *s, int max)
{
    size_t n = 0;
    for (int i = 0; i < max && s[i] && n + 3 < cap; i++) {
        uint8_t c = s[i];
        if (c == '"' || c == '\\') out[n++] = '\\', out[n++] = (char)c;
        else if (c < 0x20 || c > 0x7E) out[n++] = '?';
        else out[n++] = (char)c;
    }
    out[n] = 0;
}

/* A detection's line: live "{...}" (an update with "upd":1), or replayed "DETR {"t":"det",...}"
 * with "age". The fields and their order are the ones the line always had; a kept catch adds
 * its boot id and number. 0 when it does not fit. */
static int fmtDet(char *out, size_t cap, const Det &d, bool update, uint32_t seq, bool replay, uint32_t ageMs)
{
    char m[40], ds[130];
    detEsc(m, sizeof m, d.match);
    detEsc(ds, sizeof ds, d.desc);
    size_t n = 0;
    cat(out, cap, n,
        "%s{%s\"mac\":\"%s\",\"alias\":\"\",\"rssi\":%d,\"type\":\"%s\",\"match\":\"%s\",\"desc\":\"%s\",\"node\":\"%s\","
        "\"dom\":\"%s\"",
        replay ? "DETR " : "", replay ? "\"t\":\"det\"," : "", d.mac, d.rssi, detlogTypeCode(d.type), m, ds, d.node,
        d.wifi ? "wifi" : "ble");
    if (update) cat(out, cap, n, ",\"upd\":1");
    if (d.hasPos)
        cat(out, cap, n, ",\"lat\":%.7f,\"lon\":%.7f,\"acc\":%.1f,\"gsrc\":\"%s\"", d.lat / 1e7, d.lon / 1e7, d.acc / 10.0,
            d.phonePos ? "phone" : "onboard");
    if (seq) cat(out, cap, n, ",\"boot\":\"%08lX\",\"seq\":%lu", (unsigned long)detlogBoot(), (unsigned long)seq);
    if (replay) cat(out, cap, n, ",\"age\":%lu", (unsigned long)ageMs);
    cat(out, cap, n, "}\n");
    return n < cap ? (int)n : 0;
}

static int16_t rd16(const uint8_t *&p) { int16_t v = (int16_t)(p[0] | (p[1] << 8)); p += 2; return v; }
static int32_t rd32(const uint8_t *&p)
{
    int32_t v = (int32_t)(p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24));
    p += 4;
    return v;
}

int detlogRidLine(char *out, size_t cap, const uint8_t *b, int len, uint32_t seq, bool replay, uint32_t ageMs)
{
    const uint8_t *p = b;
    char node[7], mac[18];
    snprintf(node, sizeof node, "%02X%02X%02X", p[0], p[1], p[2]);
    p += 3;
    int8_t rssi = (int8_t)*p++;
    uint8_t src = *p++, has = *p++;
    snprintf(mac, sizeof mac, "%02x:%02x:%02x:%02x:%02x:%02x", p[0], p[1], p[2], p[3], p[4], p[5]);
    p += 6;
    double lat = rd32(p) / 1e7;
    double lon = rd32(p) / 1e7;
    int altGeo = rd16(p);
    int altBaro = rd16(p);
    int height = rd16(p);
    float speed = (uint16_t)rd16(p) / 100.0f;
    float vspeed = rd16(p) / 100.0f;
    float dir = (uint16_t)rd16(p) / 10.0f;
    uint8_t status = *p++, uaType = *p++, idType = *p++, opLoc = *p++;
    double plat = rd32(p) / 1e7;
    double plon = rd32(p) / 1e7;
    int palt = rd16(p);
    const uint8_t *id = p, *opId = p + 20, *desc = p + 40;
    static const char *srcs[] = {"wifi", "nan", "ble", "lora"};   /* lora: put in from a Meshtastic link (bridge_core.h) */
    char t[50];
    size_t n = 0;
    cat(out, cap, n, "%s{%s\"mac\":\"%s\",\"node\":\"%s\",\"rssi\":%d,\"src\":\"%s\"", replay ? "DETR " : "RID ",
        replay ? "\"t\":\"rid\"," : "", mac, node, rssi, src < 4 ? srcs[src] : "?");
    if (has & H_BASIC) {
        ridEsc(t, sizeof t, id, 20);
        cat(out, cap, n, ",\"id\":\"%s\",\"idt\":%u,\"uat\":%u", t, idType, uaType);
    }
    if (has & H_LOC)
        cat(out, cap, n, ",\"lat\":%.7f,\"lon\":%.7f,\"alt\":%d,\"altb\":%d,\"hagl\":%d,\"spd\":%.2f,\"vspd\":%.2f,\"hdg\":%.1f,\"st\":%u",
            lat, lon, altGeo, altBaro, height, (double)speed, (double)vspeed, (double)dir, status);
    if (has & H_SYS) cat(out, cap, n, ",\"plat\":%.7f,\"plon\":%.7f,\"palt\":%d,\"ploc\":%u", plat, plon, palt, opLoc);
    if (has & H_OP) {
        ridEsc(t, sizeof t, opId, 20);
        cat(out, cap, n, ",\"op\":\"%s\"", t);
    }
    if (has & H_SELF) {
        ridEsc(t, sizeof t, desc, 23);
        cat(out, cap, n, ",\"desc\":\"%s\"", t);
    }
    /* the extension (ouispy-detector rid.cpp printBody): each field only when the drone sent it */
    const uint8_t *x = b + DL_RID_BODY;
    if (len >= DL_RID_WIRE && x[0] == 1) {
        x++;
        uint8_t href = *x++, a1 = *x++, a2 = *x++;
        uint16_t fts = (uint16_t)rd16(x);
        uint8_t tsAcc = *x++, cls = *x++, eu = *x++;
        uint16_t acnt = (uint16_t)rd16(x), arad = (uint16_t)rd16(x);
        int aceil = rd16(x), aflr = rd16(x);
        uint32_t sts = (uint32_t)rd32(x);
        uint8_t opt = *x++, idt2 = *x++, auth = *x++;
        const uint8_t *id2 = x;
        if (has & H_LOC) {
            cat(out, cap, n, ",\"href\":%u", href);
            if (a1 & 0x0F) cat(out, cap, n, ",\"hacc\":%u", a1 & 0x0F);
            if (a1 >> 4) cat(out, cap, n, ",\"vacc\":%u", a1 >> 4);
            if (a2 & 0x0F) cat(out, cap, n, ",\"bacc\":%u", a2 & 0x0F);
            if (a2 >> 4) cat(out, cap, n, ",\"sacc\":%u", a2 >> 4);
            if (fts != 0xFFFF) cat(out, cap, n, ",\"fts\":%.1f", fts / 10.0);
            if (tsAcc) cat(out, cap, n, ",\"tsacc\":%u", tsAcc);
        }
        if (has & H_SYS) {
            cat(out, cap, n, ",\"cls\":%u", cls);
            if (cls == 1) cat(out, cap, n, ",\"cat\":%u,\"ecls\":%u", eu & 0x0F, eu >> 4);
            if (acnt > 1 || arad) cat(out, cap, n, ",\"acnt\":%u,\"arad\":%u", acnt, arad);
            if (aceil > -1000) cat(out, cap, n, ",\"aceil\":%d", aceil);
            if (aflr > -1000) cat(out, cap, n, ",\"aflr\":%d", aflr);
            if (sts) cat(out, cap, n, ",\"sts\":%lu", (unsigned long)(sts + 1546300800UL));
        }
        if (has & H_OP) cat(out, cap, n, ",\"opt\":%u", opt);
        if (id2[0]) {
            ridEsc(t, sizeof t, id2, 20);
            cat(out, cap, n, ",\"id2\":\"%s\",\"idt2\":%u", t, idt2);
        }
        if (auth != 0xFF) cat(out, cap, n, ",\"auth\":%u", auth);
    }
    if (seq) cat(out, cap, n, ",\"boot\":\"%08lX\",\"seq\":%lu", (unsigned long)detlogBoot(), (unsigned long)seq);
    if (replay) cat(out, cap, n, ",\"age\":%lu", (unsigned long)ageMs);
    cat(out, cap, n, "}\n");
    return n < cap ? (int)n : 0;
}

static void printLine(const char *s, int n)
{
    if (n > 0) Serial.write((const uint8_t *)s, (size_t)n);
}

/* ----------------------------------------------------------------- the catches */
uint32_t detlogDetection(const char *mac, const char *node, const char *match, const char *desc, int rssi,
                         uint8_t type, bool wifi, bool update, bool own, bool print)
{
    Det d;
    memset(&d, 0, sizeof d);
    snprintf(d.mac, sizeof d.mac, "%s", mac ? mac : "");
    for (char *c = d.mac; *c; c++) *c = (char)toupper((unsigned char)*c);
    snprintf(d.node, sizeof d.node, "%s", node ? node : "");
    snprintf(d.match, sizeof d.match, "%s", match ? match : "");
    snprintf(d.desc, sizeof d.desc, "%s", desc ? desc : "");
    d.rssi = (int8_t)(rssi < -128 ? -128 : rssi > 127 ? 127 : rssi);
    d.type = type;
    d.wifi = wifi;
    double la, lo;
    float acc;
    GpsUse gu;
    if (own && gpsFixNow(la, lo, acc, &gu)) {    /* where the Recon is as it is caught */
        d.hasPos = true;
        d.phonePos = gu == GPS_USE_PHONE;
        d.lat = (int32_t)llround(la * 1e7);
        d.lon = (int32_t)llround(lo * 1e7);
        float dm = acc * 10.0f;
        d.acc = (uint16_t)(dm < 0 ? 0 : dm > 65535.0f ? 65535 : lroundf(dm));
    }
    /* the line is printed from the record, so a replayed one reads the same (an update is
     * never kept, but reads as a kept one would) */
    uint8_t r[DL_REC_MAX];
    uint8_t len = packDet(r, d, millis());
    uint32_t ms, seq = update ? 0 : logAdd(r, len);
    unpackDet(r, d, ms);
    char *l = print ? lineBuf() : nullptr;
    if (l) printLine(l, fmtDet(l, DL_LINE_MAX, d, update, seq, false, 0));
    return seq;
}

/* The drones the thinning remembers (PSRAM): when one was last kept, where it was then, and
 * everything its kept reports said between them. */
struct RidSeen { uint8_t mac[6]; uint8_t has; bool used; uint32_t ms; int32_t lat, lon; };
static RidSeen *s_rid;

static bool ridCatch(const uint8_t *body, uint32_t now)
{
    if (!s_rid) s_rid = (RidSeen *)heap_caps_calloc(DL_RID_SEEN, sizeof(RidSeen), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_rid) return false;                        /* no memory: reports go out live only */
    const uint8_t *mac = body + 6, *pos = body + 12;
    uint8_t has = body[5];
    int32_t lat = rd32(pos), lon = rd32(pos);
    int at = -1, free = -1, old = -1;
    for (int i = 0; i < DL_RID_SEEN; i++) {
        if (!s_rid[i].used) {
            if (free < 0) free = i;
        } else if (!memcmp(s_rid[i].mac, mac, 6)) {
            at = i;
            break;
        } else if (old < 0 || (int32_t)(s_rid[i].ms - s_rid[old].ms) < 0) {
            old = i;
        }
    }
    if (at >= 0 && !(has & ~s_rid[at].has)) {
        /* nothing it had not said: kept once a second while it moves, every 5 s while it sits */
        bool moved = (has & H_LOC) && (lat != s_rid[at].lat || lon != s_rid[at].lon);
        uint32_t age = now - s_rid[at].ms;
        if (age < DL_RID_MOVING || (age < DL_RID_EVERY && !moved)) return false;
    }
    if (at < 0) {
        at = free >= 0 ? free : old;
        memcpy(s_rid[at].mac, mac, 6);
        s_rid[at].used = true;
        s_rid[at].has = 0;
    }
    s_rid[at].has |= has;
    s_rid[at].ms = now;
    if (has & H_LOC) {
        s_rid[at].lat = lat;
        s_rid[at].lon = lon;
    }
    return true;
}

uint32_t detlogRid(const uint8_t *body, int len, bool print)
{
    len = len >= DL_RID_WIRE ? DL_RID_WIRE : DL_RID_BODY;   /* the base, or with its extension */
    uint32_t now = millis(), seq = 0;
    if (ridCatch(body, now)) {
        uint8_t r[2 + 4 + DL_RID_WIRE], *p = r + 2;
        put32(p, now);
        memcpy(p, body, (size_t)len);
        r[0] = (uint8_t)(2 + 4 + len);
        r[1] = K_RID;
        seq = logAdd(r, r[0]);
    }
    char *l = print ? lineBuf() : nullptr;
    if (l) printLine(l, detlogRidLine(l, DL_LINE_MAX, body, len, seq, false, 0));
    return seq;
}

/* ----------------------------------------------------------------- catching up */
static struct {
    uint8_t to;                       /* RBM_SRC_USB or RBM_SRC_BLE: who asked; 0: none */
    uint32_t next, last, at;          /* the next catch to send, the last, where next starts */
    uint32_t from, sent, lost;
} s_rp;

#if defined(RB_QUAKE) && RB_QUAKE
/* The log in a ring of `size` bytes, its oldest record first. The loop only, as all that touches it. */
static bool logResize(uint32_t size)
{
    if (s_used > size) return false;
    if (!s_tail) {                         /* (in a row already: it stays where it is, or goes whole) */
        uint8_t *p = (uint8_t *)heap_caps_realloc(s_log, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!p) return false;
        s_log = p;
    } else {
        uint8_t *p = (uint8_t *)heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!p) return false;
        logGet(s_tail, p, s_used);
        for (uint32_t i = 0; i < DL_NIDX; i++) s_idx[i] = (s_idx[i] % s_size + s_size - s_tail) % s_size;
        if (s_rp.to) s_rp.at = (s_rp.at + s_size - s_tail) % s_size;
        heap_caps_free(s_log);
        s_log = p;
        s_tail = 0;
    }
    s_head = s_used % size;
    s_size = size;
    return true;
}

/* As wdLogLend: all it holds stays, with room for some 2,000 catches more. */
void detlogLend(bool lend)
{
    static uint32_t tried;
    if (!s_log) return;
    if (lend) {
        const uint32_t size = (s_used + 128 * 1024 + 4095) & ~4095u;
        if (size + 64 * 1024 <= s_size) logResize(size);
    } else if (s_size < DL_LOG_BYTES && (!tried || millis() - tried > 5000)) tried = logResize(DL_LOG_BYTES) ? 0 : (millis() - 1) | 1;
}
#endif

void detlogTick(void)
{
    if (!s_rp.to) return;
    if (!rb_pace_up(s_rp.to)) {
        s_rp.to = 0;
        return;
    }
    char *l = lineBuf();
    if (!l) return;
    uint32_t budget = RB_PACE_PASS;
    while (s_rp.next <= s_rp.last) {
        if (!s_log || s_rp.next < s_old) {             /* the log let them go meanwhile: counted */
            uint32_t keep = s_log && s_old <= s_rp.last ? s_old : s_rp.last + 1;
            s_rp.lost += keep - s_rp.next;
            s_rp.next = keep;
            s_rp.at = s_tail;
            continue;
        }
        uint8_t len = s_log[s_rp.at];
        if (len < DL_REC_MIN || len > DL_REC_MAX) {    /* never written so: stop rather than send junk */
            s_rp.lost += s_rp.last + 1 - s_rp.next;
            s_rp.next = s_rp.last + 1;
            break;
        }
        if (!rb_pace_room(s_rp.to, DL_LINE_MAX)) return;
        uint8_t r[DL_REC_MAX];
        logGet(s_rp.at, r, len);
        int n;
        if ((r[1] & K_MASK) == K_RID) {
            const uint8_t *p = r + 2;
            uint32_t ms = get32(p);
            n = detlogRidLine(l, DL_LINE_MAX, r + 6, len - 6, s_rp.next, true, millis() - ms);
        } else {
            Det d;
            uint32_t ms;
            unpackDet(r, d, ms);
            n = fmtDet(l, DL_LINE_MAX, d, false, s_rp.next, true, millis() - ms);
        }
        if (n > 0) rb_pace_send(s_rp.to, l, (size_t)n);
        s_rp.at = logNext(s_rp.at);
        s_rp.next++;
        s_rp.sent++;
        if ((uint32_t)n >= budget) return;
        budget -= (uint32_t)n;
    }
    char d[160];
    if (!rb_pace_room(s_rp.to, sizeof d)) return;     /* the done line goes whole */
    int n = snprintf(d, sizeof d, "DETDONE {\"boot\":\"%08lX\",\"from\":%lu,\"to\":%lu,\"sent\":%lu,\"lost\":%lu}\n",
                     (unsigned long)detlogBoot(), (unsigned long)s_rp.from, (unsigned long)s_rp.last,
                     (unsigned long)s_rp.sent, (unsigned long)s_rp.lost);
    rb_pace_send(s_rp.to, d, (size_t)n);
    s_rp.to = 0;
}

static uint32_t num(const char *s, bool &bad)          /* decimal, 0 to 4294967295 */
{
    char *e;
    unsigned long long v = strtoull(s, &e, 10);
    if (!isdigit((unsigned char)s[0]) || *e || v > 0xFFFFFFFFull) bad = true;
    return (uint32_t)v;
}

/* det since <boot|-> <seq> [<to>]: see rb_detlog.h. Never answered "ERR usage:" (a job waiting
 * on the app's side would take that as its own answer). */
static void since(const String &args)
{
    uint8_t src = rbmesh_console_src();
    if (src != RBM_SRC_USB && src != RBM_SRC_BLE) {
        Serial.println("ERR det since: asked over USB or Bluetooth only");
        return;
    }
    if (rb_out_capturing()) {                        /* its lines go to the link, past MCP's location gate */
        Serial.println("ERR det since: the phone app's catch-up, not an MCP command (det log tells what is kept)");
        return;
    }
    char tb[12] = "", ts[12] = "", tt[12] = "";
    int k = sscanf(args.c_str(), " %11s %11s %11s", tb, ts, tt);
    bool anyBoot = !strcmp(tb, "-");
    char *e = nullptr;
    uint32_t boot = anyBoot ? 0 : strtoul(tb, &e, 16);
    bool bad = k < 2 || (!anyBoot && (!*tb || *e || strlen(tb) > 8));
    uint32_t seq = num(ts, bad), hi = s_seq;
    if (k > 2) {
        uint32_t to = num(tt, bad);
        if (to < hi) hi = to;
    }
    if (bad) {
        Serial.println("ERR det since: det since <boot|-> <seq> [<to>]");
        return;
    }
    bool same = !anyBoot && boot == detlogBoot();
    uint64_t want = same ? (uint64_t)seq + 1 : 1;
    uint64_t from = want > s_old ? want : s_old;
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
    int len = snprintf(l, sizeof l, "DETSINCE {\"boot\":\"%08lX\",\"from\":%lu,\"to\":%lu,\"n\":%lu,\"lost\":%lu,\"same\":%d}\n",
                       (unsigned long)detlogBoot(), (unsigned long)s_rp.from, (unsigned long)hi, (unsigned long)n,
                       (unsigned long)lost, same ? 1 : 0);
    rb_pace_send(src, l, (size_t)len);
}

static void status(void)
{
    uint32_t kept = s_log && s_seq >= s_old ? s_seq - s_old + 1 : 0;
    Serial.printf("DETST {\"boot\":\"%08lX\",\"seq\":%lu,\"kept\":%lu,\"oldest\":%lu,\"span_s\":%lu,\"log_kb\":%lu,"
                  "\"max_kb\":%lu,\"replay\":%d}\n",
                  (unsigned long)detlogBoot(), (unsigned long)s_seq, (unsigned long)kept,
                  (unsigned long)(kept ? s_old : 0), (unsigned long)logSpanS(), (unsigned long)(s_used / 1024),
                  (unsigned long)(s_log ? LOG_NOW / 1024 : 0), s_rp.to ? 1 : 0);
}

bool detlogConsole(const String &verb, const String &rest)
{
    if (verb != "det") return false;
    if (rest == "since" || rest.startsWith("since ")) {
        since(rest.substring(5));
        return true;
    }
    if (rest == "log") {
        status();
        return true;
    }
    return false;
}
