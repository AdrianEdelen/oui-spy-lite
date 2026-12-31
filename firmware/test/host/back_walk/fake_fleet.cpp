// test/host/back_walk: stand-ins for WARDRIVE's table, the mesh, the BLUE app's modes and what they list
// (detections, frames, drones, mesh nodes), the Detector's presets. Everything starts empty or off; a
// world (world.cpp) turns each on with the e_* calls. Weak: a file built later that defines one wins.
#include <Arduino.h>
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "shell.h"
#include "map_points.h"
#include "rb_dash.h"
#include "rb_live.h"
#include "rb_mesh.h"
#include "rb_modectl.h"
#include "rb_gps.h"
#include "mode_iface.h"
#include "det_kind.h"

#define W __attribute__((weak))

// ------------------------------------------------------------------ knobs (world.cpp)
static bool s_wd;                 // the wardrive on
static int s_npts;                // wardrive devices
static int s_ndet;                // detections (0 none)
static uint8_t s_detKind;         // the kind they all are (0 a mix)
static int s_ndrone, s_nnode, s_nframe;
static int s_cap = -1;            // capture state: -1 none, 0 idle, 1 recording, 2 paused, 3 stopped
static int s_presets = 0x7F;      // the Detector's presets on (bits, k_pre order)
static int s_others = 2;

void e_wardrive(bool on, int n);
void e_dets(int n, uint8_t kind);
void e_drones(int n);
void e_nodes(int n);
void e_frames(int n, int capState);
void e_presets(int mask, int others);

// ---------------------------------------------------------------------- the modes
// The registry is fake_misc.cpp's: the Detector is its first.
void e_mode_stop(void) { ModeManager::deactivate(); }

W void coscan_summary(char *v, size_t n, uint16_t *col)
{
    snprintf(v, n, "2G 5G ZB");
    *col = C_GREEN;
}

// ---------------------------------------------------------------------- the mesh
W void rbmesh_self_id(char out[7]) { strcpy(out, "A1B2C3"); }
W RbMeshState rbmesh_state(void) { return RBM_UP; }
W const char *rbmesh_state_word(void) { return "UP"; }
W uint8_t rbmesh_channel(void) { return 6; }
/* This node's alias for the dashboard: a String by value, which no autostub can give back. */
static String s_alias = "RIDGE";
W String rbmesh_alias(void) { return s_alias; }
W bool rbmesh_set_alias(const String &alias)
{
    s_alias = alias;
    return true;
}
W bool rbmesh_home(void) { return true; }
W void rbmesh_stats(RbMeshStats &s)
{
    memset(&s, 0, sizeof s);
    s.peers = (uint8_t)(s_nnode > 1 ? s_nnode - 1 : 0);
    s.enc = true;
    s.rx = 4182;
    s.tx = 1290;
    s.drones = (uint32_t)s_ndrone;
}

// ---------------------------------------------------------------------- wardrive
struct WdSeed { const char *addr, *name; uint8_t radio, sec, ch; int8_t rssi; int agoS; bool pos; };
static const WdSeed k_wd[] = {
    { "3C:84:6A:11:22:33", "HOME-NET-5G", 0, WS_WPA2, 44, -48, 2, true },
    { "A4:2B:B0:5E:19:C2", "XFINITYWIFI", 0, WS_OPEN, 6, -71, 4, true },
    { "7C:10:C9:88:01:AF", "", 0, WS_WPA2, 11, -80, 9, true },
    { "D8:3A:DD:4F:10:0B", "TP-LINK_EXTENDER_2.4", 0, WS_WPA, 1, -66, 12, true },
    { "F4:F5:D8:02:AA:91", "GOOGLE HOME 7F", 1, WS_UNKNOWN, 0, -59, 15, true },
    { "5A:21:9C:3D:77:E4", "", 1, WS_UNKNOWN, 0, -88, 21, false },
    { "00:17:88:A1:B2:C3", "HUE BRIDGE", 2, WS_UNKNOWN, 15, -74, 33, true },
    { "B0:BE:76:12:9F:3E", "CAFE GUEST", 0, WS_WEP, 1, -77, 40, true },
    { "C8:D7:19:6E:02:14", "NETGEAR-WPA3-LAB", 0, WS_WPA3, 149, -62, 58, true },
    { "E4:5F:01:23:45:67", "RASPBERRYPI", 1, WS_UNKNOWN, 0, -69, 75, true },
    { "68:72:51:0C:3B:D2", "UBNT-OFFICE", 0, WS_WPA23, 36, -83, 95, true },
    { "AC:BC:32:7D:E0:11", "JOHNS AIRPODS PRO", 1, WS_UNKNOWN, 0, -57, 130, true },
    { "00:12:4B:00:1C:AA", "", 2, WS_UNKNOWN, 20, -90, 200, false },
    { "90:9A:4A:55:66:77", "PRINTER-HP-M402", 0, WS_WPA2, 6, -70, 360, true },
    { "2C:30:33:9A:8B:7C", "LINKSYS_SETUP_GUEST_NETWORK_5GHZ", 0, WS_WPA2, 157, -73, 7, true },   // 32: the longest an SSID is
};
#define NWD ((int)(sizeof k_wd / sizeof k_wd[0]))
static MapPt s_pts[NWD];
static uint32_t s_ver = 1, s_sesMs;

