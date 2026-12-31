// Drone Remote ID decoding and reporting. See rid.h.
// OUI SPY RECON BLUE: vendored from ouispy-detector src/rid.cpp (dev: the 400 ms pace, the
// hold-back, the wire extension); adds ridInject() for the drones the Recon's C5 decodes on
// 5 GHz, reports a drone's news the moment it comes, and prints a node's repeats once.
#include "rid.h"
#include "rid_serial.h"
#include "rb_dash.h"
#include "rb_detlog.h"
#include "mesh.h"
#include <esp_heap_caps.h>
extern "C" {
#include "opendroneid.h"
#include "odid_wifi.h"
}

bool isSerialConnected();
void ridOnNewDrone();   // main.cpp
// lib/blue_modes rb_hooks.h (rb_mesh.cpp): a device detected, queued and paced there (a new one at
// once, then its signal every 10 s), to the DASH app, the phone and the mesh.
void rb_detection(const char *mac, const char *match, const char *desc, int rssi, uint8_t type, bool wifi);
#define RID_FT_SVC 3   // rb_hooks.h RB_FT_SVC: what matched is a service data UUID (FFFA)

#define RID_MAX        12
// A drone's news (a new fix, its pilot moving, an ID or a text it had not sent) goes into the mesh
// as it comes, at most this often per drone: a drone sending its position once a second is
// reported once a second, each fix within a loop pass of its arrival; one sending ten a second,
// 2.5 a second (the mesh's air is shared). Before (1 s for every report, whatever it said), the
// Basic ID advert between two Location ones took the turn and held the fix back up to a second.
#define RID_REPORT_MS  400UL
// The phone's line (and the DASH screen, the card's log): every new fix as it comes, at most this
// often per drone, so a drone sending ten fixes a second has all ten drawn, its path as flown (the
// user, 2026-12-07: "no drops if transmission is happening"). Up to 0.2.322 the phone had the
// mesh's pace, 2.5 a second.
#define RID_PHONE_MS   100UL
// With nothing new (the same fix again, the adverts between two fixes), a drone is reported this
// often, so its signal and the time it was last heard stay current wherever it is shown.
// Hold-back (as the fleet's nodes): a report is skipped while another node reported the same
// drone within RID_REPORT_MS and heard it louder; a full one still goes every RID_FULL_MS, so the
// drone's heard-by list stays whole.
#define RID_FULL_MS    2000UL
#define RID_EXPIRE_MS  60000UL
// A node's report that says nothing its last printed one did not (the copy each report gets
// 150 ms later; a node pacing a drone that sent no new fix) is printed once in this long, signal
// aside: the phone's link carries a drone's news, not its echoes.
#define RID_REPEAT_MS  1500UL

enum : uint8_t { RID_SRC_BEACON = 0, RID_SRC_NAN = 1, RID_SRC_BLE = 2 };
enum : uint8_t { H_BASIC = 1, H_LOC = 2, H_SYS = 4, H_OP = 8, H_SELF = 16 };

struct Drone {
    bool used, dirty, fresh, news;     // news: something it had not said at its last mesh report
    bool pnews;                        // news the phone has not had yet (RID_PHONE_MS)
    bool bridge;                       // a DroneScout bridge's own Remote ID (ridDsName): a detection
    bool shown;                        // reported as a drone (before its name came, if a bridge)
    uint8_t mac[6];
    int8_t rssi;
    uint8_t src, has;
    uint32_t seen, reported;
    uint32_t meshAt;                   // our last report into the mesh
    uint32_t newsAt;                   // when its last report with news went into the mesh
    uint32_t otherAt; int8_t otherRssi;   // another node's last report of it, and how loud it heard it
    char id[ODID_ID_SIZE + 1];
    uint8_t idType, uaType;
    char opId[ODID_ID_SIZE + 1];
    char desc[ODID_STR_SIZE + 1];
    double lat, lon, plat, plon;
    float altGeo, altBaro, height, speed, vspeed, dir, palt;
    uint8_t status, opLocType;
    // the rest of Remote ID (wire extension)
    uint8_t heightRef, hAcc, vAcc, bAcc, sAcc, tsAcc;
    float fixTs;                       // seconds after the UTC hour, <0 unknown
    uint8_t cls, catEU, classEU, opIdType;
    uint16_t areaCount, areaRadius;
    float areaCeil, areaFloor;
    uint32_t sysTs;                    // seconds since 2019-01-01 UTC, 0 unknown
    char id2[ODID_ID_SIZE + 1];        // a second Basic ID (another ID type), when sent
    uint8_t idType2, authType;         // authType 0xFF: no authentication message seen
};

