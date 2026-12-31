// dash_drone_test - the DASH app's drones (lib/oui_mesh/src/rb_dash.cpp) fed the wire bodies the
// mesh carries (rid.cpp): one drone heard on several radios (its Bluetooth Remote ID, its Wi-Fi
// beacon, a network named RID-<serial>) is one drone, matched by the ID they all send, its other
// addresses linked to it; an address heard before its ID folds in once the ID comes, its path
// and position kept; a CAA registration or two serials never make two drones one; a report from
// a linked address lands on its drone. Built with the address sanitizer where the compiler has
// it: a path freed twice or kept by two slots after a fold fails the run.
#include <Arduino.h>
#include <esp_heap_caps.h>

#include <cstdio>
#include <cstring>

#include "rb_dash.h"
#include "rb_mesh.h"
#include "rb_out.h"
#include "rb_pace.h"
#include "rid.h"
#include "shell.h"

// ------------------------------------------------------------- the world it runs in
static uint32_t g_ms = 1000;
uint32_t millis() { return g_ms; }
void *heap_caps_malloc(size_t n, uint32_t) { return malloc(n); }
void *heap_caps_calloc(size_t c, size_t n, uint32_t) { return calloc(c, n); }
void *heap_caps_realloc(void *p, size_t n, uint32_t) { return realloc(p, n); }
void heap_caps_free(void *p) { free(p); }

HostSerial Serial;
int HostSerial::availableForWrite() { return 32768; }
size_t HostSerial::write(const uint8_t *, size_t n) { return n; }
HostSerial::operator bool() const { return true; }
RbOut rb_out;
size_t RbOut::write(const uint8_t *, size_t n) { return n; }
RbOut::operator bool() const { return true; }

// what rb_dash.cpp calls of the rest of the firmware, none of it about drones
void shell_beep(uint16_t, uint16_t) {}
size_t rb_json_esc(char *out, size_t cap, const char *s) { return (size_t)snprintf(out, cap, "%s", s); }
void rb_list_begin(const char *) {}
void rb_list_printf(const char *, ...) {}
void rb_list_end(void) {}
bool rbmesh_home(void) { return true; }
uint8_t rbmesh_channel(void) { return 1; }
String rbmesh_alias(void) { return String(""); }
void rbmesh_self_id(char out[7]) { strcpy(out, "0A0B0C"); }
int rbmesh_peers(RbMeshPeer *, int) { return 0; }
void sdlog_det(const char *, const char *, const char *, const char *, int, uint8_t, bool, bool) {}
void sdlog_pos(const char *, double, double, float, uint8_t) {}

static long checks = 0, fails = 0;
#define CHECK(c, ...)                                                       \
    do {                                                                    \
        ++checks;                                                           \
        if (!(c)) {                                                         \
            if (++fails <= 40) {                                            \
                printf("FAIL %s:%d: ", __FILE__, __LINE__);                 \
                printf(__VA_ARGS__);                                        \
                printf("\n");                                               \
            }                                                               \
        }                                                                   \
    } while (0)

// ------------------------------------------------------------- reports
enum { SRC_BEACON = 0, SRC_NAN = 1, SRC_BLE = 2 };
enum { H_BASIC = 1, H_LOC = 2, H_SYS = 4 };

struct Rep {
    const char *mac;
    uint8_t src = SRC_BLE, has = 0;
    const char *id = "";
    uint8_t idType = 1;
    double lat = 0, lon = 0;
    double plat = 0, plon = 0;
    int rssi = -60;
    const char *node = "\x0A\x0B\x0C";
};

static void put16(uint8_t *&p, int32_t v) { *p++ = v & 0xFF; *p++ = (v >> 8) & 0xFF; }
static void put32(uint8_t *&p, int32_t v) { put16(p, v & 0xFFFF); put16(p, (v >> 16) & 0xFFFF); }