void e_wardrive(bool on, int n)
{
    s_wd = on;
    s_npts = n > NWD ? NWD : n;
    uint32_t now = millis();
    s_sesMs = now - 47 * 60000;
    for (int i = 0; i < s_npts; ++i) {
        const WdSeed &d = k_wd[i];
        MapPt &p = s_pts[i];
        memset(&p, 0, sizeof p);
        strlcpy(p.addr, d.addr, sizeof p.addr);
        strlcpy(p.name, d.name, sizeof p.name);
        p.radio = d.radio;
        p.sec = d.sec;
        p.open = d.radio == 0 && d.sec == WS_OPEN;
        p.ch = d.ch;
        p.rssi = (int8_t)(d.rssi + 6);
        p.rssiNow = d.rssi;
        p.seen = (uint16_t)(3 + i * 7);
        p.hasPos = d.pos;
        p.lat = 37.774929 + i * 0.0003;
        p.lon = -122.419416 - i * 0.0002;
        p.last = now - (uint32_t)d.agoS * 1000;
        p.first = p.last - (uint32_t)(60 + i * 90) * 1000;
        p.ses = d.pos ? i : -1;
    }
    ++s_ver;
}
W int map_points_count(void) { return s_npts; }
W const MapPt *map_point(int i) { return i >= 0 && i < s_npts ? &s_pts[i] : nullptr; }
W const MapPt *map_point_by(const char *a)
{
    for (int i = 0; i < s_npts; ++i)
        if (!strcasecmp(s_pts[i].addr, a)) return &s_pts[i];
    return nullptr;
}
W uint32_t map_points_version(void) { return s_ver; }
W uint32_t map_points_session_ms(void) { return s_sesMs; }
W void map_points_reset(void) { s_npts = 0; ++s_ver; }
W void map_session_totals(uint32_t out[MPK_N])
{
    memset(out, 0, sizeof(uint32_t) * MPK_N);
    if (!s_npts) return;
    out[MPK_WIFI24] = 412;
    out[MPK_WIFI5] = 138;
    out[MPK_BLE] = 1287;
    out[MPK_ZB] = 9;
}
W const char *map_sec_name(uint8_t s)
{
    static const char *k[] = { "OPEN", "WEP", "WPA", "WPA2", "WPA3", "WPA2/3" };
    return s < 6 ? k[s] : "?";
}
W bool wdOn() { return s_wd; }
W bool wdSaved() { return s_wd; }
W uint32_t wdWifiCount() { return s_npts ? 3112 : 0; }
W uint32_t wdBleCount() { return s_npts ? 8840 : 0; }
W uint32_t wdZbCount() { return s_npts ? 57 : 0; }
W void wdChannelsText(char *o, size_t n) { snprintf(o, n, "1-13"); }
W bool wdGpsFix(double &la, double &lo, float &acc)
{
    la = 37.7749, lo = -122.4194, acc = 5;
    return true;
}
W bool gpsFix(double &la, double &lo, float &acc, GpsUse *use, uint32_t *fixMs)
{
    la = 37.7749, lo = -122.4194, acc = 5;
    if (use) *use = GPS_USE_PHONE;
    if (fixMs) *fixMs = millis();
    return true;
}

