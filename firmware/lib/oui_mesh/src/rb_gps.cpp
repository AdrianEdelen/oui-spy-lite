/*
 * rb_gps.cpp - the Recon's position: the onboard GPS or the phone's (rb_gps.h).
 */
#include "rb_gps.h"
#include <Preferences.h>
#include <sys/time.h>
#include <math.h>
#include "mesh.h"
#include "rb_dash.h"
#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console */
#include "ride_core.h"         /* the nodes riding with this board */
#include "gps_gate.h"          /* which of the receiver's fixes are taken */
#include <SPIFFS.h>
#include <esp_spiffs.h>

#define GPS_ONBOARD_FRESH_MS 5000UL    /* the C5 sends one a second */
#define GPS_PHONE_FRESH_MS   10000UL   /* the app sends one a second; a phone pauses now and then */
#define GPS_LINE_MS          500UL     /* each new fix as it comes (the C5 and the phone: one a second), so the app's map never waits on a skipped one */
#define GPS_LINE_IDLE_MS     2000UL    /* the same fix again, while none is new */
#define GPS_MESH_MS          10000UL   /* MESH_T_POS: every 10 s, sooner (3 s) once moved 10 m */
#define GPS_MESH_MIN_MS      3000UL
#define GPS_MESH_MOVE_M      10.0

struct Fix { bool fix; double lat, lon; float acc; uint32_t ms; float mps, crs; };   /* mps < 0: not given */

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static Fix s_onb, s_phone;
static bool s_onbPresent;
static int s_onbSats;
static uint32_t s_onbMs;         /* last line from the receiver, fix or not */
static GpsLine s_rx;             /* that line */
static gps_gate_t s_gate;
static GpsSrc s_src = GPS_SRC_AUTO;

void gpsBegin()
{
    Preferences p;
    p.begin("gps", true);
    uint8_t v = p.getUChar("src", GPS_SRC_AUTO);
    p.end();
    s_src = v <= GPS_SRC_ONBOARD ? (GpsSrc)v : GPS_SRC_AUTO;
}

static void saveSrc(GpsSrc s)
{
    s_src = s;
    Preferences p;
    p.begin("gps", false);
    p.putUChar("src", (uint8_t)s);
    p.end();
}

void gpsOnboardLine(const GpsLine &l)
{
    uint32_t now = millis();
    portENTER_CRITICAL(&s_mux);
    s_rx = l;
    s_onbPresent = l.present;
    s_onbSats = l.sats;
    s_onbMs = now;
    if (l.present && gps_gate(&s_gate, now, l.fix, l.q, l.dim, l.sats, l.hdop)) {
        /* back-dated by its age: taken then, the C5 only sent it (a backlog it read late is old) */
        uint32_t age = l.ageMs < GPS_ONBOARD_FRESH_MS ? l.ageMs : GPS_ONBOARD_FRESH_MS;
        s_onb = { true, l.lat, l.lon, l.hdop * 5.0f, now - age, l.mps, l.crs };
        if (!s_onb.ms) s_onb.ms = 1;
    } else if (!l.present) {
        s_gate.run = 0;
    }
    portEXIT_CRITICAL(&s_mux);
}

bool gpsOnboardRx(GpsLine &l, bool *taken)
{
    uint32_t now = millis();
    portENTER_CRITICAL(&s_mux);
    l = s_rx;
    bool heard = s_onbMs && now - s_onbMs < GPS_ONBOARD_FRESH_MS;
    if (taken) *taken = heard && gps_gate_locked(&s_gate, now);
    portEXIT_CRITICAL(&s_mux);
    return heard;
}

static bool fresh(const Fix &f, uint32_t maxMs) { return f.fix && millis() - f.ms < maxMs; }

static const Fix *inUse(GpsUse &u)   /* under s_mux */
{
    bool on = fresh(s_onb, GPS_ONBOARD_FRESH_MS), ph = s_src != GPS_SRC_ONBOARD && fresh(s_phone, GPS_PHONE_FRESH_MS);
    /* auto: the receiver's fix 2 s old (it gives one a second) gives way to a newer phone fix, not at 5 s:
     * every find of seconds 2 to 5 of an outage stacked on its last place */
    if (s_src == GPS_SRC_AUTO && on && ph && (int32_t)(millis() - s_onb.ms) > 2000 && (int32_t)(s_phone.ms - s_onb.ms) > 0) on = false;
    u = GPS_USE_NONE;
    if (s_src == GPS_SRC_PHONE ? ph : !on && ph) return u = GPS_USE_PHONE, &s_phone;
    if (on) return u = GPS_USE_ONBOARD, &s_onb;
    return nullptr;
}

