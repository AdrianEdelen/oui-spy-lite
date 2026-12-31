#include "mesh.h"
#include "rid.h"
#include <SPIFFS.h>   /* the Recon's data partition is SPIFFS: the Detector and Flock-You modes format it so */
#include <esp_spiffs.h>
#include "mesh_ota.h"
#include <esp_now.h>
#include <esp_wifi.h>
#include <WiFi.h>
#include <Preferences.h>
#include <rom/crc.h>
#include <string.h>
#include <esp_mac.h>
#include <mbedtls/md.h>
#include <mbedtls/gcm.h>
#include <mbedtls/sha256.h>
#include <esp_random.h>
#include <esp_heap_caps.h>
#include <esp_idf_version.h>
#include <soc/soc_caps.h>
#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console */
#include "mesh_txctr.h"
#include "ride_core.h"   /* the nodes riding with a board, in its POS frames */
#include "sense_core.h"  /* a mesh sensor's readings, MESH_T_SENSE */
#include "flood_core.h" /* the duplicate cache, the hop limit, the managed flood's relay */
#include <time.h>

// OUI SPY RECON BLUE: vendored from ouispy-detector src/mesh.cpp, wire
// identical. Local changes:
//  - NVS namespace "ouispy-mesh" (MESH_NVS) instead of "ouispy": Unified
//    Blue's Detector mode owns "ouispy" and clears it on factory reset.
//  - the boot counter's SPIFFS mirror mounts without formatting: the
//    partition is shared with modes that format it as SPIFFS.
//  - meshSelfId() reads the eFuse (as meshSelfIdHex does), valid before
//    mesh_init too.
//  - the fleet key's send counter never stands below the seconds since
//    2026 (mesh_txctr.h): a RESET ALL put it back at 0, a full NVS back
//    at its last save on every restart, and every node refused the
//    Recon's commands as replays.
//  - MESH_T_VOICE (14): TALK's push-to-talk frames (talk.cpp, talk_core.h),
//    ttl 1, never relayed, kept out of the duplicate cache (they carry their
//    own over and frame numbers; twenty a second would churn it for every
//    other kind); their time from esp_now_send to the send callback is kept
//    per sealed size (meshVoiceAir). Nodes without it ignore the type.
//  - MESH_T_SENSE (16): a mesh sensor's readings (sense_core.h), relayed and
//    handed to meshOnSense. Nodes without it ignore the type and do not
//    relay it.
//  - MESH_T_TRACK (17): a radar's people as fast as it places them
//    (sense_core.h TRACK), up to ten a second: ttl 1, never relayed, kept out
//    of the duplicate cache and off the origin's packet sequence (as TALK's
//    frames, they would churn the cache and wrap the sequence for every
//    other kind), handed to meshOnTrack. A copy is the same packet sealed
//    afresh, so it comes through again: the receiver keeps only the newest
//    of the radar's own sequence (sense_store.h). With its SENSE frames a
//    radar's counter moves about fourteen a second, so the replay window's 32
//    still takes a relayed frame of it about two seconds late. Nodes without
//    it ignore the type, but still mark it in their duplicate cache: its
//    header's sequence is one fixed byte (MESH_TRACK_SEQ), so there it is one
//    entry a radar a minute, not ten new ones a second crowding the rest out.
//  - ESP-IDF 5 (Arduino-ESP32 3.x, the sensor node's ESP32-C6): its ESP-NOW
//    callbacks' signatures. Arduino 2.0.17 (IDF 4.4) builds exactly as
//    before.
#define MESH_NVS "ouispy-mesh"
// This build's time, seconds since 1970 (rb_mesh.cpp, tools/build_stamp.py).
extern "C" const uint32_t FW_BUILD_UNIX;
// The role a node takes before one is saved. The Recon is the fleet's home
// (common.ini sets it true); a detector node defaults to remote.
#ifndef MESH_HOME_DEFAULT
#define MESH_HOME_DEFAULT false
#endif

// Serial-guard shared with main.cpp
extern bool isSerialConnected();

// ================================
// Packet layout (wire format, v3)
// ================================
//  0  magic[2]      'O' 'S'
//  2  version       3
//  3  type          1 = announce, 2 = detection, 3 = command, 4 = ack, 5 = bye
//  4  ttl           flood hop limit (relay only if > 1)
//  5  seq           origin-side rolling counter
//  6  origin[6]     MAC of the node that first produced the packet
// 12  body          ALWAYS starts with nodeId[3] — the factory eFuse MAC
//                  tail (stable across reboots; the roster and UI key on
//                  this, never on the randomized origin MAC), then per type:
//
// Announce body:  {u8 nodeId[3], u8 role, u8 channel}  (channel: the
//                  sender's mesh channel; older builds send no channel byte)
// Detection body: {u8 nodeId[3], i8 rssi, u8 dtype, u8 flags(bit0=wifi),
//                  char mac[18], char ident[18], char desc[40], u16 detId}
//                  detId (origin's detection counter) makes delivery
//                  reliable: the home acks it, the origin retries until
//                  acked, every node alerts once per (origin, detId).
// Det-ack body:   {u8 nodeId[3] (home), u8 origin[3], u16 detId}
// Command body:   {u8 nodeId[3], u8 cmd, u16 cmdId, u16 offset, u8 more,
//                  u32 crc32, data[]}  (crc covers the reassembled payload)
// Ack body:       {u8 nodeId[3], u8 cmd, u16 cmdId, u8 status, u8 count}
// Bye body:       {u8 nodeId[3], u8 reason}
// Status body:    {u8 nodeId[3], data[]}  (management reply, layout owned
//                  by main.cpp; flooded, ttl MESH_TTL)
//
// Encryption (fleet key set): EVERY frame is sealed whole — nothing of the
// layout above is visible on air:
//   frame     = nonce[12] | AES-256-GCM(plain) | tag[8]
//   plain     = len | u16 boot | u32 ctr | packet[len] | zero padding
//   frame len = 64, 128, 192 or 250 bytes (padded: announces, acks and
//               detections look alike)
// key   = SHA-256("OUISPY-MESH-ENC-v1" | fleet key); nonce = 12 random bytes
//         from the hardware RNG, fresh for every transmission (relays
//         re-seal, so a relayed copy shares no bytes with the original).
// boot/ctr belong to the frame's ORIGIN (boot counts up every boot in NVS)
// and feed a per-sender replay window. No magic, type, seq or node ID in
// the clear: a receiver recognises fleet frames by authenticating them.
#define MESH_MAGIC0   'O'
#define MESH_MAGIC1   'S'
#define MESH_VERSION  3
#define MESH_T_ANNOUNCE 1
#define MESH_T_DETECT   2
#define MESH_T_COMMAND  3
#define MESH_T_ACK      4
#define MESH_T_BYE      5
#define MESH_T_DETACK   7    // 6 is the esp-lr-mesh library's DATA_TO
#define MESH_T_STATUS   8
#define MESH_T_OTA      9    // firmware update session (mesh_ota.cpp)
#define MESH_T_NACK     10   // chunks a command transfer is missing (receiver -> sender)
#define MESH_T_DRONE    11   // Remote ID drone report (rid.cpp wire body), best effort
#define MESH_T_WD       13   // a wardriver's sightings, batched (rb_wardrive.cpp wire body, as ouispy-detector's wardrive.cpp), best effort
#define MESH_T_POS      12   // a GPS node's position: id(3) lat,lon i32 x1e7, acc dm u16, sats u8, spd dm/s u16, crs cdeg u16
#define MESH_T_VOICE    14   // TALK: a push-to-talk frame (talk_core.h body), ttl 1, never relayed
#define MESH_T_CHAT     15   // CHAT: a text message (chat_core.h body), to everyone or one node, relayed
#define MESH_T_SENSE    16   // a mesh sensor's readings (sense_core.h body: id, ver, seq, flags, text), best effort, relayed
#include "cpz_link.h"
#define MESH_T_CPZ      19   // addressed, authenticated Cardputer requests and replies
#define MESH_T_PLUTO    18   // id[3], center kHz LE32, span kHz LE16, 72 peak levels
#define MESH_T_TRACK    17   // a radar's people, fast (sense_core.h TRACK body), ttl 1, never relayed, no duplicate cache
#define MESH_TRACK_SEQ  0xFF // a TRACK frame's header sequence, always (older firmware marks it in its duplicate cache)
#define MESH_SEAL_NONCE 12
#define MESH_SEAL_TAG   8
#define MESH_SEAL_INNER 7      // len + u16 boot + u32 ctr ahead of the packet
static const uint8_t kSealSizes[] = { 64, 128, 192, 250 };   // padded frame sizes
#define MESH_TTL        5    // hop budget: origin + up to 4 relays
#define MESH_HDR_LEN    12
#define MESH_MIN_LEN    (MESH_HDR_LEN + 3)   // header + nodeId: every packet has both
#define MESH_PKT_MAX    250
#define MESH_BODY       MESH_HDR_LEN
#define MESH_DETECT_LEN (MESH_HDR_LEN + 3 + 1 + 1 + 1 + 18 + 18 + 40)   // legacy, no detId
#define MESH_DETECT_ID_LEN (MESH_DETECT_LEN + 2)
#define MESH_DETACK_LEN (MESH_HDR_LEN + 3 + 3 + 2)
#define MESH_CMD_MIN    (MESH_HDR_LEN + 3 + 1 + 2 + 2 + 1 + 4)
#define MESH_ACK_LEN    (MESH_HDR_LEN + 3 + 1 + 2 + 1 + 1)
#define MESH_BYE_LEN    (MESH_HDR_LEN + 3 + 1)
#define MESH_NACK_LEN   (MESH_HDR_LEN + 3 + 3 + 2 + 4)   // requester, sender, cmdId, missing mask
#define MESH_NACK_QUIET_MS 1200   // transfer silent this long with holes: ask for them
#define MESH_NACK_TRIES    6
#define MESH_CMD_CHUNK  180
#define MESH_STAGE_MAX  4096
#define MESH_STAGE_CHUNKS ((MESH_STAGE_MAX + MESH_CMD_CHUNK - 1) / MESH_CMD_CHUNK)   // 23
#define MESH_STAGE_GAP_MS 60000UL

// Signed commands (fleet key): the wire cmd byte carries MESH_CMD_SIGNED and
// the reassembled payload ends in {u32 counter, u8 tag[16]}. Nodes without
// the key (or older firmware) see an unknown command and refuse it.
#define MESH_CMD_SIGNED   0x80
#define MESH_SIG_TAG_LEN  16
#define MESH_SIG_LEN      (4 + MESH_SIG_TAG_LEN)
#define MESH_KEYCTR_SLOTS 8

#define MESH_TXQ_SIZE   8    // deep queues blast too many frames at once when
                             // a window opens and wedge the driver (fails +
                             // RX silence) — 8 caps the per-flush burst
#define MESH_TXQ_RESERVE 2   // slots a command transfer leaves free for
                             // announces, acks and relays
#define MESH_RXQ_SIZE   24   // retries + relays arrive in bursts; TALK's frames twice (the C5 hands them back)
#define MESH_SEEN_SIZE  32
#define MESH_SEEN_TTL_MS    60000UL
#define MESH_ROSTER_SIZE    8
#define MESH_ROSTER_TIMEOUT 8000UL    // management view: who can be managed
#define MESH_LIGHT_TIMEOUT_MS 4500UL  // link LED: freshest last-heard window
#define MESH_ANNOUNCE_MS    1500UL
#define MESH_ANNOUNCE_LONE_MS 1500UL
#define MESH_BURST_LEN      8
#define MESH_BURST_GAP_MS   120
#define MESH_CH_MIN 1
#define MESH_CH_MAX 11

MeshConfig meshCfg = { false, false, 6, "" };

// ================================
// Reliable detection delivery
// ================================
// The origin keeps each detection here and resends it (fresh seq, so relays
// forward it again) until a home node acks it or MESH_DET_GIVEUP_MS passes.
// The sweep visits the mesh channel every ~300 ms (main.cpp), so early
// retries are tight; gaps grow and carry jitter so they never lock onto a
// peer's cycle. With no home in the roster (or when this node IS the home)
// nobody acks, so a detection goes out MESH_DET_BLIND times instead,
// spanning more than a peer's longest off-channel stretch.
#define MESH_DET_PENDING   12
#define MESH_DET_GIVEUP_MS 30000UL
#define MESH_DET_BLIND     4
#define MESH_DET_SEEN      32
#define MESH_DET_SEEN_TTL_MS 120000UL
static const uint16_t kDetRetryMs[] = { 90, 90, 100, 110, 130, 160, 200, 300, 500, 800, 1200, 2000, 3000 };
// Device intel (devinfo.h TLV) rides after detId; nodes from before it ignore
// bytes past MESH_DETECT_ID_LEN. 98 + 120 still fits the largest sealed frame.
#define MESH_DET_INFO_MAX 120
struct MeshPendDet { bool used; uint16_t detId; uint8_t body[MESH_DETECT_ID_LEN - MESH_HDR_LEN];
                     uint8_t info[MESH_DET_INFO_MAX]; uint8_t infoLen;
                     uint32_t firstAt, nextAt; uint8_t tries; };
/* pendDet, rxQ, stageBuf, outBuf and relayPend are in PSRAM, allocated once by
 * meshAllocBuffers() at the start of mesh_init(): about 18 KB that sat in internal
 * RAM, which Bluetooth and Wi-Fi need. Only tasks touch them (the shell loop, and the
 * ESP-NOW receive callback in the Wi-Fi task), never an ISR or DMA, and nothing reads
 * them before mesh_init(): every reader checks meshStarted or is the receive callback
 * mesh_init() registers. They stay allocated after mesh_deinit(). */
static bool meshAllocBuffers();
static MeshPendDet *pendDet;                       /* [MESH_DET_PENDING] */
static uint16_t detCounter = 0;
struct MeshDetSeen { uint8_t origin[3]; uint16_t detId; uint32_t ts; bool live; };
static MeshDetSeen detSeen[MESH_DET_SEEN];
static uint32_t detSent = 0, detRetries = 0, detAcked = 0, detExpired = 0, detEvicted = 0;

static bool meshStarted = false;
static uint16_t encBoot = 0;   // encryption nonce epoch (NVS, +1 per boot)
static uint32_t encCtr = 0;    // frames sealed this boot
static void encSetup();
static bool meshLrRateOk = false;   // ESP-NOW really transmitting at the LR rate
static volatile bool txInflight = false;   // a frame is on the air, awaiting its send callback
static bool meshParked = false;
static uint8_t selfMac[6] = {0};
static uint8_t selfId[3] = {0};   // factory MAC tail — the stable node ID
static uint8_t meshSeq = 0;

// (origin, seq) duplicate cache — drops re-flooded copies within the TTL
// window. Our own packets never need an entry: the receive path drops
// anything carrying our origin MAC before the cache is consulted.
static FloodSeen seenCache[MESH_SEEN_SIZE];   // flood_core.h

// TX queue: loop-context only (meshQueueDetection / command pump / relay /
// acks), so no locking.
static uint8_t txQ[MESH_TXQ_SIZE][MESH_PKT_MAX];
static uint8_t txLen[MESH_TXQ_SIZE];
static uint8_t txKind[MESH_TXQ_SIZE];   // the packet's type, read before it was sealed

// TALK's frames on the air: esp_now_send to the send callback (the driver's wait for the
// channel, coexistence with Bluetooth, the frame's own time at the LR rate), per sealed size.
static volatile uint32_t voiceSentUs = 0;
static volatile int8_t voiceCls = -1;   // the class of the voice frame in flight, -1 none
static volatile uint32_t voiceAirN[4], voiceAirSum[4], voiceAirMax[4];
static int8_t sealClass(uint8_t len) { return len <= 64 ? 0 : len <= 128 ? 1 : len <= 192 ? 2 : 3; }
static uint8_t txHead = 0, txTail = 0, txCount = 0;

// RX ring: filled from the ESP-NOW recv callback (WiFi driver task), drained
// in meshTick — same portMUX pattern as the detection ring in main.cpp.
static uint8_t (*rxQ)[MESH_PKT_MAX];               /* [MESH_RXQ_SIZE], PSRAM (pendDet) */
static uint8_t rxLen[MESH_RXQ_SIZE];
static uint8_t rxChan[MESH_RXQ_SIZE];   // radio channel when each frame arrived
static uint8_t rxFrom[MESH_RXQ_SIZE][6];  // transmitter: the neighbor (origin or relay) we heard
static int8_t rxRssi[MESH_RXQ_SIZE];     // its signal, when the radio that heard it said (the C5's, TALK); 0 unknown
static uint32_t rxUs[MESH_RXQ_SIZE];     // micros() when it was queued (the receive callback)
static int8_t curRxRssi = 0;             // the frame being handled now (meshRxRssi)
static uint32_t curRxUs = 0;             // ...and when it came (meshRxUs)

// The channel the radio is on right now (0 = unknown, e.g. an MQTT STA
// window). Frames heard on any OTHER channel than the mesh's come from a
// node parked somewhere else, caught while our sweep passed its channel:
// they must not count as a link. Treating them as one hid split fleets —
// the roster flapped, and heal never ran because the stray frames kept
// resetting its silence timer.
static volatile uint8_t radioCh = 0;

// Stray sightings: nodes heard on a channel other than ours.
#define MESH_STRAY_SLOTS 4
struct MeshStray { uint8_t id[3]; uint8_t ch; uint8_t role; uint32_t ts; };
static MeshStray strays[MESH_STRAY_SLOTS];

// The channel each node last stated in its announces. Its other frames carry
// no channel, and the radio channel they arrived on lies when they leaked in
// from a channel nearby (a node a few metres away on 4 is heard on 7) or came
// in during a Wi-Fi scan. Counted as links they kept a split fleet looking
// joined: the roster flapped (joined, offline, joined) and neither heal nor
// the fleet follow below ever ran, so the Recon sat on 7 beside a fleet on 4.
// A node whose last announce put it on another channel is a stray, whatever
// the radio was on.
#define MESH_STATED_SLOTS  12
#define MESH_STATED_TTL_MS 60000UL
struct MeshStated { uint8_t id[3]; uint8_t ch; uint8_t hits; uint32_t first, ts; };
static MeshStated stated[MESH_STATED_SLOTS];

// Fleet follow: a remote alone on its channel joins the fleet where the fleet
// is. Two or more nodes announcing the same other channel within the window
// (sealed with our fleet key, so they are ours), or one announcing it for
// MESH_FLEET_ONE_MS, is the fleet. Heal alone could not do this: it only
// sweeps while the radio is free, and leaked frames kept resetting it.
#define MESH_FLEET_WINDOW_MS 30000UL
#define MESH_FLEET_ONE_MS    10000UL
#define MESH_FLEET_QUIET_MS  10000UL   // no link on our own channel for this long first

// Remote fast-follow: a remote that hears the HOME announcing on another
// channel moves there (the home is the fleet's channel anchor and never
// heals on its own). Needs repeated sightings so one odd frame can't move it.
#define MESH_FOLLOW_HITS     3
#define MESH_FOLLOW_WINDOW_MS 15000UL
static uint8_t  followCh = 0, followHits = 0;
static uint32_t followFirstAt = 0, homeLinkedAt = 0;
static uint8_t rxHead = 0, rxTail = 0, rxCount = 0;
static portMUX_TYPE rxMux = portMUX_INITIALIZER_UNLOCKED;

// Roster of other nodes, keyed by the STABLE nodeId (never the MAC).
struct MeshNode { uint8_t id[3]; uint32_t lastSeen; uint8_t role; uint32_t pkts; bool live; uint8_t mac[6];
                 uint32_t lastDirect; };   // last frame straight from it (not relayed): a link
static MeshNode roster[MESH_ROSTER_SIZE];

// Ack counters for the last few command batches (successful acks only).
struct MeshAck { uint16_t cmdId; uint8_t count; };
static MeshAck acks[4];

// Command reassembly staging. Chunks always start on a 180-byte boundary,
// so completeness is tracked per chunk: a partial slot can never pass for a
// received one. The transfer stays open until every chunk up to the final
// one is in (or the gap timeout), so a final chunk that overtakes an earlier
// one on a relay path no longer kills it.
static uint8_t *stageBuf;            // [MESH_STAGE_MAX], PSRAM (pendDet)
static uint32_t stageChunks = 0;     // bit k = chunk k received
static uint16_t stageCmdId = 0;
static uint8_t  stageCmd = 0;
static uint8_t  stageOrigin[3] = {0};
static uint32_t stageLastChunk = 0;
static bool     stageActive = false;
static bool     stageHaveFinal = false;
static uint16_t stageTotal = 0;
static uint32_t stageCrc = 0;

