// Host test of the catch log and its catch-up (lib/oui_mesh/src/rb_detlog.cpp) and of the paced
// list answers (lib/oui_mesh/src/rb_pace.cpp): every catch numbered under the boot id whoever
// listens, an update never kept, a drone's reports thinned, the PSRAM ring through wrap-around,
// `det since` with its pacing, its lost counts and the link that asked, a firmware update taking
// the log's memory; a list sent whole lines at a time to the link that asked, at once for the
// Recon itself or MCP. Every line printed is also written to build-host/det_lines.txt for the
// JSON check in run_tests.sh. No hardware needed.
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

// ------------------------------------------------------------- the world it runs in
static uint32_t g_ms = 1000;
uint32_t millis() { return g_ms; }
uint32_t wdBoot() { return 0x1234ABCDu; }

static bool g_failBig;                            // PSRAM is out (for blocks over 100 KB)
void *heap_caps_malloc(size_t n, uint32_t) { return g_failBig && n > 100000 ? nullptr : malloc(n); }
void *heap_caps_calloc(size_t c, size_t n, uint32_t) { return g_failBig && c * n > 100000 ? nullptr : calloc(c, n); }
void heap_caps_free(void *p) { free(p); }

// What each listener got, as lines: every listener (live, rb_out), and the Bluetooth console or
// USB alone (a catch-up and a list answer only the link that asked).
struct Sink {
    std::string part;
    std::vector<std::string> lines;
    size_t bytes = 0;
    void add(const uint8_t *b, size_t n)
    {
        bytes += n;
        for (size_t i = 0; i < n; i++) {
            if (b[i] != '\n') {
                part += (char)b[i];
                continue;
            }
            if (!part.empty() && part.back() == '\r') part.pop_back();
            lines.push_back(part);
            part.clear();
        }
    }
    void clear()
    {
        part.clear();
        lines.clear();
        bytes = 0;
    }
};
static Sink g_live, g_ble, g_usb;
static FILE *g_dump;

static bool g_listen = true;                      // someone listens (USB open or a phone linked)
static bool g_bleUp = true;                       // a paired phone on the Bluetooth console
static size_t g_bleQueued;                        // bytes waiting for the phone
static bool g_usbUp = true;
static size_t g_usbRoom = 32768;
static uint8_t g_src = RBM_SRC_BLE;
static bool g_capturing;                          // MCP keeps what a verb prints

HostSerial Serial;
int HostSerial::availableForWrite() { return (int)g_usbRoom; }
size_t HostSerial::write(const uint8_t *, size_t n) { return n; }
HostSerial::operator bool() const { return g_usbUp; }

static void dump(const uint8_t *b, size_t n)
{
    if (g_dump) fwrite(b, 1, n, g_dump);
}

RbOut rb_out;
size_t RbOut::write(const uint8_t *b, size_t n)
{
    g_live.add(b, n);
    dump(b, n);
    return n;
}
RbOut::operator bool() const { return g_listen; }
size_t rb_out_usb_room(void) { return g_usbUp ? g_usbRoom : 0; }
bool rb_out_usb_packet(const uint8_t *p, size_t n)
{
    if (!g_usbUp || n > g_usbRoom) return false;
    g_usb.add(p, n);
    dump(p, n);
    return true;
}
bool rb_out_capturing(void) { return g_capturing; }

bool rb_ble_ready(void) { return g_bleUp; }
void rb_ble_text(const uint8_t *b, size_t n)
{
    if (!g_bleUp) return;
    g_ble.add(b, n);
    g_bleQueued += n;
    dump(b, n);
}
size_t rb_ble_room(void) { return g_bleUp ? 65535 - std::min<size_t>(g_bleQueued, 65535) : 0; }
size_t rb_ble_queued(void) { return g_bleUp ? g_bleQueued : 0; }
uint8_t rbmesh_console_src(void) { return g_src; }

static int g_fix;                                 // 0 none, 1 the phone's, 2 onboard
bool gpsFixNow(double &lat, double &lon, float &acc, GpsUse *use)
{
    if (!g_fix) return false;
    lat = 35.5950581;
    lon = -82.5514869;
    acc = g_fix == 1 ? 4.6f : 2.1f;
    if (use) *use = g_fix == 1 ? GPS_USE_PHONE : GPS_USE_ONBOARD;
    return true;
}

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

static long num(const std::string &l, const char *k)
{
    std::string key = std::string("\"") + k + "\":";
    size_t i = l.find(key);
    return i == std::string::npos ? -1 : atol(l.c_str() + i + key.size());
}

static std::string str(const std::string &l, const char *k)
{
    std::string key = std::string("\"") + k + "\":\"";
    size_t i = l.find(key);
    if (i == std::string::npos) return "";
    size_t e = l.find('"', i + key.size());
    return l.substr(i + key.size(), e - i - key.size());
}

static bool starts(const std::string &l, const char *p) { return l.compare(0, strlen(p), p) == 0; }
static bool has(const std::string &l, const char *p) { return l.find(p) != std::string::npos; }

static std::vector<std::string> with(const std::vector<std::string> &ls, const char *p)
{
    std::vector<std::string> out;
    for (auto &l : ls)
        if (starts(l, p)) out.push_back(l);
    return out;
}

