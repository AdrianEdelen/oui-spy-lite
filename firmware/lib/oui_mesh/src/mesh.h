#pragma once
#include <Arduino.h>
#include <stdint.h>

// ================================
// Node Mesh (ESP-NOW Long Range)
// ================================
// Every node runs the same firmware; a config flag decides the role:
//   - remote node: detections are published into the mesh instead of MQTT
//   - home node:   receives mesh-wide detections and reports them via MQTT
// Packets are flooded with an (origin, seq) duplicate cache and a TTL hop
// limit, so any-to-any connectivity emerges without a peer table. ESP-NOW
// frames are vendor-specific action frames; every node enables the LR
// protocol on its STA interface. ESP-NOW itself goes out at the driver's
// default rate unless the build defines MESH_ESPNOW_LR_RATE (e.g.
// WIFI_PHY_RATE_LORA_250K) — a fleet-wide setting, all nodes alike.

struct MeshConfig {
    bool enabled;
    bool home;        // true = home node (MQTT uplink), false = remote node
    uint8_t channel;  // 1-11, must match on every node
    char key[64];     // fleet key: signs commands (empty = unauthenticated)
};

extern MeshConfig meshCfg;

void mesh_loadConfig();
void mesh_saveConfig();

// Fleet key. When set, every command this node sends is signed
// (HMAC-SHA256, with a persisted counter against replays), and it only
// obeys commands signed with the same key. Setting a new key forgets all
// remembered counters. Persists to NVS.
bool meshKeySet();
void meshSetKey(const char* key);
// The send counter (TLM "ktx"): the next signed command carries a higher one,
// never below the seconds since 2026-01-01 of the clock (mesh_txctr.h).
uint32_t meshKeyTxCtr();
// Lost nodes: their packets are dropped (not relayed) and reported as "DENIED {...}".
void meshSetDeny(const uint8_t* ids, uint8_t n);
// A GPS node's position, flooded to the home (printed there as POS {...}), naming the nodes riding
// with it (ride_core.h, RIDE_MAX at most): every board that reads it places them there too.
void meshSendPos(double lat, double lon, float acc, uint8_t sats, float spd, float crs,
                 const uint8_t (*riders)[3] = nullptr, uint8_t nRiders = 0);
uint8_t meshDenyCount();
uint32_t meshDeniedRx();

// Starts ESP-NOW on the mesh channel with the LR protocol enabled. Requires
// WiFi STA mode to be started already. Returns false on init failure.
bool mesh_init();
void mesh_deinit();

// True when the mesh is enabled and this node relays to peers instead of
// publishing MQTT itself (remote role).
bool meshIsRemoteUplink();

// Queue a LOCAL detection for mesh-wide delivery (never re-queue one that
// arrived over the mesh). Retried until a home acks it. loop() only.
// update = a signal update for a device still in view (flags bit1): no alert.
void meshQueueDetection(const char* mac, const char* ident, const char* desc,
                        int rssi, uint8_t dtype, bool wifiDomain, bool update = false,
                        const uint8_t* info = nullptr, uint8_t infoLen = 0);
// Give up the LOCAL detections of mac still waiting for a home's ack (a sensor whose someone went
// before the home heard of them: never delivered late, after they left). loop() only. How many.
int meshCancelDetections(const char* mac);