// The drone table and the copies waiting to go, in PSRAM (the Recon's internal RAM is its
// Bluetooth's and Wi-Fi's), allocated by the first ridLoop(); until then nothing is kept.
struct RidMem {
    Drone drones[RID_MAX];
    uint8_t copyBody[RID_MAX][RID_WIRE_LEN];
    uint8_t copyLeft[RID_MAX];
    uint32_t copyAt[RID_MAX];
};
static RidMem *M;
static portMUX_TYPE ridMux = portMUX_INITIALIZER_UNLOCKED;
// One decode buffer per producer task (WiFi driver, NimBLE host): ODID_UAS_Data
// is ~1 KB, too big for those stacks and not shared between them.
static ODID_UAS_Data wifiUas, bleUas;

bool ridDsName(const char* s, size_t n) {
    char t[48];
    size_t k = 0;
    for (size_t i = 0; i < n && s[i] && k + 1 < sizeof(t); i++) {
        char c = s[i];
        if (c >= 'A' && c <= 'Z') c += 'a' - 'A';
        if (c >= 'a' && c <= 'z') t[k++] = c;
    }
    t[k] = 0;
    return strstr(t, "dronescout") != nullptr;
}

// [bridge]: the messages are a DroneScout bridge's own (relayRoute: its ping's address, the ping
// its last Basic ID), whatever they say: a slot made of them is the bridge's.
static void merge(const uint8_t mac[6], int8_t rssi, uint8_t src, const ODID_UAS_Data& u, bool bridge = false) {
    uint8_t has = (u.BasicIDValid[0] ? H_BASIC : 0) | (u.LocationValid ? H_LOC : 0) |
                  (u.SystemValid ? H_SYS : 0) | (u.OperatorIDValid ? H_OP : 0) | (u.SelfIDValid ? H_SELF : 0);
    if (!has || !M) return;
    Drone* drones = M->drones;
    uint32_t now = millis();
    portENTER_CRITICAL(&ridMux);
    int slot = -1, oldest = 0;
    for (int i = 0; i < RID_MAX; i++) {
        if (drones[i].used && !memcmp(drones[i].mac, mac, 6)) { slot = i; break; }
    }
    if (slot < 0) {
        for (int i = 0; i < RID_MAX; i++) {
            if (!drones[i].used) { slot = i; break; }
            if (drones[i].seen < drones[oldest].seen) oldest = i;
        }
        if (slot < 0) slot = oldest;
        memset(&drones[slot], 0, sizeof(Drone));
        drones[slot].used = true;
        drones[slot].fresh = true;
        memcpy(drones[slot].mac, mac, 6);
        drones[slot].fixTs = -1;
        drones[slot].authType = 0xFF;
        drones[slot].areaCeil = drones[slot].areaFloor = -1000;
    }
    Drone& d = drones[slot];
    bool news = d.fresh || (has & ~d.has);
    d.rssi = rssi;
    d.src = src;
    d.seen = now;
    d.has |= has;
    // Basic ID: up to two (say a serial and a CAA registration), possibly one per advert.
    // The serial is the main one; another ID type is kept beside it. The first ID heard is the
    // main one until a serial comes (the line's "id"), as the Recon always printed it.
    for (int b = 0; b < ODID_BASIC_ID_MAX_MESSAGES; b++) {
        if (!u.BasicIDValid[b] || !u.BasicID[b].UASID[0]) continue;
        const ODID_BasicID_data& bi = u.BasicID[b];
        bool main = !d.id[0] || bi.IDType == d.idType || bi.IDType == ODID_IDTYPE_SERIAL_NUMBER ||
                    !strncmp(bi.UASID, d.id, ODID_ID_SIZE);
        if (main && d.id[0] && bi.IDType != d.idType && d.idType != ODID_IDTYPE_NONE &&
            strncmp(bi.UASID, d.id, ODID_ID_SIZE)) {
            // a serial arriving after another ID type: the old one becomes the second
            strlcpy(d.id2, d.id, sizeof(d.id2));
            d.idType2 = d.idType;
        }
        char* to = main ? d.id : d.id2;
        if (strncmp(to, bi.UASID, ODID_ID_SIZE)) news = true;
        strlcpy(to, bi.UASID, ODID_ID_SIZE + 1);
        if (main) {
            d.idType = bi.IDType;
            d.uaType = bi.UAType;
        } else {
            d.idType2 = bi.IDType;
        }
    }
    if (u.LocationValid) {
        // a new fix: where it is, or how high, moved since the last one
        if (u.Location.Latitude != d.lat || u.Location.Longitude != d.lon || u.Location.AltitudeGeo != d.altGeo ||
            u.Location.AltitudeBaro != d.altBaro || u.Location.Height != d.height)
            news = true;
        d.lat = u.Location.Latitude; d.lon = u.Location.Longitude;
        d.altGeo = u.Location.AltitudeGeo; d.altBaro = u.Location.AltitudeBaro;
        d.height = u.Location.Height; d.speed = u.Location.SpeedHorizontal;
        d.vspeed = u.Location.SpeedVertical; d.dir = u.Location.Direction;
        d.status = u.Location.Status;
        d.heightRef = u.Location.HeightType;
        d.hAcc = u.Location.HorizAccuracy; d.vAcc = u.Location.VertAccuracy;
        d.bAcc = u.Location.BaroAccuracy; d.sAcc = u.Location.SpeedAccuracy;
        d.tsAcc = u.Location.TSAccuracy;
        d.fixTs = (u.Location.TimeStamp >= 0 && u.Location.TimeStamp <= 3600) ? u.Location.TimeStamp : -1;
    }
    if (u.SystemValid) {
        if (u.System.OperatorLatitude != d.plat || u.System.OperatorLongitude != d.plon) news = true;
        d.plat = u.System.OperatorLatitude; d.plon = u.System.OperatorLongitude;
        d.palt = u.System.OperatorAltitudeGeo; d.opLocType = u.System.OperatorLocationType;
        d.cls = u.System.ClassificationType; d.catEU = u.System.CategoryEU; d.classEU = u.System.ClassEU;
        d.areaCount = u.System.AreaCount; d.areaRadius = u.System.AreaRadius;
        d.areaCeil = u.System.AreaCeiling; d.areaFloor = u.System.AreaFloor;
        d.sysTs = u.System.Timestamp;
    }
    if (u.AuthValid[0]) d.authType = u.Auth[0].AuthType;
    if (u.OperatorIDValid) {
        if (strncmp(d.opId, u.OperatorID.OperatorId, ODID_ID_SIZE)) news = true;
        strlcpy(d.opId, u.OperatorID.OperatorId, sizeof(d.opId));
        d.opIdType = u.OperatorID.OperatorIdType;
    }
    if (u.SelfIDValid) {
        if (strncmp(d.desc, u.SelfID.Desc, ODID_STR_SIZE)) news = true;
        strlcpy(d.desc, u.SelfID.Desc, sizeof(d.desc));
    }
    // a DroneScout bridge by its name (its ID or its text): the bridge for as long as it is kept
    if (!d.bridge && (bridge || ridDsName(d.id, sizeof(d.id)) || ridDsName(d.id2, sizeof(d.id2)) || ridDsName(d.desc, sizeof(d.desc)))) {
        d.bridge = true;
        news = true;
    }
    d.dirty = true;
    if (news) d.news = d.pnews = true;
    portEXIT_CRITICAL(&ridMux);
}

