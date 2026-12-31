// fox_track_test - the fox track (lib/recon_shell/src/fox_track_core.c, its points, pages, lines and
// estimates; lib/recon_shell/src/fox_track.cpp, the board's side and the console), built against the
// stand-ins in stubs/ with the paced lists (lib/oui_mesh/src/rb_pace.cpp):
//
//   a second     its readings' mean in mW then dBm, the strongest, how many, the radio most came by;
//                readings that are no RSSI left out
//   the ring     an hour of points, the oldest going past it, the index going on through hunts
//   no fix       a second with readings and no position not kept, counted
//   the hot spot each second smoothed over 2 s either side: a broad peak beats one lucky second
//   the centroid the points within 6 dB of the hot spot, weighed by their power
//   the fit      RSSI = P0 - 10 n log10 r on a grid round the track: a walk round a made-up target
//                lands on it, BLE's prior and FPV's free P0, a slice a step, never more
//   lines        FOXPT and the OK line exactly, positions as %.7f prints them, FOXEST
//   the console  fox track with no hunt, a hunt's pages (since, more), clear, a new target, STOP and
//                the same target again, FPV's hunt and Foxhunter's readings kept out of it, usage,
//                the pages paced over Bluetooth, printed at once for the Recon itself
//   a probe hunt fox_probe.cpp on the board: Foxhunter hunting a network's probe requests is a hunt of
//                its own (its key, a new id), its requests the track's "probe" points and nothing
//                else; each one counted a FOXPROBE line and a reading of Foxhunter's signal; the board's
//                own 2 s hold a device (the C5's already held); not its name, a wildcard, case: none;
//                the last one's sender and age, its channel for a minute; a new name starts over, the
//                same again goes on
//
// Every FOXPT, FOXEST and FOXPROBE line printed goes to the file given (build-host/fox_lines.txt) for
// the JSON check in run_tests.sh. The positions, network names and addresses are made up (the South
// Pacific, no land).
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_random.h>

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "fox_probe.h"
#include "fox_track.h"
#include "rb_ble.h"
#include "rb_gps.h"
#include "rb_mesh.h"
#include "rb_out.h"
#include "rb_pace.h"

// ------------------------------------------------------------- the world it runs in
static uint32_t g_ms = 5000, g_us = 0;
uint32_t millis() { return g_ms; }
uint32_t micros() { return g_us += 50; }
uint32_t esp_random(void) { return 123456u; }

void *heap_caps_malloc(size_t n, uint32_t) { return malloc(n); }
void *heap_caps_calloc(size_t c, size_t n, uint32_t) { return calloc(c, n); }
void heap_caps_free(void *p) { free(p); }
void *heap_caps_realloc(void *p, size_t n, uint32_t) { return realloc(p, n); }

struct Sink {
    std::string part;
    std::vector<std::string> lines;
    void add(const uint8_t *b, size_t n)
    {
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
    }
};
static Sink g_live, g_ble;
static FILE *g_dump;
static void dump(const std::string &l)
{
    if (g_dump && (!l.compare(0, 6, "FOXPT ") || !l.compare(0, 7, "FOXEST ") || !l.compare(0, 9, "FOXPROBE ")))
        fprintf(g_dump, "%s\n", l.c_str());
}

static uint8_t g_src = RBM_SRC_LOCAL;            // the Recon itself: lists printed at once
static size_t g_bleQueued;

HostSerial Serial;
int HostSerial::availableForWrite() { return 65536; }
size_t HostSerial::write(const uint8_t *, size_t n) { return n; }
HostSerial::operator bool() const { return true; }

RbOut rb_out;
size_t RbOut::write(const uint8_t *b, size_t n)
{
    g_live.add(b, n);
    return n;
}
RbOut::operator bool() const { return true; }
size_t rb_out_usb_room(void) { return 65536; }
static int g_usbOnly;                             // lines for USB alone (rb_out_usb_line)
void rb_out_usb_line(const char *prefix, const char *text, size_t len)
{
    g_usbOnly++;
    g_live.add((const uint8_t *)prefix, strlen(prefix));
    g_live.add((const uint8_t *)text, len);
    g_live.add((const uint8_t *)"\n", 1);
}
bool rb_out_usb_packet(const uint8_t *, size_t) { return true; }
bool rb_out_capturing(void) { return false; }
bool rb_ble_ready(void) { return true; }
void rb_ble_text(const uint8_t *b, size_t n)
{
    g_ble.add(b, n);
    g_bleQueued += n;
}
size_t rb_ble_room(void) { return 65535 - std::min<size_t>(g_bleQueued, 65535); }
size_t rb_ble_queued(void) { return g_bleQueued; }
uint8_t rbmesh_console_src(void) { return g_src; }

// Where the board is: made up, walked about in metres from a spot in the South Pacific.
static const double LAT0 = -45.0, LON0 = -140.0;
static int g_fix;                                 // 0 none, 1 the phone's, 2 onboard
static double g_east, g_north;
static void at(double east, double north, double &lat, double &lon)
{
    lat = LAT0 + north / 110540.0;
    lon = LON0 + east / (111320.0 * cos(LAT0 * M_PI / 180.0));
}
bool gpsFixNow(double &lat, double &lon, float &acc, GpsUse *use)
{
    if (!g_fix) return false;
    at(g_east, g_north, lat, lon);
    acc = g_fix == 1 ? 4.6f : 2.1f;
    if (use) *use = g_fix == 1 ? GPS_USE_PHONE : GPS_USE_ONBOARD;
    return true;
}

// Foxhunter (mode_foxhunter.cpp) and the screen's other hunts (fox_hunt.cpp), as the test sets them.
static bool g_running;
static char g_target[18];
bool fox_running(void) { return g_running; }
void fox_target(char out[18])
{
    out[0] = 0;
    if (g_running) snprintf(out, 18, "%s", g_target);
}
static const char *g_srcHunt;                     // "FPV R6 5843", NULL none
static int g_srcKind;
bool fox_hunt_src_key(char *out, size_t n, int *kind)
{
    if (!g_srcHunt) return false;
    snprintf(out, n, "%s", g_srcHunt);
    *kind = g_srcKind;
    return true;
}
// Foxhunter's probe hunt (mode_foxhunter.cpp fox_probe, fox_probe_feed): the network's name as the
// test sets it (its MAC target "" meanwhile, as Foxhunter's), and its signal fed.
static fp_name_t g_probe;
static int g_feeds, g_feedRssi;
size_t fox_probe(uint8_t out[32])
{
    if (!g_running || !g_probe.n) return 0;
    if (out) memcpy(out, g_probe.b, g_probe.n);
    return g_probe.n;
}
bool fox_probe_feed(int rssi)
{
    if (!g_running || !g_probe.n) return false;
    g_feeds++;
    g_feedRssi = rssi;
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
    return i == std::string::npos ? -999999 : atol(l.c_str() + i + key.size());
}

static std::string fixfmt(int32_t v7)
{
    char b[24];
    snprintf(b, sizeof b, "%.7f", (double)v7 / 1e7);
    return b;
}

static ft_fix_t fixAt(double east, double north, float acc = 3.0f, uint8_t gsrc = FT_GPS_ONBOARD)
{
    double la, lo;
    at(east, north, la, lo);
    ft_fix_t f;
    f.lat7 = (int32_t)lround(la * 1e7);
    f.lon7 = (int32_t)lround(lo * 1e7);
    f.acc = acc;
    f.gsrc = gsrc;
    return f;
}

static double eastOf(int32_t lon7) { return (lon7 / 1e7 - LON0) * 111320.0 * cos(LAT0 * M_PI / 180.0); }
static double northOf(int32_t lat7) { return (lat7 / 1e7 - LAT0) * 110540.0; }

// One second's readings, all at rssi, n of them.
static ft_acc_t accOf(int rssi, int n = 1, int kind = FT_BLE)
{
    ft_acc_t a = {};
    for (int k = 0; k < n; ++k) ft_acc_add(&a, kind, rssi);
    return a;
}

static ft_pt_t *g_ring;