// Transfers already applied, so a sender's late resend can't apply twice.
struct MeshDone { uint8_t origin[3]; uint16_t cmdId; uint32_t ts; bool live; };
static MeshDone doneCache[4];

// Outgoing command transfer: chunks are fed into the TX queue as it drains,
// so one command can carry the full 4096-byte staging size without ever
// deepening the queue.
static uint8_t *outBuf;              // [MESH_STAGE_MAX], PSRAM (pendDet)
static uint16_t outLen = 0, outOff = 0, outCmdId = 0;
static uint8_t  outCmd = 0;
static uint32_t outCrc = 0;
static bool     outActive = false;
// Selective repeat: a receiver missing chunks after the rounds names them in
// a NACK, and the sender (which still holds outBuf) sends just those.
// Broadcast frames have no link-layer retry and a burst loses random chunks
// (BLE coexistence, a busy loop pass), so rounds alone often never filled
// every gap of a big transfer (a 33-filter report is 8 chunks).
static uint32_t outResendMask = 0;
static uint32_t outDoneAt = 0;          // last round finished (NACKs honored for 30 s)

// Command repeat rounds. Every node time-slices its radio (WiFi sweep, BLE
// scan, mesh window), so a command sent once only lands if the receiver is
// on the mesh channel at that moment — in scanning mode most single-shot
// commands simply vanished. A transfer now goes out in several rounds
// spread over ~4 s (longer than a receiver's sweep cycle); receivers drop
// rounds of a command they already applied (doneRecently, plus an RTC copy
// that survives the reboot a REBOOT/FILTERS/PRESET command causes). Big
// transfers repeat less so they don't hog the channel.
static const uint16_t kCmdRoundGapMs[] = { 150, 250, 350, 450, 600, 800, 1000 };
static uint8_t  outRepeatLeft = 0, outRoundIdx = 0;
static uint32_t outRepeatAt = 0;

// Listen window: after sending a command (or while owing a reply) the node
// keeps its radio on the mesh channel, without BLE, so the answers coming
// back aren't lost to a BLE scan (coexistence gives it ~2/3 of the air).
static uint32_t listenUntil = 0;

// Acks go out three times (receivers would otherwise miss them the same
// way); the commander counts and reports each node's ack once.
#define MESH_ACK_COPIES 3
struct MeshAckRep { bool used; uint8_t body[5]; uint8_t left; uint32_t nextAt; };
static MeshAckRep ackRep[4];
struct MeshAckSeen { uint8_t node[3]; uint16_t cmdId; uint32_t ts; };
static MeshAckSeen ackSeen[16];

// Fleet key replay protection: highest counter accepted per commander, and
// this node's own send counter. Both persist across reboots; the send
// counter also never stands below the time (mesh_txctr.h).
struct MeshKeyCtr { uint8_t id[3]; uint32_t ctr; };
static MeshKeyCtr keyCtr[MESH_KEYCTR_SLOTS];
static uint32_t keyTxCtr = 0;

// RSSI sniffing: the promiscuous callback (sweep phases) sees every frame
// with rx_ctrl, including our own ESP-NOW broadcasts — signal strength is
// recorded here keyed by nodeId for range diagnostics and the UI JSON.
#define MESH_SNIFF_SLOTS 8
static uint8_t  sniffMac[MESH_SNIFF_SLOTS][6];   // origin MAC (clear header; the node ID may be encrypted)
static int8_t   sniffRssi[MESH_SNIFF_SLOTS];
static uint32_t sniffTs[MESH_SNIFF_SLOTS];

static unsigned long lastAnnounce = 0;
static uint8_t burstRemaining = 0;
static unsigned long burstNextAt = 0;
static volatile uint32_t sendFailures = 0;

// Channel auto-heal: a node that has heard nothing for a while (e.g. its
// channel setting was corrupted by an interrupted NVS write, or the fleet
// moved) sweeps the mesh channels listening for mesh traffic, adopts the
// channel it finds the fleet on, and persists it. Without this, a channel
// mismatch is a silent permanent partition.
static bool healActive = false;
static uint8_t healCh = MESH_CH_MIN;
static unsigned long healStepAt = 0;
static unsigned long lastTrafficAt = 0;
#define MESH_HEAL_AFTER_MS   120000UL
#define MESH_HEAL_DWELL_MS   3000UL

bool meshHealing() { return healActive; }
static bool healAllowed = true;
void meshSetHealAllowed(bool allowed) {
    healAllowed = allowed;
    if (!allowed && healActive) {
        // Abort a sweep already in progress and go back to the configured
        // channel, or the portal AP would keep following the sweep.
        healActive = false;
        if (meshStarted) {
            esp_wifi_set_channel(meshCfg.channel, WIFI_SECOND_CHAN_NONE);
            meshParked = true;
        }
        lastTrafficAt = millis();
    }
}

// Link diagnostics — surfaced in the heartbeat line.
volatile uint32_t meshRxAll = 0, meshRxQueued = 0, meshRxDup = 0,
                meshRxSelf = 0, meshRxBad = 0, meshRxShort = 0;
volatile uint32_t meshTxSent = 0, meshTxFail = 0, meshTxCbFail = 0;
// Why the driver refused frames (meshTxFail counts every refused esp_now_send): frames given up
// after their three tries (never sent); refusals of a firmware update's frames (MESH_T_OTA);
// of the other frames, refusals for want of buffer room (ESP_ERR_ESPNOW_NO_MEM: the one radio
// busy with Bluetooth, or a long run of frames queued), the rest being meshTxFail less those
// two; the last refusal's code; and when the counters began (millis() at meshCountClear, 0 =
// boot).
static volatile uint32_t meshTxDrop = 0, meshTxFailMem = 0, meshTxFailOta = 0;
static volatile int32_t meshTxLastErr = 0;
static volatile uint32_t meshCountSince = 0;

void meshStats(uint32_t& rxAll, uint32_t& rxQueued, uint32_t& rxDup,
               uint32_t& rxSelf, uint32_t& rxBad,
               uint32_t& txSent, uint32_t& txFail, uint32_t& txCbFail) {
    rxAll = meshRxAll; rxQueued = meshRxQueued; rxDup = meshRxDup;
    rxSelf = meshRxSelf; rxBad = meshRxBad;
    txSent = meshTxSent; txFail = meshTxFail; txCbFail = meshTxCbFail;
}

void meshTxWhy(uint32_t& dropped, uint32_t& update, uint32_t& noRoom, int32_t& lastErr, uint32_t& countedS) {
    dropped = meshTxDrop; update = meshTxFailOta; noRoom = meshTxFailMem; lastErr = meshTxLastErr;
    countedS = (millis() - meshCountSince) / 1000;
}

void meshCountClear() {
    meshRxAll = meshRxQueued = meshRxDup = meshRxSelf = meshRxBad = meshRxShort = 0;
    meshTxSent = meshTxFail = meshTxCbFail = 0;
    meshTxDrop = meshTxFailMem = meshTxFailOta = 0;
    meshTxLastErr = 0;
    meshCountSince = millis();
}

// True while this node has something time-critical to put on the air: a
// detection younger than MESH_URGENT_MS still awaiting delivery, queued
// frames, or a command transfer. The sweep holds the mesh channel while
// it is set, so the frame meets the receiver's next mesh visit instead of
// waiting for this node's own schedule to come round.
#define MESH_URGENT_MS 1500UL
static bool meshRelaysPending();
bool meshUrgent() {
    if (!meshStarted) return false;
    if (txCount > 0 || outActive || outRepeatLeft || outResendMask || meshRelaysPending()) return true;
    if ((int32_t)(listenUntil - millis()) > 0) return true;
    uint32_t now = millis();
    for (int i = 0; i < MESH_DET_PENDING; i++) {
        if (pendDet[i].used && now - pendDet[i].firstAt < MESH_URGENT_MS) return true;
    }
    return false;
}

void meshDeliveryStats(uint32_t& sent, uint32_t& retries, uint32_t& acked,
                       uint32_t& expired, uint8_t& pending) {
    sent = detSent; retries = detRetries; acked = detAcked;
    expired = detExpired + detEvicted;
    pending = 0;
    if (!pendDet) return;                          /* mesh never started: nothing pending */
    for (int i = 0; i < MESH_DET_PENDING; i++) if (pendDet[i].used) pending++;
}

void meshSniffRssi(const uint8_t* mac, int8_t rssi) {
    static const uint8_t zero[6] = {0};
    uint32_t now = millis();
    int slot = -1, empty = -1;
    for (int i = 0; i < MESH_SNIFF_SLOTS; i++) {
        if (memcmp(sniffMac[i], mac, 6) == 0) { slot = i; break; }
        if (empty < 0 && memcmp(sniffMac[i], zero, 6) == 0) empty = i;
    }
    if (slot < 0) slot = empty;
    if (slot < 0) {
        uint32_t oldest = 0xFFFFFFFF;
        for (int i = 0; i < MESH_SNIFF_SLOTS; i++) {
            if (sniffTs[i] < oldest) { oldest = sniffTs[i]; slot = i; }
        }
    }
    memcpy(sniffMac[slot], mac, 6);
    sniffRssi[slot] = rssi;
    sniffTs[slot] = now;
}

/* The Recon's S3 runs no promiscuous capture of its own (its Wi-Fi scanning is on the C5),
 * so nothing ever measured how loud each node is (the Mesh pages read RSSI 0). While no
 * mode holds promiscuous mode, the mesh takes it and notes the signal of ESP-NOW frames
 * only (vendor action, Espressif): neighbours' beacons would push
 * the nodes out of the few slots. A mode that starts its own capture takes it over; it
 * comes back when that mode stops. */
static void rssiTapCb(void* buf, wifi_promiscuous_pkt_type_t type) {
    if (type != WIFI_PKT_MGMT) return;
    const wifi_promiscuous_pkt_t* pkt = (const wifi_promiscuous_pkt_t*)buf;
    const uint8_t* f = pkt->payload;
    int len = pkt->rx_ctrl.sig_len;
    if (len < 28 || f[0] != 0xD0) return;                              /* action frames */
    if (f[24] != 0x7F || f[25] != 0x18 || f[26] != 0xFE || f[27] != 0x34) return;   /* ESP-NOW */
    meshSniffRssi(f + 10, (int8_t)pkt->rx_ctrl.rssi);
}

/* Promiscuous mode is the tap's: it turned it on, and no capture has asked for a channel since
 * (meshTapLetGo). The radio share (rb_mesh.cpp, radio_share.h) takes the tap for no capture: it
 * listens on the mesh's own channel, and the radio stays there. */
static bool tapHolds = false;

static void rssiTapTick() {
    static uint32_t last;
    uint32_t now = millis();
    if (now - last < 5000) return;
    last = now;
    bool on = false;
    if (esp_wifi_get_promiscuous(&on) != ESP_OK || on) return;    /* a mode's capture runs */
    /* the filter stays at its default (all): a mode that starts its capture after this and
     * sets no filter of its own (Sky Spy) must see every frame; this callback drops the rest */
    esp_wifi_set_promiscuous_rx_cb(rssiTapCb);
    esp_wifi_set_promiscuous(true);
    tapHolds = true;
}

bool meshTapHolds() {
    bool on = false;
    if (esp_wifi_get_promiscuous(&on) != ESP_OK || !on) tapHolds = false;   /* let go: whoever turns it on next is a capture */
    return tapHolds;
}

void meshTapLetGo() { tapHolds = false; }

int8_t meshLinkRssi() {
    uint32_t now = millis();
    int8_t best = 0;
    uint32_t bestTs = 0;
    for (int i = 0; i < MESH_SNIFF_SLOTS; i++) {
        if (!sniffTs[i]) continue;
        if (now - sniffTs[i] > 10000) continue;
        if (sniffTs[i] > bestTs) { bestTs = sniffTs[i]; best = sniffRssi[i]; }
    }
    return best;
}

// ================================
// NVS persistence
// ================================
static void keyCtrSave() {
    Preferences p;
    p.begin(MESH_NVS, false);
    p.putBytes("mk_rx", keyCtr, sizeof(keyCtr));
    p.end();
}

// A board moving here from the detector's firmware (Sky-Spy and the other node images are the same
// code: their namespace is "ouispy") keeps its place in the fleet. The first time this build finds
// nothing of its own, it takes that firmware's mesh settings: on or off, home or remote, the
// channel, the fleet key, and the counters with it. The boot epoch matters most: one below the
// last the fleet heard from this board reads as a replay on every node. The key never leaves the
// board, and the old settings stay where they are (that firmware flashed back finds them).
static void mesh_takeOldConfig() {
    Preferences n;
    bool mine = false;
    if (n.begin(MESH_NVS, true)) {           // read-only: false when the namespace was never made
        mine = n.isKey("mesh_en") || n.isKey("mesh_key") || n.isKey("mk_boot");
        n.end();
    }
    if (mine) return;
    Preferences o;
    if (!o.begin("ouispy", true)) return;
    if (!o.isKey("mesh_en") && !o.isKey("mesh_key")) {
        o.end();
        return;
    }
    bool en = o.getBool("mesh_en", false);
    bool home = o.getBool("mesh_home", false);
    uint8_t ch = o.getUChar("mesh_ch", 6);
    String key = o.getString("mesh_key", "");
    uint32_t tx = o.getULong("mk_tx", 0);
    bool hasBoot = o.isKey("mk_boot");
    uint16_t boot = o.getUShort("mk_boot", 0);
    static MeshKeyCtr rx[MESH_KEYCTR_SLOTS];
    size_t nrx = o.getBytesLength("mk_rx") == sizeof(rx) ? o.getBytes("mk_rx", rx, sizeof(rx)) : 0;
    o.end();
    if (!n.begin(MESH_NVS, false)) return;
    n.putBool("mesh_en", en);
    n.putBool("mesh_home", home);
    n.putUChar("mesh_ch", ch);
    n.putString("mesh_key", key);
    if (tx) n.putULong("mk_tx", tx);
    if (hasBoot) n.putUShort("mk_boot", boot);
    if (nrx == sizeof(rx)) n.putBytes("mk_rx", rx, sizeof(rx));
    n.end();
    if (isSerialConnected())
        Serial.printf("[MESH] the detector firmware's mesh settings taken over: %s, %s, channel %u, fleet key %s\n",
                      en ? "on" : "off", home ? "home" : "remote", ch, key.length() ? "kept" : "none");
}

void mesh_loadConfig() {
    mesh_takeOldConfig();
    Preferences p;
    p.begin(MESH_NVS, true);
    meshCfg.enabled = p.getBool("mesh_en", false);
    meshCfg.home    = p.getBool("mesh_home", MESH_HOME_DEFAULT);
    meshCfg.channel = (uint8_t)p.getUChar("mesh_ch", 6);
    String key = p.getString("mesh_key", "");
    strlcpy(meshCfg.key, key.c_str(), sizeof(meshCfg.key));
    memset(keyCtr, 0, sizeof(keyCtr));
    if (p.getBytesLength("mk_rx") == sizeof(keyCtr)) p.getBytes("mk_rx", keyCtr, sizeof(keyCtr));
    keyTxCtr = mesh_txctr_start(p.getULong("mk_tx", 0), FW_BUILD_UNIX);
    p.end();
    // Encryption nonce epoch: counts up every boot (and is saved first), so
    // (boot, frame counter) never repeats even though the counter restarts.
    // It is half of every AES-GCM nonce: it MUST move forward on every boot.
    // It is kept in NVS and mirrored in a SPIFFS file; the boot value is
    // the larger of the two plus one, written to both, so a full NVS (a big
    // filter list once filled it: boots reused the counter, every frame read
    // as a replay and nonces repeated) can no longer stall it.
    {
        Preferences w;
        w.begin(MESH_NVS, false);
        bool haveNvs = w.isKey("mk_boot");
        uint16_t nv = w.getUShort("mk_boot", 0);
        uint16_t fv = 0;
        bool haveFile = false;
        /* SPIFFS, like the modes on this partition: mounted as LittleFS it read
         * as corrupted on every boot (the modes format it SPIFFS), so the
         * counter was never mirrored. Never formatted here (4 MB of SPIFFS
         * takes tens of seconds at boot): until a mode has formatted it, NVS
         * alone keeps the counter. A mode started before the mesh (the saved
         * mode after a restart, and at every power-up on the OUI SPY board)
         * has it mounted already: then it stays mounted. Unmounted under the
         * Detector or Flock-You, every session save after failed, and their
         * autosave tried again on every pass, each failure printed (and sent
         * to the phone). */
        bool wasMounted = esp_spiffs_mounted(NULL);
        bool haveFs = wasMounted || SPIFFS.begin(false);
        if (haveFs) {
            File f = SPIFFS.open("/mk_boot", "r");
            if (f) { haveFile = f.read((uint8_t*)&fv, 2) == 2; f.close(); }
        }
        uint16_t base = (!haveNvs && !haveFile) ? (uint16_t)(esp_random() & 0x7FFF)
                      : (!haveFile ? nv : !haveNvs ? fv : ((int16_t)(fv - nv) > 0 ? fv : nv));
        encBoot = (uint16_t)(base + 1);
        bool okNvs = w.putUShort("mk_boot", encBoot) == 2;
        w.end();
        bool okFile = false;
        File f = haveFs ? SPIFFS.open("/mk_boot", "w") : File();
        if (f) { okFile = f.write((const uint8_t*)&encBoot, 2) == 2; f.close(); }
        if (haveFs && !wasMounted) SPIFFS.end();     // Recon Blue: the modes mount this partition themselves
        if (!okNvs && !okFile && isSerialConnected()) {
            Serial.println("[MESH] WARNING: boot counter could not be saved anywhere (NVS and file system)");
        }
        encCtr = 0;
    }
    encSetup();
    // One radio, two interfaces: in AP_STA the AP beacon follows the STA
    // channel, so a mesh channel of 12-13 would drag the portal AP onto a
    // band many client devices can't even see. Clamp the fleet to
    // universally visible channels.
    if (meshCfg.channel < MESH_CH_MIN || meshCfg.channel > MESH_CH_MAX) meshCfg.channel = 6;
}

void mesh_saveConfig() {
    Preferences p;
    p.begin(MESH_NVS, false);
    p.putBool("mesh_en", meshCfg.enabled);
    p.putBool("mesh_home", meshCfg.home);
    p.putUChar("mesh_ch", meshCfg.channel);
    p.putString("mesh_key", meshCfg.key);
    p.end();
}

bool meshKeySet() { return meshCfg.key[0] != 0; }
uint32_t meshKeyTxCtr() { return keyTxCtr; }

// ---------------------------------------------------------------- deny list
// Nodes reported lost: everything from them is dropped before it is processed or relayed,
// and seeing one is reported ("DENIED {..}") so the dashboard can raise the alarm. Kept in
// NVS; replaced as a whole by MESH_CMD_DENY from the dashboard.
#define DENY_MAX 32
static uint8_t denyIds[DENY_MAX][3];
static uint8_t denyN = 0;
static bool denyLoaded = false;
static uint32_t denyRx = 0;

static void denyLoad() {
    denyLoaded = true;
    Preferences p;
    p.begin("mesh", true);
    size_t n = p.getBytesLength("deny");
    if (n && n % 3 == 0 && n <= sizeof(denyIds)) {
        p.getBytes("deny", denyIds, n);
        denyN = n / 3;
    }
    p.end();
}

void meshSetDeny(const uint8_t* ids, uint8_t n) {
    if (n > DENY_MAX) n = DENY_MAX;
    memcpy(denyIds, ids, n * 3);
    denyN = n;
    denyLoaded = true;
    Preferences p;
    p.begin("mesh", false);
    if (n) p.putBytes("deny", denyIds, n * 3);
    else p.remove("deny");
    p.end();
}

uint8_t meshDenyCount() { if (!denyLoaded) denyLoad(); return denyN; }
uint32_t meshDeniedRx() { return denyRx; }

static bool meshDenied(const uint8_t* id) {
    if (!denyLoaded) denyLoad();
    for (uint8_t i = 0; i < denyN; i++)
        if (!memcmp(denyIds[i], id, 3)) return true;
    return false;
}

void meshSetKey(const char* key) {
    if (strncmp(meshCfg.key, key, sizeof(meshCfg.key)) == 0) return;
    strlcpy(meshCfg.key, key, sizeof(meshCfg.key));
    // A new key starts a new trust epoch: forget every commander's counter
    // so a re-provisioned home (counter back at 0) is accepted again.
    memset(keyCtr, 0, sizeof(keyCtr));
    keyCtrSave();
    mesh_saveConfig();
    encSetup();   // traffic is (re)keyed immediately
}