void ridWifiFrame(const uint8_t* f, int len, int8_t rssi) {
    if (len < 24) return;
    static const uint8_t nanDest[6] = {0x51, 0x6f, 0x9a, 0x01, 0x00, 0x00};
    if (!memcmp(f + 4, nanDest, 6)) {
        memset(&wifiUas, 0, sizeof(wifiUas));
        char op[6];
        if (odid_wifi_receive_message_pack_nan_action_frame(&wifiUas, op, (uint8_t*)f, len) == 0)
            merge(f + 10, rssi, RID_SRC_NAN, wifiUas);
        return;
    }
    if (f[0] != 0x80) return;   // beacon
    int off = 36;
    while (off + 2 <= len) {
        uint8_t typ = f[off], l = f[off + 1];
        if (off + 2 + l > len) break;
        if (typ == 0xDD && l > 5 &&
            ((f[off + 2] == 0x90 && f[off + 3] == 0x3A && f[off + 4] == 0xE6) ||
             (f[off + 2] == 0xFA && f[off + 3] == 0x0B && f[off + 4] == 0xBC))) {
            // vendor IE: OUI(3) type(1) msg counter(1), then the message pack
            memset(&wifiUas, 0, sizeof(wifiUas));
            if (odid_message_process_pack(&wifiUas, (uint8_t*)f + off + 7, l - 5) >= 0)
                merge(f + 10, rssi, RID_SRC_BEACON, wifiUas);
            return;
        }
        off += 2 + l;
    }
    // No Remote ID in it: a network named RID-<serial> (rid_serial.h) is that drone, by its
    // serial alone (no position); the DASH app and the phone match it to the same serial heard
    // on the drone's other radio (as the Recon's C5 does, sky-spy-c5).
    if (len >= 38 && f[36] == 0 && 38 + f[37] <= len) {
        char id[RID_SERIAL_MAX + 1];
        if (rid_ssid_serial(f + 38, f[37], id)) {
            memset(&wifiUas, 0, sizeof(wifiUas));
            wifiUas.BasicIDValid[0] = 1;
            wifiUas.BasicID[0].IDType = ODID_IDTYPE_SERIAL_NUMBER;
            strlcpy(wifiUas.BasicID[0].UASID, id, sizeof(wifiUas.BasicID[0].UASID));
            merge(f + 10, rssi, RID_SRC_BEACON, wifiUas);
        }
    }
}

