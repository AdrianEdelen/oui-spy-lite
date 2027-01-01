// Firmware updates over the ESP-NOW mesh. Protocol overview in mesh_ota.h.
#include "mesh_ota.h"
#include "ouispy_exp.h"
#include "sdkconfig.h"
#include "mesh.h"
#include "c5_ota.h"
#include <Preferences.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_heap_caps.h>
#include <mbedtls/sha256.h>
#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console */

bool isSerialConnected();
void wdLogRelease() __attribute__((weak));   // rb_wardrive.cpp: the Recon's wardrive log
void detlogRelease(void) __attribute__((weak));   // rb_detlog.cpp: the Recon's catch log
void rb_cap_ram_release(void) __attribute__((weak));   // rb_capture.cpp: the capture's copy in memory (ring:cap)

#define OTA_CHUNK      192     // data bytes per frame (sealed frame stays <= 250)
#define OTA_WIN        32      // chunks per window (bitmap is a u32)
#define OTA_SUB_DATA   1       // home -> target: idx(2) data
#define OTA_SUB_STATE  2       // target -> home (v1): base(2) bitmap(4) status(1) err(1)
#define OTA_SUB_POLL   3       // home -> target: "where are you?"
#define OTA_SUB_ABORT  4       // home -> target
#define OTA_SUB_STATE2 5       // target -> home (v2): count(2) status err n, n x (start(2) len(2)) missing
#define OTA_RANGES     40      // missing ranges per STATE2 (keeps the sealed frame < 250)
#define OTA_ST_RECV    0
#define OTA_ST_DONE    3
#define OTA_ST_FAIL    4
#define OTA_HDR        9       // senderId(3) sub(1) session(2) dest(3)

// Failure codes in STATE (also printed by the home).
enum { OTA_E_NONE, OTA_E_WRITE, OTA_E_HASH, OTA_E_IMAGE, OTA_E_BOOT, OTA_E_ABORT, OTA_E_TIMEOUT };
static const char* const OTA_ERR[] = { "", "flash write failed", "SHA-256 mismatch",
                                       "image rejected by ESP-IDF", "could not set boot partition",
                                       "aborted", "timed out" };

