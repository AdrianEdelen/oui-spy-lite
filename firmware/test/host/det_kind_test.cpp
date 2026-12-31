// det_kind_test.cpp - what a detection is (lib/oui_mesh/src/det_kind.c), as the screens that
// list one kind read it: AXEOFF's list is Axon devices only, by Axon's registered identifiers
// whoever caught them (AXEOFF, the Detector's axon preset, the mesh), and never a FOXHUNTER
// target or a Flock-You hit; a maker's own 128-bit UUID that holds FE6C is not Axon's. Another
// maker's body cam or police gear (I-PRO, Motorola Solutions) by the Detector's ipro and police
// presets' signatures, never the police preset's Vuzix glasses, never Axon's. Trackers
// and Meshtastic nodes by the signature that caught them, as the mesh carries it (cut to 17
// characters), never by a description: never a Galaxy phone, an iPhone or Mac, an Eddystone
// beacon, or an identifier no source ties to a tracker's advert.
//
//   test/host/run_tests.sh
#include "det_kind.h"

#include <stdio.h>

#include <initializer_list>

static int checks, fails;
#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        ++checks;                                                          \
        if (!(cond)) {                                                     \
            ++fails;                                                       \
            printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond);         \
            printf(__VA_ARGS__);                                           \
            printf("\n");                                                  \
        }                                                                  \
    } while (0)

/* rb_hooks.h RB_FT_* */
enum { OUI = 0, MAC = 1, CID = 2, SVC = 3, NAME = 4, PROBE = 6, BEACON = 7, UUID128 = 8, MFR = 9, PFX = 10 };

static void is(uint8_t want, const char *mac, const char *match, uint8_t type, const char *desc)
{
    uint8_t k = det_kind(mac, match, type, desc);
    CHECK(k == want, "det_kind(%s, %s, %u, %s) = %u, want %u", mac ? mac : "NULL", match ? match : "NULL",
          type, desc ? desc : "NULL", k, want);
}