// rid.cpp's wire body: id3 rssi1 src1 has1 mac6 lat4 lon4 altGeo2 altBaro2 height2 speed2 vspeed2
// dir2 status1 uaType1 idType1 opLoc1 plat4 plon4 palt2 id20 opId20 desc23 = 109
static void feed(const Rep &r)
{
    uint8_t b[RID_BODY_LEN] = {};
    uint8_t *p = b;
    memcpy(p, r.node, 3);
    p += 3;
    *p++ = (uint8_t)(int8_t)r.rssi;
    *p++ = r.src;
    *p++ = r.has;
    unsigned m[6];
    sscanf(r.mac, "%x:%x:%x:%x:%x:%x", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]);
    for (int i = 0; i < 6; i++) *p++ = (uint8_t)m[i];
    put32(p, (int32_t)lround(r.lat * 1e7));
    put32(p, (int32_t)lround(r.lon * 1e7));
    put16(p, 120);   // altGeo
    put16(p, 0);
    put16(p, 40);    // height
    put16(p, 500);   // 5 m/s
    put16(p, 0);
    put16(p, 900);   // 90 deg
    *p++ = 2;        // airborne
    *p++ = 2;        // multirotor
    *p++ = r.idType;
    *p++ = 0;
    put32(p, (int32_t)lround(r.plat * 1e7));
    put32(p, (int32_t)lround(r.plon * 1e7));
    put16(p, 0);
    strncpy((char *)p, r.id, 20);
    dash_drone(b, RID_BODY_LEN);
}

static const char *BLE = "60:60:1F:14:97:AE", *WIFI = "60:60:1F:14:97:AF", *SSIDAP = "60:60:1F:14:97:B0";
static const char *SERIAL = "1581F5BKD229H00D376F", *SERIAL2 = "1581F5BKD229H00D3770";

static int count() { DashDrone *d[DASH_DRONES]; return dash_drones(d); }

// Every drone's slot back to empty: the table is the whole state (S lives for good).
static void clearAll()
{
    // push every drone out by filling the table with fresh ones heard later, then let those age
    // out the same way: the eviction frees each path (the sanitizer would see a double free)
    g_ms += 600000;
    char mac[18];
    for (int i = 0; i < DASH_DRONES; i++) {
        snprintf(mac, sizeof(mac), "EE:EE:EE:00:00:%02X", i);
        Rep r;
        r.mac = mac;
        r.has = 0;
        feed(r);
        g_ms += 10;
    }
}

static void testTwoRadios()
{
    g_ms += 1000;
    Rep ble;
    ble.mac = BLE;
    ble.src = SRC_BLE;
    ble.has = H_BASIC | H_LOC | H_SYS;
    ble.id = SERIAL;
    ble.lat = 39.0;
    ble.lon = -84.5;
    ble.plat = 39.001;
    ble.plon = -84.501;
    feed(ble);
    int n0 = count();
    Rep wifi;
    wifi.mac = SSIDAP;
    wifi.src = SRC_BEACON;
    wifi.has = H_BASIC;
    wifi.id = SERIAL;   // a network named RID-<serial>: its serial, nothing else
    g_ms += 500;
    feed(wifi);
    CHECK(count() == n0, "the RID-<serial> network is the same drone: %d drones, was %d", count(), n0);
    const DashDrone *d = dash_drone_by(BLE);
    CHECK(d && !strcmp(d->mac, BLE), "kept under the address heard first");
    CHECK(d && d->links.n == 1 && !strcmp(d->links.mac[0], SSIDAP) && d->links.src[0] == SRC_BEACON,
          "the network's address linked, a Wi-Fi beacon");
    CHECK(d && d->own == SRC_BLE, "its own address is its Bluetooth Remote ID (%u)", d ? d->own : 99);
    CHECK(dash_drone_by(SSIDAP) == d, "found by the linked address");
    CHECK(d && d->lat == 39.0 && (d->has & H_LOC), "its position stays (the network has none)");
    // a later report from the linked address, without the ID, lands on the drone
    Rep wloc;
    wloc.mac = SSIDAP;
    wloc.src = SRC_BEACON;
    wloc.has = H_LOC;
    wloc.lat = 39.0005;
    wloc.lon = -84.5;
    g_ms += 1000;
    feed(wloc);
    d = dash_drone_by(BLE);
    CHECK(count() == n0, "still one drone");
    CHECK(d && fabs(d->lat - 39.0005) < 1e-9, "its fix from the linked address moved it (%f)", d ? d->lat : 0.0);
    CHECK(d && d->trk.n == 2, "and its path (%u points)", d ? d->trk.n : 0);
    CHECK(d && d->reports == 3, "three reports (%lu)", d ? (unsigned long)d->reports : 0UL);
}