// Called when the radio is parked on the mesh channel (mesh RX possible).
void meshParkChannel();
// Called when something else owns the radio (WiFi sweep / MQTT STA window).
void meshUnparkChannel();
// The radio is on the mesh channel (parked), as the mesh knows it.
bool meshIsParked();
// Promiscuous mode is held by the mesh's own signal tap (it notes how loud each node's ESP-NOW
// frames are, on the mesh's channel), not by a capture: the radio share keeps the radio parked.
bool meshTapHolds();
// A capture asked for a channel (rb_wifi_set_channel): promiscuous mode is a capture's now.
void meshTapLetGo();
// Fleet-key encryption: whether it's on, and frames dropped as plaintext
// (not our fleet), failing authentication (wrong key / tampered) or replayed.
void meshEncStats(bool& on, uint32_t& dropPlain, uint32_t& dropAuth, uint32_t& dropReplay);
// ESP-NOW TX rate actually in force: "lr250k", "lr500k", "1m" (LR not
// built in) or "lr-failed" (the driver refused the LR rate).
const char* meshTxRateName();
// True while the mesh has work that justifies pausing BLE scanning: a
// command transfer, a listen window (replies owed/expected), a fresh
// detection. Unlike meshUrgent(), queued routine announces don't count.
bool meshNeedsAir();
// Keep the radio on the mesh channel (meshUrgent() true) for at least ms:
// used while commands go out and while this node owes a reply.
void meshHoldRadio(uint32_t ms);
// The main loop's WiFi sweep moved the radio to channel ch (any channel).
void meshNoteRadioChannel(uint8_t ch);
// Nodes heard on another channel than ours in the last 60 s, as a JSON
// array: [{"id","ch","last"}]. A healthy fleet has none.
void meshStraysJson(String& out);
// Tell the duty accounting whether a BLE scan shares the radio right now.
void meshSetBlePhase(bool scanning);
// Rolling 10 s: % of time parked on the mesh channel, and % parked while a
// BLE scan was also running (coexistence takes most of that airtime).
void meshDutyStats(uint8_t& parkPct, uint8_t& parkBlePct);

// loop()-context housekeeping: drain received packets (inject + relay),
// flush the TX queue, send periodic presence announcements, prune the node
// roster. Never call from an interrupt or driver callback.
void meshTick();

// Reliable detection delivery counters: first sends, retries, detections
// acked by a home, detections given up (no ack in 30 s / table overflow),
// and how many are still in flight.
void meshDeliveryStats(uint32_t& sent, uint32_t& retries, uint32_t& acked,
                       uint32_t& expired, uint8_t& pending);

// True while a fresh detection, queued frame or command transfer is waiting
// to go out: the WiFi sweep holds the mesh channel until it clears.
bool meshUrgent();

// Number of distinct mesh nodes heard from in the roster window.
uint8_t meshNodeCount();

// Link diagnostics for the heartbeat line: frames seen by the ESP-NOW
// callback vs queued/dropped, plus TX attempts and failures.
void meshStats(uint32_t& rxAll, uint32_t& rxQueued, uint32_t& rxDup,
               uint32_t& rxSelf, uint32_t& rxBad,
               uint32_t& txSent, uint32_t& txFail, uint32_t& txCbFail);

// Why the driver refused frames (txFail above): frames given up after three tries, refusals of
// a firmware update's frames, refusals of the others for want of buffer room (the radio busy),
// the last refusal's esp_err_t, and the seconds the counters have run (since boot or
// meshCountClear).
void meshTxWhy(uint32_t& dropped, uint32_t& update, uint32_t& noRoom, int32_t& lastErr, uint32_t& countedS);

// Every link counter above (and meshTxWhy's) back to 0, counting from now: the console's
// `meshcount clear`, the app's Fleet card.
void meshCountClear();

// Managed-flood relays: frames this node re-broadcast vs ones it held back
// because other nodes had already carried them.
extern uint32_t meshRelaySent, meshRelaySuppressed;

// Called from the promiscuous callback when an air frame carries our mesh
// magic — records RSSI for range testing (driver context, keep it cheap).
void meshSniffRssi(const uint8_t* mac, int8_t rssi);
// Freshest sniffed mesh RSSI within the last 10 s, 0 = silence.
int8_t meshLinkRssi();
// Link-LED truth: any frame from any node within the tight freshness
// window (~4.5 s). Stricter than the roster timeout so a dead peer's light
// goes dark quickly while management state (roster) rides the longer one.
bool meshLinkFresh();
// True while channel auto-heal is sweeping — the main loop suppresses the
// scan phase machine so nothing fights the per-channel dwell.
bool meshHealing();
// Allow/forbid channel auto-heal. The config-mode portal AP shares the radio
// in AP_STA, so a heal sweep would drag the AP across channels: the home's
// portal turns it off.
void meshSetHealAllowed(bool allowed);

