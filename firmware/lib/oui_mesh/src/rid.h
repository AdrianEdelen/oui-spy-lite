// Drone Remote ID (ASTM F3411 / OpenDroneID) on every OUI-SPY node: the same
// decoding Sky-Spy does (WiFi beacon vendor IE, WiFi NAN action frames, BLE
// legacy adverts), merged per drone, printed as "RID {json}" and flooded over
// the mesh (MESH_T_DRONE) so the home hears every node's drones.
#pragma once
#include <Arduino.h>

#define RID_BODY_LEN 109   // mesh body after the 3-byte node id is included
// The rest of what Remote ID says (height reference, accuracies, fix time, EU class,
// operating area, a second ID, authentication), after the 109 bytes, as the fleet's nodes
// send it (ouispy-detector rid.h). It fills the same sealed frame size (192), so it costs no
// airtime; a node with older firmware reads the first 109 bytes and never sees it.
#define RID_EXT_LEN  44
#define RID_WIRE_LEN (RID_BODY_LEN + RID_EXT_LEN)

// Where a Bluetooth Remote ID advert's messages go (ridBleAdvert): a drone on its own address; a
// DroneScout bridge's own Remote ID (its ping: never a drone); a drone a bridge relays, kept under
// the address made from its ID (ridRelayAddr); nobody's yet (a bridge's message for a drone whose
// Basic ID has not come).
enum RidRoute : int { RID_ROUTE_NONE = -2, RID_ROUTE_BRIDGE = -1, RID_ROUTE_OWN = 0, RID_ROUTE_RELAYED = 1 };

// Producers (radio callbacks; heap-free).
void ridWifiFrame(const uint8_t* frame, int len, int8_t rssi);
// A Bluetooth advert [adv] from [mac]: its Remote ID's route (RidRoute), [to] (when given) the
// address its drone is kept under; kept as a drone report only with [keep] (the mesh not paused).
// An advert with no Remote ID is RID_ROUTE_OWN.
int ridBleAdvert(const uint8_t* adv, int len, const uint8_t mac[6], int8_t rssi, uint8_t to[6] = nullptr, bool keep = true);
// [adv] from [mac] is a DroneScout bridge's Remote ID: its ping (a Basic ID naming it), or any
// Remote ID from an address a ping came from this session (it relays every drone from that one).
// The Detector's Remote ID filter makes it a detection as the bridge, never a drone.
bool ridDsBridgeAdvert(const uint8_t* adv, int len, const uint8_t mac[6]);

// A drone decoded somewhere else (Recon Blue: the C5's 5 GHz reports). loop() only. idType: its
// ID's ODID type as the C5 read it (1 a serial; 0 when it did not say); src: the frame it came
// in, 0 a Wi-Fi beacon (its Remote ID, or a network named RID-<serial>), 1 a NAN frame.
void ridInject(const uint8_t mac[6], int8_t rssi, const char* id, double lat, double lon, float alt,
               double plat, double plon, uint8_t idType = 0, uint8_t src = 1,
               const uint8_t* loc = nullptr, const uint8_t* sys = nullptr);

// loop(): a drone's news as it comes, at most every 400 ms, and every 2 s with none (serial +
// mesh), expiry.
void ridLoop();

// Mesh: a drone report from another node (body = after the packet header: 109 bytes, or
// RID_WIRE_LEN with the extension). A node's repeat of its last report is printed once.
void ridFromMesh(const uint8_t* body, int len);

extern uint32_t ridLastSendMs;   // millis() of the last drone report queued for the mesh

// Number of drones heard in the last minute (telemetry). A DroneScout bridge is none.
uint8_t ridActive();

// A DroneScout bridge's own Remote ID (BlueMark's DroneScout ds110 with Relay ping on): the text
// [s] (at most [n] bytes) names it, on its letters alone ("DroneScout Bridge", "dronescout-bridge",
// "Drone Scout"), as the app matches it (data/odid.dart dsPing). The bridge: a detection
// ("DroneScout Bridge", service data FFFA) under its address, never a drone, never Sky Spy's beep
// or line, never the Detector's "Remote ID broadcast". The drones it relays from that same address
// (each one's messages after its Basic ID) stay drones, each under an address made from its ID
// (ridRelayAddr).
bool ridDsName(const char* s, size_t n);
// The address a drone a DroneScout bridge relays is kept under, made from its ID [id]: locally
// administered (02:...), the same for the same ID wherever it is heard; the app makes the same
// (data/odid.dart dsRelayAddr).
void ridRelayAddr(const char* id, uint8_t out[6]);
// Host hook (rb_mesh.cpp): print RID lines now (USB and the Bluetooth console).
bool ridPrintOn();