bool meshIsRemoteUplink() { return meshCfg.enabled && !meshCfg.home; }

// ================================
// Dedup cache + roster
// ================================
// Returns true if this (origin, seq) was already handled within the TTL —
// i.e. the caller must drop the packet. Otherwise claims a slot and returns
// false. The whole table is searched for a hit before any slot is claimed,
// so a fresh entry stored behind a free or expired slot is still found.
static bool meshSeen(const uint8_t* origin, uint8_t seq, uint32_t now) {
    return flood_seen(seenCache, MESH_SEEN_SIZE, origin, seq, now, MESH_SEEN_TTL_MS);
}

// How many other copies of a frame have been heard (0 = only the first).
static uint8_t meshSeenCopies(const uint8_t* origin, uint8_t seq) {
    return flood_copies(seenCache, MESH_SEEN_SIZE, origin, seq);
}

// Returns true only when the ID claimed a NEW roster slot (a genuine join) —
// the caller answers with a burst so both sides' link LEDs light at the
// same moment instead of waiting for the next announce timer. The role is
// only ever taken from an announce: other packet types refresh presence
// without touching it.
static bool meshRosterUpdate(const uint8_t* id, bool hasRole, uint8_t role, uint32_t now) {
    int empty = -1;
    for (int i = 0; i < MESH_ROSTER_SIZE; i++) {
        if (roster[i].live && memcmp(roster[i].id, id, 3) == 0) {
            roster[i].lastSeen = now;
            if (hasRole) roster[i].role = role;
            roster[i].pkts++;
            return false;
        }
        if (!roster[i].live && empty < 0) empty = i;
    }
    int slot = empty;
    if (slot < 0) {  // full: steal the stalest
        uint32_t oldestAge = 0;
        for (int i = 0; i < MESH_ROSTER_SIZE; i++) {
            uint32_t age = now - roster[i].lastSeen;
            if (slot < 0 || age > oldestAge) { oldestAge = age; slot = i; }
        }
    }
    if (slot < 0) return false;
    memcpy(roster[slot].id, id, 3);
    roster[slot].lastSeen = now;
    roster[slot].role = hasRole ? role : 0xFF;
    roster[slot].pkts = 1;
    roster[slot].live = true;
    if (isSerialConnected()) {
        if (!hasRole) {
            Serial.printf("[MESH] node %02X%02X%02X joined\n", id[0], id[1], id[2]);
        } else {
            Serial.printf("[MESH] node %02X%02X%02X joined (%s)\n",
                          id[0], id[1], id[2], role ? "home" : "remote");
        }
    }
    return true;
}

uint8_t meshNodeCount() {
    uint32_t now = millis();
    uint8_t n = 0;
    for (int i = 0; i < MESH_ROSTER_SIZE; i++) {
        if (roster[i].live && now - roster[i].lastSeen < MESH_ROSTER_TIMEOUT) n++;
    }
    return n;
}

// Link LED truth: any frame heard from any node within the light window.
// Kept tighter than the roster timeout so a dead peer's LED goes dark
// ~4.5 s after the last frame instead of riding the management timeout.
bool meshLinkFresh() {
    uint32_t now = millis();
    for (int i = 0; i < MESH_ROSTER_SIZE; i++) {
        if (roster[i].live && now - roster[i].lastSeen < MESH_LIGHT_TIMEOUT_MS) return true;
    }
    return false;
}

// Nodes heard first-hand in the last 20 s: {id[3], rssi, age s} each.
// The dashboard draws the mesh's real links from every node's list.
uint8_t meshNeighbors(uint8_t* out, uint8_t max) {
    uint32_t now = millis();
    uint8_t n = 0;
    for (int i = 0; i < MESH_ROSTER_SIZE && n < max; i++) {
        const MeshNode& r = roster[i];
        if (!r.live || !r.lastDirect || now - r.lastDirect > 20000) continue;   // gone quiet: link down
        int8_t rssi = 0;
        for (int s = 0; s < MESH_SNIFF_SLOTS; s++) {
            if (sniffTs[s] && memcmp(sniffMac[s], r.mac, 6) == 0 && (int32_t)(now - sniffTs[s]) < 60000) { rssi = sniffRssi[s]; break; }
        }
        uint32_t age = (now - r.lastDirect) / 1000;
        uint8_t* o = out + n * 5;
        memcpy(o, r.id, 3);
        o[3] = (uint8_t)rssi;
        o[4] = (uint8_t)(age > 255 ? 255 : age);
        n++;
    }
    return n;
}

void meshNodesJson(String& out) {
    uint32_t now = millis();
    out = "{\"nodes\":[";
    bool first = true;
    for (int i = 0; i < MESH_ROSTER_SIZE; i++) {
        if (!roster[i].live || now - roster[i].lastSeen >= MESH_ROSTER_TIMEOUT) continue;
        if (!first) out += ",";
        first = false;
        const MeshNode& n = roster[i];
        const char* role = (n.role == 0xFF) ? "unknown" : (n.role ? "home" : "remote");
        int8_t rssi = 0;
        for (int s = 0; s < MESH_SNIFF_SLOTS; s++) {
            if (memcmp(sniffMac[s], n.mac, 6) == 0 && now - sniffTs[s] < 10000) {
                rssi = sniffRssi[s];
                break;
            }
        }
        char idHex[7];
        snprintf(idHex, sizeof(idHex), "%02X%02X%02X", n.id[0], n.id[1], n.id[2]);
        out += "{\"id\":\"" + String(idHex) +
               "\",\"role\":\"" + role +
               "\",\"last\":" + String((now - n.lastSeen) / 1000) +
               ",\"pkts\":" + String(n.pkts) +
               ",\"rssi\":" + String(rssi) + "}";
    }
    out += "]}";
}

// ================================
// Packet builders
// ================================
static uint8_t meshBuildHeader(uint8_t* out, uint8_t type, uint8_t ttl) {
    out[0] = MESH_MAGIC0;
    out[1] = MESH_MAGIC1;
    out[2] = MESH_VERSION;
    out[3] = type;
    out[4] = ttl;
    out[5] = meshSeq++;
    memcpy(out + 6, selfMac, 6);
    return MESH_HDR_LEN;
}

static uint8_t meshBuildBodyId(uint8_t* out) {
    memcpy(out, selfId, 3);
    return 3;
}

// ================================
// TX queue
// ================================
// ================================
// Encryption (fleet key)
// ================================
static mbedtls_gcm_context encGcm;
static bool encReady = false;
static uint32_t encDropPlain = 0, encDropAuth = 0, encDropReplay = 0;
// Replay window per sender: highest (boot, ctr) seen + a 32-frame bitmap
// for frames that arrive slightly out of order (relays, repeat copies).
struct MeshReplay { uint8_t id[3]; uint16_t boot; uint32_t top; uint32_t bits; uint32_t ts; uint32_t ok; };
// A sender with nothing accepted for this long starts a fresh window: it was
// reflashed or reset and its boot counter may have gone back (a wiped NVS
// draws a random one, older half the time). Rejected frames kept its slot
// warm, so it was refused until this node rebooted (the home dropped a Recon
// for 16 h, 72k "replays"). A live sender keeps its window: its old frames
// are still refused.
#define REPLAY_RESET_MS 120000UL
static MeshReplay replayWin[12];

static void encSetup() {
    if (encReady) { mbedtls_gcm_free(&encGcm); encReady = false; }
    memset(replayWin, 0, sizeof(replayWin));
    if (!meshCfg.key[0]) return;
    uint8_t k[32];
    mbedtls_sha256_context sh;
    mbedtls_sha256_init(&sh);
    mbedtls_sha256_starts(&sh, 0);
    mbedtls_sha256_update(&sh, (const unsigned char*)"OUISPY-MESH-ENC-v1", 18);
    mbedtls_sha256_update(&sh, (const unsigned char*)meshCfg.key, strlen(meshCfg.key));
    mbedtls_sha256_finish(&sh, k);
    mbedtls_sha256_free(&sh);
    mbedtls_gcm_init(&encGcm);
    encReady = mbedtls_gcm_setkey(&encGcm, MBEDTLS_CIPHER_ID_AES, k, 256) == 0;
    memset(k, 0, sizeof(k));
}

// Relay context: a relayed frame keeps its ORIGIN's boot/ctr (the replay
// windows downstream key on the origin), only the nonce is fresh.
static bool sealRelay = false;
static uint16_t curBoot = 0;
static uint32_t curCtr = 0;

// Seal packet[len] into out (a whole frame). Returns the frame length, 0 if
// the packet is too big to seal.
static uint8_t encSeal(const uint8_t* packet, uint8_t len, uint8_t* out) {
    uint8_t inner = 0;
    for (uint8_t sz : kSealSizes) {
        if (len + MESH_SEAL_INNER + MESH_SEAL_NONCE + MESH_SEAL_TAG <= sz) { inner = sz - MESH_SEAL_NONCE - MESH_SEAL_TAG; break; }
    }
    if (!inner) return 0;
    uint8_t plain[MESH_PKT_MAX];
    memset(plain, 0, inner);
    uint16_t boot = sealRelay ? curBoot : encBoot;
    uint32_t ctr  = sealRelay ? curCtr  : ++encCtr;
    plain[0] = len;
    memcpy(plain + 1, &boot, 2);
    memcpy(plain + 3, &ctr, 4);
    memcpy(plain + MESH_SEAL_INNER, packet, len);
    esp_fill_random(out, MESH_SEAL_NONCE);
    if (mbedtls_gcm_crypt_and_tag(&encGcm, MBEDTLS_GCM_ENCRYPT, inner, out, MESH_SEAL_NONCE,
                                  nullptr, 0, plain, out + MESH_SEAL_NONCE,
                                  MESH_SEAL_TAG, out + MESH_SEAL_NONCE + inner) != 0) return 0;
    return inner + MESH_SEAL_NONCE + MESH_SEAL_TAG;
}

// Sliding-window replay check for (sender, boot, ctr); records it if fresh.
static bool replayFresh(const uint8_t* id, uint16_t boot, uint32_t ctr, uint32_t now) {
    int slot = -1, oldest = 0;
    for (int i = 0; i < 12; i++) {
        if (replayWin[i].ts && memcmp(replayWin[i].id, id, 3) == 0) { slot = i; break; }
        if (replayWin[i].ts < replayWin[oldest].ts) oldest = i;
    }
    if (slot < 0) {   // first frame from this sender since we booted / rekeyed
        slot = oldest;
        memcpy(replayWin[slot].id, id, 3);
        replayWin[slot].boot = boot;
        replayWin[slot].top = ctr;
        replayWin[slot].bits = 1;
        replayWin[slot].ts = now ? now : 1;
        replayWin[slot].ok = now;
        return true;
    }
    MeshReplay& w = replayWin[slot];
    w.ts = now ? now : 1;
    if (now - w.ok > REPLAY_RESET_MS) {                       // silent that long: start over
        bool rebooted = boot != w.boot;
        w.boot = boot; w.top = ctr; w.bits = 1; w.ok = now;
        if (rebooted && meshOnPeerRestart) meshOnPeerRestart(id);
        return true;
    }
    if ((int16_t)(boot - w.boot) < 0) return false;          // an older boot session
    if (boot != w.boot) {                                     // it rebooted: CHAT's keys with it go
        w.boot = boot; w.top = ctr; w.bits = 1; w.ok = now;
        if (meshOnPeerRestart) meshOnPeerRestart(id);
        return true;
    }
    if (ctr > w.top) {
        uint32_t shift = ctr - w.top;
        w.bits = (shift >= 32) ? 1 : ((w.bits << shift) | 1);
        w.top = ctr;
        w.ok = now;
        return true;
    }
    uint32_t back = w.top - ctr;
    if (back >= 32 || (w.bits & (1UL << back))) return false;
    w.bits |= (1UL << back);
    w.ok = now;
    return true;
}

// frame -> packet (into out). Fails on a wrong key / tampering, a malformed
// inside or a replay. boot/ctr of the origin are returned for relaying.
static bool encOpen(const uint8_t* frame, uint8_t flen, uint8_t* out, uint8_t& len,
                    uint16_t& boot, uint32_t& ctr, uint32_t now) {
    if (flen < MESH_SEAL_NONCE + MESH_SEAL_TAG + MESH_SEAL_INNER + MESH_MIN_LEN) return false;
    uint8_t inner = flen - MESH_SEAL_NONCE - MESH_SEAL_TAG;
    uint8_t plain[MESH_PKT_MAX];
    if (mbedtls_gcm_auth_decrypt(&encGcm, inner, frame, MESH_SEAL_NONCE, nullptr, 0,
                                 frame + MESH_SEAL_NONCE + inner, MESH_SEAL_TAG,
                                 frame + MESH_SEAL_NONCE, plain) != 0) {
        encDropAuth++;   // not ours: another fleet's key, another ESP-NOW device, or tampered
        return false;
    }
    len = plain[0];
    if (len < MESH_MIN_LEN || len > inner - MESH_SEAL_INNER) return false;
    memcpy(&boot, plain + 1, 2);
    memcpy(&ctr, plain + 3, 4);
    memcpy(out, plain + MESH_SEAL_INNER, len);
    if (out[0] != MESH_MAGIC0 || out[1] != MESH_MAGIC1 || out[2] != MESH_VERSION) return false;
    return true;
}

void meshEncStats(bool& on, uint32_t& dropPlain, uint32_t& dropAuth, uint32_t& dropReplay) {
    on = encReady;
    dropPlain = encDropPlain;
    dropAuth = encDropAuth;
    dropReplay = encDropReplay;
}

// Every frame goes through here: with a fleet key it is sealed on the way
// into the queue (relays included — they re-seal with a fresh nonce).
// Every new frame this radio takes or sends, as it went over the air (sealed on a sealed fleet), for
// a USB link to a board next to it (mesh.h meshSetFrameTap). Never TALK's voice. Loop context.
static volatile mesh_frame_tap_t meshFrameTap = nullptr;
void meshSetFrameTap(mesh_frame_tap_t fn) { meshFrameTap = fn; }

static bool meshTxPush(const uint8_t* pkt, uint8_t len) {
    if (txCount >= MESH_TXQ_SIZE) return false;
    txKind[txHead] = len > 3 ? pkt[3] : 0;
    if (encReady) {
        len = encSeal(pkt, len, txQ[txHead]);
        if (!len) return false;
    } else {
        memcpy(txQ[txHead], pkt, len);
    }
    txLen[txHead] = len;
    txHead = (txHead + 1) % MESH_TXQ_SIZE;
    txCount++;
    return true;
}

// Feed the next chunks of the outgoing command into the TX queue, leaving
// MESH_TXQ_RESERVE slots for announces, acks and relays. Chunk k carries
// bytes [180k, 180k+180); the final chunk carries the CRC of the payload.
static uint16_t meshPushChunk(uint16_t off);
static void meshPumpCommand() {
    if (!outActive && outRepeatLeft && (int32_t)(millis() - outRepeatAt) >= 0) {
        outOff = 0;            // next round: the whole transfer again
        outActive = true;
        outRepeatLeft--;
    }
    while (outActive && txCount < MESH_TXQ_SIZE - MESH_TXQ_RESERVE) {
        uint16_t chunkLen = meshPushChunk(outOff);
        bool more = (outOff + chunkLen) < outLen;
        outOff += chunkLen;
        if (!more) {
            outActive = false;
            if (outRepeatLeft) {
                outRepeatAt = millis() + kCmdRoundGapMs[min((int)outRoundIdx, 6)] + random(0, 80);
                outRoundIdx++;
            } else {
                outDoneAt = millis();
            }
        }
    }
    // Rounds done: resend only the chunks a receiver said it is missing.
    while (!outActive && !outRepeatLeft && outResendMask &&
           txCount < MESH_TXQ_SIZE - MESH_TXQ_RESERVE) {
        uint8_t k = (uint8_t)__builtin_ctz(outResendMask);
        outResendMask &= ~(1UL << k);
        uint32_t off = (uint32_t)k * MESH_CMD_CHUNK;
        if (off < outLen) meshPushChunk((uint16_t)off);
    }
}

// Chunk at `off` of the outgoing transfer into the TX queue; returns its length.
static uint16_t meshPushChunk(uint16_t off) {
    uint16_t chunkLen = min((uint16_t)MESH_CMD_CHUNK, (uint16_t)(outLen - off));
    bool more = (off + chunkLen) < outLen;
    uint8_t pkt[MESH_PKT_MAX];
    uint8_t n = meshBuildHeader(pkt, MESH_T_COMMAND, MESH_TTL);
    n += meshBuildBodyId(pkt + n);
    pkt[n++] = outCmd;
    pkt[n++] = (uint8_t)(outCmdId & 0xFF);
    pkt[n++] = (uint8_t)(outCmdId >> 8);
    pkt[n++] = (uint8_t)(off & 0xFF);
    pkt[n++] = (uint8_t)(off >> 8);
    pkt[n++] = more ? 1 : 0;
    uint32_t crc = more ? 0 : outCrc;
    memcpy(pkt + n, &crc, 4); n += 4;
    if (chunkLen > 0) { memcpy(pkt + n, outBuf + off, chunkLen); n += chunkLen; }
    meshTxPush(pkt, n);
    return chunkLen;
}

// Receiver side: ask `sender` for the chunks of transfer `cmdId` in `mask`.
static void meshSendNack(const uint8_t* sender, uint16_t cmdId, uint32_t mask) {
    uint8_t pkt[MESH_NACK_LEN];
    uint8_t n = meshBuildHeader(pkt, MESH_T_NACK, MESH_TTL);
    n += meshBuildBodyId(pkt + n);
    memcpy(pkt + n, sender, 3); n += 3;
    pkt[n++] = (uint8_t)(cmdId & 0xFF);
    pkt[n++] = (uint8_t)(cmdId >> 8);
    memcpy(pkt + n, &mask, 4); n += 4;
    meshTxPush(pkt, n);
}

// Sender side: a NACK for our last transfer.
static void meshOnNack(const uint8_t* body) {
    uint16_t id = body[6] | (body[7] << 8);
    uint32_t mask;
    memcpy(&mask, body + 8, 4);
    if (id != outCmdId || outLen == 0 || outActive || outRepeatLeft ||
        (int32_t)(millis() - outDoneAt) > 30000) return;
    uint16_t chunks = (outLen + MESH_CMD_CHUNK - 1) / MESH_CMD_CHUNK;
    if (chunks < 32) mask &= (1UL << chunks) - 1;
    if (!mask) return;
    outResendMask |= mask;
    meshHoldRadio(3000);
    if (isSerialConnected()) {
        Serial.printf("[MESH] resending chunks %08lX of transfer %u on request\n", (unsigned long)mask, id);
    }
}

// Flush the TX queue — ONLY while the radio is parked on the mesh channel.
// Sending while a WiFi sweep owns the radio (or mid channel hop) fails at
// the driver level. Packets wait for the next BLE phase; the loop calls
// this every pass, so the delay is at most one phase (~2.2 s). A frame the
// driver rejects (typically a BLE coexistence collision) gets exactly one
// retry next flush instead of vanishing.
static void meshPumpDetections(uint32_t now);
static void meshAckRepeatTick(uint32_t now);
static void meshRelayTick(uint32_t now);
static uint32_t txSentMs = 0;              // when the frame on the air went to the driver
bool meshTxLeave = false;                  // mesh.h: the Recon's MAP is moving