// ------------------------------------------------------------------- the core
static void testSecond()
{
    CHECK(fabsf(ft_mw(-60) - 1e-6f) < 1e-12f, "-60 dBm is a microwatt: %g", ft_mw(-60));
    CHECK(ft_mw(0) == 1.0f && ft_mw(5) == 1.0f && ft_mw(-200) == ft_mw(-127), "clamped");
    for (int r = -127; r <= 0; ++r)
        CHECK(fabs(ft_mw(r) / pow(10.0, r / 10.0) - 1) < 1e-6, "the table at %d", r);

    ft_acc_t a = {};
    ft_acc_add(&a, FT_BLE, -60);
    ft_acc_add(&a, FT_BLE, -70);
    CHECK(a.n == 2 && a.max == -60 && a.cnt[FT_BLE] == 2, "two readings, the strongest -60: n %u max %d", a.n, a.max);
    CHECK(fabsf(a.mw - 1.1e-6f) < 1e-11f, "their power summed in mW: %g", a.mw);
    ft_acc_add(&a, FT_BLE, 0);                    // no RSSI
    ft_acc_add(&a, FT_BLE, 7);
    ft_acc_add(&a, FT_BLE, -128);
    ft_acc_add(&a, -1, -50);
    ft_acc_add(&a, FT_KINDS, -50);
    CHECK(a.n == 2 && a.max == -60, "readings that are no RSSI, and radios that are none, left out: n %u", a.n);

    ft_track_t t;
    ft_init(&t, g_ring, FT_RING_N);
    ft_hunt(&t, 7);
    CHECK(t.h == 7 && t.n == 0 && t.next_i == 1 && t.hot == -1, "a new hunt: empty, its id");
    ft_fix_t f = fixAt(10, 20, 4.6f, FT_GPS_PHONE);
    CHECK(ft_close(&t, &a, 10000, &f), "a second with readings and a fix is a point");
    const ft_pt_t *p = ft_at(&t, 0);
    CHECK(p && p->i == 1 && p->ms == 10000, "its index 1, its second's start: i %u ms %u", p->i, p->ms);
    CHECK(p->rssi == -63, "the mean in mW (5.5e-7, -62.6 dBm), back in dBm: %d", p->rssi);
    CHECK(p->max == -60 && p->n == 2 && p->kind == FT_BLE, "the strongest, how many, the radio");
    CHECK(p->acc_dm == 46 && p->gsrc == FT_GPS_PHONE && p->lat7 == f.lat7 && p->lon7 == f.lon7, "where");

    ft_acc_t none = {};
    CHECK(!ft_close(&t, &none, 11000, &f) && t.n == 1 && t.nofix == 0, "a second with no reading: nothing");
    CHECK(!ft_close(&t, &a, 12000, NULL) && t.n == 1 && t.nofix == 1, "readings and no fix: not kept, counted");
    CHECK(!ft_close(&t, &none, 13000, NULL) && t.nofix == 1, "no readings and no fix: not counted");

    ft_acc_t mix = {};
    ft_acc_add(&mix, FT_WIFI, -50);
    ft_acc_add(&mix, FT_WIFI, -52);
    ft_acc_add(&mix, FT_BLE, -40);
    ft_close(&t, &mix, 14000, &f);
    p = ft_at(&t, 1);
    CHECK(p->kind == FT_WIFI && p->max == -40 && p->n == 3, "the radio most readings came by: %s", ft_kind_name(p->kind));
    CHECK(p->i == 2, "the next index: %u", p->i);
    ft_acc_t loud = accOf(-1, 3);
    ft_close(&t, &loud, 15000, &f);
    CHECK(ft_at(&t, 2)->rssi == -1 && ft_at(&t, 2)->max == -1, "the strongest a reading can be: -1");
    ft_fix_t far = f;
    far.acc = 90000;
    ft_close(&t, &loud, 16000, &far);
    CHECK(ft_at(&t, 3)->acc_dm == 65535, "an accuracy past what is kept: held at its most");
}

static void testLines()
{
    ft_track_t t;
    ft_init(&t, g_ring, FT_RING_N);
    ft_hunt(&t, 7);
    ft_acc_t a = {};
    ft_acc_add(&a, FT_BLE, -60);
    ft_acc_add(&a, FT_BLE, -70);
    ft_fix_t f = { -449987655, -1400006789, 4.6f, FT_GPS_PHONE };
    ft_close(&t, &a, 10000, &f);
    char l[256];
    int n = ft_fmt_pt(l, sizeof l, t.h, ft_at(&t, 0), 12345);
    const char *want = "FOXPT {\"h\":7,\"i\":1,\"ago\":2345,\"src\":\"ble\",\"rssi\":-63,\"max\":-60,\"n\":2,"
                       "\"lat\":-44.9987655,\"lon\":-140.0006789,\"acc\":4.6,\"gsrc\":\"phone\"}\n";
    CHECK(std::string(l) == want && n == (int)strlen(want), "the FOXPT line:\n  %s  want\n  %s", l, want);
    dump(std::string(l, n - 1));
    ft_fix_t g = { -123456789, -987654321, 2.0f, FT_GPS_ONBOARD };   // the open Pacific too
    ft_acc_t z = accOf(-88, 1, FT_ZIGBEE);
    ft_close(&t, &z, 11000, &g);
    ft_fmt_pt(l, sizeof l, 4294967295u, ft_at(&t, 1), 11000);
    want = "FOXPT {\"h\":4294967295,\"i\":2,\"ago\":0,\"src\":\"zigbee\",\"rssi\":-88,\"max\":-88,\"n\":1,"
           "\"lat\":-12.3456789,\"lon\":-98.7654321,\"acc\":2.0,\"gsrc\":\"onboard\"}\n";
    CHECK(std::string(l) == want, "another:\n  %s  want\n  %s", l, want);
    dump(std::string(l, strlen(l) - 1));
    static const char *const kinds[FT_KINDS] = { "ble", "wifi", "zigbee", "fpv", "sdr", "probe" };
    for (int k = 0; k < FT_KINDS; ++k) {
        ft_acc_t b = accOf(-70, 1, k);
        ft_close(&t, &b, 12000 + 1000 * k, &f);
        ft_fmt_pt(l, sizeof l, t.h, ft_at(&t, t.n - 1), 20000);
        CHECK(strstr(l, (std::string("\"src\":\"") + kinds[k] + "\"").c_str()) != NULL, "src %s: %s", kinds[k], l);
        dump(std::string(l, strlen(l) - 1));
    }

    ft_fmt_ok(l, sizeof l, 7, 1, 1, false, 1);
    CHECK(!strcmp(l, "OK fox track 7 1 1 0 1"), "the OK line: %s", l);
    ft_fmt_ok(l, sizeof l, 0, 0, 0, false, 0);
    CHECK(!strcmp(l, "OK fox track 0 0 0 0 0"), "no hunt: %s", l);
    ft_fmt_ok(l, sizeof l, 4294967295u, 120, 4294967295u, true, 4294967295u);
    CHECK(!strcmp(l, "OK fox track 4294967295 120 4294967295 1 4294967295"), "the longest: %s", l);

    // positions: what %.7f prints, for every kind of value (the MCP's location filter takes
    // numbers of 5 or more places for positions)
    const int32_t vals[] = { 0, 1, -1, 5, -5, 9999999, -9999999, 10000000, -10000000, 123456789, -123456789,
                             900000000, -900000000, 1800000000, -1800000000, 2147483647, -2147483647, INT32_MIN,
                             -449987655, -1400006789, 3, -30, 400000001 };
    for (int32_t v : vals) {
        char b[24];
        ft_fmt_deg7(b, sizeof b, v);
        CHECK(fixfmt(v) == b, "%d: %s, %%.7f %s", v, b, fixfmt(v).c_str());
    }
    for (int k = 0; k < 200000; ++k) {            // and a spread of others
        int32_t v = (int32_t)((int64_t)((k * 2654435761ull) % 3600000001ull) - 1800000000);
        char b[24];
        ft_fmt_deg7(b, sizeof b, v);
        if (fixfmt(v) != b) {
            CHECK(false, "%d: %s, %%.7f %s", v, b, fixfmt(v).c_str());
            break;
        }
    }
    char tiny[6];
    ft_fmt_deg7(tiny, sizeof tiny, -1234567890);
    CHECK(strlen(tiny) == 5, "never past its buffer: %s", tiny);

    n = ft_fmt_est(l, sizeof l, NULL, NULL, 0);
    CHECK(!strcmp(l, "FOXEST {\"h\":0,\"n\":0,\"src\":null,\"hot\":null,\"cen\":null,\"fit\":null}\n"), "FOXEST, no hunt: %s", l);
    dump(std::string(l, n - 1));
    char est[400];
    n = ft_fmt_est(est, sizeof est, &t, NULL, 30000);
    CHECK(!strncmp(est, "FOXEST {\"h\":7,\"n\":", 18) && strstr(est, "\"hot\":{\"lat\":") && strstr(est, "\"cen\":{\"lat\":") &&
              strstr(est, "\"fit\":null}"),
          "FOXEST with a track: %s", est);
    dump(std::string(est, n - 1));
    ft_fitres_t fr = {};
    fr.ok = true;
    fr.h = 7;
    fr.ms = 29000;
    fr.lat7 = -449000001;
    fr.lon7 = -1399000002;
    fr.err = 12.4f;
    fr.p0 = -58.6f;
    fr.pts = 23;
    n = ft_fmt_est(est, sizeof est, &t, &fr, 30000);
    CHECK(strstr(est, "\"fit\":{\"lat\":-44.9000001,\"lon\":-139.9000002,\"err\":12,\"p0\":-59,\"pts\":23,\"ago\":1000}}") != NULL,
          "FOXEST's fit: %s", est);
    dump(std::string(est, n - 1));
    fr.h = 8;
    ft_fmt_est(est, sizeof est, &t, &fr, 30000);
    CHECK(strstr(est, "\"fit\":null") != NULL, "another hunt's fit is none of this one's");
    for (size_t cap = 1; cap < 300; ++cap) {      // never past the end, whatever the room
        char b[400];
        memset(b, 'x', sizeof b);
        ft_fmt_est(b, cap, &t, &fr, 30000);
        bool ok = memchr(b, 0, cap) != NULL && b[cap] == 'x';
        if (!ok) {
            CHECK(false, "FOXEST in %zu bytes", cap);
            break;
        }
    }
}

