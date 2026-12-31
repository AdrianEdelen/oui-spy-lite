#pragma once
/**
 * det_kind.h - what a detection is, for the screens that list one kind (blue_live.cpp) and the
 * light and buzz a new one plays (feedback_core.c fb_det_kind): read from what every reporter
 * gives rb_detection (the address, the match, the type, the desc), so this node's hits and the
 * mesh's come out the same.
 *
 *   DK_AXON   an Axon device, by Axon's own registered identifiers, whoever caught it:
 *               its address in the IEEE block 00:25:DF   Axon Enterprise, Inc.
 *               Bluetooth SIG company ID 0x034D          TASER International, Inc.
 *               SIG member service UUID 0xFC81           Axon Enterprise, Inc.
 *               SIG member service UUIDs 0xFE6B, 0xFE6C  TASER International, Inc.
 *             (a service UUID also in its 128-bit form on the Bluetooth base UUID)
 *   DK_BODYCAM  another maker's body cam or police gear, by the signatures the Detector's ipro
 *             and police presets match (det_presets.h):
 *               its address in the IEEE block D4:2D:C5             I-PRO body cams
 *               Bluetooth SIG company ID 0x04EC                    Motorola Solutions
 *               service UUIDs 0xFD8E, 0xFE04                       Motorola Solutions
 *               its address in the IEEE blocks 00:04:7D, 00:18:85,  Motorola Solutions
 *                 00:1F:92, 4C:CC:34, 10:74:6F, 9C:86:2B, B8:E2:8C
 *               its address in the IEEE block 00:1D:96              WatchGuard Video
 *                 00:23:BD                                          Digital Ally
 *                 00:09:BC, 00:16:ED                                Utility (BodyWorn)
 *                 00:BF:15, 0C:BF:15                                Genetec (AutoVu plate readers)
 *                 D4:11:D6                                          ShotSpotter
 *             (Motorola's body cams and radios share these: nothing in the advert tells them
 *             apart; a service UUID also in its 128-bit form; the police preset's Vuzix glasses
 *             are not a body cam)
 *   DK_FLOCK  a Flock-You hit: its desc is "FLOCK <method>"
 *   DK_FOX    FOXHUNTER's report of its target ("FOXHUNT TARGET"): a hunt, not a detection
 *   DK_TRACKER  an item tracker, by the signature that caught it (the Detector's trackers preset;
 *             the research behind each is in det_presets.h):
 *               company data 004C:1219<status>, status not 00   Apple Find My, away from its owner
 *                 (AirTag, Find My accessory, AirPods; 00 is an iPhone, iPad or Mac)
 *               service UUID FD5A, FD59                          Samsung SmartTag (set up, not yet)
 *               service UUID FEED, FEEC                          Tile (activated, not yet)
 *               service UUID FE33                                Chipolo on its own network
 *               service UUID FA25                                Pebblebee on its own network
 *               service UUID FCB2                                any make, the DULT standard
 *               "FEAA:40", "FEAA:41"                             Google Find Hub tag (the Detector's
 *                                                                own frame check, det_sig.h)
 *             (a 16-bit UUID also in its 128-bit form on the Bluetooth base UUID; a plain FEAA is
 *             any Eddystone beacon and never a tracker)
 *   DK_MESHT  a Meshtastic node: the 128-bit service UUID 6ba1b218-15a8-461f-9fa8-5dcae273eafd,
 *             as long as the mesh carries it (its first 15 hex digits at least)
 *
 * Pure C, host-tested (test/host/det_kind_test.cpp).
 */
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DK_AXON  0x01
#define DK_FLOCK 0x02
#define DK_FOX   0x04
#define DK_TRACKER 0x08
#define DK_MESHT 0x10
#define DK_BODYCAM 0x20

/* The filter types it reads (rb_hooks.h RB_FT_*, the mesh's wire values; rb_dash.cpp checks
 * they agree). */
#define DK_FT_CID     2
#define DK_FT_SVC     3
#define DK_FT_UUID128 8
#define DK_FT_MFR     9

/* mac "00:25:DF:..." (any case, colons or none), match as the reporter wrote it ("034D",
 * "0xFE6C", a 128-bit UUID, company data "004C:121910/FFFF30", cut short as the mesh carries it),
 * type an RB_FT_*, desc with any "[mesh ...]" tag taken off. */
uint8_t det_kind(const char *mac, const char *match, uint8_t type, const char *desc);

#ifdef __cplusplus
}
#endif