static void say(const char *args) { detlogConsole("det", args); }

// Runs a catch-up to its end, the phone's link taking everything each pass.
static void drain(Sink &s, int maxPasses = 200000)
{
    for (int k = 0; k < maxPasses; k++) {
        g_bleQueued = 0;
        detlogTick();
        if (!s.lines.empty() && starts(s.lines.back(), "DETDONE")) return;
    }
}

// Paced lists to their end.
static void drainLists(int maxPasses = 10000)
{
    for (int k = 0; k < maxPasses && rb_list_pending(); k++) {
        g_bleQueued = 0;
        rb_list_tick();
    }
}

// A detection of device i: this Recon's own, or relayed by node.
static uint32_t det(uint32_t i, const char *node = "ABCDEF", bool update = false, bool print = true, const char *desc = nullptr)
{
    char mac[18], d[64];
    snprintf(mac, sizeof mac, "c0:%02x:%02x:%02x:%02x:01", (unsigned)(i >> 24) & 255, (unsigned)(i >> 16) & 255,
             (unsigned)(i >> 8) & 255, (unsigned)i & 255);
    if (desc) snprintf(d, sizeof d, "%s", desc);
    else snprintf(d, sizeof d, "Tracker %u%s%s", (unsigned)i, strcmp(node, "ABCDEF") ? " [mesh " : "", strcmp(node, "ABCDEF") ? node : "");
    if (strcmp(node, "ABCDEF") && !desc) strncat(d, "]", sizeof d - strlen(d) - 1);
    return detlogDetection(mac, node, i % 2 ? "C0FFEE" : "", d, -40 - (int)(i % 50), (uint8_t)(i % 12), i % 3 == 0,
                           update, !strcmp(node, "ABCDEF"), print);
}

static uint32_t macNum(const std::string &l)
{
    std::string m = str(l, "mac");                // C0:ii:ii:ii:ii:01
    unsigned a, b, c, d;
    if (sscanf(m.c_str(), "C0:%x:%x:%x:%x:01", &a, &b, &c, &d) != 4) return 0xFFFFFFFF;
    return a << 24 | b << 16 | c << 8 | d;
}

// A drone's wire body (rid.cpp encode): node, rssi, src, what it says, its MAC, where it is.
static void ridBody(uint8_t b[109], uint8_t droneNo, uint8_t hasBits, int32_t lat7 = 355950000, const char *id = "1581F5FKD229400B")
{
    memset(b, 0, 109);
    uint8_t *p = b;
    *p++ = 0xAB, *p++ = 0xCD, *p++ = 0xEF;        // heard by this node
    *p++ = (uint8_t)(int8_t)-71;
    *p++ = 2;                                     // BLE
    *p++ = hasBits;
    uint8_t mac[6] = {0x60, 0x60, 0x1F, 0x00, 0x00, droneNo};
    memcpy(p, mac, 6);
    p += 6;
    auto put16 = [&](int32_t v) { *p++ = v & 0xFF; *p++ = (v >> 8) & 0xFF; };
    auto put32 = [&](int32_t v) { put16(v & 0xFFFF); put16((v >> 16) & 0xFFFF); };
    put32(lat7);
    put32(-825510000);
    put16(120), put16(118), put16(45);             // alt geo, baro, height
    put16(1234), put16(-56), put16(2705);          // speed 12.34 m/s, vspeed -0.56, dir 270.5
    *p++ = 2, *p++ = 2, *p++ = 1, *p++ = 1;        // status, UA type, ID type, op location type
    put32(355940000);
    put32(-825520000);
    put16(30);
    memcpy(p, id, strlen(id));
    p += 20;
    memcpy(p, "OP\"1\\", 5);                      // an operator ID with a quote and a backslash
    p += 20;
    memcpy(p, "Survey \x01 flight\xff", 16);      // a control byte and a non-ASCII one
}

// The wire extension after the 109 bytes (ouispy-detector rid.cpp encode): fix time fts10
// (0.1 s after the hour), accuracies, an EU class, an operating area, the system time, a CAA ID.
static void ridExt(uint8_t x[44], uint16_t fts10)
{
    memset(x, 0, 44);
    uint8_t *p = x;
    auto put16 = [&](int32_t v) { *p++ = v & 0xFF; *p++ = (v >> 8) & 0xFF; };
    *p++ = 1;                                     // version
    *p++ = 1;                                     // height above ground
    *p++ = 10 | 4 << 4;                           // horizontal and vertical accuracy
    *p++ = 3 | 2 << 4;                            // pressure and speed accuracy
    put16(fts10);
    *p++ = 3;                                     // its accuracy
    *p++ = 1;                                     // EU class
    *p++ = 2 | 3 << 4;                            // category 2, class 3
    put16(4), put16(150);                         // area: 4 aircraft within 150 m
    put16(120), put16(-1000);                     // ceiling 120 m, no floor
    put16(100000000 & 0xFFFF), put16(100000000 >> 16);   // system time: 2019-01-01 + 100000000 s
    *p++ = 1;                                     // operator ID type
    *p++ = 2;                                     // the second ID: a CAA registration
    *p++ = 0xFF;                                  // no authentication
    memcpy(p, "CAA-1234-AB", 11);
}