// DroneScout bridges (BlueMark's ds110). A bridge sends its own ping ("DroneScout Bridge") and
// every drone it relays from one Bluetooth address, one message an advert (BT4 legacy), each
// drone's after its Basic ID. Per bridge address: whose its messages are now (its last Basic ID),
// so the ping goes to the bridge (its own address: never a drone) and each drone to a slot of its
// own, under an address made from its ID (ridRelayAddr). An address is a bridge once it sends the
// ping (its notes on drones do not make one: a drone with its own address is kept under it). The
// NimBLE host task's alone.
#define RID_RELAYS 4
static struct Relay {
    bool used, ping, has;   // ping: its messages are its ping's now; has: a drone's ([cur])
    uint8_t mac[6], cur[6];
    uint32_t seen;
} relays[RID_RELAYS];

// The addresses bridges sent their ping from, this session, kept past a relay's expiry: a bridge
// back after a quiet minute whose first advert relays a drone is the bridge still, never that
// drone under the bridge's address. Asked by Sky Spy's scan and the Detector's (the NimBLE host
// task) and by the tests; locked all the same, for a scan run from another task.
#define RID_DS_SEEN 8
static uint8_t dsSeen[RID_DS_SEEN][6];
static uint8_t dsSeenN, dsSeenNext;
static portMUX_TYPE dsMux = portMUX_INITIALIZER_UNLOCKED;

static bool dsKnownLocked(const uint8_t mac[6]) {
    for (int i = 0; i < dsSeenN; i++)
        if (!memcmp(dsSeen[i], mac, 6)) return true;
    return false;
}

static void dsNote(const uint8_t mac[6]) {
    portENTER_CRITICAL(&dsMux);
    if (!dsKnownLocked(mac)) {
        memcpy(dsSeen[dsSeenNext], mac, 6);
        dsSeenNext = (dsSeenNext + 1) % RID_DS_SEEN;
        if (dsSeenN < RID_DS_SEEN) dsSeenN++;
    }
    portEXIT_CRITICAL(&dsMux);
}

static bool dsKnown(const uint8_t mac[6]) {
    portENTER_CRITICAL(&dsMux);
    bool known = dsKnownLocked(mac);
    portEXIT_CRITICAL(&dsMux);
    return known;
}

void ridRelayAddr(const char* id, uint8_t out[6]) {
    size_t n = strnlen(id, ODID_ID_SIZE);
    while (n && id[n - 1] == ' ') n--;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; i++) h = (h ^ (uint8_t)id[i]) * 16777619u;
    uint32_t g = h;
    for (size_t i = 0; i < n; i++) g = (g ^ (uint8_t)id[i]) * 16777619u;
    out[0] = 0x02;
    out[1] = h >> 24; out[2] = h >> 16; out[3] = h >> 8; out[4] = h;
    out[5] = g;
}

// The drone a slot's messages say they are: its Basic ID, a serial before another ID type (a pack
// may carry two), so a drone's key holds; null when they carry none.
static const char* uasBasicId(const ODID_UAS_Data& u) {
    const char* id = nullptr;
    for (int b = 0; b < ODID_BASIC_ID_MAX_MESSAGES; b++)
        if (u.BasicIDValid[b] && u.BasicID[b].UASID[0] && (!id || u.BasicID[b].IDType == ODID_IDTYPE_SERIAL_NUMBER))
            id = u.BasicID[b].UASID;
    return id;
}

// Where the messages of the drone [id] names (null: none named) heard from [mac] go (RidRoute),
// [to] filled with the address they are kept under.
static int relayRoute(const uint8_t mac[6], const char* id, uint8_t to[6]) {
    memcpy(to, mac, 6);
    bool ping = id && ridDsName(id, ODID_ID_SIZE);
    if (ping) dsNote(mac);
    uint32_t now = millis();
    int at = -1, old = 0;
    for (int i = 0; i < RID_RELAYS; i++) {
        if (relays[i].used && now - relays[i].seen > RID_EXPIRE_MS) relays[i].used = false;
        if (relays[i].used && !memcmp(relays[i].mac, mac, 6)) at = i;
        if (!relays[i].used || (relays[old].used && relays[i].seen < relays[old].seen)) old = i;
    }
    if (at < 0) {
        if (!ping && !dsKnown(mac)) return RID_ROUTE_OWN;   // not a bridge: a drone on its own address
        at = old;
        memset(&relays[at], 0, sizeof(relays[at]));
        relays[at].used = true;
        memcpy(relays[at].mac, mac, 6);
    }
    Relay& r = relays[at];
    r.seen = now;
    if (id) {
        r.ping = ping;
        if (!ping) {
            ridRelayAddr(id, r.cur);
            r.has = true;
        }
    }
    if (r.ping) return RID_ROUTE_BRIDGE;     // the bridge's own: never a drone
    if (!r.has) return RID_ROUTE_NONE;       // a drone's whose Basic ID has not come
    memcpy(to, r.cur, 6);
    return RID_ROUTE_RELAYED;
}