static void testRing()
{
    ft_track_t t;
    ft_init(&t, g_ring, FT_RING_N);
    ft_hunt(&t, 1);
    ft_fix_t f = fixAt(0, 0);
    for (int s = 0; s < FT_RING_N + 5; ++s) {
        ft_acc_t a = accOf(-70 + (s % 7));
        f = fixAt(s * 0.5, 0);
        ft_close(&t, &a, 1000u * s, &f);
    }
    CHECK(t.n == FT_RING_N, "an hour of points kept: %d", t.n);
    CHECK(ft_at(&t, 0)->i == 6 && ft_last_i(&t) == FT_RING_N + 5, "the oldest gone: %u .. %u", ft_at(&t, 0)->i, ft_last_i(&t));
    bool run = true;
    for (int k = 1; k < t.n; ++k) run = run && ft_at(&t, k)->i == ft_at(&t, k - 1)->i + 1 && ft_at(&t, k)->ms > ft_at(&t, k - 1)->ms;
    CHECK(run, "every index once, oldest first, through the wrap");
    CHECK(ft_at(&t, t.n) == NULL && ft_at(&t, -1) == NULL, "nothing past either end");

    int first;
    bool more;
    int c = ft_after(&t, 0, FT_PAGE_MAX, &first, &more);
    CHECK(c == 120 && first == 0 && more && ft_at(&t, first)->i == 6, "the first page: from the oldest kept (%d, %d)", c, first);
    c = ft_after(&t, 5, FT_PAGE_MAX, &first, &more);
    CHECK(c == 120 && first == 0, "since one that went: from the oldest kept");
    c = ft_after(&t, 6, FT_PAGE_MAX, &first, &more);
    CHECK(c == 120 && ft_at(&t, first)->i == 7, "since the oldest: the one after it");
    c = ft_after(&t, FT_RING_N + 5 - 10, FT_PAGE_MAX, &first, &more);
    CHECK(c == 10 && !more && ft_at(&t, first)->i == FT_RING_N + 5 - 9, "the last page: %d", c);
    c = ft_after(&t, FT_RING_N + 5, FT_PAGE_MAX, &first, &more);
    CHECK(c == 0 && !more, "since the newest: none");
    c = ft_after(&t, 4000000000u, FT_PAGE_MAX, &first, &more);
    CHECK(c == 0 && !more, "since one never made: none");
    uint32_t since = 0;
    int pages = 0, got = 0;
    do {
        c = ft_after(&t, since, FT_PAGE_MAX, &first, &more);
        got += c;
        if (c) since = ft_at(&t, first + c - 1)->i;
        pages++;
    } while (more && pages < 100);
    CHECK(got == FT_RING_N && pages == 30, "all of it in pages of 120: %d in %d", got, pages);

    uint32_t next = t.next_i;
    t.nofix = 3;
    ft_hunt(&t, 2);
    CHECK(t.n == 0 && t.nofix == 0 && t.h == 2 && t.hot == -1 && !t.cen.ok, "a new hunt: the ring empty, nothing of the last");
    ft_acc_t a = accOf(-60);
    ft_close(&t, &a, 999000, &f);
    CHECK(ft_at(&t, 0)->i == next, "the index goes on through hunts: %u, was %u", ft_at(&t, 0)->i, next);
    c = ft_after(&t, 0, FT_PAGE_MAX, &first, &more);
    CHECK(c == 1 && !more, "and the new hunt has only its own");

    ft_track_t none;                              // no memory for the ring: nothing kept, nothing broken
    ft_init(&none, NULL, FT_RING_N);
    ft_hunt(&none, 3);
    CHECK(!ft_close(&none, &a, 1000, &f) && none.n == 0, "no ring: no point");
    c = ft_after(&none, 0, FT_PAGE_MAX, &first, &more);
    CHECK(c == 0 && !more && ft_last_i(&none) == 0, "and no page");
}

// A walk east along north = 0, a second a metre: rssi(east) for each second.
static void walk(ft_track_t *t, int secs, int (*rssi)(int s))
{
    for (int s = 0; s < secs; ++s) {
        ft_acc_t a = accOf(rssi(s), 5);
        ft_fix_t f = fixAt(s, 0);
        ft_close(t, &a, 1000u * s, &f);
    }
}

static int peakAndSpike(int s)
{
    if (s == 10) return -47;                      // one lucky second
    if (s >= 36 && s <= 44) {                     // the broad peak, at 40 m
        static const int k[] = { -58, -56, -53, -51, -50, -51, -53, -56, -58 };
        return k[s - 36];
    }
    return -75;
}