bool gpsMotion(float &mps, float &crs)
{
    GpsUse u;
    portENTER_CRITICAL(&s_mux);
    const Fix *f = inUse(u);
    bool ok = f && f->mps >= 0;
    if (ok) mps = f->mps, crs = f->crs;
    portEXIT_CRITICAL(&s_mux);
    return ok;
}

bool gpsFix(double &lat, double &lon, float &acc, GpsUse *use, uint32_t *fixMs)
{
    portENTER_CRITICAL(&s_mux);
    bool on = fresh(s_onb, GPS_ONBOARD_FRESH_MS), ph = s_src != GPS_SRC_ONBOARD && fresh(s_phone, GPS_PHONE_FRESH_MS);
    /* auto: the receiver's fix 2 s old (it gives one a second) gives way to a newer phone fix, not at 5 s:
     * every find of seconds 2 to 5 of an outage stacked on its last place */
    if (s_src == GPS_SRC_AUTO && on && ph && (int32_t)(millis() - s_onb.ms) > 2000 && (int32_t)(s_phone.ms - s_onb.ms) > 0) on = false;
    const Fix *f = nullptr;
    GpsUse u = GPS_USE_NONE;
    if (s_src == GPS_SRC_PHONE ? ph : !on && ph) f = &s_phone, u = GPS_USE_PHONE;
    else if (on) f = &s_onb, u = GPS_USE_ONBOARD;
    if (f) {
        lat = f->lat, lon = f->lon, acc = f->acc;
        if (fixMs) *fixMs = f->ms;
    }
    portEXIT_CRITICAL(&s_mux);
    if (use) *use = u;
    return f != nullptr;
}

bool gpsFixNow(double &lat, double &lon, float &acc, GpsUse *use)
{
    uint32_t ms = 0;
    if (!gpsFix(lat, lon, acc, use, &ms)) return false;
    float mps, crs;
    if (gpsMotion(mps, crs) && mps >= 0.8f && crs >= 0) {
        double t = fmin(fmax(0.0, (double)(int32_t)(millis() - ms)), 2000.0) / 1000.0, d = mps * t, h = crs * M_PI / 180;
        lat += d * cos(h) / 111195.0;
        lon += d * sin(h) / (111195.0 * cos(lat * M_PI / 180));
    }
    return true;
}

GpsUse gpsUse()
{
    double a, b;
    float c;
    GpsUse u;
    gpsFix(a, b, c, &u);
    return u;
}

void gpsOnboardJson(char *out, size_t n)
{
    GpsLine l;
    bool taken = false, heard = gpsOnboardRx(l, &taken);
    const char *st = !heard ? "unheard" : !l.present ? "silent"
                   : taken ? (l.dim == 3 ? "fix3d" : l.dim == 2 ? "fix2d" : "fix")
                   : l.fix ? "settling" : "searching";
    bool sky = heard && l.present;
    snprintf(out, n, "{\"st\":\"%s\",\"used\":%d,\"heard\":%d,\"cn0\":%d}", st, sky ? l.sats : -1, sky ? l.trk : -1,
             sky ? l.cn0 : -1);
}

GpsSrc gpsSrc() { return s_src; }
bool gpsOnboardPresent() { return s_onbPresent && millis() - s_onbMs < GPS_ONBOARD_FRESH_MS; }
int gpsSats() { return gpsUse() == GPS_USE_ONBOARD ? s_onbSats : 0; }

const char *gpsUseName(GpsUse u) { return u == GPS_USE_PHONE ? "phone" : u == GPS_USE_ONBOARD ? "onboard" : "none"; }
const char *gpsSrcName(GpsSrc s) { return s == GPS_SRC_PHONE ? "phone" : s == GPS_SRC_ONBOARD ? "onboard" : "auto"; }

/* The clock from the phone or a GPS fix's own time: PCAP, BLE Sniff and the card log stamp with it. */
static void setClock(double unixS)
{
    if (unixS < 1.6e9 || unixS > 4.1e9) return;
    struct timeval now;
    gettimeofday(&now, nullptr);
    double have = now.tv_sec + now.tv_usec / 1e6;
    if (fabs(have - unixS) < 2.0) return;
    struct timeval tv = { (time_t)unixS, (suseconds_t)((unixS - floor(unixS)) * 1e6) };
    settimeofday(&tv, nullptr);
}

void gpsClock(double unixS) { setClock(unixS); }

