// dash_link_test - one drone heard on several radios (lib/oui_mesh/src/dash_link.h,
// lib/recon_shell/src/rid_serial.h): which IDs make two drones one, the other addresses a drone
// keeps, and the RID-<serial> network names the C5 scanner reads as a drone.
#include "dash_link.h"
#include "rid_serial.h"

#include <cstdio>
#include <cstring>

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

static const char *SERIAL = "1581F5BKD229H00D376F";   // DJI's maker code, 'F' = 15 characters after it

static void testSerial()
{
    CHECK(rid_cta_serial(SERIAL), "a DJI serial");
    CHECK(!rid_cta_serial("1581F5FKD229400Z"), "length 'F' wants 15 characters, '5FKD229400Z' is 11");
    CHECK(rid_cta_serial("ABCD3XYZ"), "length 3, 3 characters");
    CHECK(!rid_cta_serial("ABCD4XYZ"), "length 4, 3 characters");
    CHECK(!rid_cta_serial("ABCD0"), "too short, and '0' is no length");
    CHECK(!rid_cta_serial("ABCD0XYZ"), "'0' is no length");
    CHECK(!rid_cta_serial("ABCDGXYZ"), "'G' is no length");
    CHECK(!rid_cta_serial("abcd3xyz"), "capitals only, as sent");
    CHECK(!rid_cta_serial("ABCD3X-Z"), "digits and capitals only");
    CHECK(!rid_cta_serial("0000000000"), "a made-up number some modules send");
    CHECK(!rid_cta_serial(""), "empty");
    CHECK(!rid_cta_serial(nullptr), "none");
    CHECK(rid_cta_serial("ABCDF123456789012345"), "the longest: 20 characters");
    CHECK(!rid_cta_serial("ABCDF1234567890123456"), "21 characters is no Remote ID serial");
    CHECK(rid_serial_len_char('9') == 9 && rid_serial_len_char('A') == 10 && rid_serial_len_char('F') == 15, "length characters");
}

static bool ssid(const char *name, char *out)
{
    return rid_ssid_serial((const uint8_t *)name, (int)strlen(name), out);
}

static void testSsid()
{
    char id[RID_SERIAL_MAX + 1];
    CHECK(ssid("RID-1581F5BKD229H00D376F", id) && !strcmp(id, SERIAL), "RID-<serial>: %s", id);
    CHECK(!ssid("RID_1581F5BKD229H00D376F", id), "RID_ is not DJI's form: ArduRemoteID's setup network uses it");
    CHECK(!ssid("RID_a1b27c3d4e5f", id), "ArduRemoteID's setup network (RID_ and a MAC) whose 5th digit reads as a length");
    CHECK(ssid("rid-1581f5bkd229h00d376f", id) && !strcmp(id, SERIAL), "any case, read in capitals: %s", id);
    CHECK(!ssid("RID-1581F5BKD229H00D376", id), "one character short of what its length says");
    CHECK(!ssid("RID 1581F5BKD229H00D376F", id), "a space is not the separator");
    CHECK(!ssid("RIDE-1581F5BKD229H00D376F", id), "another word");
    CHECK(!ssid("RID-", id), "nothing after it");
    CHECK(!ssid("RID-HOME", id), "a network a person named");
    CHECK(!ssid("MyRID-1581F5BKD229H00D376F", id), "RID- not at the start");
    CHECK(!ssid("RID-1581F5BKD229H00D376F!", id), "a character no serial has");
    CHECK(!ssid("RID-ABCDF1234567890123456", id), "longer than a serial can be");
    // a name with a NUL inside (a beacon's SSID is bytes, not a C string)
    const uint8_t nul[] = { 'R', 'I', 'D', '-', 'A', 'B', 'C', 'D', '3', 'X', 0, 'Z' };
    CHECK(!rid_ssid_serial(nul, sizeof(nul), id), "a NUL inside");
    CHECK(!rid_ssid_serial(nullptr, 10, id), "none");
}