static void put16(uint8_t* p, uint16_t v) { p[0] = v & 0xFF; p[1] = v >> 8; }
static void put32(uint8_t* p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (v >> (8 * i)) & 0xFF; }
static uint16_t get16(const uint8_t* p) { return p[0] | (p[1] << 8); }
static uint32_t get32(const uint8_t* p) { return p[0] | (p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static void hexId(const uint8_t id[3], char out[7]) { snprintf(out, 7, "%02X%02X%02X", id[0], id[1], id[2]); }

static void otaHeader(uint8_t* b, uint8_t sub, uint16_t session, const uint8_t dest[3]) {
    meshSelfIdBytes(b);
    b[3] = sub;
    put16(b + 4, session);
    memcpy(b + 6, dest, 3);
}

// =====================================================================
// Home: staging (image arrives over USB into the spare partition)
// =====================================================================
static const esp_partition_t* stagePart = nullptr;
static uint32_t stageSize = 0, stageWritten = 0;
static uint8_t stageSha[32];
static uint8_t* stageBuf = nullptr;          // whole image in PSRAM while it arrives
static bool stageOpen = false, stageReady = false;
static bool stageC5 = false;                 // the staged image is for the board's C5 (c5_ota.h)
static bool stageOther = false;              // ... for another chip: a mesh sensor node's ESP32-C6 (fwsend only)
static bool stageLater = false;              // no PSRAM block for it at fwbegin: its first data decides (stageDecide)
static esp_ota_handle_t stageOta = 0;        // the spare slot open: an image for this chip going straight into it

// PSRAM free, and its largest free block (bytes; 0 without PSRAM). An image staged in memory needs one
// block its size: on a Recon's 8 MB, the wardrive and catch logs (2.5 MB), the PCAP or BLE SNIFF mode's
// capture ring (6, 4 or 2 MB, taken when either mode first starts and kept until a restart), the
// screens' buffers and every malloc over 4 KB (CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL) all sit in it.
static uint32_t psramFree() { return (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM); }
static uint32_t psramLargest() { return (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM); }

// An ESP-IDF app image built for a chip other than this one (its header's chip id): an image this
// board only passes on to the node it is for, as a mesh sensor node's.
static bool imgChipOther(const uint8_t* h, uint32_t len) {
    return len > 24 && h[0] == 0xE9 && (uint16_t)(h[12] | (h[13] << 8)) != (uint16_t)CONFIG_IDF_FIRMWARE_CHIP_ID;
}
static uint32_t stageLastAt = 0;
static mbedtls_sha256_context stageCtx;

// The image is collected in PSRAM and only written to flash at fwend, when
// the USB link is quiet: flash writes while USB data was streaming in reset
// the S3 (the home dropped off USB a few KB into staging).
// With no PSRAM block its size at fwbegin (2026-12-08: a Recon refused its own
// 4.4 MB image, "no PSRAM for the image", where a 1.5 MB C5 image had gone in
// the same evening), an image for this chip goes straight into the spare slot
// as it comes, where fwend would have put it, a sector erased as each is
// reached. Nothing streams in meanwhile: each fwdata line is answered once it
// is written, and the uploaders (the app, recon_ota.py) send the next only
// then. An image for a C5 or another chip stays in PSRAM after fwend (never in
// the spare slot), so room is made for it in PSRAM as before.
static void stageDrop() {
    if (stageOpen) mbedtls_sha256_free(&stageCtx);
    stageOpen = false;
    stageLater = false;
    if (stageOta) { esp_ota_abort(stageOta); stageOta = 0; }
    if (stageBuf) { free(stageBuf); stageBuf = nullptr; }
}

// PSRAM for an image that stays in memory (a C5's, another chip's). The Recon's
// logs make room if they must: the update restarts the node, which empties them
// anyway, and the app is told the lines they held are lost.
static uint8_t* stageRoom(uint32_t size) {
    uint8_t* p = (uint8_t*)ps_malloc(size);
    if (!p && wdLogRelease) {           // the wardrive log (2 MB)
        wdLogRelease();
        p = (uint8_t*)ps_malloc(size);
    }
    if (!p && detlogRelease) {          // ... then the catch log (512 KB)
        detlogRelease();
        p = (uint8_t*)ps_malloc(size);
    }
    if (!p && rb_cap_ram_release) {     // ... then the capture's copy in memory (up to 4 MB on the OUI SPY)
        rb_cap_ram_release();
        p = (uint8_t*)ps_malloc(size);
    }
    return p;
}

// Why the spare slot would not open: almost always a running image still on
// trial, its spare slot holding the image to roll back to (otaRollbackTick).
static const char* otaBeginWhy() {
    const esp_partition_t* run = esp_ota_get_running_partition();
    esp_ota_img_states_t st = ESP_OTA_IMG_UNDEFINED;
    if (run && esp_ota_get_state_partition(run, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY)
        return "the running firmware is not confirmed yet (its spare slot holds the one to go back to): try again in a minute";
    return "esp_ota_begin failed";
}

// The first data of an image that had no PSRAM block at fwbegin: its header says which chip it is for.
static bool stageDecide(const uint8_t* data, uint16_t len, String& err) {
    stageLater = false;
    if (len <= 24 || c5OtaIsC5Image(data, len) || imgChipOther(data, len)) {
        // A C5's or another chip's (or too short to tell): in PSRAM, room made for it
        stageBuf = stageRoom(stageSize);
        if (stageBuf) return true;
        char b[96];
        snprintf(b, sizeof b, "no PSRAM for the image (its largest free block is %u KB, %u KB free)",
                 (unsigned)(psramLargest() >> 10), (unsigned)(psramFree() >> 10));
        err = b;
        return false;
    }
    // This chip's: into the spare slot from here on, so fwend has nothing left to write
    if (esp_ota_begin(stagePart, OTA_WITH_SEQUENTIAL_WRITES, &stageOta) != ESP_OK) {
        stageOta = 0;
        err = otaBeginWhy();
        return false;
    }
    return true;
}

// A console upload in progress (fwbegin .. fwend, 30 s of silence ends it):
// the C5 co-scan keeps the C5 off video meanwhile (its USB passthrough
// starved the upload and the S3 restarted mid-way).
static uint32_t stagingAt;
bool otaStaging() { return stagingAt && millis() - stagingAt < 30000; }

static const char* slotBusy();   // (below, with the sender and the receiver)

bool otaStageBegin(uint32_t size, const uint8_t sha[32], String& err) {
    // Not over an image going out or coming in: both use the spare slot (and a C5's image going
    // out, its PSRAM copy), which a new image overwrites from its first data on.
    if (const char* why = slotBusy()) { err = why; return false; }
    stagingAt = millis() | 1;
    stageDrop();
    stageReady = false;
    stageC5 = false;
    stageOther = false;
    stagePart = esp_ota_get_next_update_partition(nullptr);
    if (!stagePart) { err = "no OTA partition (flash this node once over USB with the OTA layout)"; return false; }
    if (size == 0 || size > stagePart->size) { err = "image does not fit the OTA partition"; return false; }
    stageBuf = (uint8_t*)ps_malloc(size);
    // No block that size: the first data says which chip the image is for (stageDecide), and with it
    // whether it goes straight into the spare slot (nothing freed for it) or needs room made in PSRAM.
    stageLater = !stageBuf;
    if (stageLater && isSerialConnected())
        Serial.printf("[OTA] PSRAM has no %u KB block (its largest is %u KB, %u KB free): an image for this board goes straight into its spare slot\n",
                      (unsigned)(size >> 10), (unsigned)(psramLargest() >> 10), (unsigned)(psramFree() >> 10));
    // (one for a C5 or another chip still needs that block: the logs make room for it then)
    stageSize = size;
    stageWritten = 0;
    memcpy(stageSha, sha, 32);
    mbedtls_sha256_init(&stageCtx);
    mbedtls_sha256_starts(&stageCtx, 0);
    stageOpen = true;
    stageLastAt = millis();
    return true;
}

bool otaStageData(uint32_t offset, const uint8_t* data, uint16_t len, String& err) {
    stagingAt = millis() | 1;
    if (!stageOpen) { err = "no fwbegin"; return false; }
    if (offset != stageWritten) { err = "expected offset " + String(stageWritten); return false; }
    if (stageWritten + len > stageSize) { err = "past the announced size"; return false; }
    if (stageLater && len && !stageDecide(data, len, err)) { stageDrop(); return false; }
    if (stageOta) {
        // (an erase every 4 KB, ~50 ms: the line is answered after it, as the uploaders wait for)
        if (len && esp_ota_write(stageOta, data, len) != ESP_OK) { err = "flash write failed"; stageDrop(); return false; }
    } else if (stageBuf) {
        memcpy(stageBuf + stageWritten, data, len);
    }
    mbedtls_sha256_update(&stageCtx, data, len);
    stageWritten += len;
    stageLastAt = millis();
    return true;
}

bool otaStageEnd(String& err) {
    stagingAt = millis() | 1;   // the C5 relay (fwc5) usually follows within seconds
    if (!stageOpen) { err = "no fwbegin"; return false; }
    uint8_t got[32];
    mbedtls_sha256_finish(&stageCtx, got);
    mbedtls_sha256_free(&stageCtx);
    stageOpen = false;
    stageLater = false;
    bool ok = false;
    esp_ota_handle_t h = 0;
    if (stageWritten != stageSize) err = "short image";
    else if (memcmp(got, stageSha, 32) != 0) err = "SHA-256 mismatch";
    else if (stageOta) {
        // Already in the spare slot (no PSRAM block for it at fwbegin): only ESP-IDF's check is left
        ok = esp_ota_end(stageOta) == ESP_OK;   // (the handle is gone either way)
        stageOta = 0;
        if (!ok) err = "image rejected by ESP-IDF (not a valid ESP32-S3 app?)";
    }
    else if (c5OtaIsC5Image(stageBuf, stageSize)) {
        // An image for the Recon's C5: it stays in PSRAM, for fwc5 or for
        // fwsend to another Recon. Never in the spare slot: right after an
        // update that slot holds the image to roll back to.
        stageC5 = true;
        stageReady = true;
        return true;
    }
    else if (imgChipOther(stageBuf, stageSize)) {
        // An image for another chip (a mesh sensor node's ESP32-C6): it stays in PSRAM for fwsend
        // to that node. Never in the spare slot (it would not run here), never installed here.
        stageOther = true;
        stageReady = true;
        return true;
    }
    /* Erased a sector at a time as it is written (not all 1.4 MB up front: 12 s of erase with the
     * cache off starved Bluetooth, and the phone that sent the image dropped right at its OK
     * fwend), a breath between sectors for the Bluetooth host */
    else if (esp_ota_begin(stagePart, OTA_WITH_SEQUENTIAL_WRITES, &h) != ESP_OK) err = otaBeginWhy();
    else {
        ok = true;
        for (uint32_t off = 0; off < stageSize && ok; off += 4096) {
            uint32_t n = stageSize - off < 4096 ? stageSize - off : 4096;
            if (esp_ota_write(h, stageBuf + off, n) != ESP_OK) { err = "flash write failed"; ok = false; }
            vTaskDelay(pdMS_TO_TICKS(3));
            /* the phone hears the save go on (its link otherwise sat silent for the ~25 s) */
            if (off % (128 * 1024) == 0 && off && isSerialConnected())
                Serial.printf("[OTA] saving the image: %u%%\n", (unsigned)((uint64_t)off * 100 / stageSize));
        }
        if (!ok) esp_ota_abort(h);
        else if (esp_ota_end(h) != ESP_OK) { err = "image rejected by ESP-IDF (not a valid ESP32-S3 app?)"; ok = false; }
    }
    if (stageOta) { esp_ota_abort(stageOta); stageOta = 0; }   // straight into the slot, but short or not the image announced
    free(stageBuf);
    stageBuf = nullptr;
    stageReady = ok;
    return ok;
}

// An upload the dashboard abandoned (closed, crashed) must not hold the
// node in update mode forever: after a minute of silence, drop it.
static void stageTick(uint32_t now) {
    if (stageOpen && now - stageLastAt > 60000) {
        stageDrop();
        if (isSerialConnected()) Serial.println("[OTA] firmware upload abandoned (no data for 60 s)");
    }
}

#if OUISPY_EXP_FAST_USB_FLASH
bool otaStageReceiving() {
    return stageOpen && (uint32_t)(millis() - stageLastAt) < 60000;
}

void otaStageTick() {
    stageTick(millis());
}
#else
bool otaStageReceiving() { return false; }
void otaStageTick() {}
#endif

bool otaStaged(uint32_t& size) { size = stageSize; return stageReady; }
bool otaStagedC5() { return stageReady && stageC5; }

// The staged C5 image to this board's C5: a copy while PSRAM holds a second one, so it stays
// staged for fwsend to another Recon; else the staged image itself (nothing else in PSRAM is
// dropped for it), and fwsend wants it staged again. Whether the C5 side would take it is asked
// first, so a refusal (no slot for it yet: c5boot another first) never costs the staged image.
bool otaStagedToC5(String& err) {
    if (!stageReady || !stageC5 || !stageBuf) { err = "no C5 image staged (fwbegin/fwdata/fwend a C5 image first)"; return false; }
    if (!c5OtaWouldTake(stageBuf, stageSize, err)) return false;
    uint8_t* buf = (uint8_t*)ps_malloc(stageSize);
    if (buf) memcpy(buf, stageBuf, stageSize);
    else {
        buf = stageBuf;
        stageBuf = nullptr;
        stageReady = false;
        stageC5 = false;
        if (isSerialConnected()) Serial.println("[OTA] no PSRAM for a copy: the staged image itself goes to the C5 (stage it again for fwsend)");
    }
    return c5OtaStart(buf, stageSize, stageSha, err);
}

bool otaSelfInstall(String& err) {
    if (!stageReady) { err = "nothing staged"; return false; }
    if (stageC5) return otaStagedToC5(err);   // caller: no restart (otaStagedC5)
    if (stageOther) { err = "the staged image is for another chip: it goes to its node (fwsend <id>)"; return false; }
    if (esp_ota_set_boot_partition(stagePart) != ESP_OK) { err = "could not set boot partition"; return false; }
    return true;   // caller announces and restarts
}

// =====================================================================
// Home: sending one staged image to one target
// =====================================================================
// Two receivers exist in the field. v1 (the first OTA build) takes a window
// of 32 chunks at a time and reports it with STATE. v2 holds the whole image
// in PSRAM, takes chunks in any order and reports missing ranges with
// STATE2 (the first 40 runs of chunks it is missing), with no stop-and-wait
// (v1 crawled at ~5 kbps on a weak link). The sender learns which one it
// talks to from the first report.
//
// v2, sending. Every report goes into a map of the image: a bit for each chunk the target is
// known to have, a bit for each chunk known lost (missing from a report made well after it went
// out: TX_HOLD_MS). Lost chunks go again first, lowest first, then the image carries on where it
// was, so the holes stay near the front, where a report still lists them all. A report is asked
// for (POLL) whenever one is overdue, not only once there is nothing left to send. With the image
// all sent and nothing known lost, chunks not yet confirmed go again unasked while it waits, and
// it polls quickly, so the target's DONE (three copies, then answers for 2.5 s before it restarts)
// is heard. Should all of those be lost, a target of this build answers the polls with DONE again
// for a minute once it is back from the restart (doneAnswer, below): it is heard then.
// The sender this replaced resent one report's ranges and then sat idle until the next report
// came, polling only then, from the top of every report it heard. On 2026-12-05 the first pass
// to a remote node took two minutes and the rest eight more. In a model of both ends (the
// channel of test/host/mesh_ota_test.cpp) losing about nine reports in ten on the way back does
// just that to it, and it gave up ("target went silent") on targets that had finished, their
// DONE lost; this sender takes under four minutes there.
enum { TX_IDLE, TX_OFFER, TX_SEND, TX_DONE, TX_FAIL };
static uint8_t txState = TX_IDLE;
static uint8_t txProto = 0;                      // 1 = v1 windows, 2 = v2 stream
static uint8_t txTarget[3];
static uint16_t txSession;
static uint32_t txChunks, txBase, txAcked;       // v1: window base; acked bitmap of it
static uint32_t txSentMask;                      // v1: sent in the current round
static uint32_t txCursor, txGot;                 // v2: next chunk never sent; most chunks the target reported
static uint8_t* txHave = nullptr;                // v2: a bit per chunk the target has
static uint8_t* txLost = nullptr;                // v2: a bit per chunk to send again
static uint16_t* txSentAt = nullptr;             // v2: when each chunk last went out (millis, low 16 bits)
static uint32_t txLostN, txLostLo, txHaveN, txHaveLo, txBlindI;   // v2: lost chunks, none below txLostLo; chunks had, the first not; the unasked sweep
static uint32_t txOfferAt, txLastStateAt, txLastPushAt, txPollAt, txStartAt, txReportAt, txDirectAt, txRelayAt, txNearAt;
static uint8_t txPolls;
static bool txDirect = false;                    // target heard first-hand lately
static char txErr[80];

#define TX_HOLD_MS      300     // v2: a chunk sent this recently may still be on its way: a report that misses it is older
#define TX_AGAIN_MS     300     // v2: a chunk not known lost goes again unasked at most this often, and an eighth of the
                                //     time since the last report more (a target gone, or restarted into the image its DONE
                                //     lost, takes less of the channel while the sender waits it out)
#define TX_POLL_QUIET   700     // v2: while sending, poll once no report came for this long (the target sends one every 500 ms) ...
#define TX_POLL_EVERY   300     //     ... and again this often until one comes
#define TX_POLL_END     120     // v2: all sent, nothing known lost: poll this often (a relayed target: TX_POLL_EVERY) ...
#define TX_NEAR         128     //     ... and once no more than this many are unconfirmed, its DONE may be near (three
                                //     copies, then answers to polls for 2.5 s before it restarts): a target heard first-hand
#define TX_POLL_NEAR    20      //     then gets one every this many ms, two a pass at most ...
#define TX_QUIET_MS     10000   // v2: ... but not after no report for this long
#define TX_POLL_OFFER   500     // v2: while the offer waits, poll this often
#define TX_SILENT_MS    60000   // v2: no report for this long: the target is gone

// The waits above were set on nodes' images (1.4-1.8 MB). A target erases and writes an image bigger than
// 2 MB for longer (about 12 s a MB on these boards, a minute for a Recon's own 4.4 MB), and one of an older
// build says nothing meanwhile: it erases the whole image first when its PSRAM cannot hold it (at the
// offer), or writes it in one go once it has it all (at the end). It gets that much longer there.
static uint32_t txBigMs() {
    const uint32_t two = 2u << 20;
    return stageSize > two ? (uint32_t)((uint64_t)(stageSize - two) * 12 / 1000) : 0;
}

static bool mapHas(const uint8_t* m, uint32_t i) { return m[i >> 3] & (1 << (i & 7)); }
static void mapSet(uint8_t* m, uint32_t i) { m[i >> 3] |= 1 << (i & 7); }
static void mapClr(uint8_t* m, uint32_t i) { m[i >> 3] &= ~(1 << (i & 7)); }

static void txRelease() {
    free(txHave);
    free(txLost);
    free(txSentAt);
    txHave = txLost = nullptr;
    txSentAt = nullptr;
}

// The v2 map, in PSRAM where there is some (a 1.4 MB image: 7342 chunks, 16 KB).
static bool txAlloc(uint32_t chunks) {
    txRelease();
    size_t bytes = (chunks + 7) / 8;
    void* p[3] = { nullptr, nullptr, nullptr };
    size_t n[3] = { bytes, bytes, chunks * sizeof(uint16_t) };
    for (int i = 0; i < 3; i++) {
        p[i] = psramFound() ? ps_malloc(n[i]) : nullptr;
        if (!p[i]) p[i] = malloc(n[i]);
    }
    txHave = (uint8_t*)p[0];
    txLost = (uint8_t*)p[1];
    txSentAt = (uint16_t*)p[2];
    if (!txHave || !txLost || !txSentAt) { txRelease(); return false; }
    memset(txHave, 0, bytes);
    memset(txLost, 0, bytes);
    memset(txSentAt, 0, n[2]);
    return true;
}

static uint32_t winSize(uint32_t base) { uint32_t left = txChunks - base; return left < OTA_WIN ? left : OTA_WIN; }
static uint32_t winFull(uint32_t base) { uint32_t n = winSize(base); return n >= 32 ? 0xFFFFFFFFUL : ((1UL << n) - 1); }

static void txReport(const char* state) {
    if (!isSerialConnected()) return;
    char id[7];
    hexId(txTarget, id);
    uint32_t done = (txProto == 2 ? txGot : txBase) * OTA_CHUNK;
    if (done > stageSize || txState == TX_DONE) done = stageSize;
    uint32_t pct = stageSize ? (uint32_t)((uint64_t)done * 100 / stageSize) : 0;
    uint32_t secs = (millis() - txStartAt) / 1000;
    uint32_t kbps = secs ? (done * 8 / 1000) / secs : 0;
    Serial.printf("OTA {\"node\":\"%s\",\"state\":\"%s\",\"pct\":%u,\"bytes\":%u,\"size\":%u,\"kbps\":%u,\"direct\":%d,\"proto\":%u,\"err\":\"%s\"}\n",
                  id, state, pct, done, stageSize, kbps, txDirect ? 1 : 0, txProto, txErr);
}

static void txFail(const char* why) {
    strlcpy(txErr, why, sizeof(txErr));
    txState = TX_FAIL;
    txRelease();
    uint8_t b[OTA_HDR];
    otaHeader(b, OTA_SUB_ABORT, txSession, txTarget);
    meshOtaSend(b, sizeof(b), true);
    txReport("failed");
}

uint16_t otaOfferPayload(const uint8_t target[3], uint8_t* out) {
    // {session u16, size u32, sha[32], home id[3], proto u8}. v1 receivers
    // read the first 41 bytes and ignore the rest.
    uint8_t home[3];
    meshSelfIdBytes(home);
    uint16_t session = (uint16_t)random(1, 0x10000);
    put16(out, session);
    put32(out + 2, stageSize);
    memcpy(out + 6, stageSha, 32);
    memcpy(out + 38, home, 3);
    out[41] = 2;
    return 42;
}

void otaSendBegin(const uint8_t target[3], uint16_t session) {
    memcpy(txTarget, target, 3);
    txSession = session;
    txChunks = (stageSize + OTA_CHUNK - 1) / OTA_CHUNK;
    txBase = txAcked = txSentMask = 0;
    txCursor = txGot = 0;
    txLostN = txLostLo = txHaveN = txHaveLo = txBlindI = 0;
    txProto = 0;
    txPolls = 0;
    txDirect = false;
    txErr[0] = 0;
    txOfferAt = txStartAt = txReportAt = millis();
    txLastStateAt = txLastPushAt = txPollAt = txDirectAt = txRelayAt = txNearAt = 0;
    txState = TX_OFFER;
    txReport("offered");
    if (!txAlloc(txChunks)) txFail("no memory for the send");
}

bool otaOffering() { return txState == TX_OFFER; }

void otaSendAbort() {
#if OUISPY_EXP_FAST_USB_FLASH
    if (stageOpen) stageDrop();
#endif
    if (txState == TX_OFFER || txState == TX_SEND) txFail("aborted");
}

// Common to both report kinds: who sent it, first-hand or relayed.
static bool txStateFor(const uint8_t* b, const uint8_t* originMac, const uint8_t* rxHop) {
    if (txState != TX_OFFER && txState != TX_SEND) return false;
    if (memcmp(b, txTarget, 3) != 0 || get16(b + 4) != txSession) return false;
    uint32_t now = millis();
    if (memcmp(originMac, rxHop, 6) == 0) txDirectAt = now ? now : 1;
    // Sticky for a few seconds: one relayed copy doesn't flip every data
    // frame to relaying (and doubling the airtime).
    txDirect = txDirectAt && now - txDirectAt < 8000;
    txLastStateAt = now;
    txPolls = 0;
    return true;
}

static bool txStatusDone(uint8_t status, uint8_t err) {
    if (status == OTA_ST_FAIL) { txFail(err < sizeof(OTA_ERR) / sizeof(OTA_ERR[0]) ? OTA_ERR[err] : "target failed"); return true; }
    if (status == OTA_ST_DONE) { txBase = txGot = txChunks; txState = TX_DONE; txRelease(); txReport("done"); return true; }
    if (txState == TX_OFFER) txState = TX_SEND;
    return false;
}

static void txOnState(const uint8_t* b, uint8_t len, const uint8_t* originMac, const uint8_t* rxHop) {   // v1
    if (len < OTA_HDR + 8 || !txStateFor(b, originMac, rxHop)) return;
    txProto = 1;
    uint32_t base = get16(b + OTA_HDR), bitmap = get32(b + OTA_HDR + 2);
    if (txStatusDone(b[OTA_HDR + 6], b[OTA_HDR + 7])) return;
    if (base > txBase) { txBase = base; txAcked = bitmap; txSentMask = 0; }
    else if (base == txBase) { txAcked = bitmap; txSentMask = txAcked; }   // resend only what's missing
}

// v2: chunks [from, to) are at the target.
static void txMarkHave(uint32_t from, uint32_t to) {
    for (uint32_t i = from; i < to; i++) {
        if (mapHas(txHave, i)) continue;
        mapSet(txHave, i);
        txHaveN++;
        if (mapHas(txLost, i)) { mapClr(txLost, i); txLostN--; }
    }
    while (txHaveLo < txChunks && mapHas(txHave, txHaveLo)) txHaveLo++;
}

// v2: chunk i was missing when the target made a report heard just now. Lost, unless it went
// out too recently for that report to show it (it is on its way), or never went out.
static void txMarkLost(uint32_t i, uint16_t now16) {
    if (i >= txCursor || mapHas(txHave, i) || mapHas(txLost, i)) return;
    if ((uint16_t)(now16 - txSentAt[i]) < TX_HOLD_MS) return;
    mapSet(txLost, i);
    txLostN++;
    if (i < txLostLo) txLostLo = i;
}

static void txOnState2(const uint8_t* b, uint8_t len, const uint8_t* originMac, const uint8_t* rxHop) {  // v2
    if (len < OTA_HDR + 5 || !txStateFor(b, originMac, rxHop)) return;
    txProto = 2;
    // The target's count only grows, and its report follows from what it has: a report with a
    // lower count than one already heard is an old one (a relayed copy), which still shows what
    // the target had then but no longer what it lacks.
    uint32_t count = get16(b + OTA_HDR);
    bool fresh = count >= txGot;
    if (fresh) txGot = count;
    if (txStatusDone(b[OTA_HDR + 2], b[OTA_HDR + 3])) return;
    uint8_t n = b[OTA_HDR + 4];
    if (n > OTA_RANGES || len < OTA_HDR + 5 + n * 4 || !txHave) return;
    uint16_t now16 = (uint16_t)millis();
    uint32_t at = 0;                             // the report has covered every chunk below this
    for (uint8_t k = 0; k < n; k++) {
        uint32_t start = get16(b + OTA_HDR + 5 + k * 4), run = get16(b + OTA_HDR + 7 + k * 4);
        if (start < at || start >= txChunks) return;   // not a report this sender understands: ignored from here
        uint32_t end = start + run > txChunks ? txChunks : start + run;
        txMarkHave(at, start);
        if (fresh)
            for (uint32_t i = start; i < end && i < txCursor; i++) txMarkLost(i, now16);
        at = end;
    }
    if (n < OTA_RANGES) txMarkHave(at, txChunks);   // every run listed: the target has all the rest
}

static bool txSendChunk(uint32_t idx, uint32_t now) {
    uint8_t b[OTA_HDR + 2 + OTA_CHUNK];
    otaHeader(b, OTA_SUB_DATA, txSession, txTarget);
    put16(b + OTA_HDR, (uint16_t)idx);
    uint32_t off = idx * OTA_CHUNK;
    uint16_t n = (off + OTA_CHUNK <= stageSize) ? OTA_CHUNK : (uint16_t)(stageSize - off);
    if ((stageC5 || stageOther) && stageBuf) memcpy(b + OTA_HDR + 2, stageBuf + off, n);   // a C5's or another chip's image, in PSRAM
    else if (esp_partition_read(stagePart, off, b + OTA_HDR + 2, n) != ESP_OK) { txFail("staged image unreadable"); return false; }
    if (!meshOtaSend(b, OTA_HDR + 2 + n, !txDirect)) return false;
    txLastPushAt = now;
    return true;
}

static void txPoll(uint32_t now, uint16_t limit) {   // v1
    if (++txPolls > limit) { txFail("target went silent"); return; }
    uint8_t b[OTA_HDR];
    otaHeader(b, OTA_SUB_POLL, txSession, txTarget);
    meshOtaSend(b, sizeof(b), !txDirect || txPolls > 3);   // after a few misses, try relays too
    txPollAt = now;
}

static void txPoll2(uint32_t now) {   // v2
    uint8_t b[OTA_HDR];
    otaHeader(b, OTA_SUB_POLL, txSession, txTarget);
    // Relayed when the target is not heard first-hand (while the offer waits, not yet known: once a
    // second), and once a second after a quiet couple of seconds: every node in range sends each
    // relayed poll again.
    bool relay = txState == TX_OFFER ? now - txRelayAt >= 1000 : !txDirect || (now - txLastStateAt > 2000 && now - txRelayAt >= 1000);
    if (relay) txRelayAt = now;
    meshOtaSend(b, sizeof(b), relay);
    txPollAt = now;
    txPolls++;
}

// v2: the next chunk to send: the lowest lost one, else the next never sent, else (all sent,
// nothing known lost) the next not yet confirmed that has not gone for again ms; -1 = none.
static int32_t txNext(uint16_t now16, uint16_t again) {
    while (txLostN) {
        if (txLostLo >= txCursor) { txLostN = 0; break; }   // (cannot happen: lost chunks were sent)
        if (mapHas(txLost, txLostLo)) return (int32_t)txLostLo;
        txLostLo++;
    }
    if (txCursor < txChunks) return (int32_t)txCursor;
    if (txHaveLo >= txChunks) return -1;
    if (txBlindI < txHaveLo || txBlindI >= txChunks) txBlindI = txHaveLo;
    for (uint32_t k = 0, i = txBlindI; k < txChunks; k++) {
        if (!mapHas(txHave, i) && (uint16_t)(now16 - txSentAt[i]) >= again) return (int32_t)i;
        if (++i >= txChunks) i = txHaveLo;
    }
    return -1;
}

static void txTick(uint32_t now) {
    if (txState == TX_OFFER) {
        meshHoldRadio(2000);
        if (now - txOfferAt > 60000 + txBigMs()) txFail("target never answered the offer");
        // A target that took the offer answers a poll at once: its first report sooner than
        // its own (every 2 s) when the way back loses most of them.
        else if (now - txOfferAt > 300 && now - txPollAt >= TX_POLL_OFFER) txPoll2(now);
        return;
    }
    if (txState != TX_SEND) return;
    meshHoldRadio(2000);
    if (now - txReportAt > 2000) { txReportAt = now; txReport("sending"); }
    // Progress watchdog. "Went silent" only catches a target that stops answering; one
    // that keeps answering but never confirms the image (e.g. the staged image changed
    // under the transfer) held the sender at 100% forever. No new chunk confirmed for 2 min
    // ends it with an error the dashboard can retry on.
    static uint16_t wdSession = 0;
    static uint32_t wdGot = 0, wdAt = 0;
    // v2, at the end: every chunk sent, none known lost, its last report a few short of all. Its last
    // chunks in, the target checks the image and writes it to its flash (longer for a big one: txBigMs).
    bool atEnd = txProto == 2 && txCursor >= txChunks && !txLostN && txChunks - txGot <= TX_NEAR;
    if (wdSession != txSession) wdSession = txSession, wdGot = UINT32_MAX, wdAt = now;
    uint32_t got = txProto == 2 ? txGot : txBase;
    if (got != wdGot) wdGot = got, wdAt = now;
    else if (now - wdAt > 120000 + (atEnd ? txBigMs() : 0)) { txFail("no progress for 2 min (target never confirmed the image)"); return; }
    if (txProto == 1) {
        uint32_t need = winFull(txBase) & ~txAcked & ~txSentMask;
        // Two TX slots stay free for announces, acks and relays.
        while (need && meshTxFree() > 2) {
            uint32_t i = __builtin_ctz(need);
            if (!txSendChunk(txBase + i, now)) break;
            txSentMask |= 1UL << i;
            need &= ~(1UL << i);
        }
        // Window out, no report yet: ask (quickly; on a weak link reports get lost).
        if (!need && now - txLastPushAt > 300 && now - txLastStateAt > 300 && now - txPollAt > 400) txPoll(now, 100);
        return;
    }
    // v2
    if (now - txLastStateAt > TX_SILENT_MS + (atEnd ? txBigMs() : 0)) {
        // Its last report a few chunks from the end, all of them sent since: it may have
        // finished and restarted into the image, its DONE lost on the way.
        txFail(atEnd ? "target went silent at the end: it may have the update" : "target went silent");
        return;
    }
    // A report when one is overdue, ahead of this pass's chunks, and at the end often. Once a
    // target heard first-hand is a few chunks from done, one every TX_POLL_NEAR ms, the second of
    // a pass after its chunks, whatever the length of the pass. A relayed target is polled less:
    // every node in range sends each relayed poll again, and the target's answer.
    // A target that has reported every chunk is checking the image and writing it to its flash (a
    // minute for a Recon's own), a report every second meanwhile, its DONE once it is done: polled as
    // at the end of any send, not every TX_POLL_NEAR ms all that time.
    uint32_t quiet = now - txLastStateAt;
    bool end = txCursor >= txChunks && !txLostN;
    bool near = end && txDirect && quiet < TX_QUIET_MS && txChunks - txHaveN <= TX_NEAR && txGot < txChunks;
    if (near) {
        if (now - txNearAt > 2 * TX_POLL_NEAR) txNearAt = now - 2 * TX_POLL_NEAR;
        if (now - txNearAt >= TX_POLL_NEAR) { txNearAt += TX_POLL_NEAR; txPoll2(now); }
    } else if (end ? now - txPollAt >= (txDirect ? TX_POLL_END : TX_POLL_EVERY)
                   : quiet >= TX_POLL_QUIET && now - txPollAt >= TX_POLL_EVERY) {
        txPoll2(now);
    }
    // Two TX slots stay free for announces, acks and relays.
    uint16_t now16 = (uint16_t)now, again = (uint16_t)(TX_AGAIN_MS + quiet / 8);
    while (meshTxFree() > 2) {
        int32_t i = txNext(now16, again);
        if (i < 0) break;
        if (!txSendChunk((uint32_t)i, now)) break;
        txSentAt[i] = now16;
        if ((uint32_t)i == txCursor) txCursor++;
        else if (mapHas(txLost, i)) { mapClr(txLost, i); txLostN--; }
        else txBlindI = i + 1;
    }
    if (near && txState == TX_SEND && now - txNearAt >= TX_POLL_NEAR && meshTxFree() > 1) {
        txNearAt += TX_POLL_NEAR;
        txPoll2(now);
    }
}

void otaPrintStatus() {
    static const char* const names[] = { "idle", "offered", "sending", "done", "failed" };
    if (txState == TX_DONE || txState == TX_FAIL) txReport(names[txState]);   /* the last send, then what is staged */
    if (txState != TX_OFFER && txState != TX_SEND) {
        const esp_partition_t* run = esp_ota_get_running_partition();
        esp_ota_img_states_t st = ESP_OTA_IMG_UNDEFINED;
        if (run) esp_ota_get_state_partition(run, &st);
        /* sha: the staged image's, checked at fwend, so a phone whose OK fwend was lost knows it
         * landed, and one sending the same image again need not upload it again.
         * psram_free, psram_largest: PSRAM free and its largest free block (bytes). An image that
         * stays in memory (a C5's, another chip's) needs a block its size; one for this board goes
         * straight into its spare slot when there is none. */
        char sha[65] = "";
        if (stageReady)
            for (int i = 0; i < 32; i++) snprintf(sha + i * 2, 3, "%02x", stageSha[i]);
#if OUISPY_EXP_FAST_USB_FLASH
        Serial.printf("OTA {\"state\":\"idle\",\"staged\":%d,\"size\":%u,\"sha\":\"%s\",\"c5\":%d,\"running\":\"%s\",\"pending\":%d,"
                      "\"psram_free\":%u,\"psram_largest\":%u,\"fast\":1,\"b64\":%u}\n",
                      stageReady ? 1 : 0, stageSize, sha, stageC5 ? 1 : 0, run ? run->label : "?", st == ESP_OTA_IMG_PENDING_VERIFY ? 1 : 0,
                      (unsigned)psramFree(), (unsigned)psramLargest(), (unsigned)OTA_STAGE_B64_MAX);
#else
        Serial.printf("OTA {\"state\":\"idle\",\"staged\":%d,\"size\":%u,\"sha\":\"%s\",\"c5\":%d,\"running\":\"%s\",\"pending\":%d,"
                      "\"psram_free\":%u,\"psram_largest\":%u}\n",
                      stageReady ? 1 : 0, stageSize, sha, stageC5 ? 1 : 0, run ? run->label : "?", st == ESP_OTA_IMG_PENDING_VERIFY ? 1 : 0,
                      (unsigned)psramFree(), (unsigned)psramLargest());
#endif
        return;
    }
    txReport(names[txState]);
}

// =====================================================================
// Target: receiving (v2: any order, whole image in PSRAM)
// =====================================================================
static bool rxActive = false;
static uint16_t rxSession;
static uint8_t rxHome[3];
static uint32_t rxSize, rxChunks, rxCount, rxLastAt, rxStateAt, rxDoneAt;
static uint8_t rxSha[32], rxStatus, rxErr;
static uint8_t* rxImg = nullptr;             // whole image in PSRAM; flash is written at the end
static uint8_t* rxBits = nullptr;            // one bit per chunk received
static esp_ota_handle_t rxHandle;
static const esp_partition_t* rxPart = nullptr;
static bool rxDirty = false;                 // got data since the last report
// Boards without PSRAM (AtomS3), and boards whose PSRAM has no block the image's size (a Recon
// taking its own 4.4 MB image): chunks go straight into the spare slot, each 4 KB sector erased
// just before its first chunk lands (rxErase), and the image is checked by reading it back from
// flash before it is marked bootable. The whole image erased first, as before, held the loop and
// the radio about 9 s a MB (40 s for a Recon's image) before the first report.
static bool rxToFlash = false;
static uint8_t* rxErased = nullptr;          // ... a bit per sector of the image erased
static bool rxWrite = false;                 // in PSRAM, all here and checked: rxTick writes it (rxWriteImage)
static bool rxC5 = false;                    // the update was for this board's C5: handed to c5_ota

static void rxFree() {
    if (rxImg) { free(rxImg); rxImg = nullptr; }
    if (rxBits) { free(rxBits); rxBits = nullptr; }
    if (rxErased) { free(rxErased); rxErased = nullptr; }
    rxWrite = false;
}

// Straight to flash: the sectors [off, off + n) falls in, erased once each before anything in
// them is written (chunks come in any order; none is written twice).
static bool rxErase(uint32_t off, uint32_t n) {
    for (uint32_t s = off >> 12; s <= (off + n - 1) >> 12; s++) {
        if (rxErased[s >> 3] & (1 << (s & 7))) continue;
        if (esp_partition_erase_range(rxPart, s << 12, 4096) != ESP_OK) return false;
        rxErased[s >> 3] |= 1 << (s & 7);
    }
    return true;
}

static bool rxHas(uint32_t i) { return rxBits[i >> 3] & (1 << (i & 7)); }

// STATE2: {count u16, status, err, n, n x (start u16, len u16)}: the first
// OTA_RANGES runs of missing chunks.
static void rxSendState() {
    uint8_t b[OTA_HDR + 5 + OTA_RANGES * 4];
    otaHeader(b, OTA_SUB_STATE2, rxSession, rxHome);
    put16(b + OTA_HDR, (uint16_t)rxCount);
    b[OTA_HDR + 2] = rxStatus;
    b[OTA_HDR + 3] = rxErr;
    uint8_t n = 0;
    if (rxStatus == OTA_ST_RECV && rxBits) {
        for (uint32_t i = 0; i < rxChunks && n < OTA_RANGES; ) {
            if (rxHas(i)) { i++; continue; }
            uint32_t start = i;
            while (i < rxChunks && !rxHas(i) && i - start < 0xFFFF) i++;
            put16(b + OTA_HDR + 5 + n * 4, (uint16_t)start);
            put16(b + OTA_HDR + 7 + n * 4, (uint16_t)(i - start));
            n++;
        }
    }
    b[OTA_HDR + 4] = n;
    meshOtaSend(b, OTA_HDR + 5 + n * 4, true);
    rxStateAt = millis();
    rxDirty = false;
}

static void rxFinish(uint8_t err) {
    rxErr = err;
    rxStatus = err ? OTA_ST_FAIL : OTA_ST_DONE;
    rxFree();
    if (err) {
        rxActive = false;
        if (isSerialConnected()) Serial.printf("[OTA] update failed: %s\n", OTA_ERR[err]);
    } else {
        rxDoneAt = millis();
        if (isSerialConnected()) Serial.println(rxC5 ? "[OTA] C5 update received, relaying it to the C5" : "[OTA] update verified, restarting into it");
    }
    for (int i = 0; i < 3; i++) rxSendState();   // three copies: radios time-slice
}

#if defined(RB_QUAKE) && RB_QUAKE
static bool slotTaken;         // a game has the spare slot (otaSlotTake)
#endif

bool meshOtaOffer(const uint8_t* p, uint16_t len) {
    if (len < 41 || !meshKeySet() || !meshSealed()) return false;   // updates need the fleet key
    uint16_t session = get16(p);
    uint32_t size = get32(p + 2);
    if (rxActive && session == rxSession && memcmp(p + 6, rxSha, 32) == 0) {
        rxSendState();      // same update offered again: resume where it stopped
        return true;
    }
#if defined(RB_QUAKE) && RB_QUAKE
    if (slotTaken) return false;
#endif
    rxFree();
    rxActive = false;
    rxPart = esp_ota_get_next_update_partition(nullptr);
    if (!rxPart || size == 0 || size > rxPart->size) return false;
    uint32_t chunks = (size + OTA_CHUNK - 1) / OTA_CHUNK;
    rxImg = psramFound() ? (uint8_t*)ps_malloc(size) : nullptr;
    rxBits = (uint8_t*)calloc((chunks + 7) / 8, 1);
    rxToFlash = !rxImg;
    if (rxToFlash) rxErased = (uint8_t*)calloc(((size + 4095) / 4096 + 7) / 8, 1);   // no room in RAM: straight to flash
    if (!rxBits || (rxToFlash && !rxErased)) { rxFree(); return false; }
    rxSession = session;
    rxSize = size;
    rxChunks = chunks;
    rxCount = 0;
    memcpy(rxSha, p + 6, 32);
    memcpy(rxHome, p + 38, 3);
    rxStatus = OTA_ST_RECV;
    rxErr = OTA_E_NONE;
    rxDoneAt = 0;
    rxC5 = false;
    rxActive = true;
    rxLastAt = millis();
    if (isSerialConnected()) Serial.printf("[OTA] receiving %u-byte update from the home\n", size);
    rxSendState();
    return true;
}

static void rxOnData(const uint8_t* b, uint8_t len) {
    if (!rxActive || rxStatus != OTA_ST_RECV || get16(b + 4) != rxSession || len < OTA_HDR + 3) return;
    rxLastAt = millis();
    uint32_t idx = get16(b + OTA_HDR);
    if (idx >= rxChunks) return;
    uint16_t n = len - (OTA_HDR + 2);
    uint32_t expect = (idx == rxChunks - 1) ? rxSize - idx * OTA_CHUNK : OTA_CHUNK;
    if (n != expect || rxHas(idx)) return;
    if (rxToFlash) {
        uint32_t off = idx * OTA_CHUNK;
        if (!rxErase(off, n) || esp_partition_write(rxPart, off, b + OTA_HDR + 2, n) != ESP_OK) { rxFinish(OTA_E_WRITE); return; }
    } else {
        memcpy(rxImg + idx * OTA_CHUNK, b + OTA_HDR + 2, n);
    }
    rxBits[idx >> 3] |= 1 << (idx & 7);
    rxCount++;
    rxDirty = true;
    if (rxCount < rxChunks) return;
    if (rxToFlash) {   // already in flash: hash it there, then boot it
        uint8_t got[32], buf[1024];
        mbedtls_sha256_context ctx;
        mbedtls_sha256_init(&ctx);
        mbedtls_sha256_starts(&ctx, 0);
        for (uint32_t off = 0; off < rxSize; off += sizeof buf) {
            uint32_t w = rxSize - off < sizeof buf ? rxSize - off : sizeof buf;
            if (esp_partition_read(rxPart, off, buf, w) != ESP_OK) { mbedtls_sha256_free(&ctx); rxFinish(OTA_E_WRITE); return; }
            mbedtls_sha256_update(&ctx, buf, w);
        }
        mbedtls_sha256_finish(&ctx, got);
        mbedtls_sha256_free(&ctx);
        if (memcmp(got, rxSha, 32) != 0) { rxFinish(OTA_E_HASH); return; }
        if (esp_ota_set_boot_partition(rxPart) != ESP_OK) { rxFinish(OTA_E_BOOT); return; }
        rxFinish(OTA_E_NONE);
        return;
    }
    // Everything is here: check it in RAM, then write the flash in one pass (rxTick: rxWriteImage).
    uint8_t got[32];
    mbedtls_sha256(rxImg, rxSize, got, 0);
    if (memcmp(got, rxSha, 32) != 0) { rxFinish(OTA_E_HASH); return; }
    if (c5OtaIsC5Image(rxImg, rxSize)) {
        // For the Recon's C5: relay it over the board link, no restart here.
        String err;
        uint8_t* img = rxImg;
        rxImg = nullptr;                          // c5OtaStart owns it now
        bool ok = c5OtaStart(img, rxSize, rxSha, err);
        if (!ok && isSerialConnected()) Serial.printf("[OTA] C5 update not started: %s\n", err.c_str());
        rxC5 = ok;
        rxFinish(ok ? OTA_E_NONE : OTA_E_IMAGE);
        return;
    }
    rxWrite = true;   // for this board: written from rxTick, out of the mesh's receive path
}

// The image, checked in PSRAM, into the spare slot a sector at a time with a breath for the
// Bluetooth host between (as otaStageEnd), and a report to the home every second meanwhile (all
// here, none missing): about a minute for a Recon's 4.4 MB. Before, the whole image was erased in
// one go and then written, the board saying nothing all that time; the home gives up on a target
// after a minute without a report, and the 1.4 MB erase alone (12 s, the cache off) had dropped a
// phone's Bluetooth link.
static void rxWriteImage() {
    if (esp_ota_begin(rxPart, OTA_WITH_SEQUENTIAL_WRITES, &rxHandle) != ESP_OK) { rxFinish(OTA_E_WRITE); return; }
    uint32_t told = millis();
    for (uint32_t off = 0; off < rxSize; off += 4096) {
        uint32_t w = rxSize - off < 4096 ? rxSize - off : 4096;
        if (esp_ota_write(rxHandle, rxImg + off, w) != ESP_OK) { esp_ota_abort(rxHandle); rxFinish(OTA_E_WRITE); return; }
        vTaskDelay(pdMS_TO_TICKS(3));
        if (millis() - told >= 1000) {
            // (the loop is held here: nothing else sends the report, or takes frames in; meshFlushTxNow
            // only sends, so nothing can drop the image under this loop)
            told = millis();
            rxSendState();
            meshHoldRadio(2000);
            meshFlushTxNow();
        }
        if (off % (512 * 1024) == 0 && off && isSerialConnected())
            Serial.printf("[OTA] saving the update: %u%%\n", (unsigned)((uint64_t)off * 100 / rxSize));
    }
    if (esp_ota_end(rxHandle) != ESP_OK) { rxFinish(OTA_E_IMAGE); return; }
    if (esp_ota_set_boot_partition(rxPart) != ESP_OK) { rxFinish(OTA_E_BOOT); return; }
    rxFinish(OTA_E_NONE);
}

// Why a new image cannot be staged now (otaStageBegin), or nullptr.
#if defined(RB_QUAKE) && RB_QUAKE

const char* otaSlotTake() {
    const esp_partition_t* run = esp_ota_get_running_partition();
    esp_ota_img_states_t st = ESP_OTA_IMG_UNDEFINED;
    if (slotTaken) return nullptr;
    if (slotBusy() || otaStaging() || stageOpen) return "AN UPDATE IS ON ITS WAY";
    if (!run || esp_ota_get_boot_partition() != run) return "AN UPDATE WAITS FOR A RESTART";
    if (esp_ota_get_state_partition(run, &st) == ESP_OK && st == ESP_OTA_IMG_PENDING_VERIFY)
        return "THE NEW FIRMWARE IS STILL SETTLING";           // the slot holds the one to go back to
    if (stageReady && !stageC5 && !stageOther) stageReady = false;
    return (slotTaken = true), nullptr;
}

void otaSlotGive() { slotTaken = false; }
#endif

static const char* slotBusy() {
#if defined(RB_QUAKE) && RB_QUAKE
    if (slotTaken) return "Quake 2 is open and uses the room for updates: close it first";
#endif
    if (txState == TX_OFFER || txState == TX_SEND) return "the staged image is being sent (fwabort first)";
    if (rxActive) return "this board is taking an update over the mesh";
    return nullptr;
}

// =====================================================================
// Target: DONE again after the restart into the update
// =====================================================================
// Before it restarts into the image the node sends DONE three times and answers polls with it
// for 2.5 s. On a link that loses most reports on the way back all of those can be lost: the
// home then polls on and, a minute after the last report it heard, ends with "target went silent
// at the end: it may have the update". So the image the node restarts into answers those polls:
// for a minute a POLL for that session (and no other), from that home, gets the same DONE
// {count = all chunks, status DONE, n = 0}. Nothing else about the protocol changes, and a home
// of any build ends "done" on it. A C5 update (no restart here) gets the same minute once its
// 2.5 s are over.
//
// What it needs crosses the restart in NVS: a mark {session, chunk count, home id, layout, the
// address of the partition set to boot}, written just before the restart and read and removed
// the first time this code runs after it (meshOtaTick, otaRollbackTick or a poll, mesh up or
// not), so it serves that restart only. NVS and not RTC memory: the image that writes the mark
// and the image that reads it are different builds, and an RTC_NOINIT variable sits wherever
// each build's linker put it, after every RTC variable linked before it: should one of those
// change between the two builds, the mark is lost. A mark naming a partition other than the
// running one (the bootloader kept the old image) is not answered. The namespace, key and
// layout are the detector firmware's too (ouispy-detector), so a board updated from one
// firmware to the other confirms it as well.
#define OTA_DONE_NS    "mesh"
#define OTA_DONE_KEY   "ota_done"
#define OTA_DONE_LEN   12
#define OTA_DONE_MS    60000UL      // answered for this long after the restart ...
#define OTA_DONE_HOLD  3000UL       // ... and the radio kept on the mesh this long after each poll (meshOtaBusy)
static bool doneLoaded = false, doneLive = false, doneAsked = false;
static uint16_t doneSession, doneChunks;
static uint8_t doneHome[3];
static uint32_t doneFrom, doneAskedAt;

static void doneBegin(uint16_t session, uint16_t chunks, const uint8_t home[3]) {
    doneSession = session;
    doneChunks = chunks;
    memcpy(doneHome, home, 3);
    doneFrom = millis();
    doneAsked = false;
    doneLive = true;
}

// Just before the restart into the image this node took (rxTick).
static void doneSave() {
    uint8_t m[OTA_DONE_LEN];
    put16(m, rxSession);
    put16(m + 2, (uint16_t)rxChunks);
    memcpy(m + 4, rxHome, 3);
    m[7] = 1;                                   // the mark's layout
    put32(m + 8, rxPart ? rxPart->address : 0);
    Preferences p;
    if (!p.begin(OTA_DONE_NS, false)) return;
    p.putBytes(OTA_DONE_KEY, m, sizeof m);
    p.end();
}

// Once after boot, at the first tick (or a poll before it).
static void doneLoad() {
    if (doneLoaded) return;
    doneLoaded = true;
    uint8_t m[OTA_DONE_LEN];
    bool found = false, ok = false;
    Preferences p;
    if (p.begin(OTA_DONE_NS, true)) {           // read-only: false when the namespace was never made
        found = p.isKey(OTA_DONE_KEY);
        ok = found && p.getBytes(OTA_DONE_KEY, m, sizeof m) == sizeof m && m[7] == 1;
        p.end();
    }
    if (!found) return;
    if (p.begin(OTA_DONE_NS, false)) {          // this restart only
        p.remove(OTA_DONE_KEY);
        p.end();
    }
    if (!ok) return;
    const esp_partition_t* run = esp_ota_get_running_partition();
    if (!run || run->address != get32(m + 8)) {
        if (isSerialConnected()) Serial.println("[OTA] the old image runs, not the update taken over the mesh: not confirmed to the home");
        return;
    }
    doneBegin(get16(m), get16(m + 2), m + 4);
    if (isSerialConnected()) Serial.println("[OTA] running the update taken over the mesh: DONE to the home's polls for it for a minute");
}

// A POLL for a session this node is not receiving: DONE if it is the session it finished before
// the restart, from that home, within the minute.
static void doneAnswer(const uint8_t* b) {
    doneLoad();
    if (!doneLive || get16(b + 4) != doneSession || memcmp(b, doneHome, 3) != 0) return;
    uint32_t now = millis();
    if (now - doneFrom > OTA_DONE_MS) { doneLive = false; return; }
    uint8_t s[OTA_HDR + 5];
    otaHeader(s, OTA_SUB_STATE2, doneSession, doneHome);
    put16(s + OTA_HDR, doneChunks);
    s[OTA_HDR + 2] = OTA_ST_DONE;
    s[OTA_HDR + 3] = OTA_E_NONE;
    s[OTA_HDR + 4] = 0;
    meshOtaSend(s, sizeof s, true);
    meshHoldRadio(OTA_DONE_HOLD);
    doneAsked = true;
    doneAskedAt = now;
}

void meshOtaRx(const uint8_t* b, uint8_t len, const uint8_t* originMac, const uint8_t* rxHop) {
    if (len < OTA_HDR) return;
    switch (b[3]) {
        case OTA_SUB_DATA:   rxOnData(b, len); break;
        case OTA_SUB_POLL:
            if (rxActive && get16(b + 4) == rxSession) rxSendState();
            else doneAnswer(b);
            break;
        case OTA_SUB_ABORT:
            if (rxActive && get16(b + 4) == rxSession) { rxActive = false; rxFree(); }
            break;
        case OTA_SUB_STATE:  txOnState(b, len, originMac, rxHop); break;
        case OTA_SUB_STATE2: txOnState2(b, len, originMac, rxHop); break;
    }
}

static void rxTick(uint32_t now) {
    if (!rxActive) return;
    meshHoldRadio(2000);
    if (rxWrite) {                     // all here and checked, in PSRAM: into the spare slot now
        rxWrite = false;
        rxWriteImage();
        return;
    }
    if (rxStatus == OTA_ST_DONE) {
        if (rxC5) {                    // nothing to boot here: c5_ota carries on
            if (now - rxDoneAt > 2500) {
                rxActive = false;
                doneBegin(rxSession, (uint16_t)rxChunks, rxHome);   // DONE to its polls for a minute more
            } else if (now - rxStateAt > 500) {
                rxSendState();
            }
            return;
        }
        if (now - rxDoneAt > 2500) {   // the DONE copies are out: boot the new image
            doneSave();                // which answers the home's polls with DONE again (doneAnswer)
            meshFlushTxNow();
            delay(200);
            ESP.restart();
        }
        return;
    }
    // Report what's missing: twice a second while data flows, and every 2 s
    // as a keepalive (a lost report then costs at most that long).
    if ((rxDirty && now - rxStateAt > 500) || now - rxStateAt > 2000) rxSendState();
    if (now - rxLastAt > 90000) {
        rxFree();
        rxActive = false;
        if (isSerialConnected()) Serial.println("[OTA] update timed out, back to scanning");
    }
}

void meshOtaTick() {
    uint32_t now = millis();
    doneLoad();
    if (doneLive && now - doneFrom > OTA_DONE_MS) doneLive = false;
    stageTick(now);
    txTick(now);
    rxTick(now);
}

// Staging counts too: the scan loop then services the USB console every
// millisecond instead of once per scan step (staging crawled at ~4 lines/s).
// So do the home's polls after the restart into an update, while they come:
// the radio stays on the mesh to answer them (doneAnswer).
bool meshOtaBusy() {
    return rxActive || stageOpen || txState == TX_OFFER || txState == TX_SEND ||
           (doneLive && doneAsked && millis() - doneAskedAt < OTA_DONE_HOLD);
}

// =====================================================================
// Rollback guard: a freshly updated image must prove itself.
// =====================================================================
extern "C" bool verifyRollbackLater() { return true; }   // Arduino: we decide when it's good

static bool consoleHeard = false;
void otaConsoleHeard() { consoleHeard = true; }
static bool fleetHeard = false;
void otaFleetHeard() { fleetHeard = true; }

void otaRollbackTick(bool meshAlone) {
    doneLoad();          // the restart's mark (DONE again, above), mesh up or not
    static bool settled = false;
    if (settled) return;
    const esp_partition_t* running = esp_ota_get_running_partition();
    esp_ota_img_states_t st;
    if (!running || esp_ota_get_state_partition(running, &st) != ESP_OK || st != ESP_OTA_IMG_PENDING_VERIFY) {
        settled = true;      // flashed over USB, or already marked good
        return;
    }
    uint32_t up = millis();
    // Good once it does its job: a home has run a minute; a node heard the home.
    // The Recon is also updated from its console (the phone app, USB): the
    // console talking to it again proves it too, and with the mesh off there
    // is nothing to hear, so a minute up does. A node that needs no home (a
    // mesh sensor) says when it hears its fleet (otaFleetHeard).
    bool ok = meshCfg.home || meshAlone ? up > 60000 : meshHomeHeard() || consoleHeard || fleetHeard;
    if (ok) {
        esp_ota_mark_app_valid_cancel_rollback();
        settled = true;
        if (isSerialConnected()) Serial.println("[OTA] new firmware confirmed");
    } else if (up > 180000) {
        if (isSerialConnected()) Serial.println("[OTA] new firmware never reached the mesh or the console: rolling back");
        delay(100);
        esp_ota_mark_app_invalid_rollback_and_reboot();
    }
}