static void testHotSpot()
{
    ft_track_t t;
    ft_init(&t, g_ring, FT_RING_N);
    ft_hunt(&t, 1);
    walk(&t, 80, peakAndSpike);
    ft_spot_t h;
    CHECK(ft_hot(&t, &h), "a hot spot");
    CHECK(fabs(eastOf(h.lon7) - 40) < 0.6 && fabs(northOf(h.lat7)) < 0.6,
          "the broad peak, not the lone second: %.1f m east", eastOf(h.lon7));
    double want = 10 * log10((pow(10, -5.3) + pow(10, -5.1) + pow(10, -5.0) + pow(10, -5.1) + pow(10, -5.3)) / 5);
    CHECK(fabs(h.rssi - want) < 0.05, "its power over 2 s either side: %.2f, want %.2f", h.rssi, want);
    CHECK(h.i == ft_at(&t, 40)->i, "its point: %u", h.i);
    double spike = 10 * log10((pow(10, -4.7) + 4 * pow(10, -7.5)) / 5);
    CHECK(10 * log10(ft_at(&t, 10)->smw) - spike < 0.05 && spike < want, "the lone second, smoothed: %.1f",
          10 * log10(ft_at(&t, 10)->smw));
    CHECK(ft_at(&t, 10)->rssi == -47, "its own mean stays its own");
    CHECK(fabsf(t.smax - ft_at(&t, 40)->smw) < 1e-12f && t.smin > 0 && t.smin <= ft_at(&t, 70)->smw, "the range");

    // the centroid takes every place within 6 dB, the lone second's (smoothed) too
    ft_spot_t c;
    CHECK(ft_centroid(&t, &c), "a centroid");
    int within = 0;
    double we = 0, ws = 0;
    for (int k = 0; k < t.n; ++k) {
        const ft_pt_t *p = ft_at(&t, k);
        if (p->smw < t.smax * 0.251188643f) continue;
        within++;
        we += p->smw / t.smax * eastOf(p->lon7);
        ws += p->smw / t.smax;
    }
    CHECK(c.n == within && fabs(eastOf(c.lon7) - we / ws) < 0.05, "the points within 6 dB, by power: %d at %.2f m (%.2f)", c.n,
          eastOf(c.lon7), we / ws);

    // a clean peak: its middle; two passes either side of the target: between them, where the
    // hot spot is on the one that came closer
    ft_hunt(&t, 5);
    walk(&t, 80, [](int s) { return s >= 36 && s <= 44 ? (int)lround(-50 - 2.0 * abs(s - 40)) : -75; });
    CHECK(ft_centroid(&t, &c) && fabs(eastOf(c.lon7) - 40) < 0.3 && c.n >= 3 && c.n <= 9, "a clean peak's middle: %.2f m, %d",
          eastOf(c.lon7), c.n);
    ft_hunt(&t, 6);
    for (int pass = 0; pass < 2; ++pass)
        for (int s = 0; s < 80; ++s) {             // east along y = -8, then back west along y = +10
            double x = pass ? 79 - s : s, y = pass ? 10 : -8, r = std::max(1.0, hypot(x - 40, y));
            ft_acc_t a = accOf((int)lround(-59 - 27 * log10(r)), 5);
            ft_fix_t f = fixAt(x, y);
            ft_close(&t, &a, 1000u * (pass * 80 + s), &f);
        }
    ft_hot(&t, &h);
    CHECK(ft_centroid(&t, &c) && fabs(northOf(h.lat7) + 8) < 0.5, "the hot spot on the nearer pass: %.1f m north", northOf(h.lat7));
    CHECK(fabs(eastOf(c.lon7) - 40) < 0.5 && northOf(c.lat7) > -6 && northOf(c.lat7) < 4,
          "the centroid between the passes: (%.1f, %.1f), %d points", eastOf(c.lon7), northOf(c.lat7), c.n);

    // seconds more than 2 s apart are not smoothed together
    ft_hunt(&t, 2);
    ft_acc_t a = accOf(-60);
    ft_fix_t f = fixAt(0, 0);
    ft_close(&t, &a, 0, &f);
    a = accOf(-80);
    ft_close(&t, &a, 2001, &f);
    CHECK(fabsf(ft_at(&t, 0)->smw - ft_mw(-60)) < 1e-12f && fabsf(ft_at(&t, 1)->smw - ft_mw(-80)) < 1e-14f, "2 s and more apart: alone");
    a = accOf(-70);
    ft_close(&t, &a, 4000, &f);
    float w = (ft_mw(-80) + ft_mw(-70)) / 2;
    CHECK(fabsf(ft_at(&t, 1)->smw - w) < 1e-13f && fabsf(ft_at(&t, 2)->smw - w) < 1e-13f, "2 s apart: together");
    // a second's readings weigh it, up to 5
    ft_hunt(&t, 3);
    a = accOf(-60, 20);
    ft_close(&t, &a, 0, &f);
    a = accOf(-70, 1);
    ft_close(&t, &a, 1000, &f);
    w = (5 * ft_mw(-60) + ft_mw(-70)) / 6;
    CHECK(fabsf(ft_at(&t, 0)->smw - w) / w < 1e-5f, "readings weigh a second, 5 at most");
    // the hot spot after the ring wrapped past it
    ft_hunt(&t, 4);
    for (int s = 0; s < FT_RING_N + 50; ++s) {
        ft_acc_t b = accOf(s == 20 ? -40 : s == FT_RING_N + 30 ? -45 : -80);
        ft_fix_t g = fixAt(s * 0.1, 0);
        ft_close(&t, &b, 1000u * s, &g);
    }
    ft_hot(&t, &h);
    CHECK(h.i == ft_at(&t, t.n - 20)->i, "the strongest gone with the oldest: the next strongest (%u)", h.i);
}

// ------------------------------------------------------------------- the fit
static uint32_t g_rng = 1;
static double noise(double sd)                    // deterministic, about normal
{
    double s = 0;
    for (int k = 0; k < 6; ++k) {
        g_rng = g_rng * 1103515245u + 12345u;
        s += (g_rng >> 8 & 0xffff) / 65535.0 - 0.5;
    }
    return s * sd * sqrt(2.0);
}

// A walk round the made-up target at (tx, ty), along the square x0..x1, y0..y1 (m), a second a
// metre; P0 at 1 m and n as given, readings noise sd dB.
static void squareWalk(ft_track_t *t, double tx, double ty, double x0, double y0, double x1, double y1, double p0, double n,
                       double sd, int kind)
{
    double x = x0, y = y0;
    int s = 0;
    auto step = [&](double nx, double ny) {
        double d = hypot(nx - x, ny - y);
        int k = (int)ceil(d);
        for (int i = 1; i <= k; ++i) {
            double px = x + (nx - x) * i / k, py = y + (ny - y) * i / k;
            double r = std::max(1.0, hypot(px - tx, py - ty));
            int rs = (int)lround(p0 - 10 * n * log10(r) + noise(sd));
            if (rs > -1) rs = -1;
            if (rs < -127) rs = -127;
            ft_acc_t a = accOf(rs, 3, kind);
            ft_fix_t f = fixAt(px, py);
            ft_close(t, &a, 1000u * s++, &f);
        }
        x = nx;
        y = ny;
    };
    step(x1, y0);
    step(x1, y1);
    step(x0, y1);
    step(x0, y0);
}

static int g_mixed, g_answers;                    // steps that gave a grid's answer and did cells too; answers
static int runFit(ft_fit_t *f, int budget, int *steps, int *maxCells)
{
    *steps = 0;
    *maxCells = 0;
    while (f->state == FT_FIT_RUN && *steps < 100000) {
        int before = f->next;
        bool answer = ft_fit_finishing(f);
        ft_fit_step(f, budget);
        int cells = f->next - before;
        if (answer) {
            g_answers++;
            if (f->state == FT_FIT_RUN && f->next != 0) g_mixed++;   // its answer, then cells in the same step
            if (f->state != FT_FIT_RUN && cells) g_mixed++;
        } else if (cells > *maxCells) {
            *maxCells = cells;
        }
        (*steps)++;
    }
    return f->state;
}