static void printStatus()
{
    double la = 0, lo = 0;
    float acc = 0;
    GpsUse u;
    bool fix = gpsFix(la, lo, acc, &u);
    uint32_t now = millis();
    Fix onb, ph;
    portENTER_CRITICAL(&s_mux);
    onb = s_onb, ph = s_phone;
    portEXIT_CRITICAL(&s_mux);
    char loc[80] = "";
    if (fix) snprintf(loc, sizeof loc, ",\"lat\":%.7f,\"lon\":%.7f,\"acc\":%.1f", la, lo, acc);
    GpsLine rx;
    bool taken = false, heard = gpsOnboardRx(rx, &taken);
    if (!heard) rx.q = rx.dim = rx.inview = rx.trk = rx.cn0 = -1;
    Serial.printf("GPSST {\"src\":\"%s\",\"use\":\"%s\",\"fix\":%s%s,\"sats\":%d,"
                  "\"onboard\":{\"present\":%s,\"fix\":%s,\"sats\":%d,\"age\":%ld,\"taken\":%s,\"q\":%d,\"dim\":%d,"
                  "\"inview\":%d,\"trk\":%d,\"cn0\":%d,\"mrst\":%d},"
                  "\"phone\":{\"fix\":%s,\"age\":%ld}}\n",
                  gpsSrcName(s_src), gpsUseName(u), fix ? "true" : "false", loc, gpsSats(),
                  gpsOnboardPresent() ? "true" : "false", fresh(onb, GPS_ONBOARD_FRESH_MS) ? "true" : "false",
                  s_onbSats, onb.ms ? (long)(now - onb.ms) : -1L, taken ? "true" : "false", rx.q, rx.dim, rx.inview,
                  rx.trk, rx.cn0, rx.mrst, fresh(ph, GPS_PHONE_FRESH_MS) ? "true" : "false",
                  ph.ms ? (long)(now - ph.ms) : -1L);
}

/* ------------------------------------------------------------------ riders
 * Nodes riding with this board (ride_core.h): they have no position of their own, and go where it
 * goes. Its POS frames name them, so every board on the mesh places them where it is; this board
 * places them on its own map and tells the app on its link (POS ... "by"). Kept in NVS and in
 * SPIFFS, each copy numbered: the newer that reads whole wins (a full NVS keeps only the file). */
#define RIDE_FILE "/ride.bin"
static uint8_t s_ride[RIDE_MAX][3];
static uint8_t s_nRide;
static uint16_t s_rideSeq;
static bool s_rideUp, s_rideKept = true, s_rideNow;

static bool rideFs() { return esp_spiffs_mounted(NULL) || SPIFFS.begin(false); }

/* A kept copy (seq u16, then n and the ids) read: its seq, -1 when it does not read whole. */
static long rideCopy(const uint8_t *b, size_t n, uint8_t (*ids)[3], uint8_t &count)
{
    if (n < 3) return -1;
    count = ride_load(ids, b + 2, n - 2);
    if (!count && !(n == 3 && b[2] == 0)) return -1;   /* an empty list is a list too */
    return (long)(b[0] | b[1] << 8);
}

static void rideLoad()
{
    if (s_rideUp) return;
    s_rideUp = true;
    uint8_t b[3 + RIDE_MAX * 3];
    uint8_t ids[RIDE_MAX][3];
    uint8_t n = 0;
    long best = -1;
    Preferences p;
    if (p.begin("ride", true)) {
        size_t len = p.isKey("ids") ? p.getBytes("ids", b, sizeof b) : 0;
        p.end();
        long s = len ? rideCopy(b, len, ids, n) : -1;
        if (s >= 0) best = s, s_nRide = n, memcpy(s_ride, ids, sizeof ids);
    }
    if (rideFs()) {
        File f = SPIFFS.open(RIDE_FILE, "r");
        if (f) {
            size_t len = f.read(b, sizeof b);
            f.close();
            long s = rideCopy(b, len, ids, n);
            /* the newer of the two; a seq that wrapped past 65535 counts as newer too */
            if (s >= 0 && (best < 0 || (uint16_t)(s - best) < 0x8000)) best = s, s_nRide = n, memcpy(s_ride, ids, sizeof ids);
        }
    }
    s_rideSeq = best < 0 ? 0 : (uint16_t)best;
}