static void testSame()
{
    CHECK(rid_same_aircraft(SERIAL, RID_IDT_SERIAL, SERIAL, RID_IDT_SERIAL), "one serial on two radios");
    CHECK(rid_same_aircraft(SERIAL, RID_IDT_SERIAL, SERIAL, RID_IDT_NONE), "a node that did not say the type, a serial's form");
    CHECK(rid_same_aircraft("1581f5bkd229h00d376f", RID_IDT_SERIAL, SERIAL, RID_IDT_SERIAL) == false,
          "a serial in small letters is no CTA-2063-A serial");
    CHECK(rid_same_aircraft("1581F5BKD229H00D376F   ", RID_IDT_SERIAL, SERIAL, RID_IDT_SERIAL), "a field padded with spaces");
    CHECK(!rid_same_aircraft(SERIAL, RID_IDT_SERIAL, "1581F5BKD229H00D3770", RID_IDT_SERIAL), "two serials, two drones");
    CHECK(!rid_same_aircraft("FA3XXXXXXX", RID_IDT_CAA, "FA3XXXXXXX", RID_IDT_CAA),
          "one CAA registration: one operator, maybe two drones");
    CHECK(!rid_same_aircraft(SERIAL, RID_IDT_CAA, SERIAL, RID_IDT_SERIAL), "a CAA registration never matches");
    CHECK(!rid_same_aircraft("0000000000", RID_IDT_SERIAL, "0000000000", RID_IDT_SERIAL),
          "a made-up 'serial' every unit of a module sends");
    CHECK(!rid_same_aircraft("HOME", RID_IDT_NONE, "HOME", RID_IDT_NONE), "no type and no serial's form");
    CHECK(rid_same_aircraft("3f2504e0-4f89-41d3", RID_IDT_UTM, "3f2504e0-4f89-41d3", RID_IDT_UTM), "a UTM-assigned UUID");
    CHECK(rid_same_aircraft("S3SS10N", RID_IDT_SESSION, "S3SS10N", RID_IDT_SESSION), "a specific session ID");
    CHECK(!rid_same_aircraft("", RID_IDT_SESSION, "", RID_IDT_SESSION), "no ID");
    CHECK(!rid_same_aircraft("X", 9, "X", 9), "a type Remote ID does not define");
}

static void testLinks()
{
    DashLinks l = {};
    const char *own = "60:60:1F:14:97:AE";
    CHECK(!dash_link_add(&l, own, own, 2) && l.n == 0, "its own address is no link");
    CHECK(!dash_link_add(&l, own, "60:60:1f:14:97:ae", 2) && l.n == 0, "nor in small letters");
    CHECK(dash_link_add(&l, own, "60:60:1f:14:97:af", 0) && l.n == 1 && !strcmp(l.mac[0], "60:60:1F:14:97:AF") && l.src[0] == 0,
          "its Wi-Fi beacon, kept in capitals: %s", l.mac[0]);
    CHECK(!dash_link_add(&l, own, "60:60:1F:14:97:AF", 0) && l.n == 1, "the same again: no change");
    CHECK(dash_link_add(&l, own, "60:60:1F:14:97:AF", 1) && l.n == 1 && l.src[0] == 1, "heard on another radio: brought up to date");
    CHECK(dash_link_idx(&l, "60:60:1f:14:97:af") == 0 && dash_link_idx(&l, own) == -1, "found by address, any case");
    dash_link_add(&l, own, "AA:00:00:00:00:01", 2);
    dash_link_add(&l, own, "AA:00:00:00:00:02", 2);
    dash_link_add(&l, own, "AA:00:00:00:00:03", 2);
    CHECK(l.n == DASH_LINKS, "full at %d", DASH_LINKS);
    CHECK(dash_link_add(&l, own, "AA:00:00:00:00:04", 0) && l.n == DASH_LINKS && !strcmp(l.mac[DASH_LINKS - 1], "AA:00:00:00:00:04") &&
              !strcmp(l.mac[0], "60:60:1F:14:97:AF"),
          "full: the newest takes the last place, the first stay");
    CHECK(!dash_link_add(&l, own, "", 0) && !dash_link_add(&l, own, nullptr, 0), "no address");
}

int main()
{
    testSerial();
    testSsid();
    testSame();
    testLinks();
    printf("%ld checks, %ld failed\n", checks, fails);
    return fails ? 1 : 0;
}