// leave: a frame still going out is left to finish and the next pass sends the next one. Waited for
// here it held the loop up to 25 ms a frame, and the MAP stood still under a finger.
#if defined(BOARD_OUISPY_RECON) && defined(MESH_ESPNOW_LR_RATE) && !defined(BOARD_OUISPY_XIAO)
// Stock Pi Wi-Fi delivers only unicast replies. A direct, sealed CPZ
// announcement requests one 1 Mbps response, bound to its random challenge.
// IDF 4 has one rate per interface. Drain the radio before changing it,
// and never drain the fleet queue until the original rate is restored.
#define RECON_CPZ_RATE
static struct {
    bool pending, standard;
    uint8_t mac[6], token[8];
    uint32_t asked, sent;
} cpz;
// A locally attached operator can test the downlink independently of Pi TX.
// Only the fixed, encrypted home announcement can be queued.
bool meshCpzCheck(const uint8_t *request) {
    const uint32_t now = millis();
    if (!meshCfg.home || !encReady || !meshParked || cpz.pending || cpz.standard ||
        (request[0]&1) || (cpz.sent && now-cpz.sent < 1000)) return false;
    memcpy(cpz.mac, request, 6);
    memcpy(cpz.token, request+6, 8);
    cpz.asked = now;
    cpz.pending = true;
    return true;
}
static bool cpzRestore() {
    if (!cpz.standard) return true;
    if (txInflight && millis()-txSentMs < 40) return false;
    if (esp_wifi_config_espnow_rate(WIFI_IF_STA, (wifi_phy_rate_t)MESH_ESPNOW_LR_RATE) != ESP_OK)
        return false;
    esp_now_del_peer(cpz.mac);
    cpz.standard = false;
    meshLrRateOk = true;
    return true;
}
static void cpzReply() {
    if (!cpz.pending || !meshParked || !meshLrRateOk || txCount || cpz.standard) return;
    if (txInflight && millis()-txSentMs < 40) return;
    cpz.pending = false;
    if (!meshCfg.home || !encReady || millis()-cpz.asked > 1200) return;
    uint8_t pkt[28], frame[MESH_PKT_MAX];
    uint8_t n = meshBuildHeader(pkt, MESH_T_ANNOUNCE, 1);
    n += meshBuildBodyId(pkt+n);
    pkt[n++] = 1;
    pkt[n++] = meshCfg.channel;
    memcpy(pkt+n, "CPZ", 3);
    memcpy(pkt+n+3, cpz.token, 8);
    uint8_t size = encSeal(pkt, n+11, frame);
    esp_now_peer_info_t peer = {};
    memcpy(peer.peer_addr, cpz.mac, 6);
    peer.ifidx = WIFI_IF_STA;
    if (!size || esp_now_add_peer(&peer) != ESP_OK) return;
    if (esp_wifi_config_espnow_rate(WIFI_IF_STA, WIFI_PHY_RATE_1M_L) != ESP_OK) {
        esp_now_del_peer(cpz.mac);
        return;
    }
    meshLrRateOk = false;
    cpz.standard = true;
    voiceCls = -1;
    txSentMs = cpz.sent = millis();
    txInflight = true;
    esp_err_t err = esp_now_send(cpz.mac, frame, size);
    if (err != ESP_OK) { txInflight = false; cpzRestore(); }
    if (isSerialConnected()) Serial.printf("[MESH] CPZ reply 1M %s\n", esp_err_to_name(err));
}
#endif
static void meshFlushTx(bool leave) {
#ifdef RECON_CPZ_RATE
    if (!cpzRestore()) return;
#endif
    if (!meshStarted || !meshParked) return;
    meshPumpCommand();
    meshAckRepeatTick(millis());   // here, not in meshTick: pre-reboot flush loops only call this
    meshPumpDetections(millis());
    meshRelayTick(millis());
    uint8_t bcast[6];
    memset(bcast, 0xFF, 6);
    // One frame on the air at a time: the next goes out after the driver's
    // send-done callback for the last one (25 ms cap). Firing the whole
    // queue back-to-back overflowed ESP-NOW's internal buffer — at the LR
    // rate a frame is ~4x longer on air — and the driver rejected frames,
    // sometimes the very command being delivered. A rejected frame stays at
    // the head and is retried (3 tries) instead of being thrown away.
    static uint8_t headTries = 0;
    while (txCount > 0) {
        uint32_t t0 = millis();
        if (leave && txInflight && txKind[txTail] != MESH_T_VOICE) {
            if (t0 - txSentMs < 25) return;
            txInflight = false;            // its callback never came: the cap is up already
        }
        while (txInflight && millis() - t0 < 25) delay(1);
        txInflight = false;
        if (txKind[txTail] == MESH_T_VOICE) {
            voiceSentUs = micros();
            voiceCls = sealClass(txLen[txTail]);
        } else {
            voiceCls = -1;
        }
        esp_err_t sent = esp_now_send(bcast, txQ[txTail], txLen[txTail]);
        if (sent == ESP_OK) {
            meshTxSent++;
            mesh_frame_tap_t tap = meshFrameTap;
            if (tap && txKind[txTail] != MESH_T_VOICE) tap(txQ[txTail], txLen[txTail], 0, radioCh);
            txInflight = true;
            txSentMs = millis();
            headTries = 0;
        } else {
            meshTxFail++;   // and why (meshTxWhy): the app's Fleet card says
            meshTxLastErr = sent;
            if (txKind[txTail] == MESH_T_OTA) meshTxFailOta++;
            else if (sent == ESP_ERR_ESPNOW_NO_MEM) meshTxFailMem++;
            if (++headTries < 3) { delay(2); continue; }
            headTries = 0;   // give up on this one, keep the queue moving
            meshTxDrop++;
        }
        txTail = (txTail + 1) % MESH_TXQ_SIZE;
        txCount--;
    }
}
void meshFlushTxNow() { meshFlushTx(false); }

// Frames still to send, counting command chunks not yet in the queue.
uint8_t meshTxPending() {
    uint16_t left = 0;
    if (outActive) left = (uint16_t)((outLen - outOff + MESH_CMD_CHUNK - 1) / MESH_CMD_CHUNK);
    if (outActive && left == 0) left = 1;   // empty payload: one final chunk
    left += outRepeatLeft;                  // rounds still to come
    for (int i = 0; i < 4; i++) {           // ack copies still to come: a node
        if (ackRep[i].used) left += ackRep[i].left;   // about to reboot waits for them
    }
    uint16_t total = txCount + left;
    return total > 255 ? 255 : (uint8_t)total;
}

// The factory MAC as 6 bytes. On a chip with IEEE 802.15.4 (a mesh sensor node's ESP32-C6) the
// eFuse call writes it as an 8-byte EUI-64 with FF:FE in its middle, 58:E6:C5:FF:FE:19:8D:1C for
// 58:E6:C5:19:8D:1C: read into 8 bytes there (6 overran the buffer, and the ID came out FFFE19)
// and the FF:FE taken out, so the ID is the MAC's tail as on every node (198D1C, its USB serial's).
static void meshFactoryMac(uint8_t out[6]) {
#if SOC_IEEE802154_SUPPORTED
    uint8_t m[8];
    esp_efuse_mac_get_default(m);
    memcpy(out, m, 3);
    memcpy(out + 3, m + 5, 3);
#else
    esp_efuse_mac_get_default(out);
#endif
}

// ---- a new Wi-Fi address every start ----
// The STA's (ESP-NOW goes out under it) and the soft AP's: locally administered, made from a
// secret kept on the board and its count of starts, so no two starts share one and nothing on
// the air links them. The secret is made once, with the radio's entropy (meshMacSeed, from
// mesh_init): the hardware's random numbers before the radio is on are not to be trusted, and
// until it is made a start takes them as they are. Bluetooth keeps its own address: the
// phones' bonds stand on it. The node's id is the factory MAC's tail, never this.
//
// The Wi-Fi driver reads its addresses through esp_read_mac (IDF 4.4 has no per-interface
// override, and a new base address would move Bluetooth's too): the link wraps it
// (-Wl,--wrap=esp_read_mac, the builds' platformio.ini), and the wrapper answers the Wi-Fi's two
// with this start's, everything else (Bluetooth's) as the chip has it.
#define MAC_NVS "meshmac"
static bool macRandom = false;
static uint8_t macSta[6], macAp[6];

extern "C" esp_err_t __real_esp_read_mac(uint8_t* mac, esp_mac_type_t type);
extern "C" esp_err_t __wrap_esp_read_mac(uint8_t* mac, esp_mac_type_t type) {
    if (macRandom && mac && (type == ESP_MAC_WIFI_STA || type == ESP_MAC_WIFI_SOFTAP)) {
        memcpy(mac, type == ESP_MAC_WIFI_STA ? macSta : macAp, 6);
        return ESP_OK;
    }
    return __real_esp_read_mac(mac, type);
}

void meshMacPrivacyBoot() {
    uint8_t seed[32], h[32], in[32 + 4 + 8];
    bool haveSeed = false;
    uint32_t n = 0;
    Preferences p;
    if (p.begin(MAC_NVS, false)) {
        haveSeed = p.getBytes("seed", seed, sizeof seed) == sizeof seed;
        n = p.getUInt("n", 0) + 1;
        p.putUInt("n", n);
        p.end();
    }
    if (!haveSeed) esp_fill_random(seed, sizeof seed);
    uint32_t r[2] = { esp_random(), esp_random() };
    memcpy(in, seed, 32);
    memcpy(in + 32, &n, 4);
    memcpy(in + 36, r, 8);
    mbedtls_sha256(in, sizeof in, h, 0);
    memcpy(macSta, h, 6);
    memcpy(macAp, h + 6, 6);
    macSta[0] = (uint8_t)((macSta[0] & 0xFC) | 0x02);   // locally administered, unicast
    macAp[0] = (uint8_t)((macAp[0] & 0xFC) | 0x02);
    if (memcmp(macSta, macAp, 6) == 0) macAp[5] ^= 0x01;
    macRandom = true;   // (Wi-Fi not up yet: it reads them as it starts)
    memset(seed, 0, sizeof seed);
    memset(h, 0, sizeof h);
    memset(in, 0, sizeof in);
}

// The secret for the next starts' addresses, made once with the radio on (its entropy).
static void meshMacSeed() {
    Preferences p;
    if (!p.begin(MAC_NVS, false)) return;
    if (!p.isKey("seed")) {
        uint8_t seed[32];
        esp_fill_random(seed, sizeof seed);
        p.putBytes("seed", seed, sizeof seed);
        memset(seed, 0, sizeof seed);
    }
    p.end();
}

bool meshMacNow(uint8_t out[6]) {
    uint8_t f[6];
    if (esp_wifi_get_mac(WIFI_IF_STA, out) != ESP_OK) esp_read_mac(out, ESP_MAC_WIFI_STA);
    esp_efuse_mac_get_default(f);
    return memcmp(out, f, 6) != 0;   // (what the radio has, not what was meant)
}

void meshSelfIdHex(char out[7]) {
    uint8_t baseMac[6];
    meshFactoryMac(baseMac);
    snprintf(out, 7, "%02X%02X%02X", baseMac[3], baseMac[4], baseMac[5]);
}

// ---- for mesh_ota.cpp ----
void meshSelfIdBytes(uint8_t out[3]) { memcpy(out, selfId, 3); }
bool meshSealed() { return encReady; }
uint8_t meshTxFree() { return (uint8_t)(MESH_TXQ_SIZE - txCount); }
// One OTA frame: header + body. ttl 1 = direct only, MESH_TTL = may relay.
bool meshOtaSend(const uint8_t* body, uint8_t len, bool relay) {
    if (!meshStarted || txCount >= MESH_TXQ_SIZE || MESH_HDR_LEN + len > MESH_PKT_MAX) return false;
    uint8_t pkt[MESH_PKT_MAX];
    uint8_t n = meshBuildHeader(pkt, MESH_T_OTA, relay ? MESH_TTL : 1);
    memcpy(pkt + n, body, len);
    return meshTxPush(pkt, n + len);
}
// TALK's frame: header + the node id + its body, ttl 1 (straight to the nodes in range, never
// relayed), sealed like every other. Two slots of the queue stay free for the mesh's own frames.
// CHAT's message (chat.cpp): relayed across the fleet (each copy its own frame, the copies told
// apart by the message's number in the body)
// CHAT's pictures: whether a node (id), or every node heard lately (id null), is in direct range:
// a frame straight from it (not relayed) within withinMs. Then a picture's pieces go with ttl 1:
// relayed, each one cost its receivers a piece more often than it helped (one radio: a node
// sending a relay hears nothing meanwhile). False with no node heard (nothing known of the way).
bool meshDirectRange(const uint8_t* id, uint32_t withinMs) {
    uint32_t now = millis();
    int seen = 0;
    for (int i = 0; i < MESH_ROSTER_SIZE; i++) {
        const MeshNode& r = roster[i];
        if (!r.live || now - r.lastSeen >= MESH_ROSTER_TIMEOUT) continue;
        if (id && memcmp(r.id, id, 3) != 0) continue;
        seen++;
        if (!r.lastDirect || now - r.lastDirect > withinMs) return false;
    }
    return seen > 0;
}

bool meshNodeHeard(const uint8_t* id, uint32_t withinMs) {
    uint32_t now = millis();
    for (int i = 0; i < MESH_ROSTER_SIZE; i++)
        if (roster[i].live && memcmp(roster[i].id, id, 3) == 0) return now - roster[i].lastSeen < withinMs;
    return false;
}

bool meshSendChat(const uint8_t* body, uint8_t len, uint8_t ttl) {
    if (!meshStarted || txCount >= MESH_TXQ_SIZE - MESH_TXQ_RESERVE || MESH_HDR_LEN + 3 + len > MESH_PKT_MAX) return false;
    uint8_t pkt[MESH_PKT_MAX];
    uint8_t n = meshBuildHeader(pkt, MESH_T_CHAT, ttl);
    n += meshBuildBodyId(pkt + n);
    memcpy(pkt + n, body, len);
    return meshTxPush(pkt, n + len);
}

bool meshSendVoice(const uint8_t* body, uint8_t len) {
    if (!meshStarted || txCount >= MESH_TXQ_SIZE - MESH_TXQ_RESERVE || MESH_HDR_LEN + 3 + len > MESH_PKT_MAX) return false;
    uint8_t pkt[MESH_PKT_MAX];
    uint8_t n = meshBuildHeader(pkt, MESH_T_VOICE, 1);
    n += meshBuildBodyId(pkt + n);
    memcpy(pkt + n, body, len);
    return meshTxPush(pkt, n + len);
}

// TALK's frame sealed for another radio to send (the C5's): the same bytes meshSendVoice would put
// on the air, into out (MESH_PKT_MAX). Its length, 0 when the mesh is down or it does not fit.
uint8_t meshSealVoice(const uint8_t* body, uint8_t len, uint8_t* out) {
    if (!meshStarted || MESH_HDR_LEN + 3 + len > MESH_PKT_MAX) return 0;
    uint8_t pkt[MESH_PKT_MAX];
    uint8_t n = meshBuildHeader(pkt, MESH_T_VOICE, 1);
    n += meshBuildBodyId(pkt + n);
    memcpy(pkt + n, body, len);
    n += len;
    if (!encReady) {
        memcpy(out, pkt, n);
        return n;
    }
    return encSeal(pkt, n, out);
}

#if defined(RB_DOOM) && RB_DOOM
#include <mbedtls/platform_util.h>
// DOOM's matches (mesh.h): 0xD0 0x0D, the nonce, the sealed packet, the tag; the first two are sealed in with it.
static const uint8_t kDoomMagic[2] = { 0xD0, 0x0D };
#define DOOM_HEAD (2 + MESH_SEAL_NONCE)
static mbedtls_gcm_context* doomGcm;

bool meshDoomKey(bool on) {
    if (doomGcm) {
        mbedtls_gcm_free(doomGcm);
        heap_caps_free(doomGcm);
        doomGcm = nullptr;
    }
    if (!on || !meshCfg.key[0]) return false;
    doomGcm = (mbedtls_gcm_context*)heap_caps_malloc(sizeof *doomGcm, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!doomGcm) return false;
    uint8_t k[32];
    mbedtls_sha256_context sh;
    mbedtls_sha256_init(&sh);
    mbedtls_sha256_starts(&sh, 0);
    mbedtls_sha256_update(&sh, (const unsigned char*)"OUISPY-DOOM-ENC-v1", 18);
    mbedtls_sha256_update(&sh, (const unsigned char*)meshCfg.key, strlen(meshCfg.key));
    mbedtls_sha256_finish(&sh, k);
    mbedtls_sha256_free(&sh);
    mbedtls_gcm_init(doomGcm);
    const bool ok = mbedtls_gcm_setkey(doomGcm, MBEDTLS_CIPHER_ID_AES, k, 256) == 0;
    mbedtls_platform_zeroize(k, sizeof k);
    return ok || meshDoomKey(false);
}

int meshDoomSeal(const uint8_t* packet, int n, uint8_t* out) {
    if (!doomGcm || n <= 0 || n + MESH_DOOM_MORE > MESH_DOOM_MOST) return 0;
    memcpy(out, kDoomMagic, 2);
    esp_fill_random(out + 2, MESH_SEAL_NONCE);
    if (mbedtls_gcm_crypt_and_tag(doomGcm, MBEDTLS_GCM_ENCRYPT, n, out + 2, MESH_SEAL_NONCE, out, 2, packet,
                                  out + DOOM_HEAD, MESH_SEAL_TAG, out + DOOM_HEAD + n) != 0) return 0;
    return n + MESH_DOOM_MORE;
}

int meshDoomOpen(const uint8_t* frame, int n, uint8_t* out) {
    const int in = n - MESH_DOOM_MORE;
    if (!doomGcm || in <= 0 || n > MESH_DOOM_MOST || !meshDoomIs(frame, n)) return 0;
    return mbedtls_gcm_auth_decrypt(doomGcm, in, frame + 2, MESH_SEAL_NONCE, frame, 2, frame + DOOM_HEAD + in,
                                    MESH_SEAL_TAG, frame + DOOM_HEAD, out) == 0 ? in : 0;
}

bool meshDoomIs(const uint8_t* frame, int n) { return n > MESH_DOOM_MORE && !memcmp(frame, kDoomMagic, 2); }
#endif

int8_t meshRxRssi() { return curRxRssi; }
uint32_t meshRxUs() { return curRxUs; }

void meshVoiceAir(int cls, uint32_t* n, uint32_t* avgUs, uint32_t* maxUs) {
    *n = *avgUs = *maxUs = 0;
    if (cls < 0 || cls > 3) return;
    *n = voiceAirN[cls];
    *avgUs = voiceAirN[cls] ? voiceAirSum[cls] / voiceAirN[cls] : 0;
    *maxUs = voiceAirMax[cls];
}

void meshVoiceAirReset() {
    for (int c = 0; c < 4; c++) voiceAirN[c] = voiceAirSum[c] = voiceAirMax[c] = 0;
}

bool meshHomeHeard() {
    uint32_t now = millis();
    for (int i = 0; i < MESH_ROSTER_SIZE; i++) {
        if (roster[i].live && roster[i].role == 1 && now - roster[i].lastSeen < MESH_ROSTER_TIMEOUT) return true;
    }
    return false;
}

static bool meshHomeKnown(uint32_t now) {
    for (int i = 0; i < MESH_ROSTER_SIZE; i++) {
        if (roster[i].live && roster[i].role == 1 && now - roster[i].lastSeen < MESH_ROSTER_TIMEOUT) return true;
    }
    return false;
}

void meshQueueDetection(const char* mac, const char* ident, const char* desc,
                        int rssi, uint8_t dtype, bool wifiDomain, bool update,
                        const uint8_t* info, uint8_t infoLen) {
    if (!meshStarted) return;
    uint32_t now = millis();
    // Claim a pending slot; when every slot is busy, evict the entry that
    // has been trying longest — it has had the most chances already.
    int slot = -1;
    uint32_t oldestAge = 0;
    for (int i = 0; i < MESH_DET_PENDING; i++) {
        if (!pendDet[i].used) { slot = i; break; }
        uint32_t age = now - pendDet[i].firstAt;
        if (slot < 0 || age > oldestAge) { oldestAge = age; slot = i; }
    }
    if (pendDet[slot].used) {
        detEvicted++;
        if (isSerialConnected()) Serial.println("[MESH] delivery table full, oldest detection given up");
    }
    MeshPendDet& d = pendDet[slot];
    uint8_t* b = d.body;
    memcpy(b, selfId, 3);
    b[3] = (uint8_t)(int8_t)rssi;
    b[4] = dtype;
    b[5] = (wifiDomain ? 0x01 : 0x00) | (update ? 0x02 : 0x00);   // older homes ignore bit1
    memset(b + 6, 0, 18 + 18 + 40);
    memcpy(b + 6,  mac,   min(strlen(mac) + 1, (size_t)18));
    memcpy(b + 24, ident, min(strlen(ident) + 1, (size_t)18));
    memcpy(b + 42, desc,  min(strlen(desc) + 1, (size_t)40));
    d.infoLen = (info && infoLen) ? min((int)infoLen, MESH_DET_INFO_MAX) : 0;
    if (d.infoLen) memcpy(d.info, info, d.infoLen);
    d.detId = ++detCounter;
    if (d.detId == 0) d.detId = ++detCounter;
    b[82] = (uint8_t)(d.detId & 0xFF);
    b[83] = (uint8_t)(d.detId >> 8);
    d.firstAt = now;
    d.nextAt = now;
    d.tries = 0;
    d.used = true;
}

