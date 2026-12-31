/*
 * bridge_core.h - the mesh bridge's Meshtastic side (meshbridge/, an OUI SPY with a Meshtastic radio
 * on its Grove port), as plain C for the host tests (test/host/bridge_core_test.cpp).
 *
 * Two ESP-NOW meshes, one LoRa link between them: a bridge on each side hears everything its own
 * mesh floods (detections, drones, sensor readings) and sends it over Meshtastic as short coded text
 * messages; the bridge on the other side puts what it hears back into its own mesh and on its phone's
 * link, under the node on the far side that made it. A Recon with a Unit C6L on its Grove port reads
 * the same messages (sensors.cpp): the far side's news shows on it without a bridge of its own.
 *
 * One coded line per text message (a Meshtastic text is at most 200 bytes):
 *
 *   OSM2 E<base64>   detections, as many as fit: mac[6] node[3] rssi(i8) flags type dlen desc[dlen]
 *                    flags: bit0 Wi-Fi, bit1 new (not a signal update); desc up to BC_DESC_MAX
 *   OSM2 B<base64>   detections as the home dashboard and a Tab5 send them (mtastic.py): mac[6]
 *                    node[3] rssi flags age, 12 bytes each; read, never sent
 *   OSM2 R<base64>   drones: node[3] mac[6] rssi lat lon (i32 1e-7 deg) alt height (i16 m) speed
 *                    (u16 cm/s) dir (u16 0.1 deg) plat plon (i32 1e-7) idlen id[idlen]
 *   OSM2 S <node> <seq> <ev> <text>   a mesh sensor's readings, its text as the mesh carries it
 *
 * Little endian throughout. A line the parser does not know is no bridge line (bc_parse: 0): the
 * caller shows it as a plain Meshtastic text.
 *
 * Loops and storms. Every bridge on a Meshtastic channel hears every coded line on it (the LoRa mesh
 * floods it), so each one notes what came over LoRa (bc_heard): a detection, a drone or a sensor's
 * readings heard over LoRa in the last BC_HEARD_MS never goes back out over LoRa, from this bridge or
 * from another on the same ESP-NOW mesh that heard it put there. A detection put into the ESP-NOW
 * mesh from LoRa also says so in its desc ("LORA <node> ..."), which no bridge sends over LoRa, ever.
 * On the ESP-NOW side what a bridge puts in is an ordinary frame: the mesh's own duplicate cache,
 * TTL and managed flood carry it, as any node's.
 *
 * Airtime. LoRa is slow and shared by every radio in range: one message every gap (BC_GAP_MS by
 * default) at most, whatever is waiting packed into it, the most urgent first: drones (their newest
 * fix replaces the one waiting), then new detections, then sensor readings, then signal updates.
 * The same device from the same node is not sent again within BC_DET_AGAIN_MS unless it is new
 * again; a drone not more often than every gap; a sensor's readings not more often than
 * BC_SENSE_AGAIN_MS unless they say something changed (ev).
 */
#ifndef BRIDGE_CORE_H
#define BRIDGE_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BC_TEXT_MAX      200      /* a Meshtastic text message's bytes */
#define BC_RAW_MAX       144      /* bytes in one base64 line: 192 characters + "OSM2 X" = 198 */
#define BC_DESC_MAX      20
#define BC_ID_MAX        20
#define BC_SENSE_MAX     160      /* the readings' text in an S line (the rest is its head) */
#define BC_GAP_MS        15000u   /* between two messages of ours */
#define BC_GAP_MIN_MS    5000u
#define BC_HEARD_MS      120000u  /* what came over LoRa stays LoRa's this long */
#define BC_DET_AGAIN_MS  60000u
#define BC_SENSE_AGAIN_MS 60000u
#define BC_DETS          24       /* waiting detections; past this the oldest update, then the oldest, go */
#define BC_DRONES        8
#define BC_SENSES        6
#define BC_HEARD         64
#define BC_SENT          48       /* detections recently sent, for BC_DET_AGAIN_MS */

#define BC_F_WIFI 0x01
#define BC_F_NEW  0x02

typedef struct {
    uint8_t mac[6], node[3];
    int8_t rssi;
    uint8_t flags, type;
    char desc[BC_DESC_MAX + 1];
} bc_det_t;

