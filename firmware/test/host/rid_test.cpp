// Host test of the Recon's drone reports (lib/oui_mesh/src/rid.cpp) on real Remote ID encodings
// (lib/blue_modes/src/opendroneid.c, wifi.c): what the phone gets for a drone it hears itself or
// that the mesh relays, and when. A drone sending its position once a second (BLE legacy adverts,
// one ODID message each) gets a line for each fix within a loop pass of it, and none for the
// adverts between; one sending ten a second (WiFi beacon packs) a line for each fix too, while the
// mesh has a report every 400 ms with its newest fix; one hovering a line every 2 s. A node's report and the copy it sends 150 ms later
// make one line, its repeats within 1.5 s none. The fleet's extension (fix time, accuracies, a
// second ID) is in every line and in every report sent into the mesh, with a copy 150 ms later
// (two for a fix a second after the last). A louder node's report holds this Recon's own back, but a full one still goes every 2 s.
// A DroneScout bridge's own Remote ID is a detection ("DroneScout Bridge"), never a drone; the
// drones it relays stay drones.
// Every RID line printed is also written to build-host/rid_lines.txt for the JSON check in
// run_tests.sh. No hardware needed.
#include <Arduino.h>
#include <esp_heap_caps.h>

#include <string>
#include <vector>

#include "rb_ble.h"
#include "rb_detlog.h"
#include "rb_gps.h"
#include "rb_mesh.h"
#include "rb_out.h"
#include "rb_pace.h"
#include "rid.h"
extern "C" {
#include "opendroneid.h"
#include "odid_wifi.h"
}

// ------------------------------------------------------------- the world it runs in
static uint32_t g_ms = 1000;
uint32_t millis() { return g_ms; }
uint32_t wdBoot() { return 0x1234ABCDu; }
void *heap_caps_malloc(size_t n, uint32_t) { return malloc(n); }
void *heap_caps_calloc(size_t c, size_t n, uint32_t) { return calloc(c, n); }
void heap_caps_free(void *p) { free(p); }

HostSerial Serial;
int HostSerial::availableForWrite() { return 32768; }
size_t HostSerial::write(const uint8_t *, size_t n) { return n; }
HostSerial::operator bool() const { return true; }

struct Line { uint32_t t; std::string s; };
static std::vector<Line> g_lines;
static std::string g_part;
static FILE *g_dump;
RbOut rb_out;
size_t RbOut::write(const uint8_t *b, size_t n)
{
    if (g_dump) fwrite(b, 1, n, g_dump);
    for (size_t i = 0; i < n; i++) {
        if (b[i] != '\n') { g_part += (char)b[i]; continue; }
        if (!g_part.empty() && g_part.back() == '\r') g_part.pop_back();
        g_lines.push_back({g_ms, g_part});
        g_part.clear();
    }
    return n;
}
RbOut::operator bool() const { return true; }
size_t rb_out_usb_room(void) { return 32768; }
bool rb_out_usb_packet(const uint8_t *, size_t) { return true; }
bool rb_out_capturing(void) { return false; }
void md_on_drone(const uint8_t *, int) {}   /* the mesh detect's hook (md_bridge.cpp): not this board */
bool rb_ble_ready(void) { return true; }
void rb_ble_text(const uint8_t *, size_t) {}
size_t rb_ble_room(void) { return 65535; }
size_t rb_ble_queued(void) { return 0; }
uint8_t rbmesh_console_src(void) { return RBM_SRC_BLE; }
bool gpsFixNow(double &, double &, float &, GpsUse *) { return false; }