int meshCancelDetections(const char* mac) {
    if (!meshStarted || !pendDet || !mac) return 0;
    int n = 0;
    for (int i = 0; i < MESH_DET_PENDING; i++) {
        MeshPendDet& d = pendDet[i];
        if (d.used && strncmp((const char*)d.body + 6, mac, 17) == 0) {   // as it was queued
            d.used = false;
            n++;
        }
    }
    return n;
}

// Push due detections into the TX queue (fresh header each time), keeping
// MESH_TXQ_RESERVE slots free for announces, acks and relays.
static void meshPumpDetections(uint32_t now) {
    bool homeKnown = meshHomeKnown(now);
    for (int i = 0; i < MESH_DET_PENDING; i++) {
        MeshPendDet& d = pendDet[i];
        if (!d.used || (int32_t)(now - d.nextAt) < 0) continue;
        bool waitAck = homeKnown && !meshCfg.home;
        if ((!waitAck && d.tries >= MESH_DET_BLIND) || now - d.firstAt > MESH_DET_GIVEUP_MS) {
            if (waitAck) {
                detExpired++;
                if (isSerialConnected()) Serial.printf("[MESH] detection %u not acked by home in %lus, given up\n",
                                                       d.detId, MESH_DET_GIVEUP_MS / 1000);
            }
            d.used = false;
            continue;
        }
        if (txCount >= MESH_TXQ_SIZE - MESH_TXQ_RESERVE) return;
        uint8_t pkt[MESH_PKT_MAX];
        uint8_t n = meshBuildHeader(pkt, MESH_T_DETECT, MESH_TTL);
        memcpy(pkt + n, d.body, sizeof(d.body));
        n += sizeof(d.body);
        memcpy(pkt + n, d.info, d.infoLen);
        n += d.infoLen;
        meshTxPush(pkt, n);
        if (d.tries == 0) detSent++; else detRetries++;
        uint8_t k = d.tries < (sizeof(kDetRetryMs) / sizeof(kDetRetryMs[0]))
                        ? d.tries : (sizeof(kDetRetryMs) / sizeof(kDetRetryMs[0])) - 1;
        d.tries++;
        d.nextAt = now + kDetRetryMs[k] + (uint32_t)random(0, 50);
    }
}

// Home side: alert once per (origin, detId); remember it for re-acks.
// Returns true the first time a detection is seen.
static bool detSeenFirst(const uint8_t* origin, uint16_t detId, uint32_t now) {
    int freeSlot = -1, oldest = -1;
    uint32_t oldestAge = 0;
    for (int i = 0; i < MESH_DET_SEEN; i++) {
        if (!detSeen[i].live) { if (freeSlot < 0) freeSlot = i; continue; }
        uint32_t age = now - detSeen[i].ts;
        if (age >= MESH_DET_SEEN_TTL_MS) { if (freeSlot < 0) freeSlot = i; continue; }
        if (detSeen[i].detId == detId && memcmp(detSeen[i].origin, origin, 3) == 0) return false;
        if (age >= oldestAge) { oldestAge = age; oldest = i; }
    }
    int slot = (freeSlot >= 0) ? freeSlot : oldest;
    if (slot < 0) return true;
    memcpy(detSeen[slot].origin, origin, 3);
    detSeen[slot].detId = detId;
    detSeen[slot].ts = now;
    detSeen[slot].live = true;
    return true;
}

static void meshSendDetAck(const uint8_t* origin, uint16_t detId) {
    uint8_t pkt[MESH_DETACK_LEN];
    uint8_t n = meshBuildHeader(pkt, MESH_T_DETACK, MESH_TTL);
    n += meshBuildBodyId(pkt + n);
    memcpy(pkt + n, origin, 3); n += 3;
    pkt[n++] = (uint8_t)(detId & 0xFF);
    pkt[n++] = (uint8_t)(detId >> 8);
    meshTxPush(pkt, n);   // full queue: the origin simply retries
}

static void meshSendAnnounce() {
    uint8_t pkt[MESH_BYE_LEN + 2];
    uint8_t n = meshBuildHeader(pkt, MESH_T_ANNOUNCE, 1);
    n += meshBuildBodyId(pkt + n);
    pkt[n++] = meshCfg.home ? 1 : 0;
    // Our channel, stated outright. The radio can't be trusted to tell:
    // 2.4 GHz channels overlap, so up close a frame sent on channel 4 is
    // also decoded by a node parked on 6 and looks like a working link —
    // until the nodes move apart and it vanishes.
    pkt[n++] = meshCfg.channel;
    // Announces repeat every 1.5 s, so when the queue is nearly full (a
    // command's repeat rounds, acks, status replies) skip this one quietly
    // and leave the slots for traffic that matters.
    if (txCount >= MESH_TXQ_SIZE - 1) return;
    meshTxPush(pkt, n);
}

uint16_t meshNewCmdId() {
    return (uint16_t)(random(1, 0x10000));
}

// ================================
// Fleet key (HMAC-SHA256 command signing)
// ================================
// tag = HMAC-SHA256(key, "OSMK" | cmd | cmdId(LE) | originId[3] | ctr(LE) | payload)[0:16]
static void meshSign(uint8_t cmd, uint16_t cmdId, const uint8_t* originId, uint32_t ctr,
                     const uint8_t* payload, uint16_t len, uint8_t tag[MESH_SIG_TAG_LEN]) {
    uint8_t hdr[4 + 1 + 2 + 3 + 4] = { 'O', 'S', 'M', 'K', cmd,
                                       (uint8_t)(cmdId & 0xFF), (uint8_t)(cmdId >> 8),
                                       originId[0], originId[1], originId[2],
                                       (uint8_t)ctr, (uint8_t)(ctr >> 8),
                                       (uint8_t)(ctr >> 16), (uint8_t)(ctr >> 24) };
    uint8_t mac[32];
    mbedtls_md_context_t ctx;
    mbedtls_md_init(&ctx);
    mbedtls_md_setup(&ctx, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 1);
    mbedtls_md_hmac_starts(&ctx, (const unsigned char*)meshCfg.key, strlen(meshCfg.key));
    mbedtls_md_hmac_update(&ctx, hdr, sizeof(hdr));
    if (len) mbedtls_md_hmac_update(&ctx, payload, len);
    mbedtls_md_hmac_finish(&ctx, mac);
    mbedtls_md_free(&ctx);
    memcpy(tag, mac, MESH_SIG_TAG_LEN);
}

// Counters must strictly increase per commander; a capture replayed later
// carries an old counter and is refused.
static bool keyCtrFresh(const uint8_t* id, uint32_t ctr) {
    for (int i = 0; i < MESH_KEYCTR_SLOTS; i++) {
        if (memcmp(keyCtr[i].id, id, 3) == 0 && keyCtr[i].ctr != 0) return ctr > keyCtr[i].ctr;
    }
    return ctr > 0;
}

static void keyCtrStore(const uint8_t* id, uint32_t ctr) {
    int slot = -1, lowest = 0;
    for (int i = 0; i < MESH_KEYCTR_SLOTS; i++) {
        if (memcmp(keyCtr[i].id, id, 3) == 0 && keyCtr[i].ctr != 0) { slot = i; break; }
        if (keyCtr[i].ctr < keyCtr[lowest].ctr) lowest = i;
    }
    if (slot < 0) slot = lowest;   // free slots have ctr 0, so they are lowest
    memcpy(keyCtr[slot].id, id, 3);
    keyCtr[slot].ctr = ctr;
    keyCtrSave();
}

bool meshQueueCommand(uint8_t cmd, uint16_t cmdId, const uint8_t* payload, uint16_t len) {
    if (!meshStarted || outActive || outRepeatLeft) return false;
    bool sign = meshKeySet();
    if (len > MESH_STAGE_MAX - (sign ? MESH_SIG_LEN : 0)) return false;
    if (len) memcpy(outBuf, payload, len);
    outCmd = cmd & 0x7F;
    if (sign) {
        keyTxCtr = mesh_txctr_next(keyTxCtr, mesh_txctr_floor((int64_t)time(nullptr), FW_BUILD_UNIX));
        Preferences p;
        p.begin(MESH_NVS, false);
        bool saved = p.putULong("mk_tx", keyTxCtr) == 4;
        p.end();
        static bool warned = false;
        if (!saved && !warned && isSerialConnected()) {
            warned = true;
            Serial.println("[MESH] WARNING: the command counter could not be saved (NVS full?)");
        }
        memcpy(outBuf + len, &keyTxCtr, 4);
        meshSign(outCmd, cmdId, selfId, keyTxCtr, outBuf, len, outBuf + len + 4);
        len += MESH_SIG_LEN;
        outCmd |= MESH_CMD_SIGNED;
    }
    outLen = len;
    outOff = 0;
    outCmdId = cmdId;
    uint16_t chunks = (len + MESH_CMD_CHUNK - 1) / MESH_CMD_CHUNK;
    // 8 / 4 / 3 rounds. The receiver keeps every chunk it got across rounds,
    // so a big transfer (a 30+ filter report is ~10 chunks) needs a third
    // pass less to fill gaps than to survive a weak link at all.
    outRepeatLeft = (chunks <= 2) ? 7 : (chunks <= 6) ? 3 : 2;
    outRoundIdx = 0;
    outResendMask = 0;
    meshHoldRadio(8000);   // rounds take ~4 s; replies trail them by a few more
    outCrc = crc32_le(0, outBuf, outLen);
    outActive = true;
    meshPumpCommand();
    return true;
}

void meshSendAck(uint8_t cmd, uint16_t cmdId, uint8_t status, uint8_t count) {
    if (!meshStarted) return;
    uint8_t pkt[MESH_ACK_LEN];
    // Flooded like detections, so remotes beyond the commander's direct
    // reach still get their ack home. Older nodes accept any ttl.
    uint8_t n = meshBuildHeader(pkt, MESH_T_ACK, MESH_TTL);
    n += meshBuildBodyId(pkt + n);
    pkt[n++] = cmd & 0x7F;
    pkt[n++] = (uint8_t)(cmdId & 0xFF);
    pkt[n++] = (uint8_t)(cmdId >> 8);
    pkt[n++] = status;
    pkt[n++] = count;
    if (!meshTxPush(pkt, n) && isSerialConnected()) {
        Serial.println("[MESH] TX queue full, ack dropped");
    }
    // Schedule the extra copies (fresh seq each, so relays forward them).
    int slot = 0;
    for (int i = 0; i < 4; i++) {
        if (!ackRep[i].used) { slot = i; break; }
        if (ackRep[i].nextAt < ackRep[slot].nextAt) slot = i;
    }
    memcpy(ackRep[slot].body, pkt + MESH_HDR_LEN + 3, 5);
    ackRep[slot].left = MESH_ACK_COPIES - 1;
    ackRep[slot].nextAt = millis() + 250 + random(0, 150);
    ackRep[slot].used = true;
}

static void meshAckRepeatTick(uint32_t now) {
    for (int i = 0; i < 4; i++) {
        MeshAckRep& a = ackRep[i];
        if (!a.used || (int32_t)(now - a.nextAt) < 0 || txCount >= MESH_TXQ_SIZE) continue;
        uint8_t pkt[MESH_ACK_LEN];
        uint8_t n = meshBuildHeader(pkt, MESH_T_ACK, MESH_TTL);
        n += meshBuildBodyId(pkt + n);
        memcpy(pkt + n, a.body, 5);
        n += 5;
        meshTxPush(pkt, n);
        if (--a.left == 0) a.used = false;
        else a.nextAt = now + 500 + random(0, 300);
    }
}

// True the first time (node, cmdId) acks within 30 s; copies return false.
static bool ackFirst(const uint8_t* node, uint16_t cmdId, uint32_t now) {
    int slot = 0;
    for (int i = 0; i < 16; i++) {
        if (ackSeen[i].ts && now - ackSeen[i].ts < 30000 && ackSeen[i].cmdId == cmdId &&
            memcmp(ackSeen[i].node, node, 3) == 0) return false;
        if (ackSeen[i].ts < ackSeen[slot].ts) slot = i;
    }
    memcpy(ackSeen[slot].node, node, 3);
    ackSeen[slot].cmdId = cmdId;
    ackSeen[slot].ts = now ? now : 1;
    return true;
}

void meshSendStatus(const uint8_t* data, uint8_t len) {
    if (!meshStarted || len > MESH_PKT_MAX - MESH_MIN_LEN) return;
    uint8_t pkt[MESH_PKT_MAX];
    uint8_t n = meshBuildHeader(pkt, MESH_T_STATUS, MESH_TTL);
    n += meshBuildBodyId(pkt + n);
    memcpy(pkt + n, data, len);
    n += len;
    if (!meshTxPush(pkt, n) && isSerialConnected()) {
        Serial.println("[MESH] TX queue full, status dropped");
    }
}

// Recon Blue: from the eFuse like meshSelfIdHex, so Remote ID reports made
// while the mesh is off (USB feed only) still carry this node's ID.
void meshSelfId(uint8_t out[3]) { uint8_t m[6]; meshFactoryMac(m); memcpy(out, m + 3, 3); }

// Drone reports are frequent position updates: best effort, no ack, and only
// when a TX slot is free (detections and commands keep their reserve).
void meshSendPos(double lat, double lon, float acc, uint8_t sats, float spd, float crs,
                 const uint8_t (*riders)[3], uint8_t nRiders) {
    if (!meshStarted || txCount >= MESH_TXQ_SIZE - MESH_TXQ_RESERVE) return;
    uint8_t pkt[MESH_PKT_MAX];
    const uint8_t h = meshBuildHeader(pkt, MESH_T_POS, MESH_TTL);
    uint8_t n = h;
    memcpy(pkt + n, selfId, 3);
    n += 3;
    int32_t la = (int32_t)lround(lat * 1e7), lo = (int32_t)lround(lon * 1e7);
    uint16_t a = (uint16_t)min(65535.0f, acc * 10), sp = (uint16_t)min(65535.0f, spd * 10), cr = (uint16_t)(crs * 100);
    uint8_t b[18] = {(uint8_t)la, (uint8_t)(la >> 8), (uint8_t)(la >> 16), (uint8_t)(la >> 24),
                     (uint8_t)lo, (uint8_t)(lo >> 8), (uint8_t)(lo >> 16), (uint8_t)(lo >> 24),
                     (uint8_t)a, (uint8_t)(a >> 8), sats, (uint8_t)sp, (uint8_t)(sp >> 8), (uint8_t)cr, (uint8_t)(cr >> 8)};
    memcpy(pkt + n, b, 15);
    // the nodes riding with this board, after its own position (ride_core.h)
    size_t body = ride_pack(pkt + h, MESH_PKT_MAX - h, riders, riders ? nRiders : 0);
    meshTxPush(pkt, (uint8_t)(h + body));
}

// A wardriver's batch: one TX slot more held back (a wardriver hears a lot), 3 hops: bulk
// data. False when there was no room, so the caller can keep the batch a moment.
bool meshSendWd(const uint8_t* body, uint8_t len) {
    if (!meshStarted || len > MESH_PKT_MAX - MESH_HDR_LEN) return false;
    if (txCount >= MESH_TXQ_SIZE - MESH_TXQ_RESERVE - 1) return false;
    uint8_t pkt[MESH_PKT_MAX];
    uint8_t n = meshBuildHeader(pkt, MESH_T_WD, 3);
    memcpy(pkt + n, body, len);
    return meshTxPush(pkt, n + len);
}

void meshSendDrone(const uint8_t* body, uint8_t len) {
    if (!meshStarted || len > MESH_PKT_MAX - MESH_HDR_LEN) return;
    if (txCount >= MESH_TXQ_SIZE - MESH_TXQ_RESERVE) return;
    uint8_t pkt[MESH_PKT_MAX];
    uint8_t n = meshBuildHeader(pkt, MESH_T_DRONE, MESH_TTL);
    memcpy(pkt + n, body, len);
    meshTxPush(pkt, n + len);
}

// A mesh sensor's readings (sense_core.h): best effort, carried by every node like a drone report.
// False when the mesh is down, the body is too long, or the TX queue has no room to spare.
static uint8_t senseLast[MESH_PKT_MAX];   // the last one, as built (meshResendSense)
static uint8_t senseLastLen;
extern void plutoMeshReceive(const uint8_t*, const uint8_t*) __attribute__((weak));
extern void cpzReceive(const uint8_t*, const cpzlink::Frame&) __attribute__((weak));

bool meshCpzHome(uint8_t *id) {
    const uint32_t now=millis();
    for (int i=0;i<MESH_ROSTER_SIZE;i++) {
        const auto &r=roster[i];
        if (r.live && r.role==1 && now-r.lastSeen<MESH_ROSTER_TIMEOUT) {
            memcpy(id,r.id,3);
            return true;
        }
    }
    return false;
}

bool meshCpzSend(const cpzlink::Frame &f) {
    if (!meshStarted || !encReady || !meshLrRateOk || !meshKeySet() ||
        !f.valid() || txCount>=MESH_TXQ_SIZE-MESH_TXQ_RESERVE) return false;
    uint8_t pkt[MESH_MIN_LEN+sizeof f];
    uint8_t n=meshBuildHeader(pkt,MESH_T_CPZ,MESH_TTL);
    n+=meshBuildBodyId(pkt+n);
    memcpy(pkt+n,&f,sizeof f);
    return meshTxPush(pkt,n+sizeof f);
}

bool meshSendPluto(const uint8_t *plot) {
    static uint32_t last;
    const uint32_t now=millis();
#if defined(BOARD_OUISPY_XIAO) && !defined(RB_MESH_BRIDGE)
    // Leave room for the keyboard, link replies and higher-priority telemetry.
    if (!encReady || !meshLrRateOk || meshOtaBusy()) return false;
    const uint32_t interval=450;
#else
    const uint32_t interval=1800;
#endif
    if (!meshStarted || !meshKeySet() || (last && now-last<interval) ||
        txCount >= MESH_TXQ_SIZE - MESH_TXQ_RESERVE) return false;
    uint8_t pkt[MESH_PKT_MAX];
    uint8_t n=meshBuildHeader(pkt,MESH_T_PLUTO,MESH_TTL);
    meshSelfId(pkt+n);
    memcpy(pkt+n+3,plot,78);
    if (!meshTxPush(pkt,n+81)) return false;
    last=now;
    return true;
}

bool meshSendSense(const uint8_t* body, uint8_t len) {
    if (!meshStarted || len < SENSE_HDR + 2 || len > SENSE_HDR + SENSE_TEXT_MAX ||
        len > MESH_PKT_MAX - MESH_HDR_LEN) return false;
    if (txCount >= MESH_TXQ_SIZE - MESH_TXQ_RESERVE) return false;
    uint8_t pkt[MESH_PKT_MAX];
    uint8_t n = meshBuildHeader(pkt, MESH_T_SENSE, MESH_TTL);
    memcpy(pkt + n, body, len);
    if (!meshTxPush(pkt, n + len)) return false;
    memcpy(senseLast, pkt, n + len);
    senseLastLen = n + len;
    return true;
}

// The last SENSE packet again, the very same (its seq: every node takes it once, a copy only counts):
// no acks for them, and a busy home (its phone's Bluetooth link, its own sends) heard about a quarter
// of a radar's frames on the bench; copies a moment apart get through where one did not. False when
// there is none or no room to spare.
bool meshResendSense() {
    if (!meshStarted || !senseLastLen || txCount >= MESH_TXQ_SIZE - MESH_TXQ_RESERVE) return false;
    return meshTxPush(senseLast, senseLastLen);
}

// A radar's people (sense_core.h TRACK): ttl 1, never relayed, and off the origin's packet sequence (its
// header's is always MESH_TRACK_SEQ; the body carries its own): ten a second would wrap that sequence
// every 25 s and churn the duplicate cache that every other kind is kept apart by. Older firmware still
// marks a frame of a type it does not know in that cache, by origin and header sequence: one fixed byte
// is one entry there a radar, held a minute (the radar's own frames with that sequence, one in 256, go
// unheard by it meanwhile), where ten new ones a second would push out every other node's in seconds. Kept out of that cache by the
// receivers, so a copy (meshResendTrack: the same packet, sealed afresh) comes through again, and the
// receiver keeps only the newest of the radar's own sequence. False when the mesh is down, the body is
// no TRACK body, or the TX queue has no room to spare.
static uint8_t trackLast[MESH_PKT_MAX];
static uint8_t trackLastLen;
bool meshSendTrack(const uint8_t* body, uint8_t len) {
    if (!meshStarted || len < SENSE_TRACK_HDR || len > SENSE_TRACK_MAX || MESH_HDR_LEN + len > MESH_PKT_MAX) return false;
    if (txCount >= MESH_TXQ_SIZE - MESH_TXQ_RESERVE) return false;
    uint8_t pkt[MESH_PKT_MAX];
    pkt[0] = MESH_MAGIC0;
    pkt[1] = MESH_MAGIC1;
    pkt[2] = MESH_VERSION;
    pkt[3] = MESH_T_TRACK;
    pkt[4] = 1;           // ttl 1: never relayed
    pkt[5] = MESH_TRACK_SEQ;   // not meshSeq; the body carries its own (sense_core.h)
    memcpy(pkt + 6, selfMac, 6);
    memcpy(pkt + MESH_HDR_LEN, body, len);
    if (!meshTxPush(pkt, MESH_HDR_LEN + len)) return false;
    memcpy(trackLast, pkt, MESH_HDR_LEN + len);
    trackLastLen = MESH_HDR_LEN + len;
    return true;
}