// ---------------------------------------------------------------------- detections
struct DetSeed { const char *mac, *desc, *node; uint8_t type; bool wifi; int8_t rssi; uint8_t kind; int agoS; };
static const DetSeed k_det[] = {
    { "00:25:DF:3A:7C:01", "Axon: Body 3 camera", "A1B2C3", 1, false, -61, DK_AXON, 3 },
    { "C4:0B:31:9E:22:5D", "Tracker: Find My accessory, separated", "A1B2C3", 2, false, -72, DK_TRACKER, 9 },
    { "80:E1:26:44:10:7B", "Flipper: Flipper Zero (white)", "7F3E21", 3, false, -80, 0, 25 },
    { "B4:1E:52:0D:9A:33", "FLOCK camera SSID", "A1B2C3", 7, true, -67, DK_FLOCK, 41 },
    { "D4:2D:C5:71:08:EE", "I-PRO body cam", "9C4410", 0, false, -77, DK_BODYCAM, 70 },
    { "48:B4:23:AA:61:0C", "Meta glasses: Ray-Ban Meta", "A1B2C3", 2, false, -58, 0, 95 },
    { "00:25:DF:3A:7C:09", "Axon: TASER 10", "7F3E21", 2, false, -84, DK_AXON, 130 },
    { "F0:9E:4A:2C:55:10", "Tracker: Samsung SmartTag", "A1B2C3", 3, false, -69, DK_TRACKER, 200 },
};
#define NDET ((int)(sizeof k_det / sizeof k_det[0]))
static DashDet s_dets[NDET];
static int s_ndets;

void e_dets(int n, uint8_t kind)
{
    s_ndet = n;
    s_detKind = kind;
    s_ndets = 0;
    uint32_t now = millis();
    for (int i = 0; i < NDET && s_ndets < n; ++i) {
        const DetSeed &d = k_det[i];
        if (kind && !(d.kind & kind)) continue;
        DashDet &o = s_dets[s_ndets++];
        memset(&o, 0, sizeof o);
        o.ms = now - (uint32_t)d.agoS * 1000;
        strlcpy(o.node, d.node, sizeof o.node);
        strlcpy(o.mac, d.mac, sizeof o.mac);
        strlcpy(o.desc, d.desc, sizeof o.desc);
        o.type = d.type;
        o.wifi = d.wifi;
        o.isNew = i == 0;
        o.rssi = d.rssi;
        o.kind = d.kind;
    }
}
// a detection put in front of the others: the newest, with a description of its own (39 characters,
// no "preset: " to shorten it by)
void e_det_front(const char *desc)
{
    if (s_ndets >= NDET) s_ndets = NDET - 1;
    memmove(&s_dets[1], &s_dets[0], sizeof(DashDet) * (size_t)s_ndets);
    DashDet &o = s_dets[0];
    memset(&o, 0, sizeof o);
    o.ms = millis() - 1000;
    strlcpy(o.node, "A1B2C3", sizeof o.node);
    strlcpy(o.mac, "BC:BA:C2:40:11:7E", sizeof o.mac);
    strlcpy(o.desc, desc, sizeof o.desc);
    o.type = 0;
    o.isNew = true;
    o.rssi = -55;
    ++s_ndets;
}
W int dash_det_count(void) { return s_ndets; }
W const DashDet *dash_det_at(int i) { return i >= 0 && i < s_ndets ? &s_dets[i] : nullptr; }
W const char *dash_type_code(uint8_t t)
{
    static const char *k[] = { "OUI", "MAC", "CID", "SVC", "NAME", "META", "PROBE", "BEACON" };
    return t < 8 ? k[t] : "?";
}
static DashDev s_dev;
W const DashDev *dash_dev(const char *mac)
{
    for (int i = 0; i < s_ndets; ++i)
        if (!strcmp(s_dets[i].mac, mac)) {
            memset(&s_dev, 0, sizeof s_dev);
            strlcpy(s_dev.mac, mac, sizeof s_dev.mac);
            strlcpy(s_dev.desc, s_dets[i].desc, sizeof s_dev.desc);
            strlcpy(s_dev.match, "00:25:DF", sizeof s_dev.match);
            s_dev.first = millis() - 600000;
            s_dev.last = s_dets[i].ms;
            s_dev.hits = 14;
            s_dev.nseen = 2;
            strcpy(s_dev.seen[0].node, "A1B2C3");
            s_dev.seen[0].rssi = -61;
            s_dev.seen[0].ms = s_dets[i].ms;
            strcpy(s_dev.seen[1].node, "7F3E21");
            s_dev.seen[1].rssi = -79;
            s_dev.seen[1].ms = s_dets[i].ms - 20000;
            return &s_dev;
        }
    return nullptr;
}

