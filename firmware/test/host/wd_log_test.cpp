// Host test of the wardrive log and its catch-up (lib/oui_mesh/src/rb_wardrive.cpp): every
// line numbered under a boot id, the PSRAM ring through wrap-around and drops, `wd since`
// with its pacing, its lost counts and the link that asked, and a firmware update taking the
// log's memory. Every line printed is also written to build-host/wd_lines.txt for the JSON
// check in run_tests.sh. No hardware needed.
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_random.h>

#include <string>
#include <vector>

#include "mesh.h"
#include "rb_ble.h"
#include "rb_gps.h"
#include "rb_mesh.h"
#include "rb_out.h"
#include "rb_wardrive.h"

// ------------------------------------------------------------- the world it runs in
static uint32_t g_ms = 1000;
uint32_t millis() { return g_ms; }
uint32_t esp_random(void) { return 0x1234ABCDu; }

static bool g_failBig;                            // PSRAM is out (for blocks over 100 KB)
void *heap_caps_malloc(size_t n, uint32_t) { return g_failBig && n > 100000 ? nullptr : malloc(n); }
void *heap_caps_calloc(size_t c, size_t n, uint32_t) { return g_failBig && c * n > 100000 ? nullptr : calloc(c, n); }
void heap_caps_free(void *p) { free(p); }

// What each listener got, as lines: every listener (live, rb_out), and the Bluetooth
// console or USB alone (a catch-up answers only the link that asked).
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

MeshConfig meshCfg;
void meshSelfId(uint8_t out[3])
{
    out[0] = 0xAB;
    out[1] = 0xCD;
    out[2] = 0xEF;
}
bool meshSendWd(const uint8_t *, uint8_t) { return true; }

static int g_fix;                                 // 0 none, 1 the phone's, 2 onboard
bool gpsFix(double &lat, double &lon, float &acc, GpsUse *use)
{
    if (!g_fix) return false;
    lat = 35.5950581;
    lon = -82.5514869;
    acc = g_fix == 1 ? 4.6f : 2.1f;
    if (use) *use = g_fix == 1 ? GPS_USE_PHONE : GPS_USE_ONBOARD;
    return true;
}
// the wardriver stamps a sighting with where the Recon is as it is heard (rb_gps.h gpsFixNow):
// here the same fixed point as gpsFix
bool gpsFixNow(double &lat, double &lon, float &acc, GpsUse *use)
{
    if (!g_fix) return false;
    lat = 35.5950581;
    lon = -82.5514869;
    acc = g_fix == 1 ? 4.6f : 2.1f;
    if (use) *use = g_fix == 1 ? GPS_USE_PHONE : GPS_USE_ONBOARD;
    return true;
}
GpsUse gpsUse() { return !g_fix ? GPS_USE_NONE : g_fix == 1 ? GPS_USE_PHONE : GPS_USE_ONBOARD; }
const char *gpsUseName(GpsUse u) { return u == GPS_USE_PHONE ? "phone" : u == GPS_USE_ONBOARD ? "onboard" : "none"; }
bool gpsOnboardPresent() { return false; }
int gpsSats() { return 0; }