bool meshResendTrack() {
    if (!meshStarted || !trackLastLen || txCount >= MESH_TXQ_SIZE - MESH_TXQ_RESERVE) return false;
    return meshTxPush(trackLast, trackLastLen);
}

uint8_t meshCmdAckCount(uint16_t cmdId) {
    for (int i = 0; i < 4; i++) {
        if (acks[i].cmdId == cmdId) return acks[i].count;
    }
    return 0;
}

static void meshAckRecord(uint16_t cmdId, uint8_t status) {
    if (status != 0) return;   // a refusal is not a confirmation
    int free_ = -1;
    for (int i = 0; i < 4; i++) {
        if (acks[i].cmdId == cmdId) { acks[i].count++; return; }
        if (acks[i].count == 0) free_ = i;
    }
    int slot = (free_ >= 0) ? free_ : 0;
    acks[slot].cmdId = cmdId;
    acks[slot].count = 1;
}

// ================================
// Command reassembly (loop context)
// ================================
static void stageReset() {
    stageChunks = 0;
    stageActive = false;
    stageHaveFinal = false;
    stageTotal = 0;
}

// The last command applied, kept in RTC RAM: it survives the software
// reset a REBOOT/FILTERS/PRESET command triggers, so the repeat rounds
// still on the air when the node comes back up aren't applied again.
struct MeshRtcDone { uint32_t magic; uint8_t origin[3]; uint16_t cmdId; };
static RTC_NOINIT_ATTR MeshRtcDone rtcDone;
#define MESH_RTC_MAGIC 0x4F53444EUL   // 'OSDN'

static bool doneRecently(const uint8_t* origin, uint16_t cmdId, uint32_t now) {
    if (rtcDone.magic == MESH_RTC_MAGIC && rtcDone.cmdId == cmdId &&
        memcmp(rtcDone.origin, origin, 3) == 0 && now < MESH_STAGE_GAP_MS) return true;
    for (int i = 0; i < 4; i++) {
        if (doneCache[i].live && doneCache[i].cmdId == cmdId &&
            memcmp(doneCache[i].origin, origin, 3) == 0 &&
            now - doneCache[i].ts < MESH_STAGE_GAP_MS) return true;
    }
    return false;
}

static void doneRemember(const uint8_t* origin, uint16_t cmdId, uint32_t now) {
    int slot = 0;
    uint32_t oldestAge = 0;
    for (int i = 0; i < 4; i++) {
        if (!doneCache[i].live) { slot = i; break; }
        uint32_t age = now - doneCache[i].ts;
        if (age > oldestAge) { oldestAge = age; slot = i; }
    }
    memcpy(doneCache[slot].origin, origin, 3);
    doneCache[slot].cmdId = cmdId;
    doneCache[slot].ts = now;
    doneCache[slot].live = true;
    memcpy(rtcDone.origin, origin, 3);
    rtcDone.cmdId = cmdId;
    rtcDone.magic = MESH_RTC_MAGIC;
}

// With no fleet key anyone in radio range can send a command that passes the CRC, so
// only those that can't change, erase or restart this node are taken: STATUS,
// IDENTIFY, LOCATE, GETFILTERS, and FILTERS_REPORT (a node's answer to GETFILTERS,
// which a home needs). TARGET counts as the command it carries. Everything else
// (REBOOT, SETCHAN, WIPE, filters, presets, audio, alias, deny, wardrive, mode verbs)
// needs the fleet key on every node.
static bool meshUnkeyedOk(uint8_t cmd, const uint8_t* buf, uint16_t len) {
    if (cmd == MESH_CMD_TARGET) {
        if (len < 4) return false;
        cmd = buf[3];
    }
    return cmd == MESH_CMD_STATUS || cmd == MESH_CMD_IDENTIFY || cmd == MESH_CMD_LOCATE ||
           cmd == MESH_CMD_GETFILTERS || cmd == MESH_CMD_FILTERS_REPORT;
}

// Verify (fleet key) and hand a complete, CRC-checked payload to main.cpp.
static void meshDeliverCommand(uint8_t wireCmd, uint16_t cmdId, const uint8_t* origin,
                               const uint8_t* buf, uint16_t total) {
    uint8_t cmd = wireCmd & 0x7F;
    bool isSigned = (wireCmd & MESH_CMD_SIGNED) != 0;
    if (!meshKeySet()) {
        if (isSigned) {
            if (isSerialConnected()) Serial.println("[MESH] signed command refused: no fleet key set on this node");
            meshSendAck(cmd, cmdId, 2, 0);
            return;
        }
        if (!meshUnkeyedOk(cmd, buf, total)) {
            if (isSerialConnected())
                Serial.printf("[MESH] command %u refused: it needs the fleet key, and none is set on this node\n", cmd);
            meshSendAck(cmd, cmdId, 2, 0);
            return;
        }
        meshApplyCommand(cmd, cmdId, buf, total);
        return;
    }
    if (!isSigned || total < MESH_SIG_LEN) {
        if (isSerialConnected()) Serial.println("[MESH] unsigned command refused: this node requires the fleet key");
        meshSendAck(cmd, cmdId, 2, 0);
        return;
    }
    uint16_t appLen = total - MESH_SIG_LEN;
    uint32_t ctr;
    memcpy(&ctr, buf + appLen, 4);
    uint8_t tag[MESH_SIG_TAG_LEN];
    meshSign(cmd, cmdId, origin, ctr, buf, appLen, tag);
    uint8_t diff = 0;
    for (int i = 0; i < MESH_SIG_TAG_LEN; i++) diff |= tag[i] ^ buf[appLen + 4 + i];
    if (diff) {
        if (isSerialConnected()) Serial.println("[MESH] command refused: bad fleet key signature");
        meshSendAck(cmd, cmdId, 2, 0);
        return;
    }
    if (!keyCtrFresh(origin, ctr)) {
        if (isSerialConnected()) Serial.println("[MESH] command refused: replayed (old counter)");
        meshSendAck(cmd, cmdId, 3, 0);
        return;
    }
    keyCtrStore(origin, ctr);
    meshApplyCommand(cmd, cmdId, buf, appLen);
}

static void meshHandleCommand(const uint8_t* pkt, uint8_t pktLen) {
    const uint8_t* body = pkt + MESH_HDR_LEN;
    const uint8_t* origin = body;   // nodeId
    uint8_t  cmd    = body[3];
    uint16_t cmdId  = body[4] | (body[5] << 8);
    uint16_t offset = body[6] | (body[7] << 8);
    bool     more   = body[8] != 0;
    uint32_t crc;
    memcpy(&crc, body + 9, 4);
    const uint8_t* data = body + 13;
    uint16_t len = pktLen - (MESH_HDR_LEN + 13);

    uint32_t now = millis();
    if (doneRecently(origin, cmdId, now)) return;   // already applied (late resend)

    if (offset % MESH_CMD_CHUNK != 0 || len > MESH_CMD_CHUNK ||
        offset > MESH_STAGE_MAX || len > MESH_STAGE_MAX - offset ||
        (more && len != MESH_CMD_CHUNK)) {
        if (isSerialConnected()) Serial.println("[MESH] command chunk malformed, dropped");
        return;
    }

    if (!stageActive || stageCmdId != cmdId || memcmp(stageOrigin, origin, 3) != 0 ||
        now - stageLastChunk > MESH_STAGE_GAP_MS) {
        if (stageActive && isSerialConnected()) {
            // Diagnosable instead of silent: which chunks a lost transfer had.
            Serial.printf("[MESH] transfer %02X%02X%02X/%u (cmd %u) abandoned incomplete: chunks %08lX%s\n",
                          stageOrigin[0], stageOrigin[1], stageOrigin[2], stageCmdId, stageCmd & 0x7F,
                          (unsigned long)stageChunks, stageHaveFinal ? " (final seen)" : "");
        }
        if (more && isSerialConnected()) {
            Serial.printf("[MESH] receiving %02X%02X%02X/%u (cmd %u), first chunk @%u\n",
                          origin[0], origin[1], origin[2], cmdId, cmd & 0x7F, offset);
        }
        stageReset();
        stageActive = true;
        stageCmdId = cmdId;
        stageCmd = cmd;
        memcpy(stageOrigin, origin, 3);
    }
    stageLastChunk = now;

    if (len) memcpy(stageBuf + offset, data, len);
    stageChunks |= (1UL << (offset / MESH_CMD_CHUNK));
    // Mid-transfer: stay parked on the mesh channel for the rest of it. A
    // sweep now would miss chunks that every following round must refill.
    meshHoldRadio(2500);
    if (!more) {
        stageHaveFinal = true;
        stageTotal = offset + len;
        stageCrc = crc;
    }
    if (!stageHaveFinal) return;

    // Complete once every chunk up to the final one is in.
    uint16_t lastIdx = stageTotal == 0 ? 0 : (stageTotal - 1) / MESH_CMD_CHUNK;
    uint32_t need = (lastIdx >= 31) ? 0xFFFFFFFFUL : ((1UL << (lastIdx + 1)) - 1);
    if ((stageChunks & need) != need) return;   // keep waiting for stragglers

    if (crc32_le(0, stageBuf, stageTotal) != stageCrc) {
        if (isSerialConnected()) Serial.println("[MESH] command CRC mismatch, discarded");
        stageReset();
        return;
    }
    uint8_t wireCmd = stageCmd;
    uint16_t total = stageTotal;
    uint8_t from[3];
    memcpy(from, stageOrigin, 3);
    stageReset();
    doneRemember(from, cmdId, now);
    meshDeliverCommand(wireCmd, cmdId, from, stageBuf, total);
}

// ================================
// ESP-NOW callbacks (WiFi driver task context — keep cheap, no heap)
// ================================
// Minimum frame length per (plaintext) type.
static bool meshLenOk(uint8_t type, int len) {
    switch (type) {
        case MESH_T_ANNOUNCE: return len >= MESH_MIN_LEN + 1;
        case MESH_T_DETECT:   return len >= MESH_DETECT_LEN;
        case MESH_T_COMMAND:  return len >= MESH_CMD_MIN;
        case MESH_T_ACK:      return len >= MESH_ACK_LEN;
        case MESH_T_BYE:      return len >= MESH_BYE_LEN;
        case MESH_T_DETACK:   return len >= MESH_DETACK_LEN;
        case MESH_T_STATUS:   return len >= MESH_MIN_LEN + 1;
        case MESH_T_NACK:     return len >= MESH_NACK_LEN;
        case MESH_T_OTA:      return len >= MESH_MIN_LEN + 6;
        case MESH_T_DRONE:    return len >= MESH_HDR_LEN + RID_BODY_LEN;
        case MESH_T_POS:      return len >= MESH_HDR_LEN + 18;
        case MESH_T_WD:       return len >= MESH_HDR_LEN + 5;
        case MESH_T_VOICE:    return len >= MESH_MIN_LEN + 5;   // the voice header at least
        case MESH_T_CHAT:     return len >= MESH_MIN_LEN + 8;   // the chat header at least
        case MESH_T_SENSE:    return len >= MESH_HDR_LEN + SENSE_HDR + 2;   // its header and some text
        case MESH_T_CPZ:      return len == MESH_MIN_LEN + sizeof(cpzlink::Frame);
        case MESH_T_PLUTO:    return len == MESH_HDR_LEN + 81;
        case MESH_T_TRACK:    return len >= MESH_HDR_LEN + SENSE_TRACK_HDR;   // its header at least
        default:              return len >= MESH_MIN_LEN;
    }
}

static void meshRxPush(const uint8_t* senderMac, const uint8_t* data, int len, int8_t rssi, uint8_t chan);
// Another protocol's frames on this radio (the sound key's, mesh.h meshSetRawRx): seen first.
static volatile mesh_raw_rx_t meshRawRx = nullptr;
void meshSetRawRx(mesh_raw_rx_t fn) { meshRawRx = fn; }
#if ESP_IDF_VERSION_MAJOR >= 5
// ESP-IDF 5: the sender comes in the receive info (its signal too, which this
// mesh takes from its own tap, as on IDF 4).
static void meshRecvCb(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
    mesh_raw_rx_t h = meshRawRx;
    if (h && h(data, len)) return;
    meshRxPush(info->src_addr, data, len, 0, radioCh);
}
#else
static void meshRecvCb(const uint8_t* senderMac, const uint8_t* data, int len) {
    mesh_raw_rx_t h = meshRawRx;
    if (h && h(data, len)) return;
    meshRxPush(senderMac, data, len, 0, radioCh);
}
#endif

// A frame another radio heard (the C5's, TALK on its own channel): into the receive queue as one
// of our own, with the signal it came in at. Loop context.
static uint32_t meshRxInjSkip = 0;   // frames the C5 heard that are not voice: this radio's to hear
uint32_t meshInjSkipped() { return meshRxInjSkip; }
static bool fromC5(const uint8_t* mac) { return !(mac[0] | mac[1] | mac[2] | mac[3] | mac[4] | mac[5]); }

// A frame a board on a USB link heard or sent (usb_link_core.h): into the receive queue under the USB
// hop, so it is opened, checked, deduplicated and shown as one this radio heard, never relayed.
static const uint8_t kUsbHop[6] = {0x02, 0x55, 0x53, 0x42, 0x4C, 0x4B};   // locally administered "USBLK"
static bool fromUsb(const uint8_t* mac) { return memcmp(mac, kUsbHop, 6) == 0; }
static uint32_t meshUsbIn = 0;
uint32_t meshUsbInjected() { return meshUsbIn; }
bool meshInjectUsbFrame(const uint8_t* frame, uint8_t len, int8_t rssi, uint8_t ch) {
    uint32_t before = meshRxQueued;
    meshRxPush(kUsbHop, frame, len, rssi, ch);
    if (meshRxQueued == before) return false;
    meshUsbIn++;
    return true;
}

bool meshInjectFrame(const uint8_t* frame, uint8_t len, int8_t rssi, uint8_t ch) {
    static const uint8_t none[6] = {0};   // the transmitter is not known: fromC5()
    uint32_t before = meshRxQueued;
    meshRxPush(none, frame, len, rssi, ch);
    return meshRxQueued != before;
}