// ---------------------------------------------------------------------- the mesh's nodes
static DashNode s_nodes[4];
void e_nodes(int n)
{
    s_nnode = n > 4 ? 4 : n;
    uint32_t now = millis();
    static const char *ids[] = { "A1B2C3", "7F3E21", "9C4410", "E05D7A" };
    static const char *al[] = { "", "BACK PORCH", "TRUCK", "" };
    for (int i = 0; i < s_nnode; ++i) {
        DashNode &o = s_nodes[i];
        memset(&o, 0, sizeof o);
        strcpy(o.id, ids[i]);
        strcpy(o.alias, al[i]);
        strcpy(o.fw, "Dec08 16:00:00R");
        o.self = i == 0;
        o.home = i == 1;
        o.hasStatus = true;
        o.keyed = true;
        o.ch = 6;
        o.peers = 2;
        o.lrssi = (int8_t)(i ? -60 - 9 * i : 0);
        o.up = 3600 * 5 + 1200 * i;
        o.heap = 182000;
        o.heardMs = i == 3 ? now - 400000 : now - 3000 * i;
        o.statusMs = o.heardMs;
        o.dets = (uint32_t)(i == 1 ? 12 : 0);
        o.hasPos = i == 2;
        o.lat = 37.7752, o.lon = -122.4188;
        o.acc = 4;
        o.sats = 11;
        o.posMs = now - 8000;
    }
}
W int dash_nodes(DashNode **out)
{
    for (int i = 0; i < s_nnode; ++i) out[i] = &s_nodes[i];
    return s_nnode;
}
W const DashNode *dash_node(const char *id)
{
    for (int i = 0; i < s_nnode; ++i)
        if (!strcmp(s_nodes[i].id, id)) return &s_nodes[i];
    return nullptr;
}
W const char *dash_node_name(const char *id)
{
    if (!id) return "";
    for (int i = 0; i < s_nnode; ++i)
        if (!strcmp(s_nodes[i].id, id) && s_nodes[i].alias[0]) return s_nodes[i].alias;
    static const struct { const char *id, *name; } k[] = {
        { "7F3E21", "BACK PORCH" }, { "1A2B3C", "RIDGE" },                          /* a node; TALK's peer */
        { "198D1C", "PORCH RADAR" }, { "3A07F2", "GARAGE" }, { "77E0A5", "BACK HALL SENSOR" },   /* PRESENCE's radars */
        { "5C2E91", "WORKSHOP BACK DOOR RADAR" }, { "5C2E92", "NORTH FIELD GATE RADAR BY THE OLD BARN" },
    };
    for (auto &e : k)
        if (!strcmp(id, e.id)) return e.name;
    return id;
}
W const char *dash_node_kind(const DashNode &n) { return n.self ? "RECON" : n.home ? "DETECTOR" : "SKY SPY"; }
W bool dash_node_up(const DashNode &n) { return n.self || millis() - n.heardMs < 60000; }

// ---------------------------------------------------------------------- drones
static DashDrone s_dr[3];
void e_drones(int n)
{
    s_ndrone = n > 3 ? 3 : n;
    uint32_t now = millis();
    static const char *macs[] = { "60:60:1F:A2:4C:19", "34:85:18:0B:77:E2", "90:3A:E6:5D:21:08" };
    static const char *ids[] = { "1581F5FKD229400GT1", "DJI-MINI4-7731", "" };
    for (int i = 0; i < s_ndrone; ++i) {
        DashDrone &d = s_dr[i];
        memset(&d, 0, sizeof d);
        strcpy(d.mac, macs[i]);
        strcpy(d.id, ids[i]);
        strcpy(d.op, i == 0 ? "FIN87ASTRDGE12K8" : "");
        strcpy(d.desc, i == 0 ? "Mavic 3 survey" : "");
        strcpy(d.node, "A1B2C3");
        d.has = (uint8_t)(i == 2 ? DASH_H_BASIC : DASH_H_BASIC | DASH_H_LOC | DASH_H_OP);
        d.src = 2;
        d.own = 2;
        d.status = 2;
        d.uaType = 2;
        d.rssi = (int8_t)(-62 - 8 * i);
        d.lat = 37.7760 + i * 0.001, d.lon = -122.4170;
        d.plat = i == 2 ? 0 : 37.7741, d.plon = i == 2 ? 0 : -122.4201;
        d.alt = 92, d.hagl = (float)(61 - 10 * i), d.spd = 7.5f, d.vspd = 0.4f, d.hdg = 214;
        d.last = now - (uint32_t)(i == 2 ? 240000 : 2000 + 4000 * i);
        d.first = now - (uint32_t)(300000 + 60000 * i);
        d.reports = (uint32_t)(412 - 100 * i);
    }
}
W int dash_drones(DashDrone **out)
{
    for (int i = 0; i < s_ndrone; ++i) out[i] = &s_dr[i];
    return s_ndrone;
}
W const DashDrone *dash_drone_by(const char *mac)
{
    for (int i = 0; i < s_ndrone; ++i)
        if (!strcasecmp(s_dr[i].mac, mac)) return &s_dr[i];
    return nullptr;
}
W int dash_drones_live(void)
{
    int n = 0;
    for (int i = 0; i < s_ndrone; ++i) n += millis() - s_dr[i].last < 60000;
    return n;
}
W double dash_dist_m(double la1, double lo1, double la2, double lo2)
{
    double dy = (la2 - la1) * 111320.0, dx = (lo2 - lo1) * 88000.0;
    return sqrt(dx * dx + dy * dy);
}