// ================================
// Command channel (protocol v2)
// ================================
// The home node manages remotes over the same flood: commands are broadcast
// packets every node applies and relays; a staged-chunk protocol carries
// payloads larger than one ESP-NOW frame (filter lists), verified with a
// CRC32 before applying. Nodes answer with flooded acks so the home can
// count how many nodes applied a command, including ones it can't reach
// directly. With a fleet key set, commands are signed and verified.
//
// Commands (home -> all nodes):
#define MESH_CMD_AUDIO   1   // payload: u8 buzzerOn, u8 ledOn (live, persisted)
#define MESH_CMD_FILTERS 2   // payload: binary TargetFilter records; replaces the list (live)
#define MESH_CMD_REBOOT  3   // payload: none
#define MESH_CMD_SETCHAN 4   // payload: u8 channel 1-11 (NVS + reboot to apply)
// Remote management (v3 extension; older firmware acks these as rejected):
#define MESH_CMD_TARGET  5   // payload: u8 target[3], u8 innerCmd, inner payload.
                             // Only the node whose stable ID matches (000000 =
                             // every node) applies the inner command; others
                             // stay silent. SETCHAN is fleet-wide only.
#define MESH_CMD_STATUS  6   // payload: none. Node floods a STATUS packet (jittered).
#define MESH_CMD_IDENTIFY 7  // payload: u8 seconds, u8 flags (bit0 beep, bit1 light)
#define MESH_CMD_PRESET  8   // payload: u8 preset (0 axon, 1 meta, 2 ipro, 3 verkada); live
#define MESH_CMD_GETFILTERS 9      // payload: none. Node answers with FILTERS_REPORT.
#define MESH_CMD_FILTERS_REPORT 10 // payload: filter records (node -> home). Never
                                   // applied or acked; the home prints it.
#define MESH_CMD_FILTER_ADD 11     // payload: filter records merged into the list (live)
#define MESH_CMD_FILTER_DEL 12     // payload: filter records removed by (type, id) (live)
#define MESH_CMD_ALIAS 14          // payload: the node's new alias (0-32 plain ASCII, empty clears)
#define MESH_CMD_WIPE 17           // payload: "WIPE". Erase keys, settings, filters, logs and the firmware: unusable
#define MESH_CMD_DENY 18           // payload: n x 3-byte node ids (n may be 0): the lost-node list, replaces it
#define MESH_CMD_BLUECTL 19        // payload: a Recon mode verb line (ASCII, <= 120): fox/det/pcap/sniff ...; MESH.md
#define MESH_CMD_LOCATE 16         // payload: u8 mode: 0 stop, 1 one triple beep, 2 triple beeps until stopped
#define MESH_CMD_WARDRIVE 15       // payload: u8 255, u8 raw (255 keep), u16 le channel mask (0 keep); wardrive.h
// Filter edits ack with count = filters installed afterwards; status 1 when
// refused (invalid records, or the node would be left with no filters).
// Ack body (remote -> home): u8 cmd, u16 cmdId, u8 status, u8 count
// status: 0 = applied, 1 = rejected, 2 = fleet key mismatch, 3 = replayed

// Flood a STATUS packet: body = {selfId[3], data[len]} (len <= 200).
void meshSendStatus(const uint8_t* data, uint8_t len);