static void testAddressBeforeId()
{
    clearAll();
    int base = count();
    // its Wi-Fi beacon heard first with a fix and no ID yet, then its Bluetooth Remote ID with
    // the serial, then the Wi-Fi beacon's ID: one drone, under the address heard first
    Rep w;
    w.mac = WIFI;
    w.src = SRC_BEACON;
    w.has = H_LOC;
    w.lat = 40.0;
    w.lon = -75.0;
    g_ms += 1000;
    feed(w);
    for (int i = 1; i <= 5; i++) {   // a path of six points
        w.lat = 40.0 + i * 0.0001;
        g_ms += 1000;
        feed(w);
    }
    Rep b;
    b.mac = BLE;
    b.src = SRC_BLE;
    b.has = H_BASIC | H_LOC;
    b.id = SERIAL;
    b.lat = 40.0006;
    b.lon = -75.0;
    g_ms += 1000;
    feed(b);
    int two = count();
    w.has = H_BASIC;
    w.id = SERIAL;
    g_ms += 1000;
    feed(w);
    CHECK(count() == two - 1, "the serial on the Wi-Fi beacon folds the two (%d, was %d)", count(), two);
    const DashDrone *d = dash_drone_by(WIFI);
    CHECK(d && !strcmp(d->mac, WIFI), "under the address heard first (%s)", d ? d->mac : "-");
    CHECK(d && d->links.n == 1 && !strcmp(d->links.mac[0], BLE) && d->links.src[0] == SRC_BLE, "the Bluetooth address linked");
    CHECK(dash_drone_by(BLE) == d, "found by either address");
    CHECK(d && !strcmp(d->id, SERIAL), "its serial");
    CHECK(d && d->trk.n == 6, "the longer path kept (%u points)", d ? d->trk.n : 0);
    CHECK(d && fabs(d->lat - 40.0006) < 1e-9, "the newest fix kept (%f)", d ? d->lat : 0.0);
    CHECK(d && d->reports == 8, "every report counted (%lu)", d ? (unsigned long)d->reports : 0UL);
    (void)base;
}

static void testNeverOne()
{
    clearAll();
    int base = count();
    Rep a;
    a.mac = BLE;
    a.has = H_BASIC;
    a.id = "FA3XXXXXXX";
    a.idType = 2;   // a CAA registration: the operator's, maybe two drones
    Rep b = a;
    b.mac = WIFI;
    g_ms += 1000;
    feed(a);
    feed(b);
    CHECK(dash_drone_by(BLE) != dash_drone_by(WIFI), "one CAA registration, two drones");
    Rep c;
    c.mac = "AA:AA:AA:AA:AA:01";
    c.has = H_BASIC;
    c.id = SERIAL;
    Rep e = c;
    e.mac = "AA:AA:AA:AA:AA:02";
    e.id = SERIAL2;
    feed(c);
    feed(e);
    CHECK(dash_drone_by(c.mac) != dash_drone_by(e.mac), "two serials, two drones");
    Rep f = c;
    f.mac = "AA:AA:AA:AA:AA:03";
    f.id = "0000000000";
    f.idType = 1;
    Rep g = f;
    g.mac = "AA:AA:AA:AA:AA:04";
    feed(f);
    feed(g);
    CHECK(dash_drone_by(f.mac) != dash_drone_by(g.mac), "a made-up number every unit sends is no serial");
    (void)base;
}