static void testFit()
{
    float worst = 0;
    for (float x = 0.25f; x < 1e7f; x *= 1.37f) {
        float e = fabsf(ft_log2(x) - log2f(x));
        if (e > worst) worst = e;
    }
    CHECK(worst < 0.001f, "log2 within 0.001: %.5f", worst);
    CHECK(ft_log2(1.0f) == 0.0f && ft_log2(2.0f) == 1.0f && ft_log2(0.5f) == -1.0f && ft_log2(1024.0f) == 10.0f, "exact at powers of 2");

    static ft_fit_t f;
    ft_track_t t;
    ft_init(&t, g_ring, FT_RING_N);
    ft_hunt(&t, 11);
    g_rng = 7;
    squareWalk(&t, 30, 20, -20, -20, 80, 60, -59, 2.7, 3.0, FT_BLE);
    CHECK(t.n == 360, "a 360 m walk: %d points", t.n);
    CHECK(ft_fit_begin(&f, &t, FT_BLE, 400000), "a fit of it begins");
    CHECK(f.ns >= 20 && f.ns <= FT_FIT_SP, "the track in places: %d", f.ns);
    int steps, maxCells;
    runFit(&f, 1500, &steps, &maxCells);
    CHECK(f.state == FT_FIT_DONE && f.res.ok, "and ends");
    CHECK(maxCells <= (1500 + f.ns - 1) / f.ns, "never more than its budget a step: %d cells (places %d)", maxCells, f.ns);
    CHECK(steps >= FT_FIT_G * FT_FIT_G * f.ns / 1500, "over %d steps", steps);
    double ex = eastOf(f.res.lon7), ny = northOf(f.res.lat7), miss = hypot(ex - 30, ny - 20);
    CHECK(miss < 3, "a walk round the target lands on it: %.1f m off (%.1f, %.1f), err %.1f", miss, ex, ny, f.res.err);
    CHECK(f.fine.chimin <= f.wide.chimin, "the fine grid's: %.1f <= %.1f", f.fine.chimin, f.wide.chimin);
    CHECK(f.res.err > 0.5f && f.res.err < 20 && miss < 3 * f.res.err + 3, "its error says so: %.1f m", f.res.err);
    CHECK(fabsf(f.res.p0 + 59) < 4, "P0 near the target's: %.1f", f.res.p0);
    CHECK(f.res.h == 11 && f.res.upto == ft_last_i(&t) && f.res.ms == 400000 && f.res.pts == f.ns, "whose and when");
    CHECK(g_answers == 2 && g_mixed == 0, "two grids, each answer a step of its own: %d answers, %d with cells", g_answers, g_mixed);

    // the same walk on FPV's scale (dB over the receiver's floor, less 100), P0 free
    ft_hunt(&t, 12);
    g_rng = 9;
    squareWalk(&t, 55, 35, 0, 0, 100, 70, -20, 2.7, 3.0, FT_FPV);
    CHECK(ft_fit_begin(&f, &t, FT_FPV, 0), "FPV's");
    runFit(&f, 4000, &steps, &maxCells);
    miss = hypot(eastOf(f.res.lon7) - 55, northOf(f.res.lat7) - 35);
    CHECK(f.res.ok && miss < 8, "lands with P0 free: %.1f m off, err %.1f, P0 %.1f", miss, f.res.err, f.res.p0);

    // a target off the walked square, in the grid's margin; one further out, past it (the grid grows)
    ft_hunt(&t, 13);
    g_rng = 3;
    squareWalk(&t, 85, 30, 0, 0, 60, 60, -59, 2.7, 2.0, FT_BLE);
    ft_fit_begin(&f, &t, FT_BLE, 0);
    runFit(&f, 1500, &steps, &maxCells);
    miss = hypot(eastOf(f.res.lon7) - 85, northOf(f.res.lat7) - 30);
    CHECK(f.res.ok && f.grow == 0 && miss < 15 && miss < 3 * f.res.err + 3, "outside the walk: %.1f m off, err %.1f", miss, f.res.err);
    CHECK(f.fine.ok && f.fine.err < 5 && f.wide.chimin < f.fine.chimin, "the fine grid's best, sure and wrong, loses to the wide one's");
    ft_hunt(&t, 16);
    g_rng = 4;
    squareWalk(&t, 160, 30, 0, 0, 60, 60, -59, 2.7, 2.0, FT_BLE);
    ft_fit_begin(&f, &t, FT_BLE, 0);
    runFit(&f, 1500, &steps, &maxCells);
    miss = hypot(eastOf(f.res.lon7) - 160, northOf(f.res.lat7) - 30);
    CHECK(f.res.ok && f.grow >= 1 && miss < 3 * f.res.err + 10, "past the grid: grown %d, %.1f m off, err %.1f", f.grow, miss,
          f.res.err);
    CHECK(maxCells <= (1500 + f.ns - 1) / f.ns, "growing, never more a step either");
    CHECK(g_mixed == 0, "every answer a step of its own, growing too");
    CHECK(f.fine.ok && f.wide.ok && f.wide.chimin < f.fine.chimin, "the wide grid's answer, the better: %.1f < %.1f", f.wide.chimin,
          f.fine.chimin);
    ft_hunt(&t, 18);
    g_rng = 8;
    squareWalk(&t, 400, 30, 0, 0, 60, 60, -59, 2.7, 2.0, FT_BLE);
    ft_fit_begin(&f, &t, FT_BLE, 0);
    runFit(&f, 1500, &steps, &maxCells);
    CHECK(f.state == FT_FIT_DONE && !f.res.ok && f.grow == FT_FIT_GROW, "too far to tell: no result (grown %d)", f.grow);
    // a straight walk past it: either side would do, and the error says so
    ft_hunt(&t, 17);
    g_rng = 6;
    for (int s = 0; s < 120; ++s) {
        double r = hypot(s - 60.0, 25.0);
        ft_acc_t a = accOf((int)lround(-59 - 27 * log10(r) + noise(2)), 3);
        ft_fix_t g = fixAt(s, 0);
        ft_close(&t, &a, 1000u * s, &g);
    }
    ft_fit_begin(&f, &t, FT_BLE, 0);
    runFit(&f, 1500, &steps, &maxCells);
    double side = fabs(northOf(f.res.lat7));
    CHECK(f.res.ok && fabs(eastOf(f.res.lon7) - 60) < 10 && (fabs(side - 25) < 12 || f.res.err > side),
          "a straight walk: along it right, off it %.1f m (25 either side), err %.1f", side, f.res.err);

    // too little to fit
    ft_hunt(&t, 14);
    walk(&t, FT_FIT_MIN_PTS - 1, peakAndSpike);
    CHECK(!ft_fit_begin(&f, &t, FT_BLE, 0) && f.state == FT_FIT_DONE && !f.res.ok, "fewer points than it needs: none");
    ft_hunt(&t, 15);
    for (int s = 0; s < 50; ++s) {                // standing still
        ft_acc_t a = accOf(-60);
        ft_fix_t g = fixAt(0.01 * (s % 3), 0);
        ft_close(&t, &a, 1000u * s, &g);
    }
    CHECK(!ft_fit_begin(&f, &t, FT_BLE, 0) && !f.res.ok, "all in one place: none (the hot spot says it)");
    CHECK(ft_fit_step(&f, 100), "and a step of none is done");
}

// ------------------------------------------------------------------- the console
static uint32_t g_hunts;                          // the hunt ids taken by the board so far

static void tick(int ms)                          // the shell loop, a pass every 5 ms
{
    for (int k = 0; k < ms; k += 5) {
        g_ms += 5;
        fox_probe_service();
        fox_track_service();
        rb_list_tick();
    }
}

static std::vector<std::string> run(const char *rest)   // fox track <rest>, all of what it printed
{
    g_live.clear();
    g_ble.clear();
    fox_track_console(String(rest));
    for (int k = 0; k < 400; ++k) {               // paced: the passes that follow send it
        g_bleQueued = 0;                          // the phone took what was waiting
        rb_list_tick();
    }
    std::vector<std::string> out = g_src == RBM_SRC_BLE ? g_ble.lines : g_live.lines;
    for (auto &l : out) dump(l);
    return out;
}

static std::vector<unsigned long> okWords(const std::string &l)
{
    std::vector<unsigned long> w;
    if (l.compare(0, 13, "OK fox track ")) return w;
    const char *p = l.c_str() + 13;
    char *e;
    for (;;) {
        unsigned long v = strtoul(p, &e, 10);
        if (e == p) break;
        w.push_back(v);
        p = e;
    }
    return w;
}

// A second of readings, n of them, then the second closed.
static void second(int n, int rssi, int kind = FT_BLE)
{
    for (int k = 0; k < 200; k += 5) {
        if (k / 5 < n) {
            if (kind == FT_BLE) fox_track_ble(rssi);
            else fox_track_feed(kind, rssi);
        }
        g_ms += 5;
        fox_track_service();
    }
    for (int k = 200; k < 1000; k += 5) {
        g_ms += 5;
        fox_track_service();
    }
}