// the Recon's screen, its capture and the C5 are not in this image
void wd_live_obs(uint8_t, const uint8_t *, const char *, uint8_t, int8_t, bool, uint8_t) {}
bool md_ble_rid(void) { return false; }   /* the mesh detect's switch (md_bridge.cpp): not this board */
void wd_live_mesh(uint8_t, const uint8_t *, const char *, uint8_t, int8_t, bool, uint8_t, const char *, bool, double, double) {}
bool rb_cap_on(void) { return false; }
void coscan_summary(char *value, size_t n, uint16_t *col)
{
    snprintf(value, n, "NO LINK");
    *col = 0;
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

static std::vector<std::string> with(const std::vector<std::string> &ls, const char *p)
{
    std::vector<std::string> out;
    for (auto &l : ls)
        if (starts(l, p)) out.push_back(l);
    return out;
}

static void pump(int passes = 3)
{
    for (int k = 0; k < passes; k++) wdLoop();
}

static void say(const char *args)
{
    wdConsole("wd", args);
}

// Runs a catch-up to its end, the phone's link taking everything each pass.
static void drain(Sink &s, int maxPasses = 200000)
{
    for (int k = 0; k < maxPasses; k++) {
        g_bleQueued = 0;
        wdLoop();
        if (!s.lines.empty() && starts(s.lines.back(), "WDDONE")) return;
    }
}

// The card log's hooks (recon_shell sd_log.cpp): every line it was handed, and any whose
// sighting did not say what its line says.
static std::vector<std::string> g_card, g_cardMesh;
static int g_cardBad;
void sdlog_wd(const WdSight &s, const char *line, int len)
{
    std::string l = line && len > 0 ? std::string(line, (size_t)len) : std::string();
    if (!l.empty() && l.back() == '\n') l.pop_back();
    g_card.push_back(l);
    char mac[18];
    snprintf(mac, sizeof mac, "%02X:%02X:%02X:%02X:%02X:%02X", s.mac[0], s.mac[1], s.mac[2], s.mac[3], s.mac[4], s.mac[5]);
    const char *t = s.kind == 1 ? "wifi" : s.kind == 2 ? "ble" : "154";
    bool placed = l.find("\"lat\"") != std::string::npos;
    if (!starts(l, "WD {") || str(l, "mac") != mac || str(l, "t") != t || placed != s.hasPos || num(l, "rssi") != s.rssi)
        g_cardBad++;
}
void sdlog_wd_mesh(const char *line, int len) { g_cardMesh.push_back(std::string(line, (size_t)len)); }

// A BLE device per number: its MAC carries the number, every third has a name.
static void bleDev(uint32_t i, int rssi = -60)
{
    uint8_t mac[6] = {0xC0, (uint8_t)(i >> 24), (uint8_t)(i >> 16), (uint8_t)(i >> 8), (uint8_t)i, 0x01};
    char name[16] = "";
    if (i % 3 == 0) snprintf(name, sizeof name, "Tag%u", (unsigned)(i % 100000));
    uint8_t adv[] = {2, 0x01, 0x06, 2, 0x0A, 0xF4, 5, 0x03, 0x6F, 0xFD, 0x0F, 0x18};
    wdBleAdvert(mac, i % 2, (int8_t)rssi, name, i % 4 == 0, 0x004C, i % 5 == 0 ? 0x0341 : 0, adv, sizeof adv);
}

static uint32_t macNum(const std::string &l)
{
    std::string m = str(l, "mac");                // C0:ii:ii:ii:ii:01
    unsigned a, b, c, d;
    if (sscanf(m.c_str(), "C0:%x:%x:%x:%x:01", &a, &b, &c, &d) != 4) return 0xFFFFFFFF;
    return a << 24 | b << 16 | c << 8 | d;
}

// Many devices, each heard once: wdLoop takes 12 a pass, the radio ring holds 95.
static void many(uint32_t first, uint32_t n)
{
    for (uint32_t i = 0; i < n; i++) {
        bleDev(first + i, -40 - (int)(i % 50));
        if (i % 8 == 7) wdLoop();
    }
    pump(16);
}

// A beacon with an SSID, its channel, WPA2, 802.11n, a vendor IE and a country.
static void beacon(const char *ssid, uint8_t ch)
{
    uint8_t f[160] = {0x80, 0x00, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x24, 0x5A, 0x4C, 0x10, 0x20, 0x30,
                      0x24, 0x5A, 0x4C, 0x10, 0x20, 0x30, 0, 0};
    int n = 24;
    n += 8;                                      // timestamp
    f[n++] = 0x64;                               // interval
    f[n++] = 0x00;
    f[n++] = 0x11;                               // capability: ESS, privacy
    f[n++] = 0x04;
    uint8_t sl = (uint8_t)strlen(ssid);
    f[n++] = 0;
    f[n++] = sl;
    memcpy(f + n, ssid, sl);
    n += sl;
    f[n++] = 3;
    f[n++] = 1;
    f[n++] = ch;
    const uint8_t rsn[] = {48, 20, 1, 0, 0x00, 0x0F, 0xAC, 4, 1, 0, 0x00, 0x0F, 0xAC, 4, 1, 0, 0x00, 0x0F, 0xAC, 2, 0x0C, 0};
    memcpy(f + n, rsn, sizeof rsn);
    n += sizeof rsn;
    f[n++] = 45;                                 // HT capabilities
    f[n++] = 26;
    n += 26;
    const uint8_t vend[] = {221, 7, 0x00, 0x10, 0x18, 2, 0, 0, 0};
    memcpy(f + n, vend, sizeof vend);
    n += sizeof vend;
    const uint8_t cc[] = {7, 6, 'U', 'S', ' ', 1, 11, 30};
    memcpy(f + n, cc, sizeof cc);
    n += sizeof cc;
    wdWifiFrame(f, n, 0x08, -51, ch);
}

// The live line with "age" in front of its closing brace, as a WDR line.
static std::string asReplay(const std::string &live, long age)
{
    return "WDR " + live.substr(3, live.size() - 4) + ",\"age\":" + std::to_string(age) + "}";
}

// The log as WDST tells it.
static void status(long &seq, long &kept)
{
    g_live.clear();
    wdConsole("wd", "");
    auto st = with(g_live.lines, "WDST ");
    seq = st.empty() ? -1 : num(st[0], "seq");
    kept = st.empty() ? -1 : num(st[0], "kept");
}

// ---------------------------------------------------------------------- tests
int main(int argc, char **argv)
{
    g_dump = fopen(argc > 1 ? argv[1] : "build-host/wd_lines.txt", "w");
    meshCfg.enabled = false;
    wdSet(true);
    CHECK(wdOn(), "the wardriver did not come on");
    const char *BOOT = "1234ABCD";

    // 1. Live lines carry the boot id and their number, and the fix taken when they were made.
    g_fix = 1;
    beacon("Cafe \"Free\"", 6);
    pump();
    g_fix = 0;
    bleDev(9);
    pump();
    g_fix = 2;
    wd154("00:12:4B:00:01:02", "00:12:4B:00:01:02:03:04", -77, 15, 0x1A62, 200);
    pump();
    g_fix = 0;
    auto live = with(g_live.lines, "WD ");
    CHECK(live.size() == 3, "%zu live lines", live.size());
    for (size_t k = 0; k < live.size(); k++) {
        CHECK(num(live[k], "seq") == (long)k + 1, "line %zu has seq %ld", k, num(live[k], "seq"));
        CHECK(str(live[k], "boot") == BOOT, "boot %s", str(live[k], "boot").c_str());
    }
    if (live.size() == 3) {
        CHECK(live[0].find("\"ssid\":\"Cafe \\\"Free\\\"\"") != std::string::npos, "ssid: %s", live[0].c_str());
        CHECK(live[1].find("\"lat\"") == std::string::npos, "a line with no fix has a position: %s", live[1].c_str());
        CHECK(str(live[0], "gsrc") == "phone" && live[0].find("\"lat\":35.5950581,\"lon\":-82.5514869,\"acc\":4.6") != std::string::npos,
              "the phone's fix: %s", live[0].c_str());
        CHECK(live[1].find("\"mfr\":76") == std::string::npos && live[1].find("\"svc\":[\"FD6F\",\"180F\"]") != std::string::npos,
              "ble fields: %s", live[1].c_str());
        CHECK(str(live[2], "gsrc") == "onboard" && str(live[2], "pan") == "1A62" && num(live[2], "lqi") == 200,
              "802.15.4: %s", live[2].c_str());
        CHECK(wdSeq() == 3 && wdBoot() == 0x1234ABCDu, "wdSeq %u", (unsigned)wdSeq());
    }
    // ... and the card log was handed each one, the same line, with what WiGLE needs
    CHECK(g_card.size() == 3 && !g_cardBad, "card log: %zu lines, %d not matching", g_card.size(), g_cardBad);
    for (size_t k = 0; k < g_card.size() && k < live.size(); k++)
        CHECK(g_card[k] == live[k], "\n  live %s\n  card %s", live[k].c_str(), g_card[k].c_str());

    // 2. A catch-up: to the Bluetooth console alone, each line as it was plus its age.
    g_ms += 5000;
    g_live.clear();
    say("since 1234ABCD 0");
    pump();
    auto since = with(g_ble.lines, "WDSINCE ");
    CHECK(since.size() == 1 && num(since[0], "from") == 1 && num(since[0], "to") == 3 && num(since[0], "n") == 3 &&
              num(since[0], "lost") == 0 && num(since[0], "same") == 1 && str(since[0], "boot") == BOOT,
          "WDSINCE: %s", since.empty() ? "none" : since[0].c_str());
    auto rep = with(g_ble.lines, "WDR ");
    CHECK(rep.size() == 3, "%zu WDR lines", rep.size());
    for (size_t k = 0; k < rep.size() && k < live.size(); k++)
        CHECK(rep[k] == asReplay(live[k], 5000), "\n  live %s\n  WDR  %s", live[k].c_str(), rep[k].c_str());
    auto done = with(g_ble.lines, "WDDONE ");
    CHECK(done.size() == 1 && num(done[0], "sent") == 3 && num(done[0], "lost") == 0 && num(done[0], "to") == 3,
          "WDDONE: %s", done.empty() ? "none" : done[0].c_str());
    CHECK(g_ble.lines.back() == (done.empty() ? "" : done[0]), "WDDONE comes last");
    CHECK(g_usb.lines.empty() && g_live.lines.empty(), "a catch-up for the phone went elsewhere too");

    // 3. What is asked for: after a number, up to a number, another boot, nothing left.
    struct Ask { const char *args; long from, to, n, lost, same; } asks[] = {
        {"since 1234ABCD 1", 2, 3, 2, 0, 1},
        {"since 1234abcd 0 2", 1, 2, 2, 0, 1},
        {"since DEADBEEF 2", 1, 3, 3, 0, 0},
        {"since - 0", 1, 3, 3, 0, 0},
        {"since 1234ABCD 3", 4, 3, 0, 0, 1},
        {"since 1234ABCD 99", 4, 3, 0, 0, 1},
    };
    for (auto &a : asks) {
        g_ble.clear();
        say(a.args);
        drain(g_ble);
        auto s = with(g_ble.lines, "WDSINCE ");
        auto r = with(g_ble.lines, "WDR ");
        auto d = with(g_ble.lines, "WDDONE ");
        CHECK(s.size() == 1 && num(s[0], "from") == a.from && num(s[0], "to") == a.to && num(s[0], "n") == a.n &&
                  num(s[0], "lost") == a.lost && num(s[0], "same") == a.same,
              "%s: %s", a.args, s.empty() ? "none" : s[0].c_str());
        CHECK((long)r.size() == a.n && d.size() == 1 && num(d[0], "sent") == a.n, "%s: %zu WDR", a.args, r.size());
        for (size_t k = 0; k < r.size(); k++) CHECK(num(r[k], "seq") == a.from + (long)k, "%s: seq order", a.args);
    }

    // 4. A bad ask is refused, out loud, and never as `ERR usage:` (a job waiting on the
    //    app's side takes that as its own answer); from the Recon itself too.
    const char *bad[] = {"since", "since 1234ABCD", "since zz 1", "since 1234ABCD -1", "since 1234ABCD 1 x", "since 12345678901 1"};
    for (auto b : bad) {
        g_live.clear();
        g_ble.clear();
        say(b);
        CHECK(g_live.lines.size() == 1 && starts(g_live.lines[0], "ERR wd since: ") && g_ble.lines.empty(), "%s: %s", b,
              g_live.lines.empty() ? "nothing" : g_live.lines[0].c_str());
    }
    g_src = RBM_SRC_LOCAL;
    g_live.clear();
    say("since 1234ABCD 0");
    CHECK(g_live.lines.size() == 1 && starts(g_live.lines[0], "ERR wd since: "), "from the Recon itself: %s",
          g_live.lines.empty() ? "nothing" : g_live.lines[0].c_str());

    // 5. Asked over USB: the answer is USB's alone.
    g_src = RBM_SRC_USB;
    g_ble.clear();
    g_usb.clear();
    say("since 1234ABCD 0");
    pump();
    CHECK(with(g_usb.lines, "WDR ").size() == 3 && with(g_usb.lines, "WDDONE ").size() == 1 && g_ble.lines.empty(),
          "USB got %zu lines, Bluetooth %zu", g_usb.lines.size(), g_ble.lines.size());
    g_usbRoom = 8000;                            // a host that reads slowly: nothing until room
    g_usb.clear();
    say("since 1234ABCD 0");
    pump();
    CHECK(with(g_usb.lines, "WDR ").empty(), "sent to a full USB buffer");
    g_usbRoom = 32768;
    pump();
    CHECK(with(g_usb.lines, "WDR ").size() == 3, "USB with room again: %zu", with(g_usb.lines, "WDR ").size());
    g_src = RBM_SRC_BLE;

    // 6. Paced: nothing while 8 KB wait for the phone, then 4 KB a pass at most, in order.
    g_listen = false;
    size_t cardBefore = g_card.size();
    many(1000, 600);
    // nobody listens on the console: the card log still gets every line
    CHECK(g_card.size() == cardBefore + 600 && !g_cardBad, "card log with no listener: %zu lines, %d bad",
          g_card.size() - cardBefore, g_cardBad);
    g_ble.clear();
    g_bleQueued = 9000;
    say("since 1234ABCD 0");
    pump(5);
    CHECK(with(g_ble.lines, "WDR ").empty(), "sent while the queue was full");
    size_t before = g_ble.bytes, most = 0;
    int passes = 0;
    long expect = 1;
    bool order = true;
    while (passes < 10000 && (g_ble.lines.empty() || !starts(g_ble.lines.back(), "WDDONE"))) {
        g_bleQueued = 0;
        wdLoop();
        passes++;
        most = std::max(most, g_ble.bytes - before);
        before = g_ble.bytes;
    }
    for (auto &l : with(g_ble.lines, "WDR ")) order &= num(l, "seq") == expect++;
    CHECK(order && expect == 604, "the catch-up skipped or reordered lines (ended at %ld)", expect);
    CHECK(most <= 4096 + 640 && passes > 20, "a pass sent %zu bytes, %d passes", most, passes);

    // 7. The phone goes mid-way: the catch-up stops there (the app asks again).
    g_ble.clear();
    say("since 1234ABCD 0");
    g_bleQueued = 0;
    wdLoop();
    g_bleUp = false;
    pump();
    g_bleUp = true;
    size_t got = g_ble.lines.size();
    pump(20);
    CHECK(g_ble.lines.size() == got && with(g_ble.lines, "WDDONE ").empty(), "went on after the link dropped");

    // 8. A new ask replaces one still running.
    g_ble.clear();
    say("since 1234ABCD 0");
    g_bleQueued = 0;
    wdLoop();
    say("since 1234ABCD 590");
    drain(g_ble);
    auto r8 = with(g_ble.lines, "WDR ");
    CHECK(!r8.empty() && num(r8.back(), "seq") == 603 && with(g_ble.lines, "WDDONE ").size() == 1 &&
              num(with(g_ble.lines, "WDDONE ")[0], "sent") == 13,
          "the second ask: %zu WDR", r8.size());

    // 9. Round the ring: the oldest go, a catch-up says how many and sends the rest, each
    //    line the one its number says (its MAC carries it).
    long base = wdSeq();                         // 603
    many(100000, 150000);
    long seq, kept;
    status(seq, kept);
    long oldest = seq - kept + 1;
    CHECK(seq == base + 150000 && kept > 40000 && kept < 150000 && oldest > base, "seq %ld kept %ld", seq, kept);
    printf("log: %ld lines kept of %ld, %.1f bytes a line\n", kept, seq, 2.0 * 1024 * 1024 / (kept ? kept : 1));
    g_ble.clear();
    say("since 1234ABCD 0");
    drain(g_ble);
    auto s9 = with(g_ble.lines, "WDSINCE ");
    CHECK(s9.size() == 1 && num(s9[0], "from") == oldest && num(s9[0], "lost") == oldest - 1 && num(s9[0], "n") == kept,
          "WDSINCE %s", s9.empty() ? "none" : s9[0].c_str());
    long want = oldest;
    bool right = true;
    for (auto &l : with(g_ble.lines, "WDR ")) {
        right &= num(l, "seq") == want && macNum(l) == (uint32_t)(100000 + want - base - 1);
        want++;
    }
    CHECK(right && want == seq + 1, "replayed lines out of step (reached %ld)", want);
    auto d9 = with(g_ble.lines, "WDDONE ");
    CHECK(d9.size() == 1 && num(d9[0], "sent") == kept && num(d9[0], "lost") == oldest - 1, "WDDONE %s",
          d9.empty() ? "none" : d9[0].c_str());

    // 10. Any line found from its number, wherever it sits in the ring (the index).
    bool found = true;
    for (int t = 0; t < 400; t++) {
        long k = oldest - 3 + (long)((t * 7919L) % (kept + 6));
        char a[48];
        snprintf(a, sizeof a, "since 1234ABCD %ld %ld", k, k + 2);
        g_ble.clear();
        say(a);
        drain(g_ble);
        long first = std::max(k + 1, oldest), last = std::min(k + 2, seq);
        auto r = with(g_ble.lines, "WDR ");
        bool ok = (long)r.size() == std::max(0L, last - first + 1);
        for (size_t i = 0; ok && i < r.size(); i++)
            ok = num(r[i], "seq") == first + (long)i && macNum(r[i]) == (uint32_t)(100000 + first + (long)i - base - 1);
        if (!ok) printf("  %s: %zu lines from %ld\n", a, r.size(), r.empty() ? -1 : num(r[0], "seq"));
        found &= ok;
    }
    CHECK(found, "lines not found by number");

    // 11. Lines the log lets go while a catch-up waits are counted lost, not skipped silently.
    g_ble.clear();
    g_bleQueued = 9000;
    say("since 1234ABCD 0");
    many(400000, 5000);
    long seq2, kept2;
    status(seq2, kept2);
    long oldest2 = seq2 - kept2 + 1;
    drain(g_ble);
    auto r11 = with(g_ble.lines, "WDR ");
    auto d11 = with(g_ble.lines, "WDDONE ");
    CHECK(oldest2 > oldest && !r11.empty() && num(r11[0], "seq") == oldest2, "first sent %ld, oldest %ld",
          r11.empty() ? -1 : num(r11[0], "seq"), oldest2);
    CHECK(d11.size() == 1 && num(d11[0], "lost") == oldest2 - 1 && num(d11[0], "sent") == seq - oldest2 + 1 &&
              num(d11[0], "to") == seq,
          "WDDONE %s (oldest now %ld)", d11.empty() ? "none" : d11[0].c_str(), oldest2);

    // 12. A firmware update takes the log's memory: what it held is lost, said so; a line made
    //     then is lost too; a minute on the log is back.
    g_ble.clear();
    g_bleQueued = 9000;
    say("since 1234ABCD 0");
    wdLogRelease();
    drain(g_ble);
    auto d12 = with(g_ble.lines, "WDDONE ");
    CHECK(d12.size() == 1 && num(d12[0], "sent") == 0 && num(d12[0], "lost") == seq2, "release mid-way: %s",
          d12.empty() ? "none" : d12[0].c_str());
    many(900000, 1);                             // seq2 + 1: no log to keep it in
    g_ms += 61000;
    many(900001, 1);                             // seq2 + 2: kept again
    g_ble.clear();
    say("since 1234ABCD 0");
    drain(g_ble);
    auto s12 = with(g_ble.lines, "WDSINCE ");
    CHECK(s12.size() == 1 && num(s12[0], "from") == seq2 + 2 && num(s12[0], "n") == 1 && num(s12[0], "lost") == seq2 + 1,
          "after the release: %s", s12.empty() ? "none" : s12[0].c_str());

    // 13. No PSRAM for the log: the wardriver goes on, numbering; nothing is kept until it has one.
    wdLogRelease();
    g_failBig = true;
    g_ms += 61000;
    g_listen = true;
    g_live.clear();
    many(900100, 3);
    CHECK(with(g_live.lines, "WD ").size() == 3 && num(with(g_live.lines, "WD ")[2], "seq") == seq2 + 5, "live lines without a log");
    g_failBig = false;
    g_ms += 61000;
    many(900200, 2);
    status(seq, kept);
    CHECK(seq == seq2 + 7 && kept == 2, "log back: seq %ld kept %ld", seq, kept);

    // 14. The wardriver off: what the log holds still goes to a phone that asks.
    wdSet(false);
    g_ble.clear();
    say("since 1234ABCD 0");
    drain(g_ble);
    CHECK(with(g_ble.lines, "WDR ").size() == 2, "with the wardriver off: %zu", with(g_ble.lines, "WDR ").size());

    // 15. Another wardriver's batch over the mesh: the same WD line to the console and the card.
    {
        uint8_t body[64] = {0x11, 0x22, 0x33, 1};
        int32_t la = 355950581, lo = -825514869;
        uint16_t acc = 46;
        memcpy(body + 4, &la, 4);
        memcpy(body + 8, &lo, 4);
        memcpy(body + 12, &acc, 2);
        body[14] = 2;                                // two sightings
        uint8_t *r = body + 15;
        const uint8_t w[] = {1, 0x24, 0x5A, 0x4C, 0x10, 0x20, 0x31, (uint8_t)-60, 11, 3, 1, 0, 0, 4, 'H', 'o', 'm', 'e'};
        memcpy(r, w, sizeof w);
        r += sizeof w;
        const uint8_t b[] = {2, 0xC0, 0, 0, 0, 7, 1, (uint8_t)-70, 0, 255, 3, 0x4C, 0x00, 0};
        memcpy(r, b, sizeof b);
        r += sizeof b;
        g_listen = true;
        g_live.clear();
        g_cardMesh.clear();
        wdFromMesh(body, (int)(r - body));
        auto ml = with(g_live.lines, "WD ");
        CHECK(ml.size() == 2 && g_cardMesh.size() == 2, "mesh lines: %zu live, %zu card", ml.size(), g_cardMesh.size());
        for (size_t k = 0; k < ml.size() && k < g_cardMesh.size(); k++)
            CHECK(g_cardMesh[k] == ml[k] + "\n", "\n  live %s\n  card %s", ml[k].c_str(), g_cardMesh[k].c_str());
        CHECK(!ml.empty() && str(ml[0], "node") == "112233" && str(ml[0], "ssid") == "Home", "mesh wifi: %s",
              ml.empty() ? "none" : ml[0].c_str());
        g_listen = false;                            // nobody on the console: the card still gets them
        g_cardMesh.clear();
        wdFromMesh(body, (int)(r - body));
        CHECK(g_cardMesh.size() == 2, "mesh lines with no listener: %zu", g_cardMesh.size());
        g_listen = true;
    }

    if (g_dump) fclose(g_dump);
    printf("wd_log_test: %d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