typedef struct {
    uint8_t node[3], mac[6];
    int8_t rssi;
    int32_t lat, lon, plat, plon;   /* 1e-7 degrees */
    int16_t alt, height;            /* m */
    uint16_t speed, dir;            /* cm/s, 0.1 degree */
    char id[BC_ID_MAX + 1];
} bc_drone_t;

typedef struct {
    uint8_t node[3];
    uint16_t seq;
    uint8_t ev;
    char text[BC_SENSE_MAX + 1];
} bc_sense_t;

/* ------------------------------------------------------------------ lines */
/* base64 (standard alphabet, padded). Out needs 4 * ceil(n / 3) + 1. Its length. */
size_t bc_b64(char *out, const uint8_t *in, size_t n);
/* Decoded bytes, or -1 on anything but base64 (padding at the end only). */
int bc_unb64(uint8_t *out, size_t cap, const char *in, size_t n);

/* An E line of dets[0..n), as many as fit, into out (cap >= BC_TEXT_MAX + 1): how many went in
 * (0: none, nothing written). */
int bc_line_dets(char *out, size_t cap, const bc_det_t *dets, int n);
/* An R line of drones[0..n), as many as fit. */
int bc_line_drones(char *out, size_t cap, const bc_drone_t *dr, int n);
/* An S line: its length, or 0 when the text does not fit or is not one line of printable ASCII. */
int bc_line_sense(char *out, size_t cap, const bc_sense_t *s);

/* What a line said, one call each, in order. */
typedef struct {
    void (*det)(void *ctx, const bc_det_t *d);
    void (*drone)(void *ctx, const bc_drone_t *d);
    void (*sense)(void *ctx, const bc_sense_t *s);
    void *ctx;
} bc_sink_t;

/* A Meshtastic text (the C6L's "ShortName: text" taken apart already, or the text alone): the number
 * of records it held (an S line counts 1), 0 when it is no bridge line, -1 when it is one and broken
 * (nothing of it given to the sink: a line cut short never gives half a record). */
int bc_parse(const char *text, size_t n, const bc_sink_t *sink);

/* ------------------------------------------------------------------ the out side */
typedef struct {
    uint8_t key[9];   /* node[3] + mac[6] (mac zero for a sensor) */
    uint8_t kind;     /* 1 det, 2 drone, 3 sense */
    uint32_t at;
} bc_key_t;

typedef struct {
    bc_det_t det[BC_DETS];
    uint32_t detAt[BC_DETS];
    int ndet;
    bc_drone_t drone[BC_DRONES];
    int ndrone;
    bc_sense_t sense[BC_SENSES];
    int nsense;
    bc_key_t heard[BC_HEARD];   /* came over LoRa: never back out */
    bc_key_t sent[BC_SENT];     /* went out: not again so soon */
    bc_key_t senseSent[BC_SENSES];
    uint32_t gap, lastTx;
    bool txEver;
    /* counters, for `bridge` */
    uint32_t nOffered, nEcho, nAgain, nDropped, nLines, nRecords, nHeard;
} bc_out_t;

void bc_init(bc_out_t *o, uint32_t gapMs);
void bc_set_gap(bc_out_t *o, uint32_t gapMs);   /* held to BC_GAP_MIN_MS at least */

/* What came over LoRa (each record bc_parse gave): noted, so it is never sent back. */
void bc_heard_det(bc_out_t *o, const uint8_t node[3], const uint8_t mac[6], uint32_t now);
void bc_heard_drone(bc_out_t *o, const uint8_t mac[6], uint32_t now);
void bc_heard_sense(bc_out_t *o, const uint8_t node[3], uint32_t now);

/* What the ESP-NOW mesh (or this board) has: queued for LoRa unless it came from LoRa, or the same
 * went out too lately. True when queued (or merged into what waits). */
bool bc_offer_det(bc_out_t *o, const bc_det_t *d, uint32_t now);
bool bc_offer_drone(bc_out_t *o, const bc_drone_t *d, uint32_t now);
bool bc_offer_sense(bc_out_t *o, const bc_sense_t *s, uint32_t now);