static void meshRxPush(const uint8_t* senderMac, const uint8_t* data, int len, int8_t rssi, uint8_t chan) {
    meshRxAll++;
    if (encReady && meshStarted) {
        // Sealed fleet: nothing to inspect in the clear. Only the padded
        // frame sizes can be ours; authentication happens in the drain.
        bool sized = false;
        for (uint8_t sz : kSealSizes) if (len == sz) sized = true;
        if (!sized) {
            if (len >= 2 && data[0] == MESH_MAGIC0 && data[1] == MESH_MAGIC1) encDropPlain++;
            else meshRxBad++;
            return;
        }
        portENTER_CRITICAL(&rxMux);
        if (rxCount < MESH_RXQ_SIZE) {
            memcpy(rxQ[rxHead], data, len);
            rxLen[rxHead] = (uint8_t)len;
            rxChan[rxHead] = chan;
            rxRssi[rxHead] = rssi;
            rxUs[rxHead] = micros();
            memcpy(rxFrom[rxHead], senderMac, 6);
            rxHead = (rxHead + 1) % MESH_RXQ_SIZE;
            rxCount++;
            meshRxQueued++;
        }
        portEXIT_CRITICAL(&rxMux);
        return;
    }
    if (!meshStarted || len < MESH_MIN_LEN) { meshRxShort++; return; }
    if (data[0] != MESH_MAGIC0 || data[1] != MESH_MAGIC1) { meshRxBad++; return; }

    if (data[2] != MESH_VERSION) { meshRxBad++; return; }
    uint8_t type = data[3];
    // Every type's least length, as the sealed path checks it (meshLenOk): checked one
    // type at a time here, OTA, DRONE, POS and WD were let through short and read the
    // stale bytes after them in the drain's buffer.
    if (!meshLenOk(type, len)) { meshRxShort++; return; }
    if (type != MESH_T_VOICE && fromC5(senderMac)) { meshRxInjSkip++; return; }
    if (memcmp(data + 6, selfMac, 6) == 0) { meshRxSelf++; return; }  // our own packet relayed back

    if (type != MESH_T_VOICE && type != MESH_T_TRACK && meshSeen(data + 6, data[5], millis())) { meshRxDup++; return; }

    portENTER_CRITICAL(&rxMux);
    if (rxCount < MESH_RXQ_SIZE) {
        uint8_t l = (uint8_t)min(len, MESH_PKT_MAX);
        memcpy(rxQ[rxHead], data, l);
        rxLen[rxHead] = l;
        rxChan[rxHead] = chan;
        rxRssi[rxHead] = rssi;
        rxUs[rxHead] = micros();
        memcpy(rxFrom[rxHead], senderMac, 6);
        rxHead = (rxHead + 1) % MESH_RXQ_SIZE;
        rxCount++;
        meshRxQueued++;
    }
    portEXIT_CRITICAL(&rxMux);
}

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0)
static void meshSendCb(const esp_now_send_info_t*, esp_now_send_status_t status) {   // ESP-IDF 5.5: the frame's info
#else
static void meshSendCb(const uint8_t*, esp_now_send_status_t status) {
#endif
    txInflight = false;   // the radio is free for the next frame
    int8_t c = voiceCls;
    if (c >= 0) {
        uint32_t d = micros() - voiceSentUs;
        voiceAirN[c]++;
        voiceAirSum[c] += d;
        if (d > voiceAirMax[c]) voiceAirMax[c] = d;
        voiceCls = -1;
    }
    if (status != ESP_NOW_SEND_SUCCESS) { sendFailures++; meshTxCbFail++; }
}

// ================================
// Init / teardown
// ================================
bool mesh_init() {
    if (meshStarted || !meshCfg.enabled) return meshStarted;
    if (!meshKeySet()) {   // no fleet key, no mesh: nothing goes over the air in the clear
        if (isSerialConnected()) Serial.println("[MESH] off: no fleet key (the mesh never runs in the clear)");
        return false;
    }
    if (!meshAllocBuffers()) {
        if (isSerialConnected()) Serial.println("[MESH] no memory for the mesh's buffers");
        return false;
    }

    esp_wifi_get_mac(WIFI_IF_STA, selfMac);   // (this start's own: meshMacPrivacyBoot)
    meshMacSeed();
    // Stable node ID: the factory eFuse MAC's tail, the same whatever the per-start
    // random Wi-Fi address and after NVS wipes; the roster, JSON and UI key on it.
    uint8_t baseMac[6];
    meshFactoryMac(baseMac);
    memcpy(selfId, baseMac + 3, 3);

    if (esp_now_init() != ESP_OK) {
        if (isSerialConnected()) Serial.println("[MESH] esp_now_init failed");
        return false;
    }

    // LR protocol in the STA mask on every node (both ends must have it).
    const esp_err_t protocol = esp_wifi_set_protocol(WIFI_IF_STA, WIFI_PROTOCOL_11B | WIFI_PROTOCOL_11G |
                                                     WIFI_PROTOCOL_11N | WIFI_PROTOCOL_LR);
#if defined(BOARD_OUISPY_RECON) || defined(CARDPUTER_BRIDGE)
    static_assert(MESH_ESPNOW_LR_RATE == WIFI_PHY_RATE_LORA_250K, "Recon requires ESP-NOW LR250K");
    if (protocol != ESP_OK) {
        if (isSerialConnected()) Serial.println("[MESH] LR protocol unavailable, mesh stopped");
        esp_now_deinit();
        return false;
    }
#else
    (void)protocol;
#endif
    esp_wifi_config_80211_tx_rate(WIFI_IF_STA, WIFI_PHY_RATE_1M_L);
#ifdef MESH_ESPNOW_LR_RATE
    // Opt-in (build flag): send ESP-NOW itself at the LR PHY rate. A fleet-
    // wide change — every node must run the same setting. Without it ESP-NOW
    // uses the driver's default rate.
    {
        esp_err_t re = esp_wifi_config_espnow_rate(WIFI_IF_STA, (wifi_phy_rate_t)MESH_ESPNOW_LR_RATE);
        meshLrRateOk = (re == ESP_OK);
        if (isSerialConnected()) Serial.printf("[MESH] ESP-NOW TX rate: LR (phy rate %d): %s\n",
                                               (int)MESH_ESPNOW_LR_RATE, esp_err_to_name(re));
#if defined(BOARD_OUISPY_RECON) || defined(CARDPUTER_BRIDGE)
        // Never register the broadcast peer if the driver rejected LR.
        if (!meshLrRateOk) {
            esp_now_deinit();
            return false;
        }
#endif
    }
#else
    if (isSerialConnected()) Serial.println("[MESH] ESP-NOW TX rate: driver default (1 Mbps, not LR)");
#endif
    // NOTE: deliberately no esp_wifi_set_ps()/set_max_tx_power() here. Both
    // abort inside pm_set_sleep_type from wifi_set_channel_process on this
    // core/IDF combo (bootloop, found the hard way). For a disconnected STA
    // the defaults are effectively max anyway.

    esp_now_register_recv_cb(meshRecvCb);
    esp_now_register_send_cb(meshSendCb);

    // Single broadcast peer on the current channel: meshTick only flushes
    // the TX queue while the radio is parked on the mesh channel, so TX
    // always lands there with no per-peer channel pinning (pinned peers fail
    // to send mid-sweep — observed as tx fail counter climbing).
    esp_now_peer_info_t peer;
    memset(&peer, 0, sizeof(peer));
    memset(peer.peer_addr, 0xFF, 6);
    peer.channel = 0;
    peer.ifidx = WIFI_IF_STA;
    peer.encrypt = false;
    if (esp_now_add_peer(&peer) != ESP_OK) {
        if (isSerialConnected()) Serial.println("[MESH] add broadcast peer failed");
        esp_now_deinit();
        return false;
    }

    esp_wifi_set_channel(meshCfg.channel, WIFI_SECOND_CHAN_NONE);
    meshParked = true;

#ifdef RECON_CPZ_RATE
    cpz = {};
#endif
    meshStarted = true;
    lastAnnounce = millis();
    lastTrafficAt = millis();
    if (isSerialConnected()) {
        Serial.printf("[MESH] ESP-NOW LR up: %s node, channel %d, id %02X%02X%02X, fleet key %s\n",
                      meshCfg.home ? "HOME" : "REMOTE", meshCfg.channel,
                      selfId[0], selfId[1], selfId[2], meshKeySet() ? "set" : "OFF");
    }
    return true;
}

void mesh_deinit() {
    if (!meshStarted) return;
    // Best-effort goodbye: peers drop us instantly instead of at the
    // silence threshold. Only leaves if the radio is parked on the mesh
    // channel right now — a mid-sweep bye stays queued and dies with the
    // stack, which the silence threshold covers anyway.
    uint8_t pkt[MESH_BYE_LEN];
    uint8_t n = meshBuildHeader(pkt, MESH_T_BYE, 1);
    n += meshBuildBodyId(pkt + n);
    pkt[n++] = 0;
    meshTxPush(pkt, n);
    meshFlushTxNow();
    delay(80);
    meshStarted = false;
    meshParked = false;
    outActive = false;
    if (pendDet) memset(pendDet, 0, MESH_DET_PENDING * sizeof(MeshPendDet));
    stageReset();
    burstRemaining = 0;
    esp_now_unregister_recv_cb();
    esp_now_unregister_send_cb();
    esp_now_deinit();
}

// Radio duty accounting: how much of the time this node actually sits on
// the mesh channel (and how much of that is shared with a BLE scan, which
// coexistence gives most of the airtime). Two nodes only hear each other
// while both are parked, so these numbers bound the link. Rolling 10 s.
static uint32_t dutyAt = 0, dutyParkMs = 0, dutyBleMs = 0, dutyWinAt = 0;
static bool dutyBle = false;
static uint8_t dutyParkPct = 0, dutyBlePct = 0;

static void dutyAccount(uint32_t now) {
    if (meshParked) {
        uint32_t d = now - dutyAt;
        dutyParkMs += d;
        if (dutyBle) dutyBleMs += d;
    }
    dutyAt = now;
}

void meshSetBlePhase(bool scanning) {
    dutyAccount(millis());
    dutyBle = scanning;
}

void meshDutyStats(uint8_t& parkPct, uint8_t& parkBlePct) {
    parkPct = dutyParkPct;
    parkBlePct = dutyBlePct;
}

static void dutyTick(uint32_t now) {
    if (now - dutyWinAt < 10000) return;
    dutyAccount(now);
    uint32_t win = now - dutyWinAt;
    dutyParkPct = (uint8_t)min(100UL, (unsigned long)(dutyParkMs * 100 / win));
    dutyBlePct = (uint8_t)min(100UL, (unsigned long)(dutyBleMs * 100 / win));
    dutyParkMs = dutyBleMs = 0;
    dutyWinAt = now;
}

void meshParkChannel() {
    if (!meshStarted) return;
    esp_wifi_set_channel(meshCfg.channel, WIFI_SECOND_CHAN_NONE);
    radioCh = meshCfg.channel;
    dutyAccount(millis());
    meshParked = true;
}

void meshUnparkChannel() { dutyAccount(millis()); meshParked = false; }

bool meshIsParked() { return meshStarted && meshParked; }

void meshNoteRadioChannel(uint8_t ch) { radioCh = ch; }

// Narrower than meshUrgent(): only work that justifies pausing BLE — a
// command going out, a reply owed or expected, a fresh detection. Routine
// announces sitting in the queue do NOT count (they are almost always
// there, and counting them starved BLE completely).
bool meshNeedsAir() {
    if (!meshStarted) return false;
    uint32_t now = millis();
    if (outActive || outRepeatLeft || outResendMask || (int32_t)(listenUntil - now) > 0) return true;
    for (int i = 0; i < MESH_DET_PENDING; i++) {
        if (pendDet[i].used && now - pendDet[i].firstAt < MESH_URGENT_MS) return true;
    }
    return false;
}

void meshHoldRadio(uint32_t ms) {
    uint32_t until = millis() + ms;
    if ((int32_t)(until - listenUntil) > 0) listenUntil = until;
}

const char* meshTxRateName() {
#ifdef MESH_ESPNOW_LR_RATE
    if (meshLrRateOk) return (MESH_ESPNOW_LR_RATE == WIFI_PHY_RATE_LORA_250K) ? "lr250k" : "lr500k";
    return "lr-failed";
#else
    return "1m";
#endif
}

void meshStraysJson(String& out) {
    uint32_t now = millis();
    out = "[";
    bool first = true;
    for (int i = 0; i < MESH_STRAY_SLOTS; i++) {
        if (!strays[i].ts || now - strays[i].ts > 60000) continue;
        char b[64];
        snprintf(b, sizeof(b), "%s{\"id\":\"%02X%02X%02X\",\"ch\":%u,\"last\":%lu}",
                 first ? "" : ",", strays[i].id[0], strays[i].id[1], strays[i].id[2],
                 strays[i].ch, (unsigned long)((now - strays[i].ts) / 1000));
        out += b;
        first = false;
    }
    out += "]";
}

static void statedNote(const uint8_t* id, uint8_t ch, uint32_t now) {
    int slot = 0;
    for (int i = 0; i < MESH_STATED_SLOTS; i++) {
        if (stated[i].ts && memcmp(stated[i].id, id, 3) == 0) { slot = i; break; }
        if (stated[i].ts < stated[slot].ts) slot = i;
    }
    MeshStated& s = stated[slot];
    bool same = s.ts && memcmp(s.id, id, 3) == 0 && s.ch == ch && now - s.ts < MESH_STATED_TTL_MS;
    if (!same) {
        memcpy(s.id, id, 3);
        s.ch = ch;
        s.hits = 0;
        s.first = now;
    }
    if (s.hits < 255) s.hits++;
    s.ts = now ? now : 1;
}

// The channel a node last stated, while fresh; 0 = not known.
static uint8_t statedCh(const uint8_t* id, uint32_t now) {
    for (int i = 0; i < MESH_STATED_SLOTS; i++) {
        if (stated[i].ts && memcmp(stated[i].id, id, 3) == 0)
            return now - stated[i].ts < MESH_STATED_TTL_MS ? stated[i].ch : 0;
    }
    return 0;
}

// The other channel the fleet is announcing on (0 = none): the one most nodes
// stated within the window, from two or more of them, or from one node that
// kept stating it for MESH_FLEET_ONE_MS (not one odd burst). [nodes] = how many.
static uint8_t fleetChannel(uint32_t now, uint8_t& nodes) {
    uint8_t best = 0, bestN = 0;
    bool bestLong = false;
    for (int i = 0; i < MESH_STATED_SLOTS; i++) {
        const MeshStated& a = stated[i];
        if (!a.ts || now - a.ts > MESH_FLEET_WINDOW_MS || a.ch == meshCfg.channel) continue;
        uint8_t n = 0;
        bool lng = false;
        for (int j = 0; j < MESH_STATED_SLOTS; j++) {
            const MeshStated& b = stated[j];
            if (!b.ts || now - b.ts > MESH_FLEET_WINDOW_MS || b.ch != a.ch) continue;
            n++;
            if (b.hits >= 3 && b.ts - b.first >= MESH_FLEET_ONE_MS) lng = true;
        }
        if (n > bestN) { bestN = n; best = a.ch; bestLong = lng; }
    }
    nodes = bestN;
    return bestN >= 2 || (bestN == 1 && bestLong) ? best : 0;
}

static void strayRecord(const uint8_t* id, uint8_t ch, uint8_t role, uint32_t now) {
    int slot = 0;
    for (int i = 0; i < MESH_STRAY_SLOTS; i++) {
        if (strays[i].ts && memcmp(strays[i].id, id, 3) == 0) { slot = i; break; }
        if (strays[i].ts < strays[slot].ts) slot = i;
    }
    bool fresh = !(strays[slot].ts && memcmp(strays[slot].id, id, 3) == 0 &&
                   strays[slot].ch == ch && now - strays[slot].ts < 30000);
    memcpy(strays[slot].id, id, 3);
    strays[slot].ch = ch;
    if (role != 0xFF) strays[slot].role = role;
    strays[slot].ts = now ? now : 1;
    if (fresh && isSerialConnected()) {
        Serial.printf("[MESH] node %02X%02X%02X heard on channel %u — fleet channel is %u\n",
                      id[0], id[1], id[2], ch, meshCfg.channel);
    }
}

// The frame being handled came over a USB link (meshInjectUsbFrame): the board on the other end of
// the cable (a mesh detect next to this one) carries it on the air, so this radio never relays it.
static bool curRxUsb = false;

static void meshRelayNow(uint8_t* pkt, uint8_t len) {
    if (curRxUsb) return;
    if (flood_may_relay(pkt[4]) && txCount < MESH_TXQ_SIZE) {
        pkt[4]--;
        sealRelay = true;    // keep the origin's boot/ctr (replay windows key on it)
        if (!meshTxPush(pkt, len)) pkt[4]++;  // no slot: don't burn the ttl
        sealRelay = false;
    }
}

// Managed flood: every node is a repeater, but not every node has to
// speak. A relay waits briefly, and the wait follows the link the frame
// arrived on: heard WEAKLY means it came from far away, so this node
// extends it furthest and goes first; heard strongly means it came from
// next door, so it waits. Once MESH_RELAY_ENOUGH other nodes have carried
// the same frame, ours is dropped. The first copy to reach any node rides
// the longest working hops (fewest hops to the far end), and nobody keeps
// routes: a node that dies or moves just means the next copy goes another
// way. Detections and acks keep their own end-to-end retries on top.
#define MESH_RELAY_SLOTS   12
#define MESH_RELAY_ENOUGH  2       // keep redundancy: two carriers, not one
#define MESH_RELAY_MAX_MS  4000UL  // a relay older than this is stale
struct MeshRelayPend {
    uint8_t pkt[MESH_PKT_MAX]; uint8_t len; uint32_t dueAt, at; bool used;
    uint16_t boot; uint32_t ctr;   // origin's seal counters, carried into the re-seal
};
static MeshRelayPend *relayPend;                   /* [MESH_RELAY_SLOTS], PSRAM (pendDet) */
uint32_t meshRelaySent = 0, meshRelaySuppressed = 0;

/* The buffers pendDet's note lists, once, zeroed as the static arrays were; with no
 * PSRAM they come from internal RAM as before. false: no memory, the mesh stays down. */
static bool meshAllocBuffers() {
    auto get = [](size_t n) -> void* {
        void* p = heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        return p ? p : heap_caps_calloc(1, n, MALLOC_CAP_8BIT);
    };
    if (!pendDet) pendDet = (MeshPendDet*)get(MESH_DET_PENDING * sizeof(MeshPendDet));
    if (!rxQ) rxQ = (uint8_t (*)[MESH_PKT_MAX])get(MESH_RXQ_SIZE * MESH_PKT_MAX);
    if (!stageBuf) stageBuf = (uint8_t*)get(MESH_STAGE_MAX);
    if (!outBuf) outBuf = (uint8_t*)get(MESH_STAGE_MAX);
    if (!relayPend) relayPend = (MeshRelayPend*)get(MESH_RELAY_SLOTS * sizeof(MeshRelayPend));
    return pendDet && rxQ && stageBuf && outBuf && relayPend;
}

// Link signal from the sniff table (sweep phases only); 0 when unknown.
static int8_t meshNeighborRssi(const uint8_t* mac) {
    uint32_t now = millis();
    for (int i = 0; i < MESH_SNIFF_SLOTS; i++) {
        // Signed: the sniffer callback can stamp sniffTs after `now` was read.
        if (sniffTs[i] && (int32_t)(now - sniffTs[i]) < 60000 && memcmp(sniffMac[i], mac, 6) == 0) return sniffRssi[i];
    }
    return 0;
}

// -95 dBm (edge of range) -> ~0 ms, -40 dBm (next door) -> ~110 ms,
// unknown -> the middle; plus jitter so equal links don't collide.
static uint32_t meshRelayDelayMs(int8_t rssi) {
    return flood_relay_delay_ms(rssi, esp_random());
}

static void meshRelay(uint8_t* pkt, uint8_t len, const uint8_t* fromMac) {
    if (curRxUsb || !flood_may_relay(pkt[4])) return;
    uint32_t now = millis();
    for (int i = 0; i < MESH_RELAY_SLOTS; i++) {
        if (relayPend[i].used) continue;
        memcpy(relayPend[i].pkt, pkt, len);
        relayPend[i].len = len;
        relayPend[i].at = now;
        relayPend[i].boot = curBoot;
        relayPend[i].ctr = curCtr;
        relayPend[i].dueAt = now + meshRelayDelayMs(meshNeighborRssi(fromMac));
        relayPend[i].used = true;
        return;
    }
    meshRelayNow(pkt, len);   // table full: plain flood
}

static bool meshRelaysPending() {
    for (int i = 0; i < MESH_RELAY_SLOTS; i++) if (relayPend[i].used) return true;
    return false;
}

// Radio parked: move due relays into the TX queue, or drop the ones
// enough other nodes have already carried.
static void meshRelayTick(uint32_t now) {
    for (int i = 0; i < MESH_RELAY_SLOTS; i++) {
        MeshRelayPend& r = relayPend[i];
        if (!r.used) continue;
        int step = flood_relay_step(r.at, r.dueAt, meshSeenCopies(r.pkt + 6, r.pkt[5]), now, MESH_RELAY_MAX_MS, MESH_RELAY_ENOUGH);
        if (step == FLOOD_STALE) { r.used = false; continue; }
        if (step == FLOOD_WAIT) continue;
        if (step == FLOOD_ENOUGH) {
            r.used = false;
            meshRelaySuppressed++;
            continue;
        }
        if (txCount >= MESH_TXQ_SIZE) return;   // try again next flush
        curBoot = r.boot;
        curCtr = r.ctr;
        meshRelayNow(r.pkt, r.len);
        r.used = false;
        meshRelaySent++;
    }
}

static void meshStartBurst(uint32_t now) {
    lastAnnounce = now;
    burstRemaining = MESH_BURST_LEN;
    burstNextAt = now;
}

// ================================
// loop()-context tick
// ================================
void meshTick() {
    if (meshStarted) rssiTapTick();
    if (!meshStarted) return;
    uint32_t now = millis();

    // Drain RX ring.
    while (true) {
        uint8_t pkt[MESH_PKT_MAX];
        uint8_t rxHop[6];
        uint8_t len = 0, ch = 0;
        portENTER_CRITICAL(&rxMux);
        if (rxCount > 0) {
            memcpy(pkt, rxQ[rxTail], rxLen[rxTail]);
            len = rxLen[rxTail];
            ch = rxChan[rxTail];
            memcpy(rxHop, rxFrom[rxTail], 6);
            curRxUsb = fromUsb(rxHop);
            curRxRssi = rxRssi[rxTail];
            curRxUs = rxUs[rxTail];
            rxTail = (rxTail + 1) % MESH_RXQ_SIZE;
            rxCount--;
        }
        portEXIT_CRITICAL(&rxMux);
        if (len == 0) { curRxUsb = false; break; }

        if (encReady) {
            // Sealed: open it, then the checks the receive callback can't
            // do in the clear any more (self, duplicates, replays, length).
            uint8_t frame[MESH_PKT_MAX];
            memcpy(frame, pkt, len);
            if (!encOpen(frame, len, pkt, len, curBoot, curCtr, now)) continue;
            // From the C5 only voice: the rest, before it marks the duplicate and replay windows,
            // so this radio's own copy is still taken
            bool c5 = fromC5(rxHop);
            if (c5 && pkt[3] != MESH_T_VOICE) { meshRxInjSkip++; continue; }
            if (memcmp(pkt + 6, selfMac, 6) == 0) {
                meshRxSelf++;
                // TALK's own frame back: sent by the C5, heard by this radio (its time on the way)
                if (!c5 && pkt[3] == MESH_T_VOICE && meshOnVoiceSelf && len > MESH_HDR_LEN + 3)
                    meshOnVoiceSelf(pkt + MESH_HDR_LEN + 3, (uint8_t)(len - (MESH_HDR_LEN + 3)));
                continue;
            }
            if (pkt[3] != MESH_T_VOICE && pkt[3] != MESH_T_TRACK && meshSeen(pkt + 6, pkt[5], now)) { meshRxDup++; continue; }
            if (!replayFresh(pkt + MESH_HDR_LEN, curBoot, curCtr, now)) {
                // a voice frame heard by both radios (the S3's and the C5's, TALK on the mesh's
                // channel) is a copy, not a replay
                if (pkt[3] != MESH_T_VOICE) encDropReplay++;
                continue;
            }
            if (!meshLenOk(pkt[3], len)) { meshRxShort++; continue; }
            // a new frame (not ours, not a copy): to a USB link as it came, sealed
            mesh_frame_tap_t tap = meshFrameTap;
            if (tap && !curRxUsb && pkt[3] != MESH_T_VOICE) tap(frame, len, curRxRssi, ch);
        }

        uint8_t type = pkt[3];
        const uint8_t* nodeId = pkt + MESH_HDR_LEN;
        if (meshDenied(nodeId)) {   // a node reported lost: drop, never relay, report
            denyRx++;
            static uint32_t lastReport = 0;
            if (now - lastReport > 60000 || !lastReport) {
                lastReport = now ? now : 1;
                if (isSerialConnected())
                    Serial.printf("DENIED {\"node\":\"%02X%02X%02X\",\"via\":\"%02X:%02X:%02X:%02X:%02X:%02X\",\"ch\":%u,\"n\":%lu}\n",
                                  nodeId[0], nodeId[1], nodeId[2], rxHop[0], rxHop[1], rxHop[2], rxHop[3], rxHop[4], rxHop[5],
                                  ch, (unsigned long)denyRx);
            }
            continue;
        }
        bool isAnnounce = (type == MESH_T_ANNOUNCE);
        uint8_t role = isAnnounce ? pkt[MESH_HDR_LEN + 3] : 0xFF;
        // Announces from current builds state the sender's channel; that
        // beats the radio channel (adjacent-channel leakage fakes links).
        // Its other frames go by the channel it last stated (statedNote).
        if (isAnnounce && len >= MESH_MIN_LEN + 2) {
            uint8_t stated = pkt[MESH_HDR_LEN + 4];
            if (stated >= MESH_CH_MIN && stated <= MESH_CH_MAX) {
                ch = stated;
                statedNote(nodeId, stated, now);
            }
        } else if (!isAnnounce) {
            uint8_t said = statedCh(nodeId, now);
            if (said) ch = said;
        }

        // Same channel as ours (or a heal step listening on healCh, or
        // channel unknown) = a real link. Anything else is a stray: its
        // payload still counts (a detection is a detection), but it is not
        // presence, and it doesn't reset the heal silence timer.
        bool sameCh = ch == 0 || ch == meshCfg.channel || (healActive && ch == healCh);
        if (!sameCh) {
            if (type != MESH_T_VOICE) strayRecord(nodeId, ch, role, now);   // TALK may ride another channel
            bool stated = isAnnounce && len >= MESH_MIN_LEN + 2;
            if (!meshCfg.home && isAnnounce && role == 1 && !healActive &&
                (stated || now - homeLinkedAt > MESH_FOLLOW_WINDOW_MS)) {
                if (followCh != ch || now - followFirstAt > MESH_FOLLOW_WINDOW_MS) {
                    followCh = ch;
                    followHits = 0;
                    followFirstAt = now;
                }
                if (++followHits >= MESH_FOLLOW_HITS) {
                    if (isSerialConnected()) {
                        Serial.printf("[MESH] home %02X%02X%02X is on channel %u — following it (was %u)\n",
                                      nodeId[0], nodeId[1], nodeId[2], ch, meshCfg.channel);
                    }
                    meshCfg.channel = ch;
                    mesh_saveConfig();
                    for (int i = 0; i < MESH_ROSTER_SIZE; i++) roster[i].live = false;
                    followHits = 0;
                    lastTrafficAt = now;
                    meshParkChannel();
                    meshStartBurst(now);
                }
            }
            if (isAnnounce) continue;   // an announce carries nothing else
        } else {
            lastTrafficAt = now;
            if (role == 1) homeLinkedAt = now;
        }

        bool isNewNode = sameCh && meshRosterUpdate(nodeId, isAnnounce, role, now);
        if (sameCh) {
            bool direct = memcmp(rxHop, pkt + 6, 6) == 0;   // sent by the origin itself
#ifdef RECON_CPZ_RATE
            if (encReady && meshCfg.home && isAnnounce && role == 0 && direct && !curRxUsb &&
                len == MESH_MIN_LEN+13 && pkt[MESH_HDR_LEN+4] == meshCfg.channel &&
                !memcmp(pkt+MESH_HDR_LEN+5, "CPZ", 3) && !cpz.standard &&
                (!cpz.sent || now-cpz.sent >= 1000)) {
                memcpy(cpz.mac, rxHop, 6);
                memcpy(cpz.token, pkt+MESH_HDR_LEN+8, 8);
                cpz.asked = now;
                cpz.pending = true;
            }
#endif
            for (int i = 0; i < MESH_ROSTER_SIZE; i++) {
                if (roster[i].live && memcmp(roster[i].id, nodeId, 3) == 0) {
                    memcpy(roster[i].mac, pkt + 6, 6);
                    if (direct) roster[i].lastDirect = now;
                    break;
                }
            }
        }
        if (isNewNode) {
            // Link handshake: answer a new neighbor with a full burst so
            // both sides' rosters (and link LEDs) fill within one frame of
            // each other instead of waiting for the next announce timer.
            meshStartBurst(now);
        }

        switch (type) {
        case MESH_T_DETECT: {
            const uint8_t* body = pkt + MESH_HDR_LEN;
            int8_t rssi   = (int8_t)body[3];
            uint8_t dtype = body[4];
            bool wifiDom  = (body[5] & 0x01) != 0;
            bool upd      = (body[5] & 0x02) != 0;
            // Fixed-width fields (18, 18, 40) that a sender need not end with a NUL: copied by
            // width. strlcpy copied the same bytes but read on past the field to the next
            // NUL to count it, over the rest of the packet and past its buffer.
            char mac[19], ident[19], desc[41];
            memcpy(mac,   body + 6,  18); mac[18] = 0;
            memcpy(ident, body + 24, 18); ident[18] = 0;
            memcpy(desc,  body + 42, 40); desc[40] = 0;

            // Desc arrives sender-truncated to 40 chars; append the mesh
            // provenance inside main.cpp's 64-char description budget.
            char full[64];
            snprintf(full, sizeof(full), "%.40s [mesh %02X%02X%02X]",
                     desc, nodeId[0], nodeId[1], nodeId[2]);
            if (len >= MESH_DETECT_ID_LEN) {
                // Reliable path: alert once per (origin, detId); a home
                // acks every copy (an earlier ack may have been lost).
                uint16_t detId = body[82] | (body[83] << 8);
                const uint8_t* info = pkt + MESH_DETECT_ID_LEN;
                uint8_t infoLen = len > MESH_DETECT_ID_LEN ? (uint8_t)min(len - MESH_DETECT_ID_LEN, MESH_DET_INFO_MAX) : 0;
                if (detSeenFirst(nodeId, detId, now)) meshReport(mac, ident, full, rssi, dtype, wifiDom, upd, info, infoLen);
                if (meshCfg.home) meshSendDetAck(nodeId, detId);
            } else {
                meshReport(mac, ident, full, rssi, dtype, wifiDom, false);   // legacy sender
            }
            meshRelay(pkt, len, rxHop);
            break;
        }
        case MESH_T_DETACK: {
            const uint8_t* body = pkt + MESH_HDR_LEN;
            if (memcmp(body + 3, selfId, 3) == 0) {
                uint16_t detId = body[6] | (body[7] << 8);
                for (int i = 0; i < MESH_DET_PENDING; i++) {
                    if (pendDet[i].used && pendDet[i].detId == detId) {
                        pendDet[i].used = false;
                        detAcked++;
                    }
                }
            } else {
                meshRelay(pkt, len, rxHop);   // carry it back toward its origin
            }
            break;
        }
        case MESH_T_COMMAND:
            meshRelayNow(pkt, len);   // relay first, at once: a reboot command still spreads
            meshHandleCommand(pkt, len);
            break;
        case MESH_T_ACK: {
            uint16_t ackId = pkt[MESH_HDR_LEN + 4] | (pkt[MESH_HDR_LEN + 5] << 8);
            if (ackFirst(nodeId, ackId, now)) {   // count + report each node once
                meshAckRecord(ackId, pkt[MESH_HDR_LEN + 6]);
                meshOnAck(nodeId, pkt[MESH_HDR_LEN + 3], ackId,
                          pkt[MESH_HDR_LEN + 6], pkt[MESH_HDR_LEN + 7]);
            }
            meshRelay(pkt, len, rxHop);
            break;
        }
        case MESH_T_STATUS:
            meshOnStatus(nodeId, pkt + MESH_HDR_LEN + 3, len - (MESH_HDR_LEN + 3));
            meshRelay(pkt, len, rxHop);
            break;
        case MESH_T_DRONE:
            ridFromMesh(pkt + MESH_HDR_LEN, len - MESH_HDR_LEN);
            meshRelay(pkt, len, rxHop);
            break;
        case MESH_T_WD:   // a wardriver's sightings: printed as WD lines here too
            wdFromMesh(pkt + MESH_HDR_LEN, len - MESH_HDR_LEN);
            meshRelay(pkt, len, rxHop);
            break;
        case MESH_T_POS: {   // a GPS node says where it is: the dashboard moves it on the map
            const uint8_t* b = pkt + MESH_HDR_LEN + 3;
            int32_t la = (int32_t)(b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24);
            int32_t lo = (int32_t)(b[4] | b[5] << 8 | b[6] << 16 | (uint32_t)b[7] << 24);
            if (isSerialConnected())
                Serial.printf("POS {\"node\":\"%02X%02X%02X\",\"lat\":%.7f,\"lon\":%.7f,\"acc\":%.1f,\"sats\":%u,\"spd\":%.1f,\"crs\":%.1f}\n",
                              nodeId[0], nodeId[1], nodeId[2], la / 1e7, lo / 1e7, (b[8] | b[9] << 8) / 10.0, b[10],
                              (b[11] | b[12] << 8) / 10.0, (b[13] | b[14] << 8) / 100.0);
            meshOnPos(nodeId, la / 1e7, lo / 1e7, (b[8] | b[9] << 8) / 10.0f, b[10]);
            {   // the nodes riding with it (ride_core.h): placed where it is, each said with "by"
                const uint8_t* ids;
                uint8_t nr = ride_riders(pkt + MESH_HDR_LEN, (size_t)(len - MESH_HDR_LEN), &ids);
                for (uint8_t i = 0; i < nr; i++) {
                    const uint8_t* r = ids + 3 * i;
                    if (meshDenied(r)) continue;
                    if (isSerialConnected())
                        Serial.printf("POS {\"node\":\"%02X%02X%02X\",\"lat\":%.7f,\"lon\":%.7f,\"acc\":%.1f,\"sats\":%u,\"by\":\"%02X%02X%02X\"}\n",
                                      r[0], r[1], r[2], la / 1e7, lo / 1e7, (b[8] | b[9] << 8) / 10.0, b[10], nodeId[0], nodeId[1], nodeId[2]);
                    meshOnPos(r, la / 1e7, lo / 1e7, (b[8] | b[9] << 8) / 10.0f, b[10]);
                }
            }
            meshRelay(pkt, len, rxHop);
            break;
        }
        case MESH_T_CHAT:    // CHAT (chat.cpp): shown when it is for everyone or for this node, carried on
            if (!curRxRssi) curRxRssi = meshNeighborRssi(rxHop);   // heard by this radio (its receive callback has no signal): the tap's
            if (meshOnChat) meshOnChat(nodeId, pkt + MESH_HDR_LEN + 3, (uint8_t)(len - (MESH_HDR_LEN + 3)));
            meshRelay(pkt, len, rxHop);
            break;
        case MESH_T_SENSE:   // a mesh sensor's readings (sense_core.h): a SENSE line where a board prints them, carried on
            if (meshOnSense) meshOnSense(nodeId, pkt + MESH_HDR_LEN, (uint8_t)(len - MESH_HDR_LEN));
            meshRelay(pkt, len, rxHop);
            break;
        case MESH_T_CPZ: {
            if (!encReady || !meshLrRateOk || !sameCh || curRxUsb ||
                len!=MESH_MIN_LEN+sizeof(cpzlink::Frame)) break;
            cpzlink::Frame f;
            memcpy(&f,nodeId+3,sizeof f);
            if (!f.valid()) break;
            if (!memcmp(selfId,f.target,3)) {
                if (cpzReceive) cpzReceive(nodeId,f);
            } else meshRelay(pkt,len,rxHop);
            break;
        }
        case MESH_T_PLUTO:
            if (meshKeySet() && len == MESH_HDR_LEN + 81) {
                if (plutoMeshReceive) plutoMeshReceive(nodeId,nodeId+3);
                meshRelay(pkt,len,rxHop);
            }
            break;
        case MESH_T_TRACK:   // a radar's people, fast (sense_core.h TRACK): ttl 1, never relayed
            if (meshOnTrack) meshOnTrack(nodeId, pkt + MESH_HDR_LEN, (uint8_t)(len - MESH_HDR_LEN));
            break;
        case MESH_T_VOICE:   // TALK (talk.cpp): ttl 1, never relayed
            if (!curRxRssi) {   // heard by this radio: its signal from the tap, when it has one
                for (int i = 0; i < MESH_SNIFF_SLOTS; i++)
                    if (memcmp(sniffMac[i], rxHop, 6) == 0 && now - sniffTs[i] < 2000) curRxRssi = sniffRssi[i];
            }
            if (meshOnVoice) meshOnVoice(nodeId, pkt + MESH_HDR_LEN + 3, (uint8_t)(len - (MESH_HDR_LEN + 3)));
            break;
        case MESH_T_BYE:
            // Controlled shutdown: drop the origin right now so the link
            // LED goes dark instantly instead of at the silence threshold.
            // (Power loss has no bye — that's what the threshold is for.)
            for (int i = 0; i < MESH_ROSTER_SIZE; i++) {
                if (roster[i].live && memcmp(roster[i].id, nodeId, 3) == 0) {
                    roster[i].live = false;
                    if (isSerialConnected()) {
                        Serial.printf("[MESH] node %02X%02X%02X offline (bye)\n",
                                      nodeId[0], nodeId[1], nodeId[2]);
                    }
                }
            }
            break;
        case MESH_T_OTA: {
            // Body: senderId[3], sub, session(2), dest[3], ... (mesh_ota.cpp).
            // Frames for another node are relayed at once (no managed-flood
            // wait: an update is thousands of frames); the sender sends with
            // ttl 1 when the target is in direct range, so nothing relays then.
            const uint8_t* body = pkt + MESH_HDR_LEN;
            if (memcmp(body + 6, selfId, 3) == 0) meshOtaRx(body, len - MESH_HDR_LEN, pkt + 6, rxHop);
            else meshRelayNow(pkt, len);
            break;
        }
        case MESH_T_NACK: {
            // Body: requester[3], sender[3], cmdId(2), missing mask(4).
            const uint8_t* body = pkt + MESH_HDR_LEN;
            if (memcmp(body + 3, selfId, 3) == 0) meshOnNack(body);
            else meshRelay(pkt, len, rxHop);
            break;
        }
        case MESH_T_ANNOUNCE:
        default:
            break;  // announces carry ttl=1 and are never relayed
        }
    }

    dutyTick(millis());   // park/unpark in the drain stamped dutyAt later than `now`

    // Stale partial transfer cleanup.
    // Signed and against the clock now: `now` was read at the top of this
    // tick, and a chunk handled in the drain above stamps stageLastChunk
    // with a later millis(). Unsigned `now - stageLastChunk` then wrapped
    // to ~4e9, read as "stale", and threw away every partly-received
    // multi-chunk command (filter reports from remotes never arrived).
    if (stageActive && (int32_t)(millis() - stageLastChunk) > (int32_t)MESH_STAGE_GAP_MS) stageReset();
    // Selective repeat: rounds over and still holes? Name them to the sender.
    static uint16_t nackFor = 0;
    static uint8_t  nackTries = 0;
    static uint32_t nackAt = 0;
    if (stageActive && stageChunks) {
        if (nackFor != stageCmdId) { nackFor = stageCmdId; nackTries = 0; nackAt = 0; }
        uint32_t t = millis();
        if ((int32_t)(t - stageLastChunk) > MESH_NACK_QUIET_MS && nackTries < MESH_NACK_TRIES &&
            (!nackAt || (int32_t)(t - nackAt) > MESH_NACK_QUIET_MS)) {
            uint32_t want;
            if (stageHaveFinal) {
                uint16_t lastIdx = stageTotal == 0 ? 0 : (stageTotal - 1) / MESH_CMD_CHUNK;
                uint32_t need = (lastIdx >= 31) ? 0xFFFFFFFFUL : ((1UL << (lastIdx + 1)) - 1);
                want = need & ~stageChunks;
            } else {
                want = ~stageChunks;   // the tail too: the sender trims to its length
            }
            if (want) {
                meshSendNack(stageOrigin, stageCmdId, want);
                meshHoldRadio(3000);
                nackTries++;
                nackAt = t;
            }
        }
    }
    static uint16_t stalledLogged = 0;
    if (stageActive && stalledLogged != stageCmdId && (int32_t)(millis() - stageLastChunk) > 8000) {
        stalledLogged = stageCmdId;
        if (isSerialConnected()) {
            Serial.printf("[MESH] transfer %02X%02X%02X/%u stalled 8 s: chunks %08lX%s\n",
                          stageOrigin[0], stageOrigin[1], stageOrigin[2], stageCmdId,
                          (unsigned long)stageChunks, stageHaveFinal ? " (final seen)" : "");
        }
    }

    // Fleet follow (fleetChannel): a remote with no link on its own channel
    // joins the channel its fleet is announcing on, at once, mid-heal too.
    // The home stays the anchor: it moves only by meshrechan.
    if (!meshCfg.home && meshNodeCount() == 0 && now - lastTrafficAt > MESH_FLEET_QUIET_MS) {
        uint8_t n = 0, ch = fleetChannel(now, n);
        if (ch) {
            if (isSerialConnected()) {
                Serial.printf("[MESH] the fleet is on channel %u (%u node%s) — joining it (was %u)\n",
                              ch, n, n == 1 ? "" : "s", meshCfg.channel);
            }
            meshCfg.channel = ch;
            mesh_saveConfig();
            for (int i = 0; i < MESH_ROSTER_SIZE; i++) roster[i].live = false;
            healActive = false;
            followHits = 0;
            lastTrafficAt = now;
            meshParkChannel();
            meshStartBurst(now);
        }
    }

    // Channel auto-heal: silent too long while meshing → walk the mesh
    // channels (1-11, the same range the config allows), listening on each.
    // Any mesh traffic adopts that channel permanently. The loop() bypasses
    // the scan phase machine while this runs so nothing fights the changes.
    // The HOME is the channel anchor: it never wanders (its channel changes
    // only by meshrechan, which takes the whole fleet along). Remotes heal.
    if (healAllowed && !meshCfg.home && !healActive && meshNodeCount() == 0 &&
        now - lastTrafficAt > MESH_HEAL_AFTER_MS) {
        healActive = true;
        healCh = MESH_CH_MIN;
        healStepAt = now;
        esp_wifi_set_channel(healCh, WIFI_SECOND_CHAN_NONE);
        radioCh = healCh;
        meshParked = true;
        if (isSerialConnected()) Serial.println("[MESH] alone >2min — sweeping channels for the fleet");
    }
    if (healActive) {
        if (now - lastTrafficAt <= MESH_HEAL_DWELL_MS && now - healStepAt > 500) {
            meshCfg.channel = healCh;
            mesh_saveConfig();
            healActive = false;
            meshStartBurst(now);
            if (isSerialConnected()) {
                Serial.printf("[MESH] fleet found on channel %d — adopted and saved\n", healCh);
            }
        } else if (now - healStepAt >= MESH_HEAL_DWELL_MS) {
            if (healCh >= MESH_CH_MAX) {
                // One full pass found nobody: go home to the saved channel
                // and try again after another quiet spell, so a node whose
                // fleet is simply switched off doesn't stop scanning for good.
                healActive = false;
                lastTrafficAt = now;
                meshParkChannel();
                if (isSerialConnected()) Serial.println("[MESH] heal pass found no fleet — back to saved channel");
            } else {
                healCh++;
                healStepAt = now;
                esp_wifi_set_channel(healCh, WIFI_SECOND_CHAN_NONE);
                radioCh = healCh;
            }
        }
    }

    // Flush the TX queue (parked-gated; no-op during sweeps).
    static uint32_t lastFailReport = 0;
    meshFlushTx(meshTxLeave);
#ifdef RECON_CPZ_RATE
    cpzReply();
#endif
    if (sendFailures > 0 && now - lastFailReport > 10000) {
        lastFailReport = now;
        if (isSerialConnected()) {
            Serial.printf("[MESH] %lu TX unacknowledged (broadcast ACK is best-effort)\n",
                          (unsigned long)sendFailures);
        }
        sendFailures = 0;
    }

    // Presence bursts: MESH_BURST_LEN frames MESH_BURST_GAP_MS apart. Each
    // lands in a peer's mesh window roughly half the time, so a burst makes
    // per-period delivery near certain and the link LED's freshness window
    // can be a few seconds: a yanked node shows offline in ~4.5 s and a
    // live link never flickers.
    if (burstRemaining > 0 && now >= burstNextAt) {
        meshSendAnnounce();
        burstRemaining--;
        burstNextAt = now + MESH_BURST_GAP_MS;
    }
    unsigned long announceInterval = (meshNodeCount() > 0) ? MESH_ANNOUNCE_MS
                                                           : MESH_ANNOUNCE_LONE_MS;
    if (now - lastAnnounce >= announceInterval) meshStartBurst(now);

    // Prune silent nodes.
    static unsigned long lastPrune = 0;
    if (now - lastPrune >= 3000) {
        lastPrune = now;
        for (int i = 0; i < MESH_ROSTER_SIZE; i++) {
            if (roster[i].live && now - roster[i].lastSeen >= MESH_ROSTER_TIMEOUT) {
                if (isSerialConnected()) {
                    Serial.printf("[MESH] node %02X%02X%02X offline\n",
                                  roster[i].id[0], roster[i].id[1], roster[i].id[2]);
                }
                roster[i].live = false;
            }
        }
    }
}