// ---------------------------------------------------------------------- a capture's frames
static RbLiveRow s_rows[10];
void e_frames(int n, int capState)
{
    s_nframe = n > 10 ? 10 : n;
    s_cap = capState;
    uint32_t now = millis();
    struct F { uint8_t kind, ch; int8_t rssi; const char *type, *src, *dst, *bssid, *name; uint16_t len, pan; };
    static const F k[] = {
        { RBL_K_WIFI, 6, -52, "BEACON", "3C:84:6A:11:22:33", "ff:ff:ff:ff:ff:ff", "3C:84:6A:11:22:33", "HOME-NET", 312, 0 },
        { RBL_K_WIFI, 6, -71, "PROBE-REQ", "5A:21:9C:3D:77:E4", "ff:ff:ff:ff:ff:ff", "", "STARBUCKS WIFI", 96, 0 },
        { RBL_K_WIFI, 6, -64, "QOS-DATA", "A4:2B:B0:5E:19:C2", "3C:84:6A:11:22:33", "3C:84:6A:11:22:33", "", 1514, 0 },
        { RBL_K_WIFI, 6, -80, "DEAUTH", "D8:3A:DD:4F:10:0B", "ff:ff:ff:ff:ff:ff", "D8:3A:DD:4F:10:0B", "", 26, 0 },
        { RBL_K_154, 15, -77, "DATA", "0x4F21", "0xFFFF", "", "", 41, 0x1A62 },
        { RBL_K_WIFI, 149, -68, "BEACON", "C8:D7:19:6E:02:14", "ff:ff:ff:ff:ff:ff", "C8:D7:19:6E:02:14", "NETGEAR-WPA3-LAB", 288, 0 },
        { RBL_K_WIFI, 6, -59, "ACK", "-", "3C:84:6A:11:22:33", "", "", 14, 0 },
        { RBL_K_WIFI, 6, -73, "PROBE-RESP", "3C:84:6A:11:22:33", "5A:21:9C:3D:77:E4", "3C:84:6A:11:22:33", "HOME-NET", 290, 0 },
        { RBL_K_WIFI, 1, -86, "BEACON", "B0:BE:76:12:9F:3E", "ff:ff:ff:ff:ff:ff", "B0:BE:76:12:9F:3E", "CAFE GUEST", 240, 0 },
        { RBL_K_WIFI, 6, -66, "NULL", "A4:2B:B0:5E:19:C2", "3C:84:6A:11:22:33", "3C:84:6A:11:22:33", "", 24, 0 },
    };
    static const F kb[] = {
        { RBL_K_BLE, 37, -58, "ADV_IND", "F4:F5:D8:02:AA:91", "", "", "GOOGLE HOME 7F", 31, 0x00E0 },
        { RBL_K_BLE, 38, -73, "ADV_NONCONN", "5A:21:9C:3D:77:E4", "", "", "", 27, 0x004C },
        { RBL_K_BLE, 39, -81, "SCAN_RSP", "E4:5F:01:23:45:67", "", "", "RASPBERRYPI", 18, 0 },
        { RBL_K_BLE, 37, -66, "ADV_IND", "C4:0B:31:9E:22:5D", "", "", "", 30, 0x0006 },
        { RBL_K_BLE, 38, -90, "ADV_SCAN_IND", "6E:10:22:A3:9B:04", "", "", "", 22, 0x0A11 },
    };
    bool ble = capState >= 10;
    if (ble) s_cap = capState - 10;
    for (int i = 0; i < s_nframe; ++i) {
        const F &f = ble ? kb[i % 5] : k[i];
        RbLiveRow &r = s_rows[i];
        memset(&r, 0, sizeof r);
        r.ms = now - 400 * (uint32_t)i - 3000;
        r.idx = (uint32_t)(48211 - i);
        r.kind = f.kind;
        r.ch = f.ch;
        r.rssi = f.rssi;
        r.flags = (uint8_t)(ble && i % 2 ? RBL_F_RANDOM : 0);
        r.len = f.len;
        r.txp = (int8_t)(ble && i == 0 ? 4 : -128);
        r.atype = (uint8_t)(ble && i % 2 ? 1 : 0);
        r.pan = f.pan ? f.pan : (f.kind == RBL_K_154 ? 0x1A62 : 0);
        strlcpy(r.type, f.type, sizeof r.type);
        strlcpy(r.src, f.src, sizeof r.src);
        strlcpy(r.dst, f.dst, sizeof r.dst);
        strlcpy(r.bssid, f.bssid, sizeof r.bssid);
        strlcpy(r.name, f.name, sizeof r.name);
        r.nraw = (uint8_t)(i == 0 ? 32 : 0);
        for (int b = 0; b < r.nraw; ++b) r.raw[b] = (uint8_t)(0x80 + b * 7);
    }
}
W int rb_live_count(int ring) { return ring == RBL_MODE ? s_nframe : 0; }
W bool rb_live_get(int ring, int i, RbLiveRow *out)
{
    if (ring != RBL_MODE || i < 0 || i >= s_nframe) return false;
    *out = s_rows[i];
    return true;
}
W uint32_t rb_live_seq(int ring) { return ring == RBL_MODE ? (uint32_t)s_nframe : 0; }
W uint32_t rb_live_rate(int ring) { return ring == RBL_MODE && s_nframe ? 148 : 0; }