static void rideSave()
{
    uint8_t b[3 + RIDE_MAX * 3];
    s_rideSeq++;
    b[0] = (uint8_t)s_rideSeq;
    b[1] = (uint8_t)(s_rideSeq >> 8);
    b[2] = s_nRide;
    memcpy(b + 3, s_ride, (size_t)s_nRide * 3);
    size_t n = 3 + (size_t)s_nRide * 3;
    Preferences p;
    bool nvs = false;
    if (p.begin("ride", false)) {
        nvs = p.putBytes("ids", b, n) == n;
        p.end();
    }
    bool fs = false;
    if (rideFs()) {
        File f = SPIFFS.open(RIDE_FILE, "w");
        if (f) {
            fs = f.write(b, n) == n;
            f.close();
        }
    }
    s_rideKept = nvs || fs;
}

bool gpsRides(const char *id)
{
    uint8_t n[3];
    if (!s_nRide || !ride_id(id, n)) return false;
    for (uint8_t i = 0; i < s_nRide; i++)
        if (!memcmp(s_ride[i], n, 3)) return true;
    return false;
}

static void ridePrint()
{
    char self[7];
    meshSelfIdHex(self);
    Serial.printf("RIDE {\"by\":\"%s\",\"n\":%u,\"max\":%u,\"kept\":%s,\"riders\":[", self, s_nRide, RIDE_MAX,
                  s_rideKept ? "true" : "false");
    for (uint8_t i = 0; i < s_nRide; i++)
        Serial.printf("%s\"%02X%02X%02X\"", i ? "," : "", s_ride[i][0], s_ride[i][1], s_ride[i][2]);
    Serial.println("]}");
}

/* ride [add <node id>|del <node id>|clear]: the list, then what it is now (RIDE {...}). */
static bool rideConsole(const String &arg)
{
    rideLoad();
    String what = arg, id;
    int sp = arg.indexOf(' ');
    if (sp > 0) {
        what = arg.substring(0, sp);
        id = arg.substring(sp + 1);
        id.trim();
    }
    if (what == "add" || what == "del") {
        uint8_t n[3], self[3];
        if (!ride_id(id.c_str(), n)) {
            Serial.printf("ERR ride: \"%s\" is not a node id (6 hex digits, as the fleet shows them)\n", id.c_str());
            return true;
        }
        if (what == "add") {
            meshSelfId(self);
            int r = ride_add(s_ride, &s_nRide, n, self);
            if (r == -2) { Serial.println("ERR ride: a board does not ride with itself"); return true; }
            if (r == -1) { Serial.printf("ERR ride: %u ride with this board already, take one off first\n", RIDE_MAX); return true; }
            if (r == 1) rideSave(), s_rideNow = true;
            Serial.printf("OK ride add %02X%02X%02X\n", n[0], n[1], n[2]);
        } else {
            if (ride_del(s_ride, &s_nRide, n)) rideSave();
            Serial.printf("OK ride del %02X%02X%02X\n", n[0], n[1], n[2]);
        }
    } else if (what == "clear") {
        if (s_nRide) s_nRide = 0, rideSave();
        Serial.println("OK ride clear");
    } else if (arg.length()) {
        Serial.println("ERR usage: ride [add <node id>|del <node id>|clear]");
        return true;
    }
    ridePrint();
    return true;
}

bool gpsConsole(const String &verb, const String &arg)
{
    if (verb == "ride") return rideConsole(arg);
    if (verb != "gps") return false;
    if (arg.startsWith("phone")) {
        String r = arg.substring(5);
        r.trim();
        if (r == "off") {
            portENTER_CRITICAL(&s_mux);
            s_phone.fix = false;
            portEXIT_CRITICAL(&s_mux);
            Serial.println("OK gps phone off");
            return true;
        }
        double la, lo, t = 0;
        float acc;
        long ageMs = 0;
        float mps = -1, crs = -1;
        int n = sscanf(r.c_str(), "%lf %lf %f %lf %ld %f %f", &la, &lo, &acc, &t, &ageMs, &mps, &crs);
        if (n < 3 || !(la >= -90 && la <= 90) || !(lo >= -180 && lo <= 180) || (la == 0 && lo == 0) || !(acc >= 0)) {
            Serial.println("ERR usage: gps phone <lat> <lon> <acc_m> [<unix_s> [<age_ms> [<mps> <crs>]]] | gps phone off");
            return true;
        }
        /* back-dated by its age: the fix was taken then, the Bluetooth hop only delivered it */
        if (n < 5 || ageMs < 0) ageMs = 0;
        if (ageMs > (long)GPS_PHONE_FRESH_MS) ageMs = GPS_PHONE_FRESH_MS;
        portENTER_CRITICAL(&s_mux);
        if (n < 7 || !(mps >= 0 && mps < 200)) mps = -1, crs = -1;
        else if (!(crs >= 0 && crs < 360)) crs = -1;
        s_phone = { true, la, lo, acc, millis() - (uint32_t)ageMs, mps, crs };
        if (!s_phone.ms) s_phone.ms = 1;
        portEXIT_CRITICAL(&s_mux);
        if (n >= 4) setClock(t);
        return true;                       /* once a second: no reply */
    }
    if (arg.startsWith("src")) {
        String s = arg.substring(3);
        s.trim();
        if (s == "auto") saveSrc(GPS_SRC_AUTO);
        else if (s == "phone") saveSrc(GPS_SRC_PHONE);
        else if (s == "onboard") saveSrc(GPS_SRC_ONBOARD);
        else if (s.length()) {
            Serial.println("ERR usage: gps src auto|phone|onboard");
            return true;
        }
        Serial.printf("OK gps src %s\n", gpsSrcName(s_src));
    } else if (arg.length()) {
        Serial.println("ERR usage: gps [src auto|phone|onboard] | gps phone <lat> <lon> <acc_m> [<unix_s>]");
        return true;
    }
    printStatus();
    return true;
}

