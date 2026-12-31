/**
 * rb_dash.h - what the Recon knows about the fleet, for the DASH app: the
 * same picture the Tab5 wall display gets from the home dashboard, built
 * here straight off the air (the Recon is a mesh node itself, so every
 * flooded detection, STATUS reply, drone and GPS position reaches it).
 *
 * Fed from the mesh hooks in rb_mesh.cpp, rid.cpp and mesh.cpp, all in the
 * shell loop (no locking). Lives in PSRAM. Nothing survives a reboot except
 * the device aliases and the mute list (NVS "recon-dash").
 */
#pragma once

#include <Arduino.h>

#include "dash_link.h"
#include "dash_track.h"

#define DASH_NODES   16
#define DASH_DETS    300     /* ring of the newest detections */
#define DASH_DEVS    64      /* devices, with who heard them */
#define DASH_SEEN    4       /* nodes kept per device */
#define DASH_DRONES  12
#define DASH_MUTED   32
#define DASH_ALIASES 32

#define DASH_LIVE_MS    60000UL     /* a device or drone "heard lately" */
#define DASH_NODE_UP_MS 90000UL     /* a node counts as online */

struct DashSeen { char node[7]; int8_t rssi; uint32_t ms; };

struct DashNode {
    char id[7];
    char alias[33];
    char fw[17];             /* build stamp, "Nov04 21:21:25R" */
    bool self, home, hasStatus, keyed;
    uint8_t ch, peers, buzzer, led;   /* buzzer/led: 0 off, 1 on, 2 unknown */
    int8_t lrssi;
    uint32_t up, heap, kfp;
    uint32_t heardMs, statusMs;       /* 0 = never */
    uint32_t dets;
    bool hasPos;
    double lat, lon;
    float acc;
    uint8_t sats;
    uint32_t posMs;
};

struct DashDet {
    uint32_t ms;
    char node[7];
    char mac[18];
    char desc[40];
    uint8_t type;            /* RB_FT_* / the detector's DetType */
    bool wifi, isNew;
    int8_t rssi;
    uint8_t kind;            /* det_kind.h DK_*: Axon by its identifiers, Flock-You's, the fox's, trackers, Meshtastic */
};

struct DashDev {
    char mac[18];
    char desc[40];
    char match[18];
    uint8_t type;
    bool wifi;
    uint32_t first, last, hits;
    uint8_t nseen;
    DashSeen seen[DASH_SEEN];  /* strongest first */
    int8_t lastRssi;           /* its last report's signal (the detection sounds' heartbeat) */
    uint8_t kind;              /* det_kind.h DK_*, as of its last report */
};

struct DashDrone {
    char mac[18];
    char id[21], op[21], desc[24];
    char node[7];            /* who heard it best lately */
    uint8_t has, src, status, uaType;
    int8_t rssi;
    double lat, lon, plat, plon;
    float alt, hagl, spd, vspd, hdg;
    uint32_t first, last, reports;
    DashTrk trk;             /* its path: the whole flight (dash_track.h), PSRAM */
    uint8_t idType;          /* its ID's ODID type (1 a serial) */
    uint8_t own;             /* the radio its own address is heard on (src: the last report's) */
    DashLinks links;         /* the other addresses it is heard on with the same ID (dash_link.h):
                                its Bluetooth Remote ID, its Wi-Fi beacon, a RID-<serial> network */
};

/* has bits (rid.cpp H_*) */
#define DASH_H_BASIC 1
#define DASH_H_LOC   2
#define DASH_H_SYS   4
#define DASH_H_OP    8
#define DASH_H_SELF  16

void dash_begin(void);

/* ---- feeds (rb_mesh.cpp / rid.cpp / mesh.cpp) */
void dash_det(const char *node, const char *mac, const char *match, const char *desc, int rssi,
              uint8_t type, bool wifi, bool update);
void dash_raw(const char *mac, int rssi);                  /* every local hit, for proximity */
void dash_status(const char *id, const uint8_t *d, uint8_t len);
void dash_drone(const uint8_t *body, int len);             /* rid.cpp wire body, its extension when len has it */
void dash_drone_forget(const char *mac);                   /* not a drone after all (a DroneScout bridge): its entry goes */
void dash_pos(const char *id, double lat, double lon, float acc, uint8_t sats);
void dash_tick(void);                                      /* roster, proximity beeps */

/* ---- reading (UI) */
uint32_t dash_version(void);          /* bumps on every change */
int dash_nodes(DashNode **out);       /* sorted: self, home, then by id */
const DashNode *dash_node(const char *id);
const char *dash_node_name(const char *id);   /* alias, else id */
uint16_t dash_node_color(const char *id);     /* swapped RGB565 */
const char *dash_node_kind(const DashNode &n);   /* "DETECTOR" "SKY SPY" "WARDRIVE" "GPS" "RECON" */
bool dash_node_up(const DashNode &n);

int dash_det_count(void);
const DashDet *dash_det_at(int i);    /* 0 = newest */

int dash_devs(DashDev **out, bool liveOnly);   /* newest first */
const DashDev *dash_dev(const char *mac);

int dash_drones(DashDrone **out);     /* newest first */
const DashDrone *dash_drone_by(const char *mac);   /* by its own address or one of its links */
int dash_drones_live(void);

void dash_hourly(uint16_t out[24]);   /* oldest first; the last is this hour */
uint32_t dash_dets_24h(void);

/* Last alert (a new, unmuted detection), for the overview. */
const DashDet *dash_last_alert(void);

/* ---- per-device settings (NVS) */
bool dash_muted(const char *mac);
void dash_mute_toggle(const char *mac);
const char *dash_alias(const char *mac);     /* "" = none */
bool dash_set_alias(const char *mac, const char *alias);

/* ---- console lists, paced to the link that asked (rb_pace.h) */
void dash_alias_list(void);   /* alias list: ALIASL {"mac","name"} ..., OK alias list <n> */
void dash_det_list(void);     /* dash list: DASHDET {"mac","node","type","desc","rssi","dom","kind",
                                 "muted","age"} ... newest first, OK dash list <n> */

/* Proximity: beeps and LED by this device's signal ("" = off). */
void dash_set_prox(const char *mac);
const char *dash_prox(void);
int dash_prox_rssi(void);             /* last heard, 0 = not yet */

/* "OUI" "MAC" "CID" "SVC" "NAME" "META" "PROBE" "BEACON" */
const char *dash_type_code(uint8_t type);

/* Distance in metres between two points. */
double dash_dist_m(double la1, double lo1, double la2, double lo2);