// The live line as its replayed DETR line: "t" first, "age" last.
static std::string asReplay(const std::string &live, long age)
{
    bool rid = starts(live, "RID {");
    std::string body = live.substr(rid ? 5 : 1, live.size() - (rid ? 6 : 2));
    return std::string("DETR {\"t\":\"") + (rid ? "rid" : "det") + "\"," + body + ",\"age\":" + std::to_string(age) + "}";
}

static void status(long &seq, long &kept, long &oldest)
{
    g_live.clear();
    say("log");
    auto st = with(g_live.lines, "DETST ");
    seq = st.empty() ? -1 : num(st[0], "seq");
    kept = st.empty() ? -1 : num(st[0], "kept");
    oldest = st.empty() ? -1 : num(st[0], "oldest");
}

// ---------------------------------------------------------------------- tests
int main(int argc, char **argv)
{
    g_dump = fopen(argc > 1 ? argv[1] : "build-host/det_lines.txt", "w");
    const char *BOOT = "1234ABCD";

    // 1. Live lines: the line each always was, with its boot id and number; an update has neither.
    g_fix = 1;
    CHECK(det(1) == 1, "the first catch is not number 1");
    g_fix = 0;
    CHECK(det(2, "A1B2C3") == 2, "a mesh catch is not number 2");
    CHECK(det(2, "A1B2C3", true) == 0, "an update was numbered");
    g_fix = 2;
    CHECK(det(3, "ABCDEF", false, true, "Cam \"Axon\" \\ body\x01") == 3, "number 3");
    g_fix = 0;
    auto live = g_live.lines;
    CHECK(live.size() == 4, "%zu live lines", live.size());
    if (live.size() == 4) {
        CHECK(live[0] == "{\"mac\":\"C0:00:00:00:01:01\",\"alias\":\"\",\"rssi\":-41,\"type\":\"MAC\",\"match\":\"C0FFEE\","
                         "\"desc\":\"Tracker 1\",\"node\":\"ABCDEF\",\"dom\":\"ble\",\"lat\":35.5950581,\"lon\":-82.5514869,"
                         "\"acc\":4.6,\"gsrc\":\"phone\",\"boot\":\"1234ABCD\",\"seq\":1}",
              "own catch: %s", live[0].c_str());
        CHECK(live[1] == "{\"mac\":\"C0:00:00:00:02:01\",\"alias\":\"\",\"rssi\":-42,\"type\":\"CID\",\"match\":\"\","
                         "\"desc\":\"Tracker 2 [mesh A1B2C3]\",\"node\":\"A1B2C3\",\"dom\":\"ble\",\"boot\":\"1234ABCD\",\"seq\":2}",
              "mesh catch: %s", live[1].c_str());
        CHECK(has(live[2], "\"upd\":1") && !has(live[2], "\"seq\"") && !has(live[2], "\"boot\""), "update: %s", live[2].c_str());
        CHECK(has(live[3], "\"desc\":\"Cam \\\"Axon\\\" \\\\ body \"") && str(live[3], "gsrc") == "onboard" &&
                  has(live[3], "\"dom\":\"wifi\"") && has(live[3], "\"acc\":2.1"),
              "escaped desc, onboard fix: %s", live[3].c_str());
    }
    CHECK(detlogSeq() == 3 && detlogBoot() == 0x1234ABCDu, "detlogSeq %u", (unsigned)detlogSeq());

    // ... and with no one listening (or the feed off) a catch is kept all the same, unprinted
    g_live.clear();
    CHECK(det(4, "ABCDEF", false, false) == 4 && g_live.lines.empty(), "a catch printed to no one was not kept");

    // 2. Drones: the first report kept, the next ones within 5 s not, one that says more kept,
    //    then one every 5 s; every report printed live, only the kept ones numbered.
    g_live.clear();
    uint8_t body[109];
    ridBody(body, 1, 1 | 2);                      // basic ID and location
    CHECK(detlogRid(body, 109, true) == 5, "the drone's first report not kept");
    g_ms += 1000;
    CHECK(detlogRid(body, 109, true) == 0, "a report a second later was kept");
    ridBody(body, 1, 1 | 2 | 4 | 8 | 16);         // system, operator, self ID: says more
    g_ms += 1000;
    CHECK(detlogRid(body, 109, true) == 6, "a report that says more was not kept");
    g_ms += 1000;
    CHECK(detlogRid(body, 109, true) == 0, "a report 1 s after the last kept one was kept");
    g_ms += 4000;
    CHECK(detlogRid(body, 109, true) == 7, "a report 5 s after the last kept one was not kept");
    ridBody(body, 2, 1);
    CHECK(detlogRid(body, 109, true) == 8, "a second drone's first report was not kept");
    auto rid = with(g_live.lines, "RID {");
    CHECK(rid.size() == 6, "%zu RID lines", rid.size());
    if (rid.size() == 6) {
        CHECK(rid[0] == "RID {\"mac\":\"60:60:1f:00:00:01\",\"node\":\"ABCDEF\",\"rssi\":-71,\"src\":\"ble\","
                        "\"id\":\"1581F5FKD229400B\",\"idt\":1,\"uat\":2,\"lat\":35.5950000,\"lon\":-82.5510000,\"alt\":120,"
                        "\"altb\":118,\"hagl\":45,\"spd\":12.34,\"vspd\":-0.56,\"hdg\":270.5,\"st\":2,\"boot\":\"1234ABCD\",\"seq\":5}",
              "RID line: %s", rid[0].c_str());
        CHECK(!has(rid[1], "\"seq\"") && !has(rid[1], "\"boot\""), "an unkept report has a number: %s", rid[1].c_str());
        CHECK(has(rid[2], ",\"plat\":35.5940000,\"plon\":-82.5520000,\"palt\":30,\"ploc\":1,\"op\":\"OP\\\"1\\\\\","
                          "\"desc\":\"Survey ? flight?\",\"boot\":\"1234ABCD\",\"seq\":6}"),
              "the rest of Remote ID, escaped as rid.cpp did: %s", rid[2].c_str());
    }

    // 3. A catch-up: to the Bluetooth console alone, each line as it was plus "t" and its age.
    std::vector<std::string> allLive;
    for (auto &l : live)
        if (has(l, "\"seq\"")) allLive.push_back(l);
    for (auto &l : rid)
        if (has(l, "\"seq\"")) allLive.push_back(l);
    // (4, unprinted, sits between them in number order)
    g_ms += 5000;
    g_live.clear();
    g_ble.clear();
    say("since 1234ABCD 0");
    detlogTick();
    auto since = with(g_ble.lines, "DETSINCE ");
    CHECK(since.size() == 1 && num(since[0], "from") == 1 && num(since[0], "to") == 8 && num(since[0], "n") == 8 &&
              num(since[0], "lost") == 0 && num(since[0], "same") == 1 && str(since[0], "boot") == BOOT,
          "DETSINCE: %s", since.empty() ? "none" : since[0].c_str());
    auto rep = with(g_ble.lines, "DETR ");
    CHECK(rep.size() == 8, "%zu DETR lines", rep.size());
    for (auto &r : rep) {
        long seq = num(r, "seq");
        for (auto &l : allLive)
            if (num(l, "seq") == seq) {
                long age = num(r, "age");
                CHECK(r == asReplay(l, age), "\n  live %s\n  DETR %s", l.c_str(), r.c_str());
                CHECK(age > 0 && age <= 15000, "age %ld", age);
            }
    }
    if (rep.size() == 8) {
        CHECK(num(rep[0], "age") == 12000 && num(rep[4], "age") == 12000 && num(rep[5], "age") == 10000 && num(rep[7], "age") == 5000,
              "ages: %ld %ld %ld", num(rep[0], "age"), num(rep[4], "age"), num(rep[7], "age"));
        CHECK(starts(rep[3], "DETR {\"t\":\"det\",\"mac\":\"C0:00:00:00:04:01\""), "the unprinted catch: %s", rep[3].c_str());
        CHECK(starts(rep[4], "DETR {\"t\":\"rid\","), "a drone: %s", rep[4].c_str());
    }
    auto done = with(g_ble.lines, "DETDONE ");
    CHECK(done.size() == 1 && num(done[0], "sent") == 8 && num(done[0], "lost") == 0 && num(done[0], "to") == 8,
          "DETDONE: %s", done.empty() ? "none" : done[0].c_str());
    CHECK(!g_ble.lines.empty() && g_ble.lines.back() == (done.empty() ? "" : done[0]), "DETDONE comes last");
    CHECK(g_usb.lines.empty() && g_live.lines.empty(), "a catch-up for the phone went elsewhere too");

    // 4. What is asked for: after a number, up to a number, another boot, nothing left.
    struct Ask { const char *args; long from, to, n, lost, same; } asks[] = {
        {"since 1234ABCD 2", 3, 8, 6, 0, 1},
        {"since 1234abcd 0 2", 1, 2, 2, 0, 1},
        {"since DEADBEEF 5", 1, 8, 8, 0, 0},
        {"since - 0", 1, 8, 8, 0, 0},
        {"since 1234ABCD 8", 9, 8, 0, 0, 1},
        {"since 1234ABCD 99", 9, 8, 0, 0, 1},
    };
    for (auto &a : asks) {
        g_ble.clear();
        say(a.args);
        drain(g_ble);
        auto s = with(g_ble.lines, "DETSINCE ");
        auto r = with(g_ble.lines, "DETR ");
        auto d = with(g_ble.lines, "DETDONE ");
        CHECK(s.size() == 1 && num(s[0], "from") == a.from && num(s[0], "to") == a.to && num(s[0], "n") == a.n &&
                  num(s[0], "lost") == a.lost && num(s[0], "same") == a.same,
              "%s: %s", a.args, s.empty() ? "none" : s[0].c_str());
        CHECK((long)r.size() == a.n && d.size() == 1 && num(d[0], "sent") == a.n, "%s: %zu DETR", a.args, r.size());
        for (size_t k = 0; k < r.size(); k++) CHECK(num(r[k], "seq") == a.from + (long)k, "%s: seq order", a.args);
    }

    // 5. A bad ask is refused, out loud, never as `ERR usage:`; from the Recon itself too. The
    //    Detector's own det verbs are not ours.
    const char *bad[] = {"since", "since 1234ABCD", "since zz 1", "since 1234ABCD -1", "since 1234ABCD 1 x", "since 12345678901 1"};
    for (auto b : bad) {
        g_live.clear();
        g_ble.clear();
        say(b);
        CHECK(g_live.lines.size() == 1 && starts(g_live.lines[0], "ERR det since: ") && g_ble.lines.empty(), "%s: %s", b,
              g_live.lines.empty() ? "nothing" : g_live.lines[0].c_str());
    }
    g_src = RBM_SRC_LOCAL;
    g_live.clear();
    say("since - 0");
    CHECK(g_live.lines.size() == 1 && g_live.lines[0] == "ERR det since: asked over USB or Bluetooth only", "local: %s",
          g_live.lines.empty() ? "nothing" : g_live.lines[0].c_str());
    g_src = RBM_SRC_BLE;
    g_capturing = true;                          // over MCP: its lines would pass MCP's location gate
    g_live.clear();
    g_ble.clear();
    say("since - 0");
    detlogTick();
    CHECK(g_live.lines.size() == 1 && starts(g_live.lines[0], "ERR det since: the phone app") && g_ble.lines.empty(),
          "MCP: %s", g_live.lines.empty() ? "nothing" : g_live.lines[0].c_str());
    g_capturing = false;
    CHECK(!detlogConsole("det", "devices") && !detlogConsole("det", "") && !detlogConsole("wd", "since - 0"),
          "took a verb that is not its own");

    // 6. Asked over USB: the answer goes to USB alone.
    g_src = RBM_SRC_USB;
    g_ble.clear();
    g_usb.clear();
    say("since 1234ABCD 6");
    for (int k = 0; k < 10; k++) detlogTick();
    CHECK(with(g_usb.lines, "DETR ").size() == 2 && with(g_usb.lines, "DETDONE ").size() == 1 && g_ble.lines.empty(),
          "USB catch-up: %zu lines on USB, %zu on Bluetooth", g_usb.lines.size(), g_ble.lines.size());
    g_src = RBM_SRC_BLE;

    // 7. Paced: nothing while 8 KB wait for the phone, at most about 4 KB a pass.
    for (uint32_t i = 100; i < 400; i++) det(i, i % 2 ? "ABCDEF" : "0A0B0C", false, false);
    g_ble.clear();
    g_bleQueued = 9000;
    say("since 1234ABCD 0");
    detlogTick();
    CHECK(with(g_ble.lines, "DETR ").empty(), "replayed while the phone had 9 KB waiting");
    g_bleQueued = 0;
    size_t before = g_ble.bytes;
    detlogTick();
    size_t pass = g_ble.bytes - before;
    CHECK(pass >= 3500 && pass < 4096 + DL_LINE_MAX, "one pass sent %zu bytes", pass);
    drain(g_ble);
    CHECK(with(g_ble.lines, "DETR ").size() == 308, "%zu DETR", with(g_ble.lines, "DETR ").size());

    // 8. The link going ends a catch-up (no DETDONE: the app asks again once it is back).
    g_ble.clear();
    say("since 1234ABCD 0");
    detlogTick();
    g_bleUp = false;
    detlogTick();
    g_bleUp = true;
    for (int k = 0; k < 50; k++) {
        g_bleQueued = 0;
        detlogTick();
    }
    CHECK(with(g_ble.lines, "DETDONE ").empty() && with(g_ble.lines, "DETR ").size() < 308, "went on after the link went");

    // 9. Wrap-around: the oldest go, a catch-up counts them lost and sends the rest, each the same
    //    as its live line.
    g_live.clear();
    long seq0, kept0, old0;
    status(seq0, kept0, old0);
    CHECK(seq0 == 308 && kept0 == 308 && old0 == 1, "DETST before: seq %ld kept %ld oldest %ld", seq0, kept0, old0);
    g_live.clear();
    std::vector<std::string> wrapLive;
    for (uint32_t i = 1000; i < 13000; i++) {
        det(i, i % 3 ? "ABCDEF" : "0A0B0C");
        if (i % 7 == 0) {
            ridBody(body, (uint8_t)(i % 5), 1 | 2, 355950000 + (int32_t)i);
            g_ms += 5001;
            detlogRid(body, 109, true);
        }
    }
    for (auto &l : g_live.lines)
        if (has(l, "\"seq\"")) wrapLive.push_back(l);
    long seq1, kept1, old1;
    status(seq1, kept1, old1);
    CHECK(seq1 == (long)(308 + 12000 + 1715) && kept1 > 4000 && kept1 < seq1 && old1 == seq1 - kept1 + 1,
          "DETST after: seq %ld kept %ld oldest %ld", seq1, kept1, old1);
    g_ble.clear();
    say("since 1234ABCD 0");
    drain(g_ble);
    since = with(g_ble.lines, "DETSINCE ");
    rep = with(g_ble.lines, "DETR ");
    CHECK(since.size() == 1 && num(since[0], "from") == old1 && num(since[0], "lost") == old1 - 1 && num(since[0], "n") == kept1,
          "DETSINCE after wrap: %s", since.empty() ? "none" : since[0].c_str());
    CHECK((long)rep.size() == kept1, "%zu DETR of %ld kept", rep.size(), kept1);
    size_t checked = 0, mism = 0;
    for (auto &r : rep) {
        long seq = num(r, "seq");
        long k = seq - (308 + 1);                 // wrapLive[0] is number 309
        if (k < 0 || k >= (long)wrapLive.size()) continue;
        checked++;
        if (r != asReplay(wrapLive[k], num(r, "age"))) {
            if (mism++ < 3) printf("  live %s\n  DETR %s\n", wrapLive[k].c_str(), r.c_str());
        }
    }
    CHECK(checked == rep.size() && !mism, "%zu of %zu replayed lines checked, %zu differ", checked, rep.size(), mism);
    long prev = 0;
    bool ordered = true;
    for (auto &r : rep) {
        if (num(r, "seq") != prev + 1 && prev) ordered = false;
        prev = num(r, "seq");
    }
    CHECK(ordered, "the replay skipped or repeated a number");
    // a block found through the index: asked from the middle
    g_ble.clear();
    char ask[64];
    snprintf(ask, sizeof ask, "since 1234ABCD %ld %ld", old1 + 1000, old1 + 1100);
    say(ask);
    drain(g_ble);
    rep = with(g_ble.lines, "DETR ");
    CHECK(rep.size() == 100 && num(rep[0], "seq") == old1 + 1001 && num(rep.back(), "seq") == old1 + 1100,
          "from the middle: %zu, first %ld", rep.size(), rep.empty() ? -1 : num(rep[0], "seq"));

    // 10. The log lets catches go while a catch-up runs: counted lost, the rest sent.
    g_ble.clear();
    say("since 1234ABCD 0");
    g_bleQueued = 0;
    detlogTick();
    for (uint32_t i = 20000; i < 26000; i++) det(i, "ABCDEF", false, false);
    drain(g_ble);
    done = with(g_ble.lines, "DETDONE ");
    rep = with(g_ble.lines, "DETR ");
    CHECK(done.size() == 1 && num(done[0], "lost") > old1 - 1 && num(done[0], "sent") == (long)rep.size() &&
              num(done[0], "sent") + num(done[0], "lost") == seq1,
          "DETDONE: %s (%zu DETR)", done.empty() ? "none" : done[0].c_str(), rep.size());

    // 11. A firmware update takes the log's memory: every catch asked for after is lost, the
    //     numbers go on; the log comes back a minute later, empty.
    long seq2, kept2, old2;
    status(seq2, kept2, old2);
    g_live.clear();
    detlogRelease();
    CHECK(with(g_live.lines, "[DET]").size() == 1, "no word of the release");
    CHECK(det(30000) == (uint32_t)seq2 + 1, "the number did not go on");
    g_ble.clear();
    say("since 1234ABCD 0");
    drain(g_ble);
    since = with(g_ble.lines, "DETSINCE ");
    CHECK(since.size() == 1 && num(since[0], "n") == 0 && num(since[0], "lost") == seq2 + 1, "after the release: %s",
          since.empty() ? "none" : since[0].c_str());
    g_ms += 61000;
    det(30001);
    long seq3, kept3, old3;
    status(seq3, kept3, old3);
    CHECK(kept3 == 1 && old3 == seq3, "a minute later: kept %ld oldest %ld seq %ld", kept3, old3, seq3);

    // 12. No PSRAM at all: catches go out live, numbered, and the log is tried again each minute.
    detlogRelease();
    g_failBig = false;
    g_ms += 61000;
    g_failBig = true;
    g_live.clear();
    uint32_t s5 = det(30002);
    CHECK(s5 == (uint32_t)seq3 + 1 && with(g_live.lines, "{\"mac\"").size() == 1 &&
              with(g_live.lines, "[DET] no PSRAM").size() == 1,
          "no PSRAM: seq %u", (unsigned)s5);
    g_failBig = false;
    g_ms += 61000;
    det(30003);
    long seq4, kept4, old4;
    status(seq4, kept4, old4);
    CHECK(kept4 == 1 && seq4 == (long)s5 + 1, "PSRAM back: kept %ld seq %ld", kept4, seq4);

    // 12b. The shortest record (a detection with no MAC, match or desc) replays like any other,
    //      among records of every length, and one whose MAC is not a MAC keeps its text.
    g_live.clear();
    uint32_t e1 = detlogDetection("", "ABCDEF", "", "", -50, 0, false, false, false, true);
    uint32_t e2 = detlogDetection("tag-77", "ABCDEF", "", "", -51, 4, false, false, false, true);
    det(30004);
    auto shortLive = g_live.lines;
    g_ble.clear();
    snprintf(ask, sizeof ask, "since 1234ABCD %u", (unsigned)(e1 - 1));
    say(ask);
    drain(g_ble);
    rep = with(g_ble.lines, "DETR ");
    CHECK(rep.size() == 3 && shortLive.size() == 3, "%zu DETR, %zu live", rep.size(), shortLive.size());
    for (size_t k = 0; k < rep.size() && k < shortLive.size(); k++)
        CHECK(rep[k] == asReplay(shortLive[k], num(rep[k], "age")), "\n  live %s\n  DETR %s", shortLive[k].c_str(), rep[k].c_str());
    CHECK(!shortLive.empty() && has(shortLive[0], "\"mac\":\"\"") && e2 == e1 + 1 && has(shortLive[1], "\"mac\":\"TAG-77\""),
          "odd MACs: %s / %s", shortLive.empty() ? "" : shortLive[0].c_str(), shortLive.size() > 1 ? shortLive[1].c_str() : "");

    // ---------------------------------------------------------------- the paced lists
    // 13. A list for the phone: kept, sent whole lines as the link has room, "OK <verb> <n>" last.
    g_ble.clear();
    g_live.clear();
    g_usb.clear();
    rb_list_begin("alias list");
    for (int i = 0; i < 32; i++) rb_list_printf("ALIASL {\"mac\":\"AA:BB:CC:DD:EE:%02X\",\"name\":\"Device %d\"}\n", i, i);
    rb_list_end();
    CHECK(g_ble.lines.empty() && g_live.lines.empty() && rb_list_pending() == 1, "a list went at once");
    g_bleQueued = 9000;
    rb_list_tick();
    CHECK(g_ble.lines.empty(), "a list went while 9 KB waited for the phone");
    drainLists();
    CHECK(g_ble.lines.size() == 33 && g_ble.lines.back() == "OK alias list 32" && g_ble.part.empty() && g_live.lines.empty() &&
              g_usb.lines.empty(),
          "%zu lines, last %s", g_ble.lines.size(), g_ble.lines.empty() ? "none" : g_ble.lines.back().c_str());

    // 14. Two lists go in the order asked; asking the same one again replaces it.
    g_ble.clear();
    rb_list_begin("faa list");
    rb_list_printf("FAA {\"serial\":\"A\"}\n");
    rb_list_end();
    rb_list_begin("dash list");
    rb_list_printf("DASHDET {\"mac\":\"1\"}\n");
    rb_list_end();
    rb_list_begin("faa list");
    rb_list_printf("FAA {\"serial\":\"B\"}\n");
    rb_list_end();
    CHECK(rb_list_pending() == 2, "%d lists pending", rb_list_pending());
    drainLists();
    std::vector<std::string> want = {"DASHDET {\"mac\":\"1\"}", "OK dash list 1", "FAA {\"serial\":\"B\"}", "OK faa list 1"};
    CHECK(g_ble.lines == want, "order: %s | %s | %s | %s", g_ble.lines.size() > 0 ? g_ble.lines[0].c_str() : "",
          g_ble.lines.size() > 1 ? g_ble.lines[1].c_str() : "", g_ble.lines.size() > 2 ? g_ble.lines[2].c_str() : "",
          g_ble.lines.size() > 3 ? g_ble.lines[3].c_str() : "");

    // 15. A big list goes a slice a pass; a link that goes drops what it was owed.
    g_ble.clear();
    rb_list_begin("dash list");
    for (int i = 0; i < 300; i++) rb_list_printf("DASHDET {\"mac\":\"AA:BB:CC:00:%02X:%02X\",\"desc\":\"%0120d\"}\n", i / 256, i % 256, i);
    rb_list_end();
    g_bleQueued = 0;
    rb_list_tick();
    CHECK(g_ble.bytes > 3000 && g_ble.bytes < 4096 + 512 && g_ble.part.empty(), "one pass: %zu bytes", g_ble.bytes);
    g_bleUp = false;
    rb_list_tick();
    CHECK(rb_list_pending() == 0, "the list stayed after the link went");
    g_bleUp = true;
    drainLists();
    CHECK(with(g_ble.lines, "OK dash list").empty(), "a dropped list finished");

    // 16. Asked over USB: to USB alone. Asked by the Recon itself or over MCP: printed at once.
    g_src = RBM_SRC_USB;
    g_usb.clear();
    g_ble.clear();
    rb_list_begin("alias list");
    rb_list_printf("ALIASL {\"mac\":\"1\",\"name\":\"x\"}\n");
    rb_list_end();
    drainLists();
    CHECK(g_usb.lines.size() == 2 && g_ble.lines.empty() && g_usb.lines[1] == "OK alias list 1", "USB list: %zu",
          g_usb.lines.size());
    g_src = RBM_SRC_BLE;
    g_capturing = true;
    g_live.clear();
    rb_list_begin("faa list");
    rb_list_printf("FAA {\"serial\":\"C\"}\n");
    rb_list_end();
    CHECK(g_live.lines.size() == 2 && g_live.lines[1] == "OK faa list 1" && rb_list_pending() == 0, "MCP list: %zu",
          g_live.lines.size());
    g_capturing = false;
    g_src = RBM_SRC_LOCAL;
    g_live.clear();
    rb_list_begin("alias list");
    rb_list_end();
    CHECK(g_live.lines.size() == 1 && g_live.lines[0] == "OK alias list 0", "local list: %s",
          g_live.lines.empty() ? "none" : g_live.lines[0].c_str());
    g_src = RBM_SRC_BLE;

    // 17. No memory for a list's lines: the lines are left out, the end says so.
    g_failBig = true;
    g_ble.clear();
    rb_list_begin("dash list");
    for (int i = 0; i < 2000; i++) rb_list_printf("DASHDET {\"i\":%d,\"pad\":\"%0100d\"}\n", i, i);
    rb_list_end();
    g_failBig = false;
    drainLists();
    CHECK(!g_ble.lines.empty() && starts(g_ble.lines.back(), "OK dash list ") && has(g_ble.lines.back(), "(cut short)") &&
              (long)with(g_ble.lines, "DASHDET").size() == atol(g_ble.lines.back().c_str() + 13),
          "cut list: %zu lines, %s", g_ble.lines.size(), g_ble.lines.empty() ? "none" : g_ble.lines.back().c_str());

    // 18. JSON text: quotes, backslashes, control bytes, and a UTF-8 character never cut in two.
    char e[16];
    rb_json_esc(e, sizeof e, "a\"b\\c\x01");
    CHECK(!strcmp(e, "a\\\"b\\\\c\\u0001"), "%s", e);
    rb_json_esc(e, 6, "ab\xc3\xa9\xc3\xa9");      // room for "ab", one e-acute and the NUL
    CHECK(!strcmp(e, "ab\xc3\xa9"), "cut: %s", e);
    rb_json_esc(e, 5, "ab\xe2\x82\xac");          // the euro sign does not fit: left out whole
    CHECK(!strcmp(e, "ab"), "cut euro: %s", e);

    // 19. A drone that moves: each fix kept, one in 0.8 s at most (its path, after the link was
    //     down), one that sits still every 5 s; the extension the fleet's nodes send (fix time, accuracies,
    //     class, a second ID) printed as they print it, kept with the report, replayed the same.
    {
        g_live.clear();
        uint32_t before = detlogSeq();
        uint8_t xb[153];
        int moving = 0, still = 0;
        for (int i = 0; i < 25; i++) {                 // 10 s on the move, a report every 400 ms
            ridBody(xb, 7, 1 | 2 | 4 | 8, 355950000 + i * 40);
            ridExt(xb + 109, (uint16_t)(12345 + i * 4));
            g_ms += 400;
            if (detlogRid(xb, 153, true)) moving++;
        }
        CHECK(moving == 13, "a moving drone, 10 s of reports 400 ms apart: %d kept (one in 0.8 s)", moving);
        for (int i = 0; i < 30; i++) {                 // then 12 s hovering where it stopped
            ridBody(xb, 7, 1 | 2 | 4 | 8, 355950000 + 24 * 40);
            ridExt(xb + 109, (uint16_t)(12445 + i * 4));
            g_ms += 400;
            if (detlogRid(xb, 153, true)) still++;
        }
        CHECK(still == 2, "a drone sitting still, 12 s of reports: %d kept (one every 5 s)", still);
        auto xl = with(g_live.lines, "RID {");
        CHECK(xl.size() == 55, "%zu live RID lines (every report)", xl.size());
        if (!xl.empty()) {
            CHECK(has(xl[0], ",\"st\":2,\"plat\":35.5940000,\"plon\":-82.5520000,\"palt\":30,\"ploc\":1,\"op\":\"OP\\\"1\\\\\""
                             ",\"href\":1,\"hacc\":10,\"vacc\":4,\"bacc\":3,\"sacc\":2,\"fts\":1234.5,\"tsacc\":3,\"cls\":1,"
                             "\"cat\":2,\"ecls\":3,\"acnt\":4,\"arad\":150,\"aceil\":120,\"sts\":1646300800,\"opt\":1,"
                             "\"id2\":\"CAA-1234-AB\",\"idt2\":2,\"boot\":\"1234ABCD\""),
                  "the extension as the fleet's nodes print it: %s", xl[0].c_str());
            CHECK(!has(xl[0], "\"aflr\"") && !has(xl[0], "\"auth\"") && !has(xl[0], "\"desc\""),
                  "a field the drone did not send: %s", xl[0].c_str());
        }
        std::vector<std::string> keptLive;
        for (auto &l : xl)
            if (has(l, "\"seq\"")) keptLive.push_back(l);
        g_ms += 1000;
        g_ble.clear();
        say(("since 1234ABCD " + std::to_string(before)).c_str());
        drain(g_ble);
        auto xr = with(g_ble.lines, "DETR ");
        CHECK(xr.size() == keptLive.size() && xr.size() == (size_t)(moving + still), "%zu replayed of %zu kept", xr.size(),
              keptLive.size());
        for (size_t i = 0; i < xr.size() && i < keptLive.size(); i++) {
            long age = num(xr[i], "age");
            CHECK(xr[i] == asReplay(keptLive[i], age), "replay %zu differs:\n  %s\n  %s", i, keptLive[i].c_str(), xr[i].c_str());
        }
    }

    if (g_dump) fclose(g_dump);
    printf("%d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