// The Open Drone ID message (or pack) an advert carries in Remote ID's service data (UUID 0xFFFA,
// app code 0x0D), [n] its length; null when it carries none (or too short a one).
static const uint8_t* bleOdid(const uint8_t* adv, int len, int* n) {
    for (int i = 0; i + 1 < len; ) {
        uint8_t l = adv[i];
        if (!l || i + 1 + l > len) break;
        const uint8_t* s = adv + i + 1;   // s[0] = AD type
        if (s[0] == 0x16 && l >= 6 && s[1] == 0xFA && s[2] == 0xFF && s[3] == 0x0D) {
            *n = l - 5;                   // after the type, uuid(2), app code, msg counter
            return *n >= 25 ? s + 5 : nullptr;
        }
        i += 1 + l;
    }
    return nullptr;
}

// The message or pack [m] ([n] bytes) has a Basic ID naming a DroneScout bridge: its ping.
static bool odidDsPing(const uint8_t* m, int n) {
    if ((m[0] >> 4) == ODID_MESSAGETYPE_BASIC_ID) return ridDsName((const char*)m + 2, ODID_ID_SIZE);
    if ((m[0] >> 4) != ODID_MESSAGETYPE_PACKED || m[1] != ODID_MESSAGE_SIZE) return false;
    for (int k = 0; k < m[2] && 3 + (k + 1) * ODID_MESSAGE_SIZE <= n; k++) {
        const uint8_t* s = m + 3 + k * ODID_MESSAGE_SIZE;
        if ((s[0] >> 4) == ODID_MESSAGETYPE_BASIC_ID && ridDsName((const char*)s + 2, ODID_ID_SIZE)) return true;
    }
    return false;
}

bool ridDsBridgeAdvert(const uint8_t* adv, int len, const uint8_t mac[6]) {
    int n = 0;
    const uint8_t* m = bleOdid(adv, len, &n);
    if (!m) return false;
    if (odidDsPing(m, n)) {
        dsNote(mac);
        return true;
    }
    return dsKnown(mac);
}

int ridBleAdvert(const uint8_t* adv, int len, const uint8_t mac[6], int8_t rssi, uint8_t to[6], bool keep) {
    uint8_t own[6];
    if (!to) to = own;
    memcpy(to, mac, 6);
    int n = 0;
    const uint8_t* odid = bleOdid(adv, len, &n);
    if (!odid) return RID_ROUTE_OWN;
    memset(&bleUas, 0, sizeof(bleUas));
    if ((odid[0] & 0xF0) == (ODID_MESSAGETYPE_PACKED << 4))
        odid_message_process_pack(&bleUas, (uint8_t*)odid, n);
    else
        decodeOpenDroneID(&bleUas, (uint8_t*)odid);
    int route = relayRoute(mac, uasBasicId(bleUas), to);
    if (keep && route != RID_ROUTE_NONE) merge(to, rssi, RID_SRC_BLE, bleUas, route == RID_ROUTE_BRIDGE);
    return route;
}