int main()
{
    /* AXEOFF's own hits, every signature it reports */
    is(DK_AXON, "00:25:DF:12:34:56", "0025DF", PROBE, "AXON (AXEOFF)");
    is(DK_AXON, "00:25:DF:12:34:56", "0025DF", BEACON, "AXON (AXEOFF)");
    is(DK_AXON, "6A:11:22:33:44:55", "034D", CID, "AXON (AXEOFF)");
    is(DK_AXON, "6A:11:22:33:44:55", "FC81", SVC, "AXON (AXEOFF)");
    is(DK_AXON, "6A:11:22:33:44:55", "FE6B", SVC, "AXON (AXEOFF)");
    is(DK_AXON, "6A:11:22:33:44:55", "FE6C", SVC, "AXON (AXEOFF)");
    is(DK_AXON, "00:25:DF:01:02:03", "??", OUI, "AXON (AXEOFF)");        /* its BLE MAC-prefix hit */

    /* the same devices as the Detector's axon preset and the mesh report them */
    is(DK_AXON, "00:25:df:aa:bb:cc", "0025DF", OUI, "Axon Enterprise OUI (IEEE)");
    is(DK_AXON, "0025DFAABBCC", "0025DF", OUI, "Axon Enterprise OUI (IEEE)");
    is(DK_AXON, "7B:00:00:00:00:01", "0x034d", CID, "TASER International CID (Axon body cams)");
    is(DK_AXON, "7B:00:00:00:00:01", "0xFE6C", SVC, "TASER International service UUID");
    is(DK_AXON, "7B:00:00:00:00:01", "fc81", SVC, "Axon Enterprise service UUID");
    is(DK_AXON, "7B:00:00:00:00:01", "0000FE6C-0000-1000-8000-00805F9B34FB", UUID128, "x");
    is(DK_AXON, "7B:00:00:00:00:01", "0000fe6b00001000800000805f9b34fb", UUID128, "x");
    is(DK_AXON, "00:25:DF:12:34:56", "0025DF", PROBE, "AXON (AXEOFF)");   /* relayed: the tag is off */

    /* never Axon */
    is(DK_FOX, "A4:C1:38:11:22:33", "A4:C1:38:11:22:33", MAC, "FOXHUNT TARGET");
    is(DK_FLOCK, "B4:E3:F9:01:02:03", "B4E3F9", PROBE, "FLOCK wifi-probe-oui");
    is(DK_FLOCK, "C1:02:03:04:05:06", "09C8", CID, "FLOCK ble-mfg");
    is(DK_FLOCK, "C1:02:03:04:05:06", "FLOCK", SVC, "FLOCK ble-gatt");
    is(0, "C1:02:03:04:05:06", "004C", CID, "Apple");
    is(0, "C1:02:03:04:05:06", "034E", CID, "x");
    is(0, "C1:02:03:04:05:06", "34D00", CID, "x");                       /* five digits: not a CID */
    is(0, "C1:02:03:04:05:06", "FE6C", CID, "x");                        /* an Axon UUID, as a CID */
    is(0, "C1:02:03:04:05:06", "034D", SVC, "x");                        /* Axon's CID, as a UUID */
    is(0, "C1:02:03:04:05:06", "FE6D", SVC, "x");
    is(0, "C1:02:03:04:05:06", "FD5F", SVC, "META");
    is(0, "C1:02:03:04:05:06", "034D", NAME, "x");                       /* a name that reads 034D */
    /* a maker's own 128-bit UUID with FE6C where the base form keeps it: not Axon's */
    is(0, "C1:02:03:04:05:06", "6e40fe6c-b5a3-f393-e0a9-e50e24dcca9e", UUID128, "x");
    is(0, "C1:02:03:04:05:06", "0000FE6C-0000-1000-8000-00805F9B34FC", UUID128, "x");
    is(0, "C1:02:03:04:05:06", "0001FE6C-0000-1000-8000-00805F9B34FB", UUID128, "x");
    is(0, "C1:02:03:04:05:06", "0000FD5F-0000-1000-8000-00805F9B34FB", UUID128, "x");
    is(0, "00:25:DE:12:34:56", "0025DE", OUI, "x");
    is(0, "02:25:DF:12:34:56", "", PROBE, "x");                          /* locally administered */
    is(0, "00:25", "", OUI, "x");
    is(0, "", "", OUI, "");
    is(0, NULL, NULL, CID, NULL);
    is(0, "C1:02:03:04:05:06", "", OUI, "FLOCKY");

    /* trackers: the Detector's trackers preset, as it and the mesh report each */
    const char *r = "C1:02:03:04:05:06";
    for (const char *m : { "FD5A", "fd59", "0xFEED", "FEEC", "FE33", "FA25", "FCB2" }) is(DK_TRACKER, r, m, SVC, "Tracker: x");
    is(DK_TRACKER, r, "FEAA:40", SVC, "Tracker: Google Find Hub tag");
    is(DK_TRACKER, r, "feaa:41", SVC, "x");
    is(DK_TRACKER, r, "0000FD5A-0000-1000-8000-00805F9B34FB", UUID128, "x");
    is(DK_TRACKER, r, "004C:121910/FFFF30", MFR, "Tracker: AirTag, separated");
    is(DK_TRACKER, r, "004C:121910/FFFF3", MFR, "x");                    /* as the mesh carries it */
    is(DK_TRACKER, r, "004c:121920/ffff30", MFR, "x");
    is(DK_TRACKER, r, "004C:121930", MFR, "x");
    is(DK_TRACKER, r, "004C:121908/FFFF18", MFR, "Find My tag away from its owner");   /* older nodes' rule */
    is(0, r, "004C:121900/FFFF30", MFR, "Apple device away from its owner");          /* an iPhone, iPad or Mac */
    is(0, r, "004C:1219", MFR, "x");                                     /* no status: any Find My device */
    is(0, r, "004C:12", MFR, "x");
    is(0, r, "004D:121910/FFFF30", MFR, "x");
    is(0, r, "004C:121910/FFFF30", CID, "x");
    is(0, r, "FEAA", SVC, "Eddystone");                                  /* any Eddystone beacon */
    is(0, r, "FEAA:42", SVC, "x");
    is(0, r, "FEAA:400", SVC, "x");
    is(0, r, "FD69", SVC, "Samsung phone");                              /* a Galaxy device in lost mode */
    is(0, r, "FE2C", SVC, "x");                                          /* Fast Pair */
    for (const char *m : { "FD84", "FE65" }) is(0, r, m, SVC, "Tracker: Tile tracker");   /* registered, no use documented */
    for (const char *m : { "067C", "08C3" }) is(0, r, m, CID, "Tracker: Tile (mfr data)");
    is(0, r, "FD5A", CID, "x");
    is(0, r, "x", NAME, "Tracker: AirTag");                              /* never by its description */

    /* Meshtastic: its service UUID, whole or as far as the mesh carries it */
    is(DK_MESHT, r, "6BA1B21815A8461F9FA85DCAE273EAFD", UUID128, "Meshtastic: node");
    is(DK_MESHT, r, "6ba1b218-15a8-461f-9fa8-5dcae273eafd", UUID128, "x");
    is(DK_MESHT, r, "6BA1B21815A8461F9", UUID128, "x");
    is(DK_MESHT, r, "6ba1b218-15a8-461", UUID128, "x");                  /* 15 hex digits */
    is(0, r, "6ba1b218-15a8-46", UUID128, "x");                          /* 14: too little to say */
    is(0, r, "6BA1B21815A8461F9FA85DCAE273EAFE", UUID128, "x");
    is(0, r, "6BA1B21815A8461F9FA85DCAE273EAFD00", UUID128, "x");
    is(0, r, "4FAFC2011FB5459E8FCCC5C9C331914B", UUID128, "x");          /* the OTA loader's (Arduino's example) */
    is(0, r, "Meshtastic_ab12", NAME, "x");
    is(0, r, "Meshtastic", PFX, "x");
    is(0, r, "6BA1B21815A8461F9FA85DCAE273EAFD", SVC, "x");

    /* another maker's body cam or police gear: the ipro and police presets, as the Detector and the mesh report them */
    is(DK_BODYCAM, "D4:2D:C5:12:34:56", "d4:2d:c5", OUI, "I-PRO body cam: I-PRO body cam");
    is(DK_BODYCAM, "d42dc5aabbcc", "D42DC5", OUI, "x");
    for (const char *mac : { "00:04:7D:01:02:03", "00:18:85:01:02:03", "00:1F:92:01:02:03", "4C:CC:34:01:02:03",
                             "10:74:6F:01:02:03", "9C:86:2B:01:02:03", "b8:e2:8c:01:02:03" })
        is(DK_BODYCAM, mac, "x", OUI, "Police gear: Motorola Solutions OUI");
    is(DK_BODYCAM, "B8:E2:8C:01:02:03", "B8E28C", PROBE, "x");            /* its Wi-Fi probe */
    for (const char *mac : { "00:1D:96:01:02:03", "00:23:BD:01:02:03", "00:09:BC:01:02:03", "00:16:ED:01:02:03",
                             "00:BF:15:01:02:03", "0C:BF:15:01:02:03", "d4:11:d6:01:02:03" })
        is(DK_BODYCAM, mac, "x", OUI, "Police gear: x");                 /* the Wi-Fi makers' */
    is(0, "B0:30:C8:01:02:03", "b0:30:c8", OUI, "Drone: Teal Drones");   /* a drone, not police gear */
    is(DK_BODYCAM, r, "04EC", CID, "Police gear: Motorola Solutions CID (radios, body cams)");
    is(DK_BODYCAM, r, "0x04ec", CID, "x");
    is(DK_BODYCAM, r, "FD8E", SVC, "Police gear: Motorola Solutions svc UUID");
    is(DK_BODYCAM, r, "fe04", SVC, "x");
    is(DK_BODYCAM, r, "0000FE04-0000-1000-8000-00805F9B34FB", UUID128, "x");
    /* never another maker's body cam */
    is(0, r, "060C", CID, "Police gear: Vuzix CID (smart glasses, HUDs)");
    is(0, r, "04EC", SVC, "x");                                          /* Motorola's CID, as a UUID */
    is(0, r, "FE04", CID, "x");                                          /* its UUID, as a CID */
    is(0, r, "FD8F", SVC, "x");
    is(0, r, "0001FE04-0000-1000-8000-00805F9B34FB", UUID128, "x");
    is(0, "D4:2D:C6:12:34:56", "", OUI, "x");
    is(0, "B8:E2:8D:01:02:03", "", OUI, "x");
    is(DK_AXON, r, "FE6B", SVC, "Police gear: Axon / TASER svc UUID");   /* Axon's through the police preset: Axon's */

    /* an Axon device FOXHUNTER is hunting is both: the lists drop fox reports */
    is(DK_AXON | DK_FOX, "00:25:DF:12:34:56", "00:25:DF:12:34:56", MAC, "FOXHUNT TARGET");

    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