static double metres(double la1, double lo1, double la2, double lo2)
{
    double k = M_PI / 180, x = (lo2 - lo1) * k * cos((la1 + la2) * k / 2), y = (la2 - la1) * k;
    return sqrt(x * x + y * y) * 6371000.0;
}

void gpsTick()
{
    static uint32_t lineAt, lineFixMs, meshAt, dashAt;
    static double mLat, mLon;
    double la, lo;
    float acc;
    GpsUse u;
    uint32_t fixMs = 0;
    if (!gpsFix(la, lo, acc, &u, &fixMs)) return;
    uint32_t now = millis();
    int sats = gpsSats();
    bool newFix = fixMs != lineFixMs;
    if (now - lineAt >= (newFix ? GPS_LINE_MS : GPS_LINE_IDLE_MS)) {
        lineAt = now;
        lineFixMs = fixMs;
        float mps = -1, crs = -1;
        char mo[40] = "";
        if (gpsMotion(mps, crs)) snprintf(mo, sizeof mo, ",\"spd\":%.2f,\"crs\":%.1f", mps, crs);
        /* "age": ms since the fix was taken. The same fix is said again every 2 s while none is new,
         * and the app took each as fresh, so it held off the phone's GPS for seconds after the Recon's
         * had gone (a gap in the wardrive trail, the user, 2026-12-09) */
        if (Serial)
            Serial.printf("GPS {\"fix\":1,\"lat\":%.7f,\"lon\":%.7f,\"acc\":%.1f,\"sats\":%d,\"src\":\"%s\",\"age\":%lu%s}\n", la, lo,
                          acc, sats, gpsUseName(u), (unsigned long)(now - fixMs), mo);
    }
    rideLoad();
    if (now - dashAt >= 1000) {           /* DASH: this Recon on its own map, and the nodes riding with it */
        dashAt = now;
        char self[7], r[7];
        meshSelfIdHex(self);
        dash_pos(self, la, lo, acc, (uint8_t)sats);
        for (uint8_t i = 0; i < s_nRide; i++) {
            snprintf(r, sizeof r, "%02X%02X%02X", s_ride[i][0], s_ride[i][1], s_ride[i][2]);
            dash_pos(r, la, lo, acc, (uint8_t)sats);
        }
    }
    bool moved = !meshAt || metres(mLat, mLon, la, lo) >= GPS_MESH_MOVE_M;
    if (s_rideNow || now - meshAt >= GPS_MESH_MS || (moved && now - meshAt >= GPS_MESH_MIN_MS)) {
        s_rideNow = false;
        meshAt = now ? now : 1;
        mLat = la, mLon = lo;
        meshSendPos(la, lo, acc, (uint8_t)sats, 0, 0, s_ride, s_nRide);   /* nothing while the mesh is off */
        if (s_nRide && Serial) {          /* the app on this board's link places its riders too */
            char self[7];
            meshSelfIdHex(self);
            for (uint8_t i = 0; i < s_nRide; i++)
                Serial.printf("POS {\"node\":\"%02X%02X%02X\",\"lat\":%.7f,\"lon\":%.7f,\"acc\":%.1f,\"sats\":%d,\"by\":\"%s\"}\n",
                              s_ride[i][0], s_ride[i][1], s_ride[i][2], la, lo, acc, sats, self);
        }
    }
}