// Recon Blue: a drone decoded elsewhere (the Recon's C5 on 5 GHz sends it as a
// Sky Spy JSON line over the board link). Loop context only (one shared buffer).
// [loc] / [sys]: the drone's own Location and System messages as Remote ID encodes them (25
// bytes each, the C5's DRONEX line), null when not sent: with them the fix keeps its time, speed,
// direction, heights and 1e-7 degree positions, and the System message its own; without, the
// line's numbers alone, as before (no fix time).
void ridInject(const uint8_t mac[6], int8_t rssi, const char* id, double lat, double lon, float alt,
               double plat, double plon, uint8_t idType, uint8_t src, const uint8_t* loc, const uint8_t* sys) {
    static ODID_UAS_Data u;
    memset(&u, 0, sizeof(u));
    if (id && id[0]) {
        u.BasicIDValid[0] = 1;
        strlcpy(u.BasicID[0].UASID, id, sizeof(u.BasicID[0].UASID));
        u.BasicID[0].IDType = (ODID_idtype_t)(idType <= ODID_IDTYPE_SPECIFIC_SESSION_ID ? idType : ODID_IDTYPE_NONE);
    }
    if (loc && decodeLocationMessage(&u.Location, (ODID_Location_encoded*)loc) == ODID_SUCCESS) {
        u.LocationValid = 1;
    } else if (lat != 0 || lon != 0) {
        memset(&u.Location, 0, sizeof(u.Location));
        u.LocationValid = 1;
        u.Location.Latitude = lat;
        u.Location.Longitude = lon;
        u.Location.AltitudeGeo = alt;
        u.Location.TimeStamp = -1;     // the C5's line has no fix time
    }
    if (sys && decodeSystemMessage(&u.System, (ODID_System_encoded*)sys) == ODID_SUCCESS) {
        u.SystemValid = 1;
    } else if (plat != 0 || plon != 0) {
        memset(&u.System, 0, sizeof(u.System));
        u.SystemValid = 1;
        u.System.OperatorLatitude = plat;
        u.System.OperatorLongitude = plon;
    }
    merge(mac, rssi, src == RID_SRC_BEACON ? RID_SRC_BEACON : RID_SRC_NAN, u);
}

// --- wire format (mesh body, little endian) ---------------------------------
// id3 rssi1 src1 has1 mac6 lat4 lon4 (1e-7 deg) altGeo2 altBaro2 height2 (m)
// speed2 (cm/s) vspeed2 (cm/s) dir2 (0.1 deg) status1 uaType1 idType1 opLoc1
// plat4 plon4 palt2 id20 opId20 desc23                                  = 109
// extension (RID_EXT_LEN): ver1 (=1) heightRef1 hAcc|vAcc<<4 1 bAcc|sAcc<<4 1
// fixTs2 (0.1 s after the UTC hour, 0xFFFF unknown) tsAcc1 cls1 catEU|classEU<<4 1
// areaCount2 areaRadius2 areaCeil2 areaFloor2 (m) sysTs4 opIdType1 idType2 1
// authType1 (0xFF none) id2 20                                          = 44
static void put16(uint8_t*& p, int32_t v) { *p++ = v & 0xFF; *p++ = (v >> 8) & 0xFF; }
static void put32(uint8_t*& p, int32_t v) { put16(p, v & 0xFFFF); put16(p, (v >> 16) & 0xFFFF); }
static int16_t clamp16(float v) { return v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)lroundf(v); }

static void encode(const Drone& d, const uint8_t selfId[3], uint8_t* b) {
    uint8_t* p = b;
    memcpy(p, selfId, 3); p += 3;
    *p++ = (uint8_t)d.rssi; *p++ = d.src; *p++ = d.has;
    memcpy(p, d.mac, 6); p += 6;
    put32(p, (int32_t)llround(d.lat * 1e7)); put32(p, (int32_t)llround(d.lon * 1e7));
    put16(p, clamp16(d.altGeo)); put16(p, clamp16(d.altBaro)); put16(p, clamp16(d.height));
    put16(p, (uint16_t)lroundf(d.speed * 100)); put16(p, clamp16(d.vspeed * 100)); put16(p, (uint16_t)lroundf(d.dir * 10));
    *p++ = d.status; *p++ = d.uaType; *p++ = d.idType; *p++ = d.opLocType;
    put32(p, (int32_t)llround(d.plat * 1e7)); put32(p, (int32_t)llround(d.plon * 1e7));
    put16(p, clamp16(d.palt));
    memset(p, 0, 20 + 20 + 23);
    memcpy(p, d.id, strnlen(d.id, 20)); p += 20;
    memcpy(p, d.opId, strnlen(d.opId, 20)); p += 20;
    memcpy(p, d.desc, strnlen(d.desc, 23)); p += 23;
    // extension
    memset(p, 0, RID_EXT_LEN);
    *p++ = 1;
    *p++ = d.heightRef;
    *p++ = (d.hAcc & 0x0F) | (d.vAcc << 4);
    *p++ = (d.bAcc & 0x0F) | (d.sAcc << 4);
    put16(p, d.fixTs < 0 ? 0xFFFF : (uint16_t)lroundf(d.fixTs * 10));
    *p++ = d.tsAcc;
    *p++ = d.cls;
    *p++ = (d.catEU & 0x0F) | (d.classEU << 4);
    put16(p, d.areaCount); put16(p, d.areaRadius);
    put16(p, clamp16(d.areaCeil)); put16(p, clamp16(d.areaFloor));
    put32(p, (int32_t)d.sysTs);
    *p++ = d.opIdType;
    *p++ = d.idType2;
    *p++ = d.authType;
    memcpy(p, d.id2, strnlen(d.id2, 20)); p += 20;
}