/* The next message, when one is due (its gap passed and something waits): its length, 0 when none.
 * What it carries leaves the queue. */
int bc_next(bc_out_t *o, char *out, size_t cap, uint32_t now);
/* Waiting records. */
int bc_waiting(const bc_out_t *o);

/* The desc a detection from LoRa gets on the ESP-NOW mesh: "LORA <node> <desc>", at most cap - 1. */
void bc_lora_desc(char *out, size_t cap, const uint8_t node[3], const char *desc);
/* A desc of that form: never sent over LoRa (it came from there). */
bool bc_desc_from_lora(const char *desc);
/* A drone report or a sensor's readings a bridge put into the ESP-NOW mesh from LoRa go under the
 * node on the far side that made them (the body's id), so nothing on this mesh can tell them by their
 * sender. They carry a mark instead: a drone report's source byte BC_RID_SRC_LORA ("src":"lora" on
 * its RID line; older boards print "?"), a SENSE body's flag BC_SENSE_LORA (older boards read bit 0
 * alone). Never sent back over LoRa, even by a bridge that missed the LoRa line itself. */
#define BC_RID_SRC_LORA 3
#define BC_SENSE_LORA   0x80
/* The same rule where the sender is known (the host simulation): reporter and sender differ. */
bool bc_from_other_bridge(const uint8_t origin[3], const uint8_t reporter[3]);

/* A drone report's wire body (rid.cpp: id3 rssi src has mac6 lat lon altGeo altBaro height speed
 * vspeed dir status uaType idType opLoc plat plon palt id20 opId20 desc23 = 109 bytes, then an
 * extension the bridge neither needs nor sends) and the drone a line carries. */
#define BC_RID_BODY 109
/* The drone in a body (len >= BC_RID_BODY): 1, its source byte in *src; 0 when too short. */
int bc_drone_from_body(bc_drone_t *d, uint8_t *src, const uint8_t *b, int len);
/* A body of BC_RID_BODY bytes for a drone from LoRa: under its far node, source BC_RID_SRC_LORA. */
void bc_drone_to_body(uint8_t *b, const bc_drone_t *d);


/* ------------------------------------------------------------------ the in side */
/* What came over LoRa waits a moment before it goes into the ESP-NOW mesh: several bridges on one
 * ESP-NOW mesh all hear the same LoRa line, and only one of them should put it in. Each waits a
 * random 0..BC_IN_JITTER_MS (the caller's jitter) and drops its copy when it hears another bridge's
 * on the ESP-NOW mesh first (bc_in_seen): the managed flood's rule, for LoRa. */
#define BC_IN_JITTER_MS 1500u
#define BC_IN_MAX       24
#define BC_IN_STALE_MS  10000u

typedef struct {
    uint8_t kind;          /* 0 free, 1 det, 2 drone, 3 sense */
    uint8_t key[9];
    uint32_t due, at;
    union { bc_det_t det; bc_drone_t drone; bc_sense_t sense; } r;
} bc_in_item_t;

typedef struct {
    bc_in_item_t it[BC_IN_MAX];
    uint32_t nIn, nCancelled, nStale, nFull;
} bc_in_t;

void bc_in_init(bc_in_t *q);
/* One record heard over LoRa, to go in at now + jitter. A record already waiting is refreshed. */
void bc_in_det(bc_in_t *q, const bc_det_t *d, uint32_t now, uint32_t jitter);
void bc_in_drone(bc_in_t *q, const bc_drone_t *d, uint32_t now, uint32_t jitter);
void bc_in_sense(bc_in_t *q, const bc_sense_t *s, uint32_t now, uint32_t jitter);
/* Another board put it into the ESP-NOW mesh already (heard there): ours is dropped. */
void bc_in_seen_det(bc_in_t *q, const uint8_t node[3], const uint8_t mac[6]);
void bc_in_seen_drone(bc_in_t *q, const uint8_t mac[6]);
void bc_in_seen_sense(bc_in_t *q, const uint8_t node[3]);
/* The next one due: its kind (1-3), copied into *out; 0 when none. */
int bc_in_next(bc_in_t *q, bc_in_item_t *out, uint32_t now);
int bc_in_waiting(const bc_in_t *q);

#ifdef __cplusplus
}
#endif

#endif