static int g_dash, g_card, g_newDrone;
static std::vector<std::string> g_dashMacs, g_forgot;
static std::string macOf(const uint8_t *m)
{
    char t[18];
    snprintf(t, sizeof t, "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
    return t;
}
void dash_drone(const uint8_t *b, int) { g_dash++; g_dashMacs.push_back(macOf(b + 6)); }
void dash_drone_forget(const char *mac) { g_forgot.push_back(mac); }
struct Det { uint32_t t; std::string mac, match, desc; int rssi; uint8_t type; bool wifi; };
static std::vector<Det> g_dets;
void rb_detection(const char *mac, const char *match, const char *desc, int rssi, uint8_t type, bool wifi)
{
    g_dets.push_back({g_ms, mac, match, desc, rssi, type, wifi});
}
void sdlog_rid(const uint8_t *) { g_card++; }
bool isSerialConnected() { return true; }
bool ridPrintOn() { return true; }
void ridOnNewDrone() { g_newDrone++; }
void meshSelfId(uint8_t out[3]) { out[0] = 0x5D, out[1] = 0x1E, out[2] = 0x00; }
struct Sent { uint32_t t; std::vector<uint8_t> body; };
static std::vector<Sent> g_sent;
void meshSendDrone(const uint8_t *b, uint8_t len) { g_sent.push_back({g_ms, std::vector<uint8_t>(b, b + len)}); }

// ------------------------------------------------------------------- helpers
static int g_checks, g_fails;
#define CHECK(c, ...)                                                  \
    do {                                                               \
        g_checks++;                                                    \
        if (!(c)) {                                                    \
            g_fails++;                                                 \
            printf("FAIL line %d: %s: ", __LINE__, #c);                \
            printf(__VA_ARGS__);                                       \
            printf("\n");                                              \
        }                                                              \
    } while (0)

static bool has(const std::string &l, const char *p) { return l.find(p) != std::string::npos; }
static double numf(const std::string &l, const char *k)
{
    std::string key = std::string("\"") + k + "\":";
    size_t i = l.find(key);
    return i == std::string::npos ? NAN : atof(l.c_str() + i + key.size());
}
static std::vector<Line> rids(uint32_t from = 0)
{
    std::vector<Line> out;
    for (auto &l : g_lines)
        if (l.t >= from && l.s.compare(0, 5, "RID {") == 0) out.push_back(l);
    return out;
}
// the shell loop: a pass every 20 ms (ridLoop runs once a pass)
static void run(uint32_t ms) { for (uint32_t end = g_ms + ms; g_ms < end; g_ms += 20) ridLoop(); }

// ------------------------------------------------------------------- the drone
static ODID_UAS_Data g_uas;
static void fill(double lat, double lon, float ts)
{
    odid_initUasData(&g_uas);
    g_uas.BasicIDValid[0] = 1;
    g_uas.BasicID[0].IDType = ODID_IDTYPE_SERIAL_NUMBER;
    g_uas.BasicID[0].UAType = ODID_UATYPE_HELICOPTER_OR_MULTIROTOR;
    strcpy(g_uas.BasicID[0].UASID, "1581F5FKD229400D");
    g_uas.LocationValid = 1;
    g_uas.Location.Status = ODID_STATUS_AIRBORNE;
    g_uas.Location.Latitude = lat;
    g_uas.Location.Longitude = lon;
    g_uas.Location.AltitudeGeo = 640;
    g_uas.Location.AltitudeBaro = 638;
    g_uas.Location.Height = 60;
    g_uas.Location.HeightType = ODID_HEIGHT_REF_OVER_GROUND;
    g_uas.Location.HorizAccuracy = ODID_HOR_ACC_3_METER;
    g_uas.Location.SpeedHorizontal = 10;
    g_uas.Location.Direction = 90;
    g_uas.Location.TimeStamp = ts;
    g_uas.SystemValid = 1;
    g_uas.System.OperatorLocationType = ODID_OPERATOR_LOCATION_TYPE_LIVE_GNSS;
    g_uas.System.OperatorLatitude = 35.594;
    g_uas.System.OperatorLongitude = -82.552;
    g_uas.System.AreaCount = 1;
    g_uas.OperatorIDValid = 1;
    strcpy(g_uas.OperatorID.OperatorId, "FIN87astrdge12k8");
}
static const uint8_t DRONE[6] = {0x60, 0x60, 0x1f, 0x7a, 0x22, 0x01}, DRONE2[6] = {0x60, 0x60, 0x1f, 0x7a, 0x22, 0x02};

// A BLE legacy advert: one ODID message (0 location, 1 basic ID, 2 system, 3 operator ID, 4 self ID).
static void advert(const uint8_t mac[6], int which, int8_t rssi = -74)
{
    uint8_t a[31] = {0x1E, 0x16, 0xFA, 0xFF, 0x0D, 0x00};
    uint8_t *m = a + 6;
    switch (which) {
    case 0: encodeLocationMessage((ODID_Location_encoded *)m, &g_uas.Location); break;
    case 1: encodeBasicIDMessage((ODID_BasicID_encoded *)m, &g_uas.BasicID[0]); break;
    case 2: encodeSystemMessage((ODID_System_encoded *)m, &g_uas.System); break;
    case 4: encodeSelfIDMessage((ODID_SelfID_encoded *)m, &g_uas.SelfID); break;
    default: encodeOperatorIDMessage((ODID_OperatorID_encoded *)m, &g_uas.OperatorID); break;
    }
    ridBleAdvert(a, 31, mac, rssi);
}

static void beacon(const uint8_t mac[6], int8_t rssi = -70)
{
    uint8_t buf[512];
    char m[6];
    memcpy(m, mac, 6);
    int n = odid_wifi_build_message_pack_beacon_frame(&g_uas, m, "RID-1581F5FKD", 13, 0x0064, 1, buf, sizeof buf);
    CHECK(n > 0, "beacon %d", n);
    if (n > 0) ridWifiFrame(buf, n, rssi);
}

static double latOf(int i) { return 35.5950581 + i * 0.00002; }   // ~2.2 m a step north

int main(int argc, char **argv)
{
    g_dump = argc > 1 ? fopen(argv[1], "w") : nullptr;
    run(40);   // the first loop pass takes the drone table

    // 1. A drone sending its position once a second over BLE, the other messages between: a line
    //    for each fix within a loop pass, and for the first second's ID, system and operator (each
    //    news the first time), none for the adverts between (they said nothing new): 63.
    std::vector<uint32_t> fixAt;
    for (int s = 0; s < 60; s++) {
        fill(latOf(s), -82.5514869, (float)(1000 + s));
        fixAt.push_back(g_ms);
        advert(DRONE, 0);
        for (int k = 1; k <= 5; k++) {   // basic ID, system, operator ID 200 ms apart, then a gap
            run(200);
            if (k < 4) advert(DRONE, k);
        }
    }
    auto l1 = rids();
    CHECK(g_newDrone == 1, "%d new drones", g_newDrone);
    CHECK(l1.size() == 63, "%zu lines for 60 fixes (and the first ID, system, operator)", l1.size());
    int onTime = 0;
    for (size_t i = 0; i < fixAt.size(); i++) {
        double want = latOf((int)i);
        for (auto &l : l1)
            if (fabs(numf(l.s, "lat") - want) < 1e-8) {
                if (l.t >= fixAt[i] && l.t - fixAt[i] <= 20) onTime++;
                break;
            }
    }
    // (every one: the phone's line does not wait for the mesh's 400 ms)
    CHECK(onTime == 60, "%d of 60 fixes printed within a loop pass", onTime);
    if (!l1.empty()) {
        const std::string &l = l1.back().s;
        CHECK(has(l, "\"id\":\"1581F5FKD229400D\",\"idt\":1,\"uat\":2") && has(l, ",\"href\":1,\"hacc\":11") &&
                  has(l, "\"fts\":1059.0") && has(l, "\"op\":\"FIN87astrdge12k8\"") && has(l, "\"opt\":0"),
              "the line, with the fleet's extension: %s", l.c_str());
    }

    // 2. ... and into the mesh at its own pace (400 ms): the first second's news in three reports,
    //    the second fix 200 ms late, every later fix as it came: 62 reports for the 63 lines. Each
    //    with the extension (153 bytes) and a copy 150 ms on; a fix a second or more after the
    //    last one (each is a second of the path) a second copy.
    {
        size_t full = 0, reports = 0, two = 0;
        for (size_t i = 0; i < g_sent.size();) {
            size_t j = i + 1;
            while (j < g_sent.size() && g_sent[j].body == g_sent[i].body && g_sent[j].t - g_sent[j - 1].t >= 150 &&
                   g_sent[j].t - g_sent[j - 1].t <= 170)
                j++;
            for (size_t k = i; k < j; k++) full += g_sent[k].body.size() == RID_WIRE_LEN;
            CHECK(j - i == 2 || j - i == 3, "a report sent %zu times", j - i);
            reports++;
            two += j - i == 3;
            i = j;
        }
        CHECK(full == g_sent.size() && reports == 62, "%zu sent (%zu with the extension) for %zu reports (%zu lines)",
              g_sent.size(), full, reports, l1.size());
        CHECK(two >= 58, "%zu of the reports went with two copies (the 58 fixes a second after the last)", two);
    }

    // 3. Hovering: the same fix again and again is reported every 2 s.
    uint32_t t0 = g_ms;
    for (int s = 0; s < 10; s++) {
        advert(DRONE, 0);   // the same fix (fill unchanged)
        run(500);
        advert(DRONE, 1);
        run(500);
    }
    auto l3 = rids(t0);
    CHECK(l3.size() == 5, "%zu lines in 10 s of hovering (one every 2 s)", l3.size());

    // 4. Ten fixes a second (WiFi beacon packs): a line for each, as it comes (every fix drawn, the
    //    path as flown); into the mesh a report every 400 ms, each with the newest fix.
    t0 = g_ms;
    size_t sent4 = g_sent.size();
    int late = 0;
    std::vector<std::pair<uint32_t, double>> sentFix;
    for (int i = 0; i < 100; i++) {   // 10 s
        fill(latOf(1000 + i), -82.5514869, (float)(2000 + i / 10.0));
        sentFix.push_back({g_ms, latOf(1000 + i)});
        beacon(DRONE2);
        run(100);
    }
    auto l4 = rids(t0);
    std::vector<Line> d2;
    for (auto &l : l4)
        if (has(l.s, "\"mac\":\"60:60:1f:7a:22:02\"")) d2.push_back(l);
    CHECK(d2.size() == 100, "%zu lines in 10 s of a drone sending 10 fixes a second", d2.size());
    for (size_t i = 1; i < d2.size(); i++) {
        CHECK(d2[i].t - d2[i - 1].t >= 100, "lines %u ms apart", d2[i].t - d2[i - 1].t);
        double lat = numf(d2[i].s, "lat");
        // the newest fix at the time: sent at most one beacon (100 ms) before
        uint32_t newest = 0;
        for (auto &f : sentFix)
            if (f.first <= d2[i].t && fabs(f.second - lat) < 1e-8) newest = f.first;
        if (!newest || d2[i].t - newest > 100) late++;
    }
    CHECK(late == 0, "%d lines carried a fix older than the newest", late);
    {
        // the mesh: a report (a new body; the copies repeat it) at most every 400 ms, about 25
        std::vector<const Sent *> rep;
        for (size_t i = sent4; i < g_sent.size(); i++) {
            const Sent &m = g_sent[i];
            if (memcmp(m.body.data() + 6, DRONE2, 6)) continue;
            bool copy = false;
            for (auto *r : rep) copy = copy || r->body == m.body;
            if (!copy) rep.push_back(&m);
        }
        CHECK(rep.size() >= 24 && rep.size() <= 26, "%zu reports into the mesh in 10 s of 10 fixes a second", rep.size());
        int close = 0;
        for (size_t i = 1; i < rep.size(); i++) close += rep[i]->t - rep[i - 1]->t < 400;
        CHECK(close == 0, "%d mesh reports under 400 ms apart", close);
    }

    // 5. A node's report, the copy it sends 150 ms later, and its repeats: one line. A new fix: a
    //    line at once. The same report 1.5 s on: a line (its signal and last-heard move on).
    uint8_t body[RID_WIRE_LEN];
    {
        // the node's report of drone 3: this Recon's own encoding, as from node 712B3C
        static const uint8_t D3[6] = {0x60, 0x60, 0x1f, 0x7a, 0x22, 0x03};
        fill(latOf(5000), -82.5514869, 3000.0f);
        g_sent.clear();
        advert(D3, 0);
        advert(D3, 1);
        run(20);
        const Sent *mine = nullptr;
        for (auto &x : g_sent)
            if (!mine && !memcmp(x.body.data() + 6, D3, 6)) mine = &x;
        CHECK(mine, "drone 3 reported");
        if (mine) memcpy(body, mine->body.data(), RID_WIRE_LEN);
        body[0] = 0x71, body[1] = 0x2B, body[2] = 0x3C;
        t0 = g_ms;
        ridFromMesh(body, RID_WIRE_LEN);
        g_ms += 150;
        ridFromMesh(body, RID_WIRE_LEN);                  // the copy
        g_ms += 250;
        body[3] = (uint8_t)(int8_t)-66;                    // the next report: the same fix, louder
        ridFromMesh(body, RID_WIRE_LEN);
        auto l5 = rids(t0);
        size_t node = 0;
        for (auto &l : l5) node += has(l.s, "\"node\":\"712B3C\"");
        CHECK(node == 1, "%zu lines for one report, its copy and a repeat", node);
        g_ms += 1200;                                      // 1.6 s after the first: printed again
        ridFromMesh(body, RID_WIRE_LEN);
        g_ms += 100;
        int32_t la = (int32_t)llround(latOf(5001) * 1e7);  // a new fix
        memcpy(body + 12, &la, 4);
        ridFromMesh(body, RID_WIRE_LEN);
        l5 = rids(t0);
        node = 0;
        for (auto &l : l5) node += has(l.s, "\"node\":\"712B3C\"");
        CHECK(node == 3, "%zu lines: the first, the one 1.5 s on, the new fix", node);
        CHECK(g_dash >= 5, "the DASH app heard every one (%d)", g_dash);
        // an older node's 109-byte report: printed, without the extension's fields
        g_ms += 2000;
        body[1] = 0x99;
        ridFromMesh(body, RID_BODY_LEN);
        auto l6 = rids(g_ms);
        CHECK(l6.size() == 1 && !has(l6[0].s, "\"fts\"") && has(l6[0].s, "\"node\":\"71993C\""), "a 109-byte report: %s",
              l6.empty() ? "none" : l6[0].s.c_str());
    }

    // 6. Hold-back: a louder node's report of a drone this Recon hears too holds its own report
    //    back (the phone has the node's); a full one still goes every 2 s.
    {
        static const uint8_t D4[6] = {0x60, 0x60, 0x1f, 0x7a, 0x22, 0x04};
        fill(latOf(7000), -82.5514869, 3100.0f);
        advert(D4, 0, -80);
        run(20);
        g_sent.clear();
        t0 = g_ms;
        int own = 0;
        for (int i = 0; i < 25; i++) {                     // 10 s, a new fix each 400 ms
            fill(latOf(7001 + i), -82.5514869, 3101.0f + i);
            advert(D4, 0, -80);
            // the louder node's report of it, 10 ms later
            memset(body, 0, sizeof body);
            body[0] = 0x8D, body[1] = 0x04, body[2] = 0xA8;
            body[3] = (uint8_t)(int8_t)-55;
            body[5] = 2;
            memcpy(body + 6, D4, 6);
            int32_t la = (int32_t)llround(latOf(7001 + i) * 1e7);
            memcpy(body + 12, &la, 4);
            g_ms += 10;
            ridFromMesh(body, RID_BODY_LEN);
            run(390);
        }
        for (auto &s : g_sent)
            if (!memcmp(s.body.data() + 6, D4, 6) && s.body[0] == 0x5D) own++;
        // without the hold-back: 25 reports and their copies (50 and more); held: one full report
        // every 2 s, with its two copies (each a fix 2 s after the last)
        CHECK(own >= 12 && own <= 18, "%d of this Recon's own reports (and copies) went out in 10 s under a louder node", own);
    }

    // 7. A drone the C5 heard on 5 GHz (its Sky Spy line): reported like the S3's own.
    {
        static const uint8_t D5[6] = {0x60, 0x60, 0x1f, 0x7a, 0x22, 0x05};
        t0 = g_ms;
        ridInject(D5, -60, "1581F5FKD229400Z", 35.6, -82.55, 700, 35.59, -82.551);
        run(40);
        auto l7 = rids(t0);
        CHECK(l7.size() == 1 && has(l7[0].s, "\"mac\":\"60:60:1f:7a:22:05\"") && has(l7[0].s, "\"lat\":35.6000000") &&
                  !has(l7[0].s, "\"fts\""),
              "the C5's drone: %s", l7.empty() ? "none" : l7[0].s.c_str());
        CHECK(l7.size() == 1 && has(l7[0].s, "\"src\":\"nan\"") && has(l7[0].s, "\"idt\":0"),
              "an older C5's line: a NAN frame, no ID type: %s", l7.empty() ? "none" : l7[0].s.c_str());
    }

    // 8. A network the C5 heard named RID-<serial>: the drone's serial, a Wi-Fi beacon, its ID a serial.
    {
        static const uint8_t D6[6] = {0x60, 0x60, 0x1f, 0x14, 0x97, 0xb0};
        t0 = g_ms;
        ridInject(D6, -70, "1581F5BKD229H00D376F", 0, 0, 0, 0, 0, 1, 0);
        run(40);
        auto l8 = rids(t0);
        CHECK(l8.size() == 1 && has(l8[0].s, "\"src\":\"wifi\"") && has(l8[0].s, "\"id\":\"1581F5BKD229H00D376F\"") &&
                  has(l8[0].s, "\"idt\":1") && !has(l8[0].s, "\"lat\""),
              "the C5's RID-<serial> network: %s", l8.empty() ? "none" : l8[0].s.c_str());
    }

    // 9. The S3's own Wi-Fi: a beacon with no Remote ID in it whose network is named RID-<serial>
    // is that drone (a Wi-Fi beacon, its serial, no position); any other name is not a drone.
    {
        auto plain = [](const uint8_t bssid[6], const char *ssid) {
            uint8_t f[80] = {0x80, 0x00, 0, 0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff};
            memcpy(f + 10, bssid, 6);
            memcpy(f + 16, bssid, 6);
            int n = (int)strlen(ssid);
            f[36] = 0;
            f[37] = (uint8_t)n;
            memcpy(f + 38, ssid, n);
            ridWifiFrame(f, 38 + n, -66);
        };
        static const uint8_t D7[6] = {0x60, 0x60, 0x1f, 0x14, 0x97, 0xb1}, D8[6] = {0x10, 0x20, 0x30, 0x40, 0x50, 0x60};
        t0 = g_ms;
        plain(D7, "RID-1581F5BKD229H00D376F");
        plain(D8, "RID-HOME");
        run(40);
        auto l9 = rids(t0);
        CHECK(l9.size() == 1 && has(l9[0].s, "\"mac\":\"60:60:1f:14:97:b1\"") && has(l9[0].s, "\"src\":\"wifi\"") &&
                  has(l9[0].s, "\"id\":\"1581F5BKD229H00D376F\"") && has(l9[0].s, "\"idt\":1") && !has(l9[0].s, "\"lat\""),
              "a RID-<serial> network on the S3's own Wi-Fi, and nothing for RID-HOME: %zu lines, %s", l9.size(),
              l9.empty() ? "none" : l9[0].s.c_str());
    }

    CHECK(ridActive() == 7, "%u drones in view", (unsigned)ridActive());
    g_ms += 61000;
    run(40);
    CHECK(ridActive() == 0, "%u drones a minute after the last report", (unsigned)ridActive());
    CHECK(g_card > 0, "the card log heard them");

    // 10. A DroneScout bridge (BlueMark's DroneScout ds110). Its own Remote ID (Relay ping, named
    //     "DroneScout Bridge") is the bridge: a detection under its address (FFFA, "DroneScout
    //     Bridge"), never a drone: no line, no DASH drone, no mesh report, not counted. One heard
    //     first by its position, before its name, is a drone until the name comes: then its DASH
    //     entry goes and its report's copies stay home. The drones it relays (each its own
    //     address, its note "DS WIFI B -67 dBm drone" beside) stay drones. A node with older
    //     firmware reports the bridge as a drone: printed for the phone (which makes the bridge of
    //     it), never a DASH drone or the card's.
    {
        CHECK(ridDsName("DroneScout Bridge", 20) && ridDsName("dronescout-bridge", 20) && ridDsName("Drone Scout", 20),
              "the bridge by its name");
        CHECK(!ridDsName("DS WIFI B -67 dBm drone", 23) && !ridDsName("non-compl 2 DS WIB -67", 23) &&
                  !ridDsName("1581F5FKD229400D", 20) && !ridDsName("", 20),
              "the bridge's notes, a serial, nothing: no bridge");
        CHECK(!ridDsName("DroneScout", 5), "only the bytes given are read");

        static const uint8_t B1[6] = {0x5c, 0x01, 0x02, 0x03, 0x04, 0x05}, B2[6] = {0x5c, 0x01, 0x02, 0x03, 0x04, 0x06},
                             R1[6] = {0x5c, 0x01, 0x02, 0x03, 0x04, 0x07}, B3[6] = {0x5c, 0x01, 0x02, 0x03, 0x04, 0x08};
        auto bridge = [](const char *id, const char *self) {
            odid_initUasData(&g_uas);
            g_uas.BasicIDValid[0] = 1;
            g_uas.BasicID[0].IDType = ODID_IDTYPE_SERIAL_NUMBER;
            g_uas.BasicID[0].UAType = ODID_UATYPE_OTHER;   // as a real bridge's ping says (2026-12-05)
            strcpy(g_uas.BasicID[0].UASID, id);
            g_uas.LocationValid = 1;
            g_uas.Location.Status = ODID_STATUS_GROUND;
            g_uas.Location.Latitude = 35.5951;
            g_uas.Location.Longitude = -82.5515;
            g_uas.SelfIDValid = self != nullptr;
            if (self) strcpy(g_uas.SelfID.Desc, self);
        };
        auto lines = [](uint32_t from, const char *mac) {
            size_t n = 0;
            for (auto &l : rids(from)) n += has(l.s, (std::string("\"mac\":\"") + mac + "\"").c_str());
            return n;
        };
        auto sentOf = [](const uint8_t m[6]) {
            size_t n = 0;
            for (auto &x : g_sent) n += !memcmp(x.body.data() + 6, m, 6);
            return n;
        };
        auto count = [](const std::vector<std::string> &v, const char *mac) {
            size_t n = 0;
            for (auto &x : v) n += x == mac;
            return n;
        };
        int newDrones = g_newDrone;
        g_sent.clear();
        g_dets.clear();
        g_dashMacs.clear();
        g_forgot.clear();
        t0 = g_ms;

        // its ping as a real bridge sends it (heard 2026-12-05): its Basic ID alone, an ID of the
        // serial type, the aircraft "other", every 5 s
        bridge("DroneScout Bridge", nullptr);
        for (int s = 0; s < 6; s++) {
            advert(B1, 1, -49);
            run(5000);
        }
        CHECK(lines(t0, "5c:01:02:03:04:05") == 0 && count(g_dashMacs, "5C:01:02:03:04:05") == 0 && sentOf(B1) == 0,
              "the bridge: no line, no DASH drone, no mesh report");
        size_t b1 = 0;
        bool b1ok = true;
        for (auto &d : g_dets)
            if (d.mac == "5C:01:02:03:04:05") {
                b1++;
                b1ok = b1ok && d.match == "FFFA" && d.desc == "DroneScout Bridge" && d.rssi == -49 && d.type == 3 && !d.wifi;
            }
        CHECK(b1 >= 3 && b1ok, "the bridge a detection, FFFA, \"DroneScout Bridge\", as heard (%zu)", b1);
        CHECK(ridActive() == 0 && g_newDrone == newDrones, "the bridge is no drone in view (%u)", (unsigned)ridActive());
        CHECK(count(g_forgot, "5C:01:02:03:04:05") == 0, "never a DASH drone: nothing to forget");

        // a bridge heard first by its position: a drone until its name comes, 40 ms on
        uint32_t t1 = g_ms;
        bridge("DroneScout Bridge", nullptr);
        advert(B2, 0, -55);
        run(40);
        CHECK(lines(t1, "5c:01:02:03:04:06") == 1 && count(g_dashMacs, "5C:01:02:03:04:06") == 1 && sentOf(B2) == 1,
              "before its name, a drone: %zu lines, %zu DASH, %zu sent", lines(t1, "5c:01:02:03:04:06"),
              count(g_dashMacs, "5C:01:02:03:04:06"), sentOf(B2));
        advert(B2, 1, -55);
        run(3000);
        CHECK(lines(t1, "5c:01:02:03:04:06") == 1 && count(g_dashMacs, "5C:01:02:03:04:06") == 1 && sentOf(B2) == 1,
              "named: no more lines, DASH reports or mesh reports, its copies unsent (%zu sent)", sentOf(B2));
        CHECK(count(g_forgot, "5C:01:02:03:04:06") == 1, "its DASH drone gone, once (%zu)", count(g_forgot, "5C:01:02:03:04:06"));
        size_t b2 = 0;
        for (auto &d : g_dets) b2 += d.mac == "5C:01:02:03:04:06" && d.desc == "DroneScout Bridge";
        CHECK(b2 >= 1, "then a detection");

        // its name in its text alone, an ID beside
        uint32_t t2 = g_ms;
        static const uint8_t B4[6] = {0x5c, 0x01, 0x02, 0x03, 0x04, 0x09};
        bridge("1581F5FKD2294000", "DroneScout Bridge");
        advert(B4, 4, -60);
        advert(B4, 1, -60);
        run(1000);
        CHECK(lines(t2, "5c:01:02:03:04:09") == 0 && sentOf(B4) == 0, "named in its text: the bridge");

        // a drone it relays: a drone, the bridge's note in its text
        uint32_t t3 = g_ms;
        fill(latOf(9000), -82.5514869, 3500.0f);
        strcpy(g_uas.BasicID[0].UASID, "1581F5FKD229400R");
        g_uas.SelfIDValid = 1;
        strcpy(g_uas.SelfID.Desc, "DS WIFI B -67 dBm drone");
        advert(R1, 1, -64);
        advert(R1, 0, -64);
        advert(R1, 4, -64);
        run(1000);
        auto lr = rids(t3);
        CHECK(lines(t3, "5c:01:02:03:04:07") >= 1 && sentOf(R1) >= 1 && count(g_dashMacs, "5C:01:02:03:04:07") >= 1,
              "a relayed drone: a drone (%zu lines)", lines(t3, "5c:01:02:03:04:07"));
        CHECK(!lr.empty() && has(lr.back().s, "\"desc\":\"DS WIFI B -67 dBm drone\""), "its note in its line: %s",
              lr.empty() ? "none" : lr.back().s.c_str());
        CHECK(ridActive() == 1, "one drone in view: the relayed one, not the bridges (%u)", (unsigned)ridActive());
        CHECK(g_newDrone - newDrones == 2, "new drones: the bridge before its name, the relayed one (%d)", g_newDrone - newDrones);

        // One address, the bridge's: its ping and two drones it relays, each drone's messages after
        // its Basic ID (BT4 legacy), round and round. The ping is the bridge (its message with no
        // fix after it too); each drone a drone of its own under the address made from its ID (as
        // the app makes it), its own fixes in its own lines, never the other's.
        {
            uint8_t a1[6], a2[6], a3[6];
            ridRelayAddr("1581F5FKD229400S", a1);
            ridRelayAddr("1581F5FKD229400T", a2);
            ridRelayAddr("1581F5FKD229400T  ", a3);
            CHECK(macOf(a1) == "02:2B:C1:1B:DC:F1" && macOf(a2) == "02:2A:C1:1A:49:E5" && !memcmp(a2, a3, 6),
                  "a relayed drone's address from its ID, as the app makes it: %s %s", macOf(a1).c_str(), macOf(a2).c_str());
            static const uint8_t B5[6] = {0x5c, 0x01, 0x02, 0x03, 0x04, 0x0a};
            std::vector<double> latS, latT;
            uint32_t t5 = g_ms;
            for (int k = 0; k < 8; k++) {
                bridge("DroneScout Bridge", nullptr);
                g_uas.Location.Latitude = g_uas.Location.Longitude = 0;   // no fix of its own
                advert(B5, 1, -50);
                run(100);
                advert(B5, 0, -50);
                run(100);
                const char *ids[2] = {"1581F5FKD229400S", "1581F5FKD229400T"};
                for (int j = 0; j < 2; j++) {
                    double lat = latOf((j ? 12000 : 11000) + k);
                    (j ? latT : latS).push_back(lat);
                    fill(lat, -82.5514869, 3300.0f + k);   // seconds after the hour: 3600 at most
                    strcpy(g_uas.BasicID[0].UASID, ids[j]);
                    g_uas.SelfIDValid = 1;
                    strcpy(g_uas.SelfID.Desc, j ? "DS BT5 -80 dBm addon" : "DS WIFI B -67 dBm drone");
                    advert(B5, 1, -50);
                    run(100);
                    advert(B5, 0, -50);
                    run(100);
                    advert(B5, 4, -50);
                    run(100);
                }
                run(400);
            }
            auto isOne = [](const std::vector<double> &v, double x) {
                for (double y : v)
                    if (fabs(x - y) < 1e-8) return true;
                return false;
            };
            size_t nS = 0, nT = 0, wrong = 0;
            for (auto &l : rids(t5)) {
                if (has(l.s, "\"mac\":\"02:2b:c1:1b:dc:f1\"")) {
                    nS++;
                    wrong += !has(l.s, "\"id\":\"1581F5FKD229400S\"") || (has(l.s, "\"lat\"") && !isOne(latS, numf(l.s, "lat")));
                } else if (has(l.s, "\"mac\":\"02:2a:c1:1a:49:e5\"")) {
                    nT++;
                    wrong += !has(l.s, "\"id\":\"1581F5FKD229400T\"") || (has(l.s, "\"lat\"") && !isOne(latT, numf(l.s, "lat")));
                } else if (has(l.s, "\"mac\":\"5c:01:02:03:04:0a\"")) {
                    wrong++;
                }
            }
            CHECK(nS >= 8 && nT >= 8 && wrong == 0, "two drones through one bridge: %zu and %zu lines, %zu wrong", nS, nT, wrong);
            size_t b5 = 0;
            for (auto &d : g_dets) b5 += d.mac == "5C:01:02:03:04:0A" && d.desc == "DroneScout Bridge";
            CHECK(b5 >= 1 && count(g_dashMacs, "5C:01:02:03:04:0A") == 0 && sentOf(B5) == 0,
                  "the bridge's address: a detection, no DASH drone, no mesh report");
            CHECK(ridActive() == 3, "drones in view: the one with its own address and the two relayed (%u)", (unsigned)ridActive());
            CHECK(g_newDrone - newDrones == 4, "new drones: two more (%d)", g_newDrone - newDrones);
        }

        // an older node's report of a bridge: printed for the phone, never a DASH drone or the card's
        uint32_t t4 = g_ms;
        memset(body, 0, sizeof body);
        body[0] = 0x71, body[1] = 0x2B, body[2] = 0x3D;
        body[3] = (uint8_t)(int8_t)-58;
        body[4] = 2;
        body[5] = 1;   // a Basic ID
        memcpy(body + 6, B3, 6);
        memcpy(body + 46, "DroneScout Bridge", 17);
        int dash = g_dash, card = g_card;
        ridFromMesh(body, RID_BODY_LEN);
        g_ms += 150;
        ridFromMesh(body, RID_BODY_LEN);   // its copy
        CHECK(lines(t4, "5c:01:02:03:04:08") == 1, "the node's report of it printed once, for the phone");
        CHECK(g_dash == dash && count(g_forgot, "5C:01:02:03:04:08") == 1 && g_card == card,
              "never a DASH drone (%d), any made of it gone (%zu), not on the card (%d)", g_dash - dash,
              count(g_forgot, "5C:01:02:03:04:08"), g_card - card);
    }

    // 11. The bridge on every path that hears Bluetooth Remote ID, by the same check: Sky Spy's own
    //     decoder (the route ridBleAdvert returns: its own Remote ID no drone, a relayed drone under
    //     its own address) and the Detector's Remote ID filter (ridDsBridgeAdvert: the bridge named
    //     as one, never "Remote ID broadcast"). Routed with the mesh paused too (keep false). A
    //     bridge back after a quiet minute (its relay forgotten) is the bridge still: a relayed
    //     drone's message first is never a drone under the bridge's address. Ordinary drones,
    //     single messages or packs, are untouched.
    {
        static const uint8_t BX[6] = {0x5d, 0x01, 0x02, 0x03, 0x04, 0x01}, BP[6] = {0x5d, 0x01, 0x02, 0x03, 0x04, 0x02},
                             D1[6] = {0x60, 0x60, 0x1f, 0x7a, 0x33, 0x01}, D2[6] = {0x60, 0x60, 0x1f, 0x7a, 0x33, 0x02};
        // a legacy advert carrying message [which] of g_uas (0 location, 1 basic ID, 4 self ID)
        auto legacy = [](uint8_t a[31], int which) {
            static const uint8_t h[6] = {0x1E, 0x16, 0xFA, 0xFF, 0x0D, 0x00};
            memset(a, 0, 31);
            memcpy(a, h, 6);
            if (which == 0) encodeLocationMessage((ODID_Location_encoded *)(a + 6), &g_uas.Location);
            else if (which == 1) encodeBasicIDMessage((ODID_BasicID_encoded *)(a + 6), &g_uas.BasicID[0]);
            else encodeSelfIDMessage((ODID_SelfID_encoded *)(a + 6), &g_uas.SelfID);
        };
        // an extended advert carrying a pack: g_uas's Basic ID and its Self ID
        auto packed = [](uint8_t a[59]) {
            memset(a, 0, 59);
            a[0] = 58, a[1] = 0x16, a[2] = 0xFA, a[3] = 0xFF, a[4] = 0x0D, a[5] = 0;
            uint8_t *m = a + 6;
            m[0] = 0xF2, m[1] = ODID_MESSAGE_SIZE, m[2] = 2;
            encodeBasicIDMessage((ODID_BasicID_encoded *)(m + 3), &g_uas.BasicID[0]);
            encodeSelfIDMessage((ODID_SelfID_encoded *)(m + 3 + ODID_MESSAGE_SIZE), &g_uas.SelfID);
        };
        auto drone = [](const char *id) {
            odid_initUasData(&g_uas);
            g_uas.BasicIDValid[0] = 1;
            g_uas.BasicID[0].IDType = ODID_IDTYPE_SERIAL_NUMBER;
            g_uas.BasicID[0].UAType = ODID_UATYPE_HELICOPTER_OR_MULTIROTOR;
            strcpy(g_uas.BasicID[0].UASID, id);
            g_uas.LocationValid = 1;
            g_uas.Location.Status = ODID_STATUS_AIRBORNE;
            g_uas.Location.Latitude = latOf(11000);
            g_uas.Location.Longitude = -82.5514869;
            g_uas.Location.TimeStamp = 3300.0f;
            g_uas.SelfIDValid = 1;
            strcpy(g_uas.SelfID.Desc, "survey");
        };
        auto ping = []() {
            odid_initUasData(&g_uas);
            g_uas.BasicIDValid[0] = 1;
            g_uas.BasicID[0].IDType = ODID_IDTYPE_SERIAL_NUMBER;
            g_uas.BasicID[0].UAType = ODID_UATYPE_OTHER;
            strcpy(g_uas.BasicID[0].UASID, "DroneScout Bridge");
            g_uas.SelfIDValid = 1;
            strcpy(g_uas.SelfID.Desc, "");
        };
        auto same = [](const uint8_t x[6], const uint8_t y[6]) { return !memcmp(x, y, 6); };
        uint8_t a[31], p[59], to[6], want[6];

        // an ordinary drone, its own address: never the bridge, on either path
        drone("1581F5FKD229400Q");
        legacy(a, 1);
        CHECK(ridBleAdvert(a, 31, D1, -70, to, false) == RID_ROUTE_OWN && same(to, D1), "a drone's Basic ID: its own address");
        CHECK(!ridDsBridgeAdvert(a, 31, D1), "a drone's Basic ID: no bridge for the Detector");
        legacy(a, 0);
        CHECK(ridBleAdvert(a, 31, D1, -70, to, false) == RID_ROUTE_OWN && same(to, D1) && !ridDsBridgeAdvert(a, 31, D1),
              "its position: its own address, no bridge");
        // an ordinary drone sending packs (Bluetooth 5): the same
        drone("1581F5FKD229400R");
        packed(p);
        CHECK(ridBleAdvert(p, 59, D2, -70, to, false) == RID_ROUTE_OWN && same(to, D2) && !ridDsBridgeAdvert(p, 59, D2),
              "a drone's pack: its own address, no bridge");

        // an advert with no Remote ID in it: no bridge, its own
        uint8_t plain[8] = {0x02, 0x01, 0x06, 0x04, 0x09, 'a', 'b', 'c'};
        CHECK(!ridDsBridgeAdvert(plain, 8, BX) && ridBleAdvert(plain, 8, BX, -70, to, false) == RID_ROUTE_OWN,
              "no Remote ID: no bridge");

        // the bridge's ping: the bridge on both paths
        ping();
        legacy(a, 1);
        CHECK(ridDsBridgeAdvert(a, 31, BX), "the ping: the bridge, for the Detector");
        CHECK(ridBleAdvert(a, 31, BX, -60, to, false) == RID_ROUTE_BRIDGE, "the ping: the bridge's own, no drone for Sky Spy");
        // a drone it relays, from the same address: the drone under its own, the address the bridge's still
        drone("ZZZZA0000000010");
        ridRelayAddr("ZZZZA0000000010", want);
        legacy(a, 1);
        CHECK(ridBleAdvert(a, 31, BX, -60, to, false) == RID_ROUTE_RELAYED && same(to, want),
              "a relayed drone's Basic ID: under the address made from its ID");
        CHECK(ridDsBridgeAdvert(a, 31, BX), "a relayed drone's Basic ID from the bridge: the bridge's address, for the Detector");
        legacy(a, 0);
        CHECK(ridBleAdvert(a, 31, BX, -60, to, false) == RID_ROUTE_RELAYED && same(to, want), "its position after it: the same drone");

        // quiet past a relay's minute, then a relayed drone's position before any Basic ID: no one's
        // (never a drone under the bridge's address), then its Basic ID: that drone's, kept and reported
        g_ms += 65000;   // a relay is forgotten after 60 s unheard (rid.cpp RID_EXPIRE_MS)
        run(100);
        uint32_t t5 = g_ms;
        size_t dashAt = g_dashMacs.size();
        legacy(a, 0);
        CHECK(ridBleAdvert(a, 31, BX, -60, to) == RID_ROUTE_NONE, "back after a quiet minute, a relayed position first: no one's");
        CHECK(ridDsBridgeAdvert(a, 31, BX), "and for the Detector: the bridge's still");
        legacy(a, 1);
        CHECK(ridBleAdvert(a, 31, BX, -60, to) == RID_ROUTE_RELAYED && same(to, want), "then the drone's Basic ID: its own");
        legacy(a, 0);
        ridBleAdvert(a, 31, BX, -60, to);
        run(1000);
        size_t atBridge = 0, atDrone = 0, dashBridge = 0;
        for (auto &l : rids(t5)) {
            atBridge += has(l.s, "\"mac\":\"5d:01:02:03:04:01\"");
            atDrone += has(l.s, "\"ZZZZA0000000010\"");
        }
        for (size_t i = dashAt; i < g_dashMacs.size(); i++) dashBridge += g_dashMacs[i] == "5D:01:02:03:04:01";
        CHECK(atBridge == 0 && atDrone >= 1, "lines: none under the bridge's address (%zu), the drone's under its own (%zu)",
              atBridge, atDrone);
        CHECK(dashBridge == 0, "no DASH drone at the bridge's address (%zu)", dashBridge);

        // a pack naming the bridge (a ping in Bluetooth 5): the bridge
        ping();
        packed(p);
        CHECK(ridDsBridgeAdvert(p, 59, BP) && ridBleAdvert(p, 59, BP, -60, to, false) == RID_ROUTE_BRIDGE, "a pack naming it: the bridge");

        // and the ordinary drone after all of it: untouched
        drone("1581F5FKD229400Q");
        legacy(a, 1);
        CHECK(ridBleAdvert(a, 31, D1, -70, to, false) == RID_ROUTE_OWN && same(to, D1) && !ridDsBridgeAdvert(a, 31, D1),
              "the ordinary drone after: its own address, no bridge");
    }

    if (g_dump) fclose(g_dump);
    printf("%d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