// The card log (recon_shell sd_log.cpp; weak, absent in other images): every report,
// this node's and the mesh's, whoever listens.
void sdlog_rid(const uint8_t* body) __attribute__((weak));

// A wire body (109 bytes, or with the extension): to the DASH app and the card, kept for the
// phone's catch-up when it is a catch (rb_detlog.h), and printed as one "RID {...}" line
// (rb_detlog.cpp formats it, so a replayed one reads the same).
// The mesh detect (md_bridge.cpp, meshbridge/ only; weak: absent elsewhere): every drone report this
// board prints, its own and the mesh's, offered to its Meshtastic link.
extern void md_on_drone(const uint8_t* body, int len) __attribute__((weak));

static void printBody(const uint8_t* b, int len) {
    if (md_on_drone) md_on_drone(b, len);
    dash_drone(b, len);
    if (sdlog_rid) sdlog_rid(b);
    detlogRid(b, len, isSerialConnected() && ridPrintOn());
}

// "AA:BB:CC:DD:EE:FF", as the DASH app and the detection lines write an address.
static void macText(const uint8_t m[6], char out[18]) {
    snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
}

// A wire body naming a DroneScout bridge: its ID, its text, its second ID (the extension's).
static bool bodyBridge(const uint8_t* b, int len) {
    return ridDsName((const char*)b + 46, 20) || ridDsName((const char*)b + 86, 23) ||
           (len >= RID_WIRE_LEN && b[RID_BODY_LEN] == 1 && ridDsName((const char*)b + RID_BODY_LEN + 24, 20));
}

// Each node's last printed report of each drone: who and which drone, a sum of what it said
// (its signal aside) and when. A repeat within RID_REPEAT_MS is not printed again.
#define RID_SEEN 16
static struct { uint8_t key[9]; uint32_t sum, ms; } seen[RID_SEEN];

static bool repeatOf(const uint8_t* b, int len, uint32_t now) {
    uint32_t h = 2166136261u;
    for (int i = 0; i < len; i++) {
        if (i == 3) continue;   // the signal: a repeat heard a little louder or softer is still one
        h = (h ^ b[i]) * 16777619u;
    }
    uint8_t key[9];
    memcpy(key, b, 3);
    memcpy(key + 3, b + 6, 6);
    int at = -1, old = 0;
    for (int i = 0; i < RID_SEEN; i++) {
        if (!memcmp(seen[i].key, key, 9)) { at = i; break; }
        if ((int32_t)(seen[i].ms - seen[old].ms) < 0) old = i;
    }
    if (at >= 0 && seen[at].sum == h && now - seen[at].ms < RID_REPEAT_MS) return true;
    if (at < 0) {
        at = old;
        memcpy(seen[at].key, key, 9);
    }
    seen[at].sum = h;
    seen[at].ms = now;
    return false;
}

void ridFromMesh(const uint8_t* body, int len) {
    if (len < RID_BODY_LEN) return;
    if (len > RID_WIRE_LEN) len = RID_WIRE_LEN;
    uint32_t now = millis();
    uint8_t self[3];
    meshSelfId(self);
    if (M && memcmp(body, self, 3)) {
        // another node's report of a drone we hear too: noted for the hold-back
        const uint8_t* mac = body + 6;
        portENTER_CRITICAL(&ridMux);
        for (int i = 0; i < RID_MAX; i++) {
            Drone& d = M->drones[i];
            if (d.used && !memcmp(d.mac, mac, 6)) {
                d.otherAt = now;
                d.otherRssi = (int8_t)body[3];
                break;
            }
        }
        portEXIT_CRITICAL(&ridMux);
    }
    // A DroneScout bridge's own Remote ID, as a node with older firmware reports it (a drone):
    // never on the DASH app's drones or the card's, an entry made of it before its name came
    // gone; printed and kept for the phone all the same, which makes the bridge of it.
    bool bridge = bodyBridge(body, len);
    if (repeatOf(body, len, now)) {
        if (!bridge) dash_drone(body, len);   // the DASH app's "last heard" moves on; the phone's line has it all
        return;
    }
    if (bridge) {
        char mac[18];
        macText(body + 6, mac);
        dash_drone_forget(mac);
        detlogRid(body, len, isSerialConnected() && ridPrintOn());
        return;
    }
    printBody(body, len);
}