static void testConsole()
{
    g_src = RBM_SRC_LOCAL;
    auto o = run("");
    CHECK(o.size() == 1 && o[0] == "OK fox track 0 0 0 0 0", "no hunt: %s", o.empty() ? "(nothing)" : o[0].c_str());
    o = run("since 12");
    CHECK(o.size() == 1 && o[0] == "OK fox track 0 0 0 0 0", "no hunt, since: %s", o.empty() ? "" : o[0].c_str());
    fox_track_ble(-50);                           // heard with no hunt: nothing kept
    tick(2000);
    CHECK(fox_track_now() == NULL, "no hunt, no track");

    g_running = true;
    snprintf(g_target, sizeof g_target, "AA:BB:CC:00:00:01");
    g_fix = 1;
    g_east = 3;
    g_north = 4;
    tick(10);
    const ft_track_t *t = fox_track_now();
    CHECK(t && t->h == 1 + 123456u % 900000u, "a target: a hunt, its id from the boot's random number: %u", t ? t->h : 0);
    uint32_t h = t ? t->h : 0;
    g_hunts = 1;
    second(3, -60);
    second(4, -62);
    o = run("");
    CHECK(o.size() == 3, "two seconds, two points and the OK line: %zu", o.size());
    if (o.size() == 3) {
        CHECK(!o[0].compare(0, 7, "FOXPT {") && num(o[0], "h") == (long)h && num(o[0], "i") == 1 && num(o[0], "n") == 3 &&
                  num(o[0], "rssi") == -60,
              "the first: %s", o[0].c_str());
        CHECK(num(o[1], "i") == 2 && num(o[1], "rssi") == -62 && o[1].find("\"gsrc\":\"phone\"") != std::string::npos &&
                  o[1].find("\"src\":\"ble\"") != std::string::npos && o[1].find("\"acc\":4.6") != std::string::npos,
              "the second: %s", o[1].c_str());
        double la, lo;
        at(3, 4, la, lo);
        char want[64];
        snprintf(want, sizeof want, "\"lat\":%.7f,\"lon\":%.7f,", la, lo);
        CHECK(o[0].find(want) != std::string::npos, "where it was: %s in %s", want, o[0].c_str());
        CHECK(num(o[0], "ago") >= 1000 && num(o[0], "ago") <= 2100 && num(o[1], "ago") < num(o[0], "ago"), "ago: %ld, %ld",
              num(o[0], "ago"), num(o[1], "ago"));
        auto w = okWords(o[2]);
        CHECK(w.size() == 5 && w[0] == h && w[1] == 2 && w[2] == 2 && w[3] == 0 && w[4] == 0, "OK fox track h 2 2 0 0: %s",
              o[2].c_str());
    }
    // no fix: counted; other radios: not this hunt's; a second heard nothing: nothing
    g_fix = 0;
    second(2, -61);
    g_fix = 2;
    second(0, -61);
    for (int k = 0; k < 10; ++k) fox_track_feed(FT_FPV, -40);
    tick(1000);
    second(1, -64, FT_WIFI);                      // the C5's frames of the target
    o = run("since 2");
    CHECK(o.size() == 2 && num(o[0], "i") == 3 && o[0].find("\"src\":\"wifi\"") != std::string::npos &&
              o[0].find("\"gsrc\":\"onboard\"") != std::string::npos,
          "after since: the point after it, Wi-Fi, onboard: %s", o.empty() ? "" : o[0].c_str());
    if (o.size() == 2) {
        auto w = okWords(o[1]);
        CHECK(w.size() == 5 && w[1] == 1 && w[2] == 3 && w[3] == 0 && w[4] == 1, "a second with no fix counted: %s", o[1].c_str());
    }
    o = run("since 3");
    CHECK(o.size() == 1 && okWords(o[0]).size() == 5 && okWords(o[0])[1] == 0 && okWords(o[0])[2] == 3,
          "nothing new: none, the newest index: %s", o.empty() ? "" : o[0].c_str());
    o = run("since 4000000000");
    CHECK(o.size() == 1 && okWords(o[0])[2] == 3, "since one never made: the newest index, so the app finds its place");

    // pages: 250 points, 120 at a time, the last the rest
    for (int s = 0; s < 247; ++s) second(1, -70 + s % 9);
    CHECK(fox_track_now()->n == 250, "250 points: %d", fox_track_now()->n);
    o = run("");
    CHECK(o.size() == 121 && okWords(o.back()) == (std::vector<unsigned long>{ h, 120, 120, 1, 1 }), "the first page: %zu, %s",
          o.size(), o.back().c_str());
    o = run("since 120");
    CHECK(o.size() == 121 && num(o[0], "i") == 121 && okWords(o.back()) == (std::vector<unsigned long>{ h, 120, 240, 1, 1 }),
          "the second: %s", o.back().c_str());
    o = run("since 240");
    CHECK(o.size() == 11 && okWords(o.back()) == (std::vector<unsigned long>{ h, 10, 250, 0, 1 }), "the last: %s", o.back().c_str());

    // over Bluetooth the same, paced: whole lines, the OK line last
    g_src = RBM_SRC_BLE;
    g_live.clear();
    g_ble.clear();
    g_bleQueued = 0;
    fox_track_console(String("since 100"));
    CHECK(g_ble.lines.empty() && g_live.lines.empty(), "paced: nothing at once");
    int passes = 0;
    while (g_ble.lines.size() < 121 && passes < 200) {
        g_bleQueued = 0;
        rb_list_tick();
        passes++;
    }
    CHECK(g_ble.lines.size() == 121 && passes > 1 && num(g_ble.lines[0], "i") == 101 && !g_ble.lines.back().compare(0, 13, "OK fox track "),
          "over a few passes, in order: %zu lines in %d passes", g_ble.lines.size(), passes);
    for (auto &l : g_ble.lines) dump(l);
    // asked again on the link before the first is through: the newer goes, the older is dropped
    g_ble.clear();
    g_bleQueued = 0;
    fox_track_console(String("since 0"));
    rb_list_tick();
    fox_track_console(String("since 245"));
    for (int k = 0; k < 400; ++k) {
        g_bleQueued = 0;
        rb_list_tick();
    }
    CHECK(!g_ble.lines.empty() && !g_ble.lines.back().compare(0, 13, "OK fox track ") && okWords(g_ble.lines.back())[1] == 5,
          "asked again: the last answer whole, last: %s", g_ble.lines.empty() ? "" : g_ble.lines.back().c_str());
    int oks = 0;
    for (auto &l : g_ble.lines) oks += !l.compare(0, 3, "OK ");
    CHECK(oks == 1, "one OK line: %d", oks);
    g_src = RBM_SRC_LOCAL;

    // clear: emptied, a new id
    o = run("clear");
    CHECK(o.size() == 1 && o[0] == "OK fox track clear", "clear: %s", o.empty() ? "" : o[0].c_str());
    g_hunts++;
    o = run("");
    CHECK(o.size() == 1 && okWords(o[0]) == (std::vector<unsigned long>{ h + 1, 0, 0, 0, 0 }), "after clear: h + 1, empty: %s",
          o[0].c_str());
    second(2, -55);
    o = run("");
    CHECK(o.size() == 2 && num(o[0], "i") == 251 && num(o[0], "h") == (long)h + 1, "the index goes on: %s", o[0].c_str());

    // STOP, then the same target: the same hunt goes on; a new target: a new hunt
    g_target[0] = 0;
    tick(20);
    o = run("");
    CHECK(o.size() == 1 && o[0] == "OK fox track 0 0 0 0 0", "STOP: no hunt running: %s", o[0].c_str());
    second(3, -50);
    CHECK(fox_track_now() == NULL, "nothing heard into it");
    snprintf(g_target, sizeof g_target, "AA:BB:CC:00:00:01");
    tick(20);
    o = run("");
    CHECK(o.size() == 2 && num(o[0], "h") == (long)h + 1 && num(o[0], "i") == 251, "the same target again: the same hunt, kept");
    snprintf(g_target, sizeof g_target, "AA:BB:CC:00:00:02");
    tick(20);
    o = run("");
    CHECK(o.size() == 1 && okWords(o[0]) == (std::vector<unsigned long>{ h + 2, 0, 0, 0, 0 }), "a new target: a new hunt, empty: %s",
          o[0].c_str());
    second(1, -66);
    o = run("");
    CHECK(o.size() == 2 && num(o[0], "i") == 252, "its first point: %s", o[0].c_str());
    g_running = false;                            // Foxhunter stopped
    tick(20);
    CHECK(fox_track_now() == NULL && run("")[0] == "OK fox track 0 0 0 0 0", "the mode stopped: no hunt");

    // FPV's hunt: its readings, not Foxhunter's
    g_running = true;
    g_srcHunt = "FPV R6 5843";
    g_srcKind = FT_FPV;
    tick(20);
    t = fox_track_now();
    CHECK(t && t->h == h + 3 && t->n == 0, "another radio's hunt: a new hunt");
    for (int k = 0; k < 20; ++k) fox_track_ble(-30);   // Foxhunter's target, heard meanwhile
    second(4, -62, FT_FPV);
    o = run("");
    CHECK(o.size() == 2 && o[0].find("\"src\":\"fpv\"") != std::string::npos && num(o[0], "n") == 4 && num(o[0], "rssi") == -62 &&
              num(o[0], "max") == -62,
          "FPV's readings only: %s", o.empty() ? "" : o[0].c_str());
    g_srcHunt = "SDR 5785 MHZ";
    g_srcKind = FT_SDR;
    tick(20);
    CHECK(fox_track_now()->h == h + 4, "another source: another hunt");
    second(2, -70, FT_SDR);
    o = run("");
    CHECK(o.size() == 2 && o[0].find("\"src\":\"sdr\"") != std::string::npos, "the SDR's: %s", o[0].c_str());
    g_srcHunt = NULL;
    tick(20);
    CHECK(fox_track_now()->h == h + 5, "back to Foxhunter's target: a new hunt");

    // usage
    for (const char *bad : { "since", "since x", "since -1", "since 12x", "foo", "since 99999999999", "since 4294967296", "clear x" }) {
        o = run(bad);
        CHECK(o.size() == 1 && o[0] == "ERR usage: fox track [since <i>|clear]", "'%s': %s", bad, o.empty() ? "" : o[0].c_str());
    }
    o = run("since 4294967295");
    CHECK(o.size() == 1 && !o[0].compare(0, 13, "OK fox track "), "the largest since");
    o = run("  since   0  ");
    CHECK(!o.empty() && !o.back().compare(0, 13, "OK fox track "), "spaces round it");

    // FOXEST, and the fit while something shows it
    g_live.clear();
    g_running = false;
    tick(20);
    fox_track_est_line();
    CHECK(g_live.lines.size() == 1 && g_live.lines[0] == "FOXEST {\"h\":0,\"n\":0,\"src\":null,\"hot\":null,\"cen\":null,\"fit\":null}",
          "fox est, no hunt: %s", g_live.lines.empty() ? "" : g_live.lines[0].c_str());
    dump(g_live.lines.empty() ? "" : g_live.lines[0]);
    tick(61000);                                  // that ask a minute old: no fits now
    g_running = true;
    snprintf(g_target, sizeof g_target, "AA:BB:CC:00:00:03");
    tick(20);
    g_rng = 5;
    for (int s = 0; s < 240; ++s) {               // a loop of 60 m round the target, at (20, 10)
        double a = s * 2 * M_PI / 240;
        g_east = 20 + 30 * cos(a) + 10;
        g_north = 10 + 30 * sin(a);
        double r = hypot(g_east - 20, g_north - 10);
        second(3, (int)lround(-59 - 27 * log10(r) + noise(2)));
    }
    ft_fitres_t fr;
    CHECK(!fox_track_fit(&fr), "nothing asked for a fit: none worked out");
    g_live.clear();
    fox_track_est_line();
    CHECK(g_live.lines.size() == 1 && g_live.lines[0].find("\"fit\":null") != std::string::npos &&
              g_live.lines[0].find("\"hot\":{") != std::string::npos,
          "fox est: the hot spot now, the fit to come: %s", g_live.lines[0].c_str());
    tick(3000);
    CHECK(fox_track_fit(&fr) && hypot(eastOf(fr.lon7) - 20, northOf(fr.lat7) - 10) < 8,
          "asked for: worked out a slice a pass (%.1f, %.1f), err %.1f", fr.ok ? eastOf(fr.lon7) : 0.0, fr.ok ? northOf(fr.lat7) : 0.0,
          fr.err);
    g_live.clear();
    fox_track_est_line();
    CHECK(g_live.lines.size() == 1 && g_live.lines[0].find("\"fit\":{\"lat\":") != std::string::npos, "fox est with the fit: %s",
          g_live.lines[0].c_str());
    dump(g_live.lines[0]);
    o = run("clear");
    CHECK(!fox_track_fit(&fr), "a new hunt: the last one's fit is gone");
}