W bool pcapctl_running(void) { return s_cap >= 0; }
W bool snfctl_running(void) { return s_cap >= 0; }
W bool cap_running(int) { return s_cap >= 0; }
// the capture card's line on SETUP (mode_ctl.cpp): files on the card
W void modectl_sd_state(char *out, size_t n) { snprintf(out, n, "%s", s_cap >= 0 ? "SD 12 FILES" : "NO CARD"); }
W bool cap_status(int which, RbCapStatus *st)
{
    memset(st, 0, sizeof *st);
    if (s_cap < 0) return false;
    static const char *k[] = { "idle", "recording", "paused", "stopped" };
    st->state = k[s_cap & 3];
    st->total = 48211;
    st->pps = s_cap == 1 ? 148 : 0;
    st->dropped = 3;
    st->bytes = s_cap ? 6815744 : 0;
    st->bytes2 = which == 0 && s_cap ? 21504 : 0;
    st->cap = 8388608;
    st->chan = 6;
    return true;
}
W int cap_get(int which, char *out, size_t n)
{
    if (s_cap < 0) return -1;
    if (which == 0)
        snprintf(out, n, "{\"mode\":\"hop\",\"chan\":6,\"hopmask\":8191,\"dwell\":200,\"ftmask\":7,"
                         "\"bssids\":\"3C:84:6A:11:22:33,A4:2B:B0:5E:19:C2\",\"ouis\":\"\"}");
    else
        snprintf(out, n, "{\"window\":50,\"interval\":100,\"ftmask\":127}");
    return (int)strlen(out);
}
W bool cap_set(int, const char *, const char *) { return true; }
W bool cap_session(int, const char *) { return true; }

// ---------------------------------------------------------------------- the Detector
void e_presets(int mask, int others)
{
    s_presets = mask;
    s_others = others;
}
static const char *const k_pre[] = { "axon", "police", "ipro", "meta", "wearables", "drones", "trackers", "flipper",
                                     "vehicles", "meshtastic" };
W bool det_running(void) { return ModeManager::activeIndex() == 0; }
W int det_preset_state(const char *name)
{
    for (int i = 0; i < 10; ++i)
        if (!strcmp(k_pre[i], name)) return (s_presets >> i) & 1;
    return 0;
}
W int det_other_filters(void) { return s_others; }
W bool det_beep(void) { return true; }