// Folds that move the last slot into the freed one, then the table filled and emptied again:
// any path kept by two slots, or lost, shows up under the sanitizer.
static void testChurn()
{
    clearAll();
    char m1[18], m2[18], id[21];
    for (int round = 0; round < 40; round++) {
        snprintf(id, sizeof(id), "ABCDF%015d", round);
        snprintf(m1, sizeof(m1), "B0:00:00:00:%02X:01", round & 0xFF);
        snprintf(m2, sizeof(m2), "B0:00:00:00:%02X:02", round & 0xFF);
        Rep x;
        x.mac = m1;
        x.has = H_LOC;
        x.lat = 41.0 + round * 0.001;
        x.lon = -80.0;
        for (int k = 0; k < 4; k++) {
            x.lat += 0.0001;
            g_ms += 700;
            feed(x);
        }
        Rep y;
        y.mac = m2;
        y.src = SRC_BEACON;
        y.has = H_BASIC | H_LOC;
        y.id = id;
        y.lat = x.lat + 0.0001;
        y.lon = -80.0;
        g_ms += 700;
        feed(y);
        x.has = H_BASIC;
        x.id = id;
        g_ms += 700;
        feed(x);
        const DashDrone *d = dash_drone_by(m1);
        CHECK(d && d == dash_drone_by(m2) && d->links.n == 1, "round %d: one drone on both addresses", round);
        CHECK(count() <= DASH_DRONES, "never more than the table");
    }
    clearAll();
    CHECK(count() == DASH_DRONES, "the table full of fresh drones after (%d)", count());
}

// A drone that is none (a DroneScout bridge's own Remote ID, rid.cpp): forgotten, its entry and
// its path go, the others stay as they were (the last moving into its slot).
static void testForget()
{
    clearAll();
    g_ms += 600000;
    Rep a, b, c;
    a.mac = "5C:01:02:03:04:05", b.mac = "5C:01:02:03:04:06", c.mac = "5C:01:02:03:04:07";
    a.has = b.has = c.has = H_BASIC | H_LOC;
    a.id = "1581F5BKD229H00D3771", b.id = "1581F5BKD229H00D3772", c.id = "1581F5BKD229H00D3773";
    a.lat = b.lat = c.lat = 35.6, a.lon = b.lon = c.lon = -82.5;
    for (int i = 0; i < 4; i++) {
        a.lat += 0.0001, b.lat += 0.0001, c.lat += 0.0001;
        g_ms += 1000;
        feed(a), feed(b), feed(c);
    }
    int n = count();
    dash_drone_forget("5c:01:02:03:04:05");   // its case aside
    CHECK(count() == n - 1 && !dash_drone_by("5C:01:02:03:04:05"), "forgotten (%d of %d left)", count(), n);
    const DashDrone *dc = dash_drone_by("5C:01:02:03:04:07");
    CHECK(dc && dc->trk.n == 4 && !strcmp(dc->id, "1581F5BKD229H00D3773"), "the last one moved into its slot, its path whole");
    CHECK(dash_drone_by("5C:01:02:03:04:06"), "the other kept");
    dash_drone_forget("5C:01:02:03:04:07");   // the last entry itself
    dash_drone_forget("AA:AA:AA:AA:AA:AA");   // one never heard
    CHECK(count() == n - 2, "the last one forgotten, none never heard (%d)", count());
    g_ms += 1000;
    feed(c);                                  // heard again: a drone of its own once more
    CHECK(count() == n - 1 && dash_drone_by("5C:01:02:03:04:07"), "heard again after (%d)", count());
}

int main()
{
    dash_begin();
    testTwoRadios();
    testAddressBeforeId();
    testNeverOne();
    testChurn();
    testForget();
    printf("%ld checks, %ld failed\n", checks, fails);
    return fails ? 1 : 0;
}