// ------------------------------------------------------------------- a probe hunt
static const uint8_t *nm(const char *s) { return (const uint8_t *)s; }

// A made-up device, its address locally administered: the i-th of a crowd.
static void dev(uint8_t sa[6], int i)
{
    sa[0] = 0xDA;
    sa[1] = 0xA1;
    sa[2] = 0x19;
    sa[3] = (uint8_t)(i >> 16);
    sa[4] = (uint8_t)(i >> 8);
    sa[5] = (uint8_t)i;
}

// A second of n requests for the hunted name, each from another device of the crowd as the C5 sends
// them (held there), then the second closed; all that was printed is kept in g_live.
static int g_crowd = 100;
static void probeSecond(int n, int rssi, bool ble = false)
{
    g_live.clear();
    for (int k = 0; k < 200; k += 5) {
        if (k / 5 < n) {
            uint8_t sa[6];
            dev(sa, g_crowd++);
            fox_probe_heard(sa, g_probe.b, g_probe.n, rssi, 6, true);
        }
        if (ble) fox_track_ble(-30);              // Foxhunter's BLE scan meanwhile: not this hunt's
        g_ms += 5;
        fox_probe_service();
        fox_track_service();
    }
    for (int k = 200; k < 1000; k += 5) {
        g_ms += 5;
        fox_probe_service();
        fox_track_service();
    }
    for (auto &l : g_live.lines) dump(l);
}