uint16_t meshNewCmdId();
// Floods payload in chunks, fed into the TX queue as it drains. Returns
// false when the mesh is down, another command is still going out, or the
// payload exceeds the staging buffer (4096 bytes, 4076 when signed).
bool meshQueueCommand(uint8_t cmd, uint16_t cmdId, const uint8_t* payload, uint16_t len);
// Queue an ack (flooded like detections).
void meshSendAck(uint8_t cmd, uint16_t cmdId, uint8_t status, uint8_t count);
// Number of successful acks received for cmdId (0 when unknown).
uint8_t meshCmdAckCount(uint16_t cmdId);
// Roster snapshot as JSON: {"nodes":[{id,role,last,pkts}...]}
void meshNodesJson(String& out);
// Frames still to send: TX queue plus command chunks not yet queued.
uint8_t meshTxPending();
// This node's stable ID (factory eFuse MAC tail) as 6 hex chars + NUL.
// Valid whether or not the mesh is running.
void meshSelfIdHex(char out[7]);
void meshSelfId(uint8_t out[3]);
void meshSendDrone(const uint8_t* body, uint8_t len);
// TALK (talk.cpp): a push-to-talk frame (talk_core.h's body) straight to the nodes in range (ttl 1,
// never relayed), sealed. False when the mesh is down or its TX queue is full (two slots are left
// for the mesh's own frames).
bool meshSendVoice(const uint8_t* body, uint8_t len);
// Implemented by TALK (weak: a build without it ignores the type): a voice frame heard, in loop
// context. body is talk_core.h's (after the node id).
void meshOnVoice(const uint8_t* nodeId, const uint8_t* body, uint8_t len) __attribute__((weak));
// The voice frames' time from esp_now_send to the send callback, per sealed size class (0: 64,
// 1: 128, 2: 192, 3: 250 bytes): count, mean and longest, microseconds. Reset clears them.
void meshVoiceAir(int cls, uint32_t* n, uint32_t* avgUs, uint32_t* maxUs);
void meshVoiceAirReset();
// TALK through the C5 (talk.cpp, link_proto.h LINK_T_TALK): a voice frame sealed for the C5 to send
// (into out, MESH_PKT_MAX bytes; its length, 0 when the mesh is down), a frame the C5 heard into the
// receive queue as if this radio had (false: the queue was full), and the signal of the frame being
// handled now (in meshOnVoice; dBm, 0 unknown). Loop context.
uint8_t meshSealVoice(const uint8_t* body, uint8_t len, uint8_t* out);
bool meshInjectFrame(const uint8_t* frame, uint8_t len, int8_t rssi, uint8_t ch);
#if defined(RB_DOOM) && RB_DOOM
// DOOM's matches (app_doom_air.cpp): packets of their own on a channel of their own, sent and heard by the C5, sealed
// as the mesh's frames are, under a key made of the fleet's for them alone: none passes for a frame of the mesh, nor
// one of those for them. The game's task alone calls these. meshDoomKey(true) makes the key from the fleet's as it is
// now; false: none is set, and nothing goes out (never in the clear). meshDoomKey(false) wipes it. Seal: n bytes into
// out, MESH_DOOM_MORE more than they were; open the other way. The length, 0 when it cannot be. meshDoomIs: such a
// frame, by how it begins.
#define MESH_DOOM_MOST 250
#define MESH_DOOM_MORE (2 + 12 + 8)
bool meshDoomKey(bool on);
int meshDoomSeal(const uint8_t* packet, int n, uint8_t* out);
int meshDoomOpen(const uint8_t* frame, int n, uint8_t* out);
bool meshDoomIs(const uint8_t* frame, int n);
#endif
// A USB link to a board next to this one (usb_link_core.h): the frames it heard or sent, into the
// receive queue as heard here (never relayed by this radio: that board carries them on the air); how
// many came; and the tap that hands every new frame this radio takes or sends (sealed, as on the
// air; never voice) to such a link. Loop context.
bool meshInjectUsbFrame(const uint8_t* frame, uint8_t len, int8_t rssi, uint8_t ch);
uint32_t meshUsbInjected();
typedef void (*mesh_frame_tap_t)(const uint8_t* frame, uint8_t len, int8_t rssi, uint8_t ch);
void meshSetFrameTap(mesh_frame_tap_t fn);
// Another protocol's frames on the mesh's radio (the sound key's: skey_link.cpp): fn sees every
// ESP-NOW frame first, in the Wi-Fi task, and takes it (true: the mesh never sees it) or leaves it.
// It only queues. NULL: none.
typedef bool (*mesh_raw_rx_t)(const uint8_t* data, int len);
void meshSetRawRx(mesh_raw_rx_t fn);
// The C5 hands back all it hears; only voice is taken from it (the rest this radio hears itself):
// how many others were let go.
uint32_t meshInjSkipped();
int8_t meshRxRssi();
// ...and when its receive callback queued it (micros()).
uint32_t meshRxUs();
// Implemented by TALK (weak): one of this node's own voice frames heard back by this radio (the C5
// sent it on the mesh's channel): how long the radio took, measured. Loop context.
void meshOnVoiceSelf(const uint8_t* body, uint8_t len) __attribute__((weak));
// CHAT (chat.cpp): a message out (its body after the node id; false: the queue is full, try again)
// and one heard (implemented there, weak here: a build without CHAT ignores the type).
bool meshSendChat(const uint8_t* body, uint8_t len, uint8_t ttl = 4);
// A node (id), or every node heard lately (null), heard straight (not relayed) within withinMs.
bool meshDirectRange(const uint8_t* id, uint32_t withinMs);
// A node (id) in the roster and heard (straight or relayed) within withinMs.
bool meshNodeHeard(const uint8_t* id, uint32_t withinMs);
void meshOnChat(const uint8_t* nodeId, const uint8_t* body, uint8_t len) __attribute__((weak));
// Implemented by CHAT (weak): a node heard under a newer boot than before (it restarted, and the
// keys it made in RAM went with it), in loop context, before the frame it came in is handled.
// Only with a fleet key (the boot comes inside the sealed frame).
void meshOnPeerRestart(const uint8_t* nodeId) __attribute__((weak));
// A mesh sensor's readings (sense_core.h): out (its whole body, the node id first: sense_pack;
// false when the mesh is down or its TX queue has no room), and heard, in loop context (body from
// the node id on; weak: a build that prints no SENSE lines still carries them on).
bool meshSendSense(const uint8_t* body, uint8_t len);
// The last SENSE packet again, the very same (mesh.cpp): its copies a moment apart, for a busy home.
bool meshResendSense();
void meshOnSense(const uint8_t* nodeId, const uint8_t* body, uint8_t len) __attribute__((weak));
// A radar's people as fast as it places them (sense_core.h TRACK, MESH_T_TRACK): out (its whole body, the
// node id first: sense_track_pack; ttl 1, never relayed, its own sequence; false when the mesh is down
// or its TX queue has no room to spare), the last one again (someone came or went), and heard, in loop
// context (body from the node id on; weak: a build that has no use for them drops them).
bool meshSendTrack(const uint8_t* body, uint8_t len);
bool meshResendTrack();
void meshOnTrack(const uint8_t* nodeId, const uint8_t* body, uint8_t len) __attribute__((weak));
bool meshSendWd(const uint8_t* body, uint8_t len);   // rb_wardrive.cpp's batches
void wdFromMesh(const uint8_t* body, int len);       // rb_wardrive.cpp: another wardriver's batch as WD lines
// Push everything pending in the TX queue immediately (used right before a
// command-triggered reboot so the ack actually leaves the radio). No-op
// unless the radio is parked on the mesh channel — see meshFlushTxNow.
void meshFlushTxNow();
// While true, meshTick's own flush does not wait for a frame on the air to finish before the next:
// one goes a pass (rbmesh_hurry: the Recon's MAP is moving). meshFlushTxNow always waits.
extern bool meshTxLeave;