// Copies: a drone report is best effort (no ack), so each one goes out again 150 ms later; one
// copy reaching the home is enough. The news of a drone whose fixes come a second or more apart
// goes out once more 150 ms after that: losing it loses a second of its path, not 400 ms. The
// copies go to the mesh alone: the phone has the report.
#define RID_COPIES      1
#define RID_COPIES_SLOW 2
#define RID_SLOW_MS     800UL
#define RID_COPY_MS     150UL
uint32_t ridLastSendMs = 0;   // a drone report went into the mesh queue (Sky-Spy hop logic)

static void sendDrone(const uint8_t *body) {
    meshSendDrone(body, RID_WIRE_LEN);
    ridLastSendMs = millis();
}

void ridLoop() {
    if (!M) {
        M = (RidMem*)heap_caps_calloc(1, sizeof(RidMem), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!M) return;
    }
    uint32_t now = millis();
    for (int i = 0; i < RID_MAX; i++) {
        if (!M->copyLeft[i] || (int32_t)(now - M->copyAt[i]) < 0) continue;
        portENTER_CRITICAL(&ridMux);
        bool bridge = M->drones[i].used && M->drones[i].bridge;
        portEXIT_CRITICAL(&ridMux);
        if (bridge) {   // a report from before its name: a DroneScout bridge's, not a drone's
            M->copyLeft[i] = 0;
            continue;
        }
        sendDrone(M->copyBody[i]);
        M->copyLeft[i]--;
        M->copyAt[i] = now + RID_COPY_MS;
    }
    uint8_t selfId[3];
    meshSelfId(selfId);
    for (int i = 0; i < RID_MAX; i++) {
        Drone snap;
        bool go = false, fresh = false, mesh = true, print = true;
        uint8_t copies = RID_COPIES;
        portENTER_CRITICAL(&ridMux);
        Drone& d = M->drones[i];
        if (d.used && now - d.seen > RID_EXPIRE_MS) d.used = false;
        // held back from the mesh: a louder node just reported it (and our full report is not
        // due). Only the mesh copy: the phone gets every fix this board heard as it comes, the
        // louder node's (relayed, later) beside it (the app puts them in order by their fix time).
        bool held = d.used && !d.bridge && now - d.otherAt < RID_REPORT_MS && d.otherRssi > d.rssi && now - d.meshAt < RID_FULL_MS && !d.fresh;
        // the mesh: news at most every RID_REPORT_MS, all of it every RID_FULL_MS, unless held back;
        // the phone (its line, the DASH screen, the card): every new fix as it comes (RID_PHONE_MS
        // apart at least), and all of it every RID_FULL_MS while the drone is heard. A mesh report
        // of what the phone already has is not printed again.
        bool meshDue = d.used && !held && ((d.news && now - d.meshAt >= RID_REPORT_MS) || (d.dirty && now - d.meshAt >= RID_FULL_MS));
        bool phoneDue = d.used && ((d.pnews && now - d.reported >= RID_PHONE_MS) ||
                                   (now - d.reported >= RID_FULL_MS && (int32_t)(d.seen - d.reported) > 0));
        if (meshDue || phoneDue) {
            fresh = d.fresh;
            if (meshDue) {
                if (d.news && (!d.newsAt || now - d.newsAt >= RID_SLOW_MS)) copies = RID_COPIES_SLOW;
                if (d.news) d.newsAt = now;
                d.news = d.dirty = false;
                d.meshAt = now;
            }
            if (phoneDue) {
                d.pnews = false;
                d.reported = now;
            }
            d.fresh = false;
            snap = d;
            go = true;
            mesh = meshDue;
            print = phoneDue;
            d.shown = !d.bridge;
        }
        portEXIT_CRITICAL(&ridMux);
        if (!go) continue;
        if (snap.bridge) {
            // a DroneScout bridge: a detection, never a drone (the DASH app's entry made of it
            // before its name came gone)
            char mac[18];
            macText(snap.mac, mac);
            if (snap.shown) dash_drone_forget(mac);
            rb_detection(mac, "FFFA", "DroneScout Bridge", snap.rssi, RID_FT_SVC, false);
            continue;
        }
        if (fresh) ridOnNewDrone();
        uint8_t body[RID_WIRE_LEN];
        encode(snap, selfId, body);
        if (print) printBody(body, RID_WIRE_LEN);
        if (!mesh) continue;
        sendDrone(body);
        memcpy(M->copyBody[i], body, RID_WIRE_LEN);
        M->copyLeft[i] = copies;
        M->copyAt[i] = now + RID_COPY_MS;
    }
}

uint8_t ridActive() {
    if (!M) return 0;
    uint32_t now = millis();
    uint8_t n = 0;
    for (int i = 0; i < RID_MAX; i++)
        if (M->drones[i].used && !M->drones[i].bridge && now - M->drones[i].seen < RID_EXPIRE_MS) n++;
    return n;
}