static void testProbeHunt()
{
    g_src = RBM_SRC_LOCAL;
    g_running = true;
    g_srcHunt = NULL;
    g_fix = 1;
    snprintf(g_target, sizeof g_target, "AA:BB:CC:00:00:04");
    memset(&g_probe, 0, sizeof g_probe);
    tick(20);
    const ft_track_t *t = fox_track_now();
    uint32_t h0 = t ? t->h : 0;
    uint8_t a[6], b[6];
    dev(a, 1);
    dev(b, 2);
    char id[18], pm[18];
    long pago;
    g_live.clear();
    CHECK(!fox_probe_on() && !fox_probe_heard(a, nm("Made Up Net"), 11, -60, 6, true) && g_live.lines.empty(),
          "no probe hunt: a request for any name is nothing");
    fox_hunt_id(id);
    CHECK(!strcmp(id, "AA:BB:CC:00:00:04"), "a MAC target's key is its MAC: %s", id);

    // fox target probe Made Up Net: Foxhunter's MAC target goes, a new hunt
    g_target[0] = 0;
    fp_from_text(&g_probe, "Made Up Net", 11);
    tick(20);
    t = fox_track_now();
    CHECK(t && t->h == h0 + 1 && t->n == 0, "a probe hunt is a hunt of its own: h %u after %u", t ? t->h : 0, h0);
    uint32_t hp = t ? t->h : 0;
    fox_hunt_id(id);
    CHECK(id[0] == 'P' && strlen(id) == 17 && !strchr(id, ':'), "its key: %s", id);
    fox_probe_last(pm, &pago);
    CHECK(fox_probe_on() && !pm[0] && pago == -1 && fox_probe_lock_ch() == 0, "none heard yet: pmac \"%s\" pago %ld", pm, pago);
    CHECK(fox_probe_wants(nm("Made Up Net"), 11) && !fox_probe_wants(nm("made up net"), 11) && !fox_probe_wants(nm("Made Up Ne"), 10) &&
              !fox_probe_wants(nullptr, 0),
          "the Wi-Fi task's look: its name alone");

    // a request for it from the C5 (held there): a FOXPROBE line, Foxhunter's signal, its sender and channel
    g_live.clear();
    g_feeds = 0;
    CHECK(fox_probe_heard(a, nm("Made Up Net"), 11, -61, 6, true), "a request for its name: counted");
    CHECK(g_live.lines.size() == 1 && g_live.lines[0] == "FOXPROBE {\"ssid\":\"Made Up Net\",\"mac\":\"DA:A1:19:00:00:01\",\"rssi\":-61,\"ch\":6}",
          "its line: %s", g_live.lines.empty() ? "(none)" : g_live.lines[0].c_str());
    for (auto &l : g_live.lines) dump(l);
    CHECK(g_feeds == 1 && g_feedRssi == -61, "Foxhunter's signal fed: %d, %d", g_feeds, g_feedRssi);
    fox_probe_last(pm, &pago);
    CHECK(!strcmp(pm, "DA:A1:19:00:00:01") && pago == 0 && fox_probe_lock_ch() == 6, "its sender, when, its channel: %s %ld %u", pm,
          pago, fox_probe_lock_ch());
    // not its name: another case, a byte more or less, a wildcard probe
    g_live.clear();
    CHECK(!fox_probe_heard(a, nm("made up net"), 11, -61, 6, true) && !fox_probe_heard(a, nm("Made Up Net "), 12, -61, 6, true) &&
              !fox_probe_heard(a, nm("Made Up Ne"), 10, -61, 6, true) && !fox_probe_heard(a, nullptr, 0, -61, 6, true) &&
              !fox_probe_heard(nullptr, nm("Made Up Net"), 11, -61, 6, true) && g_live.lines.empty() && g_feeds == 1,
          "another name, a wildcard: nothing");

    // the board's own hold (the OUI SPY's sniffer, a capture's frames): a device once in 2 s, another at once
    g_feeds = 0;
    g_live.clear();
    CHECK(fox_probe_heard(b, nm("Made Up Net"), 11, -70, 11, false), "a device's first: counted");
    g_ms += 600;
    CHECK(!fox_probe_heard(b, nm("Made Up Net"), 11, -70, 11, false), "its burst's repeat on the next channel: held");
    CHECK(fox_probe_heard(a, nm("Made Up Net"), 11, -64, 11, false), "another device: at once");
    g_ms += 1300;
    CHECK(!fox_probe_heard(b, nm("Made Up Net"), 11, -69, 11, false), "1.9 s on: held");
    g_ms += 150;
    CHECK(fox_probe_heard(b, nm("Made Up Net"), 11, -69, 11, false), "2 s on: counted again");
    CHECK(fox_probe_heard(b, nm("Made Up Net"), 11, -68, 11, true), "the C5's, held there: every one");
    CHECK(g_feeds == 4 && g_live.lines.size() == 4, "four counted: %d, %zu lines", g_feeds, g_live.lines.size());
    for (auto &l : g_live.lines) dump(l);
    // a reading of 0 dBm or more is none the radio gives: -1; under -127, -127
    g_live.clear();
    dev(a, 3);
    CHECK(fox_probe_heard(a, nm("Made Up Net"), 11, 0, 36, true) && g_feedRssi == -1 && num(g_live.lines[0], "rssi") == -1, "0 dBm: -1");
    dev(a, 4);
    CHECK(fox_probe_heard(a, nm("Made Up Net"), 11, -128, 149, true) && g_feedRssi == -127 && num(g_live.lines[1], "rssi") == -127 &&
              num(g_live.lines[1], "ch") == 149,
          "-128: -127, a 5 GHz channel");
    for (auto &l : g_live.lines) dump(l);
    CHECK(fox_probe_lock_ch() == 149, "the channel last heard on: %u", fox_probe_lock_ch());
    // the phone's link backed up (8 KB waiting): the line on USB alone, the reading kept
    g_live.clear();
    g_usbOnly = 0;
    g_feeds = 0;
    g_bleQueued = 9000;
    dev(a, 5);
    CHECK(fox_probe_heard(a, nm("Made Up Net"), 11, -75, 1, true) && g_usbOnly == 1 && g_feeds == 1 && g_live.lines.size() == 1 &&
              !g_live.lines[0].compare(0, 9, "FOXPROBE "),
          "backed up: USB alone (%d), counted (%d)", g_usbOnly, g_feeds);
    for (auto &l : g_live.lines) dump(l);
    g_bleQueued = 0;
    dev(a, 6);
    CHECK(fox_probe_heard(a, nm("Made Up Net"), 11, -75, 1, true) && g_usbOnly == 1, "the link caught up: both again");

    // the track: a second of its requests is a "probe" point, Foxhunter's BLE meanwhile not this hunt's
    tick(1000);                                   // the readings above in a second of their own
    ft_track_t before = *fox_track_now();
    probeSecond(3, -60, true);
    probeSecond(2, -66, true);
    auto o = run("");
    CHECK(o.size() >= 3, "points: %zu", o.size());
    if (o.size() >= 3) {
        const std::string &p1 = o[o.size() - 3], &p2 = o[o.size() - 2];
        CHECK(num(p1, "h") == (long)hp && p1.find("\"src\":\"probe\"") != std::string::npos && num(p1, "n") == 3 &&
                  num(p1, "rssi") == -60 && num(p1, "max") == -60,
              "a second of three requests, no BLE in it: %s", p1.c_str());
        CHECK(p2.find("\"src\":\"probe\"") != std::string::npos && num(p2, "n") == 2 && num(p2, "rssi") == -66, "the next: %s",
              p2.c_str());
    }
    CHECK(fox_track_now()->n == before.n + 2, "a point a second: %d after %d", fox_track_now()->n, before.n);
    g_live.clear();
    fox_track_est_line();
    CHECK(g_live.lines.size() == 1 && g_live.lines[0].find("\"src\":\"probe\"") != std::string::npos, "FOXEST says probe: %s",
          g_live.lines.empty() ? "" : g_live.lines[0].c_str());
    dump(g_live.lines.empty() ? "" : g_live.lines[0]);

    // a minute after the last request its channel is let go
    fox_probe_last(pm, &pago);
    uint8_t ch = fox_probe_lock_ch();
    CHECK(ch == 6 && pago >= 0 && pago < 2000, "the last one's channel: %u, %ld ms ago", ch, pago);
    tick(FP_LOCK_MS + 100);
    CHECK(fox_probe_lock_ch() == 0, "a minute on: no channel held");
    fox_probe_last(pm, &pago);
    CHECK(pm[0] && pago >= (long)FP_LOCK_MS, "its sender kept, its age: %ld", pago);

    // a new name: a new hunt, the last one's state gone; the same name again after STOP: the same hunt
    fp_from_text(&g_probe, "Kettle Lamp", 11);
    tick(20);
    CHECK(fox_track_now()->h == hp + 1 && fox_track_now()->n == 0, "a new name: a new hunt");
    fox_probe_last(pm, &pago);
    CHECK(!pm[0] && pago == -1 && fox_probe_lock_ch() == 0, "its own state");
    char id2[18];
    fox_hunt_id(id2);
    CHECK(id2[0] == 'P' && strcmp(id, id2), "its own key: %s, %s", id, id2);
    g_live.clear();
    CHECK(!fox_probe_heard(a, nm("Made Up Net"), 11, -60, 6, true), "the old name: nothing now");
    probeSecond(2, -58);
    CHECK(fox_track_now()->n == 1, "its first point");
    memset(&g_probe, 0, sizeof g_probe);          // STOP (fox target -)
    tick(20);
    CHECK(!fox_probe_on() && fox_track_now() == NULL, "STOP: no hunt");
    fox_hunt_id(id2);
    CHECK(!id2[0], "no key");
    fp_from_text(&g_probe, "Kettle Lamp", 11);
    tick(20);
    CHECK(fox_track_now() && fox_track_now()->h == hp + 1 && fox_track_now()->n == 1, "the same name again: the same hunt, kept");
    // Foxhunter stopped: no probe hunt, nothing counted
    g_running = false;
    tick(20);
    g_live.clear();
    CHECK(!fox_probe_on() && !fox_probe_heard(a, nm("Kettle Lamp"), 11, -60, 6, true) && g_live.lines.empty() && fox_track_now() == NULL,
          "the mode stopped: nothing");
    fox_hunt_id(id2);
    CHECK(!id2[0], "no key with the mode stopped");
    memset(&g_probe, 0, sizeof g_probe);
}

int main(int argc, char **argv)
{
    if (argc > 1) g_dump = fopen(argv[1], "w");
    g_ring = (ft_pt_t *)calloc(FT_RING_N, sizeof(ft_pt_t));
    testSecond();
    testLines();
    testRing();
    testHotSpot();
    testFit();
    testConsole();
    testProbeHunt();
    free(g_ring);
    if (g_dump) fclose(g_dump);
    printf("%d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