// For mesh_ota.cpp: raw OTA frames and the bits of mesh state it needs.
void meshSelfIdBytes(uint8_t out[3]);
// A new random Wi-Fi address at every start (the STA's and the soft AP's; Bluetooth keeps its
// own). First thing in setup(), before any Wi-Fi starts. meshMacNow: this start's STA address,
// and whether it is the random one.
void meshMacPrivacyBoot();
bool meshMacNow(uint8_t out[6]);
bool meshSealed();                 // fleet key set and frames encrypted
uint8_t meshTxFree();
bool meshOtaSend(const uint8_t* body, uint8_t len, bool relay);
bool meshHomeHeard();              // the home is live in the roster
// Direct neighbors (heard first-hand in the last 20 s), 5 bytes each:
// id[3], rssi (i8, 0 = not measured yet), seconds since last heard.
uint8_t meshNeighbors(uint8_t* out, uint8_t max);

// Implemented in main.cpp — applies a complete, CRC-verified command payload
// in loop context. May reboot the node (filter push, reboot command).
void meshApplyCommand(uint8_t cmd, uint16_t cmdId, const uint8_t* payload, uint16_t len);

// Implemented in main.cpp — a STATUS packet arrived from another node.
void meshOnStatus(const uint8_t* nodeId, const uint8_t* data, uint8_t len);
// Implemented by the host — a GPS node's position arrived (Recon Blue: the
// DASH app's radar).
void meshOnPos(const uint8_t* nodeId, double lat, double lon, float acc, uint8_t sats);
// Implemented in main.cpp — a command ack arrived (any status), with the
// stable ID of the node that sent it.
void meshOnAck(const uint8_t* nodeId, uint8_t cmd, uint16_t cmdId, uint8_t status, uint8_t count);

// Implemented in main.cpp — bridge into the shared detection ring buffer so a
// mesh-originated detection gets the same alert/MQTT treatment as a local one.
void meshReport(const char* mac, const char* ident, const char* desc,
                int rssi, uint8_t dtype, bool wifi, bool update,
                const uint8_t* info = nullptr, uint8_t infoLen = 0);
