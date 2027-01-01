// Firmware updates over the mesh (lib/oui_mesh/src/mesh_ota.cpp), both ends at once: a home sending a
// staged image and a node taking it, each the firmware's own mesh_ota.cpp, over a modelled ESP-NOW Long
// Range channel. This file is built four times (run_tests.sh): with MESH_OTA_SIDE=home, node and node2,
// each puts mesh_ota.cpp in a namespace of its own (node2: the image the node restarts into, its own
// state from power-on, the node's NVS kept); built plain, it is the channel and the checks.
//
// The channel, as the boards use it:
//  - one channel: a frame starts once it is free (CSMA: DIFS and a random backoff) and the other board
//    hears it unless it is lost; its time on the air at 250 kbps is (sealed + 43) * 32 us and a 500 us
//    preamble (talk_air_us), sealed 64, 128, 192 or 250 bytes (12 + body + 27 for the seal);
//  - each board's loop as the firmware runs it: the OTA tick, then the mesh tick (the receive ring
//    drained, the send queue of 8 flushed a frame at a time, each after the last one's send callback,
//    25 ms at most), then the rest of the pass: 40 +- 10 ms on the home (a Recon's screen, phone link
//    and C5), 2 ms on the node;
//  - announces from both: a burst of 8 every 1.5 s, 120 ms apart;
//  - loss each way, per frame, independent or in bursts (Gilbert-Elliott);
//  - the offer (a signed command) again every 4 s while the home waits for the first report, as
//    rb_mesh.cpp's reofferTick sends it;
//  - the node's restart into the image: off the air for a few seconds, then back as node2, running
//    from the slot it set to boot (or the old one: the bootloader refusing the image).
// Each board's spare slot is NOR flash holding the image before it: erased only a 4 KB sector at a time
// (ESP-IDF's esp_ota_begin and esp_ota_write erase as 4.4 does), a write over bytes written since their
// last erase counted (and ANDed in, as the chip does). Its PSRAM may have no block an image's size.
// With flashTiming an erase or a write takes its time, as does vTaskDelay, and while one board's loop
// is held the other runs its passes.
// On 2026-12-05 a Recon's 1.4 MB send to a remote node took 639 s: two minutes for the first pass, at 67 %
// confirmed, then a crawl. In this model the sender of then did the same with 32 % of frames lost on the
// way out and about 90 % on the way back: 480-535 s, and in half the runs "target went silent" after the
// node had the whole image (its DONE lost). The checks below hold the sender of now to its times there.
#include "ouispy_exp.h"

#ifdef MESH_OTA_SIDE
// ------------------------------------------------------------------ one end: mesh_ota.cpp in a namespace
#include <Arduino.h>
#include "sdkconfig.h"
#include "mesh.h"
#include "c5_ota.h"
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_heap_caps.h>
#include <mbedtls/sha256.h>
#include <Preferences.h>
#include "rb_out_redirect.h"

void delay(uint32_t ms);
long random(long lo, long hi);
bool psramFound();
void *ps_malloc(size_t n);
#define pdMS_TO_TICKS(ms) (ms)
void vTaskDelay(uint32_t ticks);
struct HostEsp {
    void restart();
};
extern HostEsp ESP;
bool host_serial_on();
void host_psram_release(int what);   // 0 the wardrive log, 1 the catch log, 2 the capture's copy
static inline String operator+(const char *a, const String &b) { return String(a) + b; }   // (the stub String lacks it)

#define OTA_CAT2(a, b) a##b
#define OTA_CAT(a, b) OTA_CAT2(a, b)
#define verifyRollbackLater OTA_CAT(verifyRollbackLater_, MESH_OTA_SIDE)   // extern "C": one per side
namespace MESH_OTA_SIDE {
#include "mesh_ota.cpp"
bool isSerialConnected() { return host_serial_on(); }
// the Recon's memory it may free for a staged image (weak there: macOS's linker wants them here)
void wdLogRelease() { host_psram_release(0); }
void detlogRelease(void) { host_psram_release(1); }
void rb_cap_ram_release(void) { host_psram_release(2); }
}
#else
// ------------------------------------------------------------------ the channel and the checks
#include <Arduino.h>
#include "mesh.h"
#include "c5_ota.h"
#include "rb_out.h"
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_heap_caps.h>
#include <mbedtls/sha256.h>
#include <deque>
#include <map>
#include <random>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

#define CHUNK 192
#define SUB_DATA 1
#define SUB_POLL 3
#define SUB_ABORT 4
#define SUB_STATE2 5
#define ST_DONE 3

namespace home {
void meshOtaRx(const uint8_t *, uint8_t, const uint8_t *, const uint8_t *);
bool otaStageBegin(uint32_t, const uint8_t[32], String &);
bool otaStageData(uint32_t, const uint8_t *, uint16_t, String &);
bool otaStageEnd(String &);
uint16_t otaOfferPayload(const uint8_t[3], uint8_t *);
void otaSendBegin(const uint8_t[3], uint16_t);
bool otaOffering();
void otaSendAbort();
bool otaStageReceiving();
void otaPrintStatus();
void meshOtaTick();
bool meshOtaBusy();
}
namespace node {
void meshOtaRx(const uint8_t *, uint8_t, const uint8_t *, const uint8_t *);
bool meshOtaOffer(const uint8_t *, uint16_t);
bool otaStageBegin(uint32_t, const uint8_t[32], String &);
void meshOtaTick();
bool meshOtaBusy();
}
namespace node2 {   // the node after its restart into the image
void meshOtaRx(const uint8_t *, uint8_t, const uint8_t *, const uint8_t *);
bool meshOtaOffer(const uint8_t *, uint16_t);
void meshOtaTick();
bool meshOtaBusy();
}

static int g_fail, g_checks;
static int VERBOSE;
#define CHECK(c, ...)                                                                                                  \
    do {                                                                                                               \
        g_checks++;                                                                                                    \
        if (!(c)) {                                                                                                    \
            g_fail++;                                                                                                  \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

// ------------------------------------------------------------------ SHA-256 (FIPS 180-4), mbedTLS's calls
static const uint32_t SHA_K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5, 0xd807aa98, 0x12835b01, 0x243185be,
    0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174, 0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa,
    0x5cb0a9dc, 0x76f988da, 0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967, 0x27b70a85,
    0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85, 0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3,
    0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070, 0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f,
    0x682e6ff3, 0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
static uint32_t ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
static void shaBlock(mbedtls_sha256_context *c, const uint8_t *p)
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++)
        w[i] = w[i - 16] + (ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3)) + w[i - 7] +
               (ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10));
    uint32_t a = c->h[0], b = c->h[1], d3 = c->h[2], d = c->h[3], e = c->h[4], f = c->h[5], g = c->h[6], h = c->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = h + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) + ((e & f) ^ (~e & g)) + SHA_K[i] + w[i];
        uint32_t t2 = (ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) + ((a & b) ^ (a & d3) ^ (b & d3));
        h = g, g = f, f = e, e = d + t1, d = d3, d3 = b, b = a, a = t1 + t2;
    }
    c->h[0] += a, c->h[1] += b, c->h[2] += d3, c->h[3] += d, c->h[4] += e, c->h[5] += f, c->h[6] += g, c->h[7] += h;
}
void mbedtls_sha256_init(mbedtls_sha256_context *c) { memset(c, 0, sizeof *c); }
void mbedtls_sha256_free(mbedtls_sha256_context *c) { memset(c, 0, sizeof *c); }
int mbedtls_sha256_starts(mbedtls_sha256_context *c, int)
{
    static const uint32_t H0[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(c->h, H0, sizeof H0);
    c->len = 0;
    c->n = 0;
    return 0;
}
int mbedtls_sha256_update(mbedtls_sha256_context *c, const unsigned char *d, size_t n)
{
    c->len += n;
    while (n) {
        size_t k = 64 - c->n < n ? 64 - c->n : n;
        memcpy(c->buf + c->n, d, k);
        c->n += k, d += k, n -= k;
        if (c->n == 64) shaBlock(c, c->buf), c->n = 0;
    }
    return 0;
}
int mbedtls_sha256_finish(mbedtls_sha256_context *c, unsigned char out[32])
{
    uint64_t bits = c->len * 8;
    uint8_t pad = 0x80, z = 0, L[8];
    mbedtls_sha256_update(c, &pad, 1);
    while (c->n != 56) mbedtls_sha256_update(c, &z, 1);
    for (int i = 0; i < 8; i++) L[i] = (uint8_t)(bits >> (56 - 8 * i));
    mbedtls_sha256_update(c, L, 8);
    for (int i = 0; i < 32; i++) out[i] = (uint8_t)(c->h[i / 4] >> (24 - 8 * (i % 4)));
    return 0;
}
int mbedtls_sha256(const unsigned char *d, size_t n, unsigned char out[32], int is224)
{
    mbedtls_sha256_context c;
    mbedtls_sha256_init(&c);
    mbedtls_sha256_starts(&c, is224);
    mbedtls_sha256_update(&c, d, n);
    mbedtls_sha256_finish(&c, out);
    return 0;
}
static std::string hex(const uint8_t *p, size_t n)
{
    std::string s;
    char b[3];
    for (size_t i = 0; i < n; i++) snprintf(b, sizeof b, "%02x", p[i]), s += b;
    return s;
}

// ------------------------------------------------------------------ the world
struct Frame {
    int from;
    std::vector<uint8_t> body;
    int kind;   // 0 OTA, 1 announce, 2 offer
};
struct Arrival {
    uint64_t at;
    Frame f;
    bool relayed;
};
struct Board {
    uint8_t id[3], mac[6];
    std::deque<Frame> txq;
    std::deque<Arrival> rxq;
    size_t rxMax;
    uint64_t nextPass;
    bool off;           // restarting into the update, or powered off
    uint64_t lastAnn, burstNext;
    int burstLeft;
    esp_partition_t part, run;
    // The spare slot, as NOR flash: a 4 KB sector erased to 0xFF, a write only clears bits. prog: the
    // byte written since its sector was last erased (at the start: all of it, the image before).
    std::vector<uint8_t> flash, prog;
    uint64_t badWrites; // bytes written over ones already written, not erased between
    uint64_t bigErase;  // the largest one erase (bytes)
    uint64_t flashUs;   // the time its flash held its loop (the run's flashTiming)
    size_t otaOff, otaSize;   // esp_ota_*: written so far; the size given to esp_ota_begin
    bool otaOpen;
    size_t psram;       // its PSRAM's largest free block
    int released;       // which of its logs it let go for an image (bits: host_psram_release)
    bool lossBad;       // Gilbert-Elliott: in a loss burst
    std::string line;   // console output being collected
    int gen;            // the node: 0 the image that took the update, 1 the one it restarted into (node2)
    uint64_t bootAt;    // off for its restart: back then (0: not coming back)
    bool bootSet;       // its spare slot set to boot
    std::map<std::string, std::map<std::string, std::vector<uint8_t>>> nvs;   // namespace, key, value
};
static Board B[2];
static uint64_t g_now;   // us
static int g_cur;
static std::mt19937_64 rng;
static double urand() { return (rng() >> 11) * (1.0 / 9007199254740992.0); }

uint32_t millis() { return (uint32_t)(g_now / 1000); }
uint32_t micros() { return (uint32_t)g_now; }
void delay(uint32_t) {}
long random(long lo, long hi) { return lo + (long)(rng() % (uint64_t)(hi - lo)); }

// Time a board's loop is held (Opts.flashTiming, from the send on; otherwise none): a flash erase or
// write, a vTaskDelay. The other board runs its passes meanwhile.
static bool g_timing;
static void hold(uint64_t us);
static void flush(int b, uint64_t &cpu);

// PSRAM: an allocation bigger than the board's largest free block fails; the logs a Recon lets go
// for an image may make one (Opts.homePsramWd).
static size_t g_homePsramWd;
bool psramFound() { return true; }
void *ps_malloc(size_t n) { return n > B[g_cur].psram ? nullptr : malloc(n); }
void host_psram_release(int what)
{
    B[g_cur].released |= 1 << what;
    if (what == 0 && g_cur == 0 && g_homePsramWd) B[0].psram = std::max(B[0].psram, g_homePsramWd);
}
static const size_t PSRAM_ALL = (size_t)8 << 20;
size_t heap_caps_get_largest_free_block(uint32_t caps) { return caps & MALLOC_CAP_SPIRAM ? std::min(B[g_cur].psram, PSRAM_ALL) : 0; }
size_t heap_caps_get_free_size(uint32_t caps) { return caps & MALLOC_CAP_SPIRAM ? std::min(B[g_cur].psram + ((size_t)1 << 20), PSRAM_ALL) : 0; }
void vTaskDelay(uint32_t ticks) { hold((uint64_t)ticks * 1000); }
struct HostEsp {
    void restart();
};
HostEsp ESP;
static double nodeDoneS, nodeBackS, c5At;
static double g_bootS;     // the run's: how long the node's restart takes (< 0: it never comes back)
static bool g_c5, c5Ok;    // the run's image is for a C5; the node handed its C5 the image, byte for byte
void HostEsp::restart()    // the node's, into the image it checked
{
    B[g_cur].off = true;
    if (g_cur != 1) return;
    nodeDoneS = g_now / 1e6;
    if (B[1].gen == 0 && g_bootS >= 0) B[1].bootAt = g_now + (uint64_t)(g_bootS * 1e6);
}
bool host_serial_on() { return true; }
MeshConfig meshCfg = {true, true, 4, "k"};

// The console: lines per board; the home's OTA lines are kept for the checks.
static std::vector<std::string> g_homeLines;
static void onLine(int b, const std::string &l)
{
    if (VERBOSE) fprintf(stderr, "[%9.3f %s] %s\n", g_now / 1e6, b ? "node" : "home", l.c_str());
    if (b == 0 && l.compare(0, 5, "OTA {") == 0) g_homeLines.push_back(l);
}
HostSerial Serial;
int HostSerial::availableForWrite() { return 4096; }
size_t HostSerial::write(const uint8_t *, size_t n) { return n; }
HostSerial::operator bool() const { return true; }
RbOut rb_out;
size_t RbOut::write(const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        char c = (char)p[i];
        if (c == '\r') continue;
        if (c == '\n') onLine(g_cur, B[g_cur].line), B[g_cur].line.clear();
        else B[g_cur].line += c;
    }
    return n;
}
RbOut::operator bool() const { return true; }

// The mesh as mesh_ota.cpp sees it.
void meshSelfIdBytes(uint8_t out[3]) { memcpy(out, B[g_cur].id, 3); }
bool meshOtaSend(const uint8_t *body, uint8_t len, bool)
{
    Board &b = B[g_cur];
    if (b.txq.size() >= 8) return false;
    b.txq.push_back(Frame{g_cur, std::vector<uint8_t>(body, body + len), 0});
    return true;
}
uint8_t meshTxFree() { return (uint8_t)(8 - B[g_cur].txq.size()); }
void meshHoldRadio(uint32_t) {}
void meshFlushTxNow()   // the send queue out now, a frame at a time, the loop held meanwhile
{
    if (!g_timing) return;
    uint64_t cpu = g_now;
    flush(g_cur, cpu);
    hold(cpu - g_now);
}
bool meshKeySet() { return true; }
bool meshSealed() { return true; }
bool meshHomeHeard() { return true; }
bool c5OtaIsC5Image(const uint8_t *, uint32_t) { return g_c5; }
bool c5OtaStart(uint8_t *img, uint32_t n, const uint8_t *sha, String &)
{
    if (g_cur == 1) {
        uint8_t got[32];
        mbedtls_sha256(img, n, got, 0);
        c5Ok = memcmp(got, sha, 32) == 0;
        c5At = g_now / 1e6;
    }
    free(img);
    return g_c5;
}
bool c5OtaBusy() { return false; }
bool c5OtaWouldTake(const uint8_t *, uint32_t, String &) { return true; }   /* c5OtaStart decides, as before */

// Flash: each board's spare slot.
const esp_partition_t *esp_ota_get_next_update_partition(const esp_partition_t *) { return &B[g_cur].part; }
const esp_partition_t *esp_ota_get_running_partition() { return &B[g_cur].run; }
esp_err_t esp_ota_get_state_partition(const esp_partition_t *, esp_ota_img_states_t *s)
{
    *s = ESP_OTA_IMG_VALID;
    return ESP_OK;
}
// The flash's times (flashTiming): a 4 KB sector erased in 35 ms (a 4.4 MB image's slot erased in one
// go took 38 s on a Recon, 8.6 s a MB), 256 bytes written in 0.7 ms.
#define ERASE_US 35000
#define PAGE_US 700
esp_err_t esp_partition_erase_range(const esp_partition_t *p, size_t off, size_t n)
{
    Board &b = B[p->board];
    if (off % 4096 || n % 4096 || off + n > b.flash.size()) return ESP_FAIL;   // sectors only, as ESP-IDF's
    memset(b.flash.data() + off, 0xFF, n);
    memset(b.prog.data() + off, 0, n);
    b.bigErase = std::max<uint64_t>(b.bigErase, n);
    uint64_t us = n / 4096 * ERASE_US;
    if (g_timing) b.flashUs += us;
    hold(us);
    return ESP_OK;
}
esp_err_t esp_partition_write(const esp_partition_t *p, size_t off, const void *src, size_t n)
{
    Board &b = B[p->board];
    if (off + n > b.flash.size()) return ESP_FAIL;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; i++) {
        if (b.prog[off + i]) b.badWrites++;
        b.flash[off + i] &= s[i];
        b.prog[off + i] = 1;
    }
    uint64_t us = (n * PAGE_US + 255) / 256;
    if (g_timing) b.flashUs += us;
    hold(us);
    return ESP_OK;
}
esp_err_t esp_partition_read(const esp_partition_t *p, size_t off, void *dst, size_t n)
{
    if (off + n > B[p->board].flash.size()) return ESP_FAIL;
    memcpy(dst, B[p->board].flash.data() + off, n);
    return ESP_OK;
}
// ESP-IDF 4.4's: the given size erased at once (the whole slot for 0); OTA_WITH_SEQUENTIAL_WRITES, each
// sector as the writes reach it.
esp_err_t esp_ota_begin(const esp_partition_t *p, size_t size, esp_ota_handle_t *h)
{
    Board &b = B[p->board];
    if (size != OTA_WITH_SEQUENTIAL_WRITES && size > p->size) return ESP_FAIL;
    if (size == 0 && esp_partition_erase_range(p, 0, p->size) != ESP_OK) return ESP_FAIL;
    if (size != 0 && size != OTA_WITH_SEQUENTIAL_WRITES && esp_partition_erase_range(p, 0, (size + 4095) & ~(size_t)4095) != ESP_OK)
        return ESP_FAIL;
    *h = (esp_ota_handle_t)p->board + 1;
    b.otaOff = 0;
    b.otaSize = size;
    b.otaOpen = true;
    return ESP_OK;
}
esp_err_t esp_ota_write(esp_ota_handle_t h, const void *src, size_t n)
{
    Board &b = B[h - 1];
    if (!b.otaOpen || b.otaOff + n > b.flash.size()) return ESP_FAIL;
    if (b.otaSize == OTA_WITH_SEQUENTIAL_WRITES && n) {
        size_t first = b.otaOff / 4096, last = (b.otaOff + n - 1) / 4096;
        esp_err_t e = ESP_OK;
        if (b.otaOff % 4096 == 0) e = esp_partition_erase_range(&b.part, b.otaOff, (last - first + 1) * 4096);
        else if (first != last) e = esp_partition_erase_range(&b.part, (first + 1) * 4096, (last - first) * 4096);
        if (e != ESP_OK) return e;
    }
    if (esp_partition_write(&b.part, b.otaOff, src, n) != ESP_OK) return ESP_FAIL;
    b.otaOff += n;
    return ESP_OK;
}
esp_err_t esp_ota_end(esp_ota_handle_t h)
{
    Board &b = B[h - 1];
    bool was = b.otaOpen;
    b.otaOpen = false;
    return was ? ESP_OK : ESP_FAIL;
}
esp_err_t esp_ota_abort(esp_ota_handle_t h)
{
    B[h - 1].otaOpen = false;
    return ESP_OK;
}
esp_err_t esp_ota_set_boot_partition(const esp_partition_t *p)
{
    Board &b = B[p->board];
    b.bootSet = p == &b.part;
    return ESP_OK;
}
esp_err_t esp_ota_mark_app_valid_cancel_rollback() { return ESP_OK; }
esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot() { return ESP_OK; }

// NVS (ota_stubs/Preferences.h): each board's own, kept across its restart.
bool host_nvs_open(const char *ns, bool readOnly)
{
    auto &nvs = B[g_cur].nvs;
    if (nvs.count(ns)) return true;
    if (readOnly) return false;   // never made
    nvs[ns];
    return true;
}
static std::map<std::string, std::vector<uint8_t>> *nvsSpace(const char *ns)
{
    auto i = B[g_cur].nvs.find(ns);
    return i == B[g_cur].nvs.end() ? nullptr : &i->second;
}
bool host_nvs_has(const char *ns, const char *key)
{
    auto *s = nvsSpace(ns);
    return s && s->count(key);
}
size_t host_nvs_get(const char *ns, const char *key, void *out, size_t n)
{
    auto *s = nvsSpace(ns);
    if (!s) return 0;
    auto k = s->find(key);
    if (k == s->end() || k->second.size() > n) return 0;
    memcpy(out, k->second.data(), k->second.size());
    return k->second.size();
}
size_t host_nvs_put(const char *ns, const char *key, const void *in, size_t n)
{
    auto *s = nvsSpace(ns);
    if (!s) return 0;
    (*s)[key].assign((const uint8_t *)in, (const uint8_t *)in + n);
    return n;
}
bool host_nvs_remove(const char *ns, const char *key)
{
    auto *s = nvsSpace(ns);
    return s && s->erase(key) > 0;
}

// ------------------------------------------------------------------ a run
struct Opts {
    double out = 0, back = 0;   // loss each way
    double burst = 1;           // mean loss burst, frames (1 = independent)
    uint32_t size = 1409536;
    uint64_t seed = 1;
    double limitS = 1500;
    bool dropDone = false;      // every DONE report the node sends before its restart lost (its first and 2.6 s after)
    double nodeOffS = -1;       // the node powered off then
    double abortS = -1;         // the home's fwabort then
    double echo = 0;            // a report lost first-hand arrives relayed (100-400 ms late) this often
    double homePassMs = 40;     // the home's loop pass, +- a quarter (a Recon's: its screen, phone link and C5)
    double bootS = 5;           // the node's restart into the image takes this long (< 0: it never comes back)
    bool rollback = false;      // ... and the bootloader keeps the old image
    bool c5 = false;            // the image is for the node's C5: handed over, no restart
    uint32_t slot = 0x200000;   // each board's spare slot (a Recon's: 0x5C0000)
    size_t homePsram = SIZE_MAX, nodePsram = SIZE_MAX;   // each board's largest free PSRAM block
    size_t homePsramWd = 0;     // the home's, once its wardrive log is let go (0: no bigger)
    bool flashTiming = false;   // erases and writes take their time, the board's loop held meanwhile
    double restageS = -1;       // a fwbegin on each board then, during the send
};
struct Result {
    std::string state, err;
    double t = -1;          // when the home said done or failed
    double nodeDoneS = -1;  // when the node had it all and checked it (restarted)
    double nodeBackS = -1;  // when it was back from the restart
    double c5At = -1;       // when it handed the image to its C5
    bool c5Ok = false;      // ... byte for byte
    bool markLeft = false;  // the node's NVS still holds its restart's mark at the end
    bool imageOk = false;   // the node's spare slot holds the image, byte for byte
    bool nodeBusy = false;  // the node still in an update at the end
    bool homeBusy = false;  // ... the home
    uint64_t sent = 0, useful = 0, dup = 0, polls = 0, reports = 0, heard = 0;
    uint64_t pollPeak = 0;  // the most polls on the air in any one second
    bool homeImageOk = false;   // the home's spare slot holds the image, byte for byte
    uint64_t badWrites = 0;     // bytes written over written ones, not erased between (both boards)
    uint64_t nodeBigErase = 0;  // the node's largest one erase (bytes)
    double nodeFlashS = 0;      // the time its flash held the node's loop (flashTiming)
    double firstReportS = -1;   // the node's first report on the air, after the first offer
    double reportGapS = 0;      // the longest the node went without a report on the air before its restart
    int homeReleased = 0;       // the logs the home let go (host_psram_release bits)
    std::string restageHome, restageNode;   // their answers to a fwbegin during the send
    std::vector<std::string> lines;
};

static uint64_t chanFree;
static uint64_t nSent, nUseful, nDup, nPoll, nState, nHeard, pollPeak;
static std::deque<uint64_t> pollTimes;   // the polls of the last second, when each went out
static std::vector<uint8_t> nodeHas;
static uint64_t doneFirstAt;             // the node's first DONE report on the air
static uint16_t g_session;               // the run's
static const Opts *O;
static std::vector<uint64_t> nodeReports;   // when each of the node's reports went on the air
static uint8_t g_offer[48];              // the run's offer (a signed command), again every 4 s
static uint16_t g_offerLen;
static uint64_t g_offerAt, g_firstOfferAt;   // (g_firstOfferAt: UINT64_MAX until the first goes)

static uint32_t sealedOf(size_t body)
{
    for (uint32_t s : {64u, 128u, 192u, 250u})
        if (12 + body + 27 <= s) return s;
    return 0;
}
static uint64_t airUs(const Frame &f) { return (uint64_t)(sealedOf(f.body.size()) + 43) * 32 + 500; }

static bool lost(Board &rx, double p)
{
    if (O->burst <= 1.0) return urand() < p;
    double toGood = 1.0 / O->burst, toBad = p * toGood / (1 - p);   // mean bad run O->burst, loss p overall
    if (rx.lossBad) {
        if (urand() < toGood) rx.lossBad = false;
    } else if (urand() < toBad) rx.lossBad = true;
    return rx.lossBad;
}

static void deliver(int from, const Frame &f, uint64_t end)
{
    int to = 1 - from;
    Board &rx = B[to];
    if (rx.off) return;
    bool ota = f.kind == 0 && f.body.size() > 3;
    bool isData = ota && f.body[3] == SUB_DATA, isState = ota && f.body[3] == SUB_STATE2;
    bool gone = lost(rx, from == 0 ? O->out : O->back);
    if (isState && from == 1 && f.body.size() > 11 && f.body[11] == ST_DONE) {
        if (!doneFirstAt) doneFirstAt = end;
        if (O->dropDone && end - doneFirstAt < 2600000) gone = true;   // all it sends before its restart
    }
    if (gone) {
        if (isState && O->echo > 0 && urand() < O->echo)   // a neighbour's relayed copy, late
            rx.rxq.push_back(Arrival{end + 100000 + (uint64_t)(urand() * 300000), f, true});
        return;
    }
    if (rx.rxq.size() >= rx.rxMax) return;   // its receive ring full
    rx.rxq.push_back(Arrival{end, f, false});
    if (isState) nHeard++;
    if (isData) {
        uint32_t idx = f.body[9] | (f.body[10] << 8);
        if (idx < nodeHas.size()) {
            if (nodeHas[idx]) nDup++;
            else nodeHas[idx] = 1, nUseful++;
        }
    }
}

static void flush(int b, uint64_t &cpu)
{
    Board &bd = B[b];
    uint64_t prevEnd = 0;
    while (!bd.txq.empty()) {
        Frame f = bd.txq.front();
        bd.txq.pop_front();
        if (prevEnd > cpu) cpu = std::min(prevEnd, cpu + 25000);   // the last frame's send callback
        uint64_t s = std::max(cpu, chanFree) + 28 + (rng() % 16) * 9;
        uint64_t e = s + airUs(f);
        chanFree = prevEnd = e;
        cpu += 150;
        if (f.kind == 0 && f.body.size() > 3) {
            if (f.body[3] == SUB_DATA) nSent++;
            else if (f.body[3] == SUB_POLL) {
                nPoll++;
                pollTimes.push_back(s);
                while (pollTimes.front() + 1000000 <= s) pollTimes.pop_front();
                pollPeak = std::max<uint64_t>(pollPeak, pollTimes.size());
            }
            else if (f.body[3] == SUB_STATE2) {
                nState++;
                if (b == 1) nodeReports.push_back(s);
            }
        }
        deliver(b, f, e);
    }
}

static void announces(int b)
{
    Board &bd = B[b];
    if (g_now - bd.lastAnn >= 1500000) bd.lastAnn = g_now, bd.burstLeft = 8, bd.burstNext = g_now;
    if (bd.burstLeft > 0 && g_now >= bd.burstNext) {
        bd.burstLeft--;
        bd.burstNext = g_now + 120000;
        if (bd.txq.size() < 8) bd.txq.push_back(Frame{b, std::vector<uint8_t>(5, 0), 1});
    }
}

static void drain(int b)
{
    Board &bd = B[b];
    // in order of arrival (a late relayed copy waits behind nothing)
    for (size_t i = 0; i < bd.rxq.size();) {
        if (bd.rxq[i].at > g_now) { i++; continue; }
        Arrival a = bd.rxq[i];
        bd.rxq.erase(bd.rxq.begin() + (long)i);
        const Frame &f = a.f;
        if (f.kind == 1) continue;
        if (f.kind == 2) {
            if (b == 1) (B[1].gen ? node2::meshOtaOffer : node::meshOtaOffer)(f.body.data(), (uint16_t)f.body.size());
            continue;
        }
        static const uint8_t relayMac[6] = {0x02, 0x99, 0x99, 0x99, 0x99, 0x99};
        const uint8_t *origin = B[f.from].mac, *hop = a.relayed ? relayMac : origin;
        if (b == 0) home::meshOtaRx(f.body.data(), (uint8_t)f.body.size(), origin, hop);
        else if (B[1].gen) node2::meshOtaRx(f.body.data(), (uint8_t)f.body.size(), origin, hop);
        else node::meshOtaRx(f.body.data(), (uint8_t)f.body.size(), origin, hop);
    }
}

// The node back from its restart: the image it restarted into from power-on (node2), its NVS as it
// left it, running from the slot it set to boot (unless the bootloader kept the old image).
static void nodeBoot()
{
    Board &b = B[1];
    b.off = false;
    b.gen = 1;
    b.bootAt = 0;
    b.txq.clear();
    b.rxq.clear();
    b.nextPass = g_now;
    if (b.bootSet && !O->rollback) std::swap(b.part, b.run);
    nodeBackS = g_now / 1e6;
}

static std::string jsonStr(const std::string &l, const char *k)
{
    std::string key = std::string("\"") + k + "\":\"";
    size_t i = l.find(key);
    if (i == std::string::npos) return "";
    i += key.size();
    return l.substr(i, l.find('"', i) - i);
}
static long jsonInt(const std::string &l, const char *k)
{
    std::string key = std::string("\"") + k + "\":";
    size_t i = l.find(key);
    return i == std::string::npos ? -1 : atol(l.c_str() + i + key.size());
}

// One loop pass of a board: the OTA tick, then the mesh tick (the receive ring drained, the send
// queue flushed), then the rest of the pass.
static void pass(int b)
{
    g_cur = b;
    if (b == 0) {
        if (home::otaOffering() && g_now >= g_offerAt) {   // the offer, and again every 4 s
            g_offerAt = g_now + 4000000;
            if (g_firstOfferAt == UINT64_MAX) g_firstOfferAt = g_now;
            if (!B[1].off && !lost(B[1], O->out))
                B[1].rxq.push_back(Arrival{g_now + 20000, Frame{0, std::vector<uint8_t>(g_offer, g_offer + g_offerLen), 2}, false});
        }
        home::meshOtaTick();
    } else if (B[1].gen) {
        node2::meshOtaTick();
    } else {
        node::meshOtaTick();
    }
    g_cur = b;
    uint64_t cpu = g_now;   // (after the tick: what its flash held it for, with flashTiming)
    if (!B[b].off) {
        drain(b);
        g_cur = b;
        cpu = std::max(cpu, g_now);
        announces(b);
        flush(b, cpu);
    }
    B[b].nextPass = cpu + (uint64_t)((b == 0 ? O->homePassMs + (urand() - 0.5) * O->homePassMs / 2 : 2) * 1000);
}

// The board on the CPU (g_cur) held for us: the other one runs the passes it has due meanwhile (one
// level: a pass of the other run in a hold only moves the time on for a hold of its own).
static int g_holding;
static void hold(uint64_t us)
{
    if (!g_timing || !us) return;
    int me = g_cur, other = 1 - me;
    uint64_t until = g_now + us;
    if (!g_holding) {
        g_holding = 1;
        while (!B[other].off && B[other].nextPass <= until) {
            g_now = std::max(g_now, B[other].nextPass);
            pass(other);
        }
        g_holding = 0;
    }
    g_cur = me;
    g_now = std::max(g_now, until);
}

static Result run(const Opts &o)
{
    O = &o;
    rng.seed(o.seed);
    g_now = 0;
    g_timing = false;
    g_holding = 0;
    chanFree = 0;
    nSent = nUseful = nDup = nPoll = nState = nHeard = pollPeak = 0;
    pollTimes.clear();
    nodeReports.clear();
    nodeDoneS = nodeBackS = c5At = -1;
    c5Ok = false;
    doneFirstAt = 0;
    g_bootS = o.bootS;
    g_c5 = o.c5;
    g_homePsramWd = o.homePsramWd;
    g_homeLines.clear();
    for (int b = 0; b < 2; b++) {
        Board &bd = B[b];
        bd = Board();
        bd.id[0] = 0x4B, bd.id[1] = 0x4C, bd.id[2] = (uint8_t)(0xFC - 0x10 * b);
        for (int i = 0; i < 6; i++) bd.mac[i] = (uint8_t)(0x20 + 0x10 * b + i);
        bd.rxMax = b == 0 ? 24 : 16;
        bd.part = {"app1", o.slot, b, 0x210000};
        bd.run = {"app0", o.slot, b, 0x10000};
        bd.flash.assign(o.slot, 0xA5);   // the image before, not erased
        bd.prog.assign(o.slot, 1);
        bd.psram = b == 0 ? o.homePsram : o.nodePsram;
        bd.lastAnn = (uint64_t)(urand() * 1500000);
    }
    // the image, staged on the home through its own fwbegin / fwdata / fwend
    std::vector<uint8_t> img(o.size);
    for (auto &x : img) x = (uint8_t)rng();
    img[0] = 0x55;   // no ESP image header: the home's own kind, staged in its spare slot
    uint8_t sha[32];
    mbedtls_sha256(img.data(), img.size(), sha, 0);
    String err;
    g_cur = 0;
    Result r;
    auto staged = [&](const std::string &fail) {
        r.state = fail;
        r.homeReleased = B[0].released;
        r.lines = g_homeLines;
        return r;
    };
    if (!home::otaStageBegin(o.size, sha, err)) return staged("stage: " + std::string(err.c_str()));
    for (uint32_t off = 0; off < o.size; off += 512)
        if (!home::otaStageData(off, img.data() + off, (uint16_t)std::min<uint32_t>(512, o.size - off), err))
            return staged("fwdata: " + std::string(err.c_str()));
    if (!home::otaStageEnd(err)) return staged("fwend: " + std::string(err.c_str()));
    home::otaPrintStatus();   // fwstatus: what is staged, and the PSRAM
    nodeHas.assign((o.size + CHUNK - 1) / CHUNK, 0);

    // fwsend: the offer goes (a signed command; here it arrives, or is lost), the send begins
    g_offerLen = home::otaOfferPayload(B[1].id, g_offer);
    g_session = (uint16_t)(g_offer[0] | g_offer[1] << 8);
    home::otaSendBegin(B[1].id, g_session);
    g_offerAt = 0;
    g_firstOfferAt = UINT64_MAX;
    B[0].nextPass = 0;
    B[1].nextPass = 1000;
    g_timing = o.flashTiming;
    size_t seen = 0;
    bool aborted = false, restaged = false;
    uint64_t endAt = (uint64_t)(o.limitS * 1e6);
    while (g_now < endAt) {
        int b = B[0].nextPass <= B[1].nextPass ? 0 : 1;
        if (B[1].off) b = 0;
        g_now = std::max(g_now, B[b].nextPass);
        if (B[1].off && B[1].bootAt && g_now >= B[1].bootAt) nodeBoot();   // its next pass is the first of node2
        if (o.nodeOffS >= 0 && g_now >= (uint64_t)(o.nodeOffS * 1e6)) B[1].off = true, B[1].bootAt = 0;
        if (o.abortS >= 0 && !aborted && g_now >= (uint64_t)(o.abortS * 1e6)) {
            g_cur = 0;
            home::otaSendAbort();
            aborted = true;
        }
        if (o.restageS >= 0 && !restaged && g_now >= (uint64_t)(o.restageS * 1e6)) {   // fwbegin on each, mid-send
            restaged = true;
            String e;
            g_cur = 0;
            r.restageHome = home::otaStageBegin(o.size, sha, e) ? "OK" : e.c_str();
            e = "";
            g_cur = 1;
            r.restageNode = node::otaStageBegin(o.size, sha, e) ? "OK" : e.c_str();
        }
        pass(b);
        for (; seen < g_homeLines.size(); seen++) {
            std::string st = jsonStr(g_homeLines[seen], "state");
            if ((st == "done" || st == "failed") && r.t < 0) {
                r.state = st, r.err = jsonStr(g_homeLines[seen], "err"), r.t = g_now / 1e6;
                endAt = g_now + 3000000;   // the last frames out (an ABORT), the node's restart
            }
        }
    }
    if (r.t < 0) r.state = "unfinished";
    g_timing = false;
    // each spare slot, written by the board's own esp_ota_write or esp_partition_write
    r.imageOk = B[1].badWrites == 0 && memcmp(B[1].flash.data(), img.data(), o.size) == 0;
    r.homeImageOk = B[0].badWrites == 0 && memcmp(B[0].flash.data(), img.data(), o.size) == 0;
    r.badWrites = B[0].badWrites + B[1].badWrites;
    r.nodeBigErase = B[1].bigErase;
    r.nodeFlashS = B[1].flashUs / 1e6;
    r.homeReleased = B[0].released;
    for (size_t i = 0; i < nodeReports.size(); i++) {
        if (nodeDoneS >= 0 && nodeReports[i] > (uint64_t)(nodeDoneS * 1e6)) break;   // (node2's, after the restart)
        if (r.firstReportS < 0 && nodeReports[i] >= g_firstOfferAt) r.firstReportS = (nodeReports[i] - g_firstOfferAt) / 1e6;
        if (i) r.reportGapS = std::max(r.reportGapS, (nodeReports[i] - nodeReports[i - 1]) / 1e6);
    }
    g_cur = 1;
    r.nodeBusy = !B[1].off && (B[1].gen ? node2::meshOtaBusy() : node::meshOtaBusy());
    r.markLeft = host_nvs_has("mesh", "ota_done");
    g_cur = 0;
    r.homeBusy = home::meshOtaBusy();
    r.nodeDoneS = nodeDoneS;
    r.nodeBackS = nodeBackS;
    r.c5At = c5At;
    r.c5Ok = c5Ok;
    r.sent = nSent, r.useful = nUseful, r.dup = nDup, r.polls = nPoll, r.reports = nState, r.heard = nHeard;
    r.pollPeak = pollPeak;
    r.lines = g_homeLines;
    return r;
}

// Each run on boards just switched on: in a child process, so neither end's state (mesh_ota.cpp's
// statics) carries over from the run before.
static Result runFresh(const Opts &o)
{
    int fd[2];
    Result r;
    if (pipe(fd) != 0) { r.state = "no pipe"; return r; }
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        close(fd[0]);
        Result c = run(o);
        std::string w = c.state + "\n" + c.err + "\n";
        char b[320];
        snprintf(b, sizeof b, "%.3f %.3f %.3f %.3f %d %d %d %d %d %llu %llu %llu %llu %llu %llu %llu %zu\n", c.t, c.nodeDoneS,
                 c.nodeBackS, c.c5At, c.c5Ok, c.markLeft, c.imageOk, c.nodeBusy, c.homeBusy, (unsigned long long)c.sent,
                 (unsigned long long)c.useful, (unsigned long long)c.dup, (unsigned long long)c.polls, (unsigned long long)c.reports,
                 (unsigned long long)c.heard, (unsigned long long)c.pollPeak, c.lines.size());
        w += b;
        snprintf(b, sizeof b, "%d %llu %llu %.3f %.3f %.3f %d\n", c.homeImageOk, (unsigned long long)c.badWrites,
                 (unsigned long long)c.nodeBigErase, c.nodeFlashS, c.firstReportS, c.reportGapS, c.homeReleased);
        w += b;
        w += c.restageHome + "\n" + c.restageNode + "\n";
        for (const std::string &l : c.lines) w += l + "\n";
        for (size_t off = 0; off < w.size();) {
            ssize_t n = ::write(fd[1], w.data() + off, w.size() - off);
            if (n <= 0) _exit(1);
            off += (size_t)n;
        }
        _exit(0);
    }
    close(fd[1]);
    std::string in;
    char b[65536];
    for (ssize_t n; (n = ::read(fd[0], b, sizeof b)) > 0;) in.append(b, (size_t)n);
    close(fd[0]);
    int st = 0;
    waitpid(pid, &st, 0);
    std::vector<std::string> ls;
    for (size_t a = 0, e; (e = in.find('\n', a)) != std::string::npos; a = e + 1) ls.push_back(in.substr(a, e - a));
    if (pid < 0 || !WIFEXITED(st) || WEXITSTATUS(st) != 0 || ls.size() < 6) {
        r.state = "crashed";
        return r;
    }
    r.state = ls[0], r.err = ls[1];
    int c5 = 0, mark = 0, img = 0, nb = 0, hb = 0;
    unsigned long long v[7];
    size_t nl = 0;
    sscanf(ls[2].c_str(), "%lf %lf %lf %lf %d %d %d %d %d %llu %llu %llu %llu %llu %llu %llu %zu", &r.t, &r.nodeDoneS, &r.nodeBackS, &r.c5At,
           &c5, &mark, &img, &nb, &hb, &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &nl);
    r.c5Ok = c5, r.markLeft = mark, r.imageOk = img, r.nodeBusy = nb, r.homeBusy = hb;
    r.sent = v[0], r.useful = v[1], r.dup = v[2], r.polls = v[3], r.reports = v[4], r.heard = v[5], r.pollPeak = v[6];
    int hi = 0;
    unsigned long long bw = 0, be = 0;
    sscanf(ls[3].c_str(), "%d %llu %llu %lf %lf %lf %d", &hi, &bw, &be, &r.nodeFlashS, &r.firstReportS, &r.reportGapS, &r.homeReleased);
    r.homeImageOk = hi, r.badWrites = bw, r.nodeBigErase = be;
    r.restageHome = ls[4], r.restageNode = ls[5];
    for (size_t i = 6; i < ls.size() && r.lines.size() < nl; i++) r.lines.push_back(ls[i]);
    return r;
}

// Checks run in a child of their own, like runFresh's runs: node2's state stays out of the runs after.
static bool inChild(void (*fn)())
{
    fflush(stdout);
    pid_t pid = fork();
    if (pid == 0) {
        g_fail = 0;
        fn();
        fflush(stdout);
        _exit(g_fail ? 1 : 0);
    }
    int st = 0;
    if (pid > 0) waitpid(pid, &st, 0);
    return pid > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

// The node back from its restart, after the run of 7 on a small image: a POLL for its session from its
// home gets one DONE {count = all chunks, status DONE, n = 0}; another session's, another home's, or one
// after the minute gets nothing. Its radio is held on the mesh while the polls come, not 3 s after.
static size_t pollNode2(const uint8_t from[3], uint16_t session)
{
    uint8_t p[9];
    memcpy(p, from, 3);
    p[3] = SUB_POLL;
    p[4] = (uint8_t)session, p[5] = (uint8_t)(session >> 8);
    memcpy(p + 6, B[1].id, 3);
    g_cur = 1;
    B[1].txq.clear();
    node2::meshOtaRx(p, sizeof p, B[0].mac, B[0].mac);
    return B[1].txq.size();
}
static void pokeRestarted()
{
    Opts o;
    o.out = 0.32, o.back = 0.3, o.dropDone = true, o.size = 20000;
    Result r = run(o);
    CHECK(r.state == "done" && B[1].gen == 1 && !B[1].off, "poke: the node is not back (%s)", r.state.c_str());
    uint8_t stranger[3] = {0x4B, 0x4C, 0x01};
    CHECK(pollNode2(B[0].id, (uint16_t)(g_session + 1)) == 0, "poke: another session's poll answered");
    CHECK(pollNode2(stranger, g_session) == 0, "poke: another home's poll answered");
    CHECK(pollNode2(B[0].id, g_session) == 1, "poke: its poll not answered");
    if (B[1].txq.size() == 1) {
        const std::vector<uint8_t> &s = B[1].txq.front().body;
        uint32_t chunks = (o.size + CHUNK - 1) / CHUNK;
        CHECK(s.size() == 14 && !memcmp(s.data(), B[1].id, 3) && s[3] == SUB_STATE2 && (s[4] | s[5] << 8) == g_session &&
                  !memcmp(s.data() + 6, B[0].id, 3) && (uint32_t)(s[9] | s[10] << 8) == chunks && s[11] == ST_DONE && s[12] == 0 &&
                  s[13] == 0,
              "poke: the answer is not its DONE");
    }
    CHECK(node2::meshOtaBusy(), "poke: the radio not held while the polls come");
    g_now += 3100000;
    node2::meshOtaTick();
    CHECK(!node2::meshOtaBusy(), "poke: the radio still held 3 s after the last poll");
    CHECK(pollNode2(B[0].id, g_session) == 1, "poke: not answered within the minute");
    g_now = (uint64_t)((r.nodeBackS + 61) * 1e6);
    node2::meshOtaTick();
    CHECK(pollNode2(B[0].id, g_session) == 0, "poke: answered after the minute");
    CHECK(!node2::meshOtaBusy(), "poke: the radio held after the minute");
    CHECK(!host_nvs_has("mesh", "ota_done"), "poke: the restart's mark still in NVS");
}

// Every OTA line the home printed is JSON with what the app reads (app/lib/data/firmware.dart), and
// during a send its percentage never goes back.
static void checkLines(const Result &r, const char *what)
{
    long lastPct = -1;
    for (const std::string &l : r.lines) {
        bool ok = l.size() > 6 && l.compare(0, 5, "OTA {") == 0 && l.back() == '}';
        // a flat JSON object of strings and numbers
        size_t i = 4;
        int fields = 0;
        while (ok && i < l.size()) {
            if (l[i] != '{' && l[i] != ',') { ok = false; break; }
            i++;
            if (l[i] != '"') { ok = false; break; }
            size_t k = l.find('"', i + 1);
            if (k == std::string::npos || l[k + 1] != ':') { ok = false; break; }
            i = k + 2;
            if (l[i] == '"') {
                size_t e = l.find('"', i + 1);
                if (e == std::string::npos) { ok = false; break; }
                i = e + 1;
            } else {
                size_t s = i;
                while (i < l.size() && isdigit((unsigned char)l[i])) i++;
                if (i == s) { ok = false; break; }
            }
            fields++;
            if (l[i] == '}') { ok = i == l.size() - 1; break; }
        }
        CHECK(ok && fields > 0, "%s: OTA line not JSON: %s", what, l.c_str());
        if (jsonStr(l, "node").empty()) continue;   // the idle status line
        for (const char *k : {"pct", "bytes", "size", "kbps", "direct", "proto"}) CHECK(jsonInt(l, k) >= 0, "%s: no %s in %s", what, k, l.c_str());
        for (const char *k : {"state", "err"}) CHECK(l.find(std::string("\"") + k + "\":\"") != std::string::npos, "%s: no %s in %s", what, k, l.c_str());
        long pct = jsonInt(l, "pct");
        CHECK(pct <= 100 && pct >= lastPct, "%s: pct went from %ld to %ld", what, lastPct, pct);
        lastPct = pct;
    }
}

static void show(const char *what, const Result &r)
{
    if (!VERBOSE) return;
    printf("  %-34s %s at %.1f s%s%s | node done %.1f s, back %.1f s, image %s | data %llu, useful %llu, dup %llu, polls %llu (%llu in a "
           "second at most), reports %llu (heard %llu)\n",
           what, r.state.c_str(), r.t, r.err.empty() ? "" : ": ", r.err.c_str(), r.nodeDoneS, r.nodeBackS, r.imageOk ? "ok" : "not there",
           (unsigned long long)r.sent, (unsigned long long)r.useful, (unsigned long long)r.dup, (unsigned long long)r.polls,
           (unsigned long long)r.pollPeak, (unsigned long long)r.reports, (unsigned long long)r.heard);
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "-v")) VERBOSE = 1;

    // SHA-256 against FIPS 180-4's examples: the image check means something
    uint8_t d[32];
    mbedtls_sha256((const uint8_t *)"abc", 3, d, 0);
    CHECK(hex(d, 32) == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", "sha256(abc) %s", hex(d, 32).c_str());
    const char *m2 = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    mbedtls_sha256((const uint8_t *)m2, strlen(m2), d, 0);
    CHECK(hex(d, 32) == "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", "sha256(448 bits) %s", hex(d, 32).c_str());

    // 1. A clean link: the image byte for byte in about the first pass's time (7342 chunks, ~62 a second),
    // each chunk sent once or nearly.
    Opts o;
    Result r = runFresh(o);
    show("clean", r);
    checkLines(r, "clean");
    CHECK(r.state == "done" && r.imageOk, "clean: %s %s, image %d", r.state.c_str(), r.err.c_str(), r.imageOk);
    CHECK(r.t < 125, "clean: %.1f s", r.t);
    CHECK(r.dup <= 20, "clean: %llu chunks sent twice", (unsigned long long)r.dup);
    double clean = r.t;

    // 2. A third of the chunks lost on the way out, none back: every chunk needs 1.47 sends, the rest
    // of the time goes to nothing (no idle waits).
    o = Opts();
    o.out = 0.32;
    r = runFresh(o);
    show("32 % out", r);
    CHECK(r.state == "done" && r.imageOk, "32 %% out: %s %s", r.state.c_str(), r.err.c_str());
    CHECK(r.t < clean / 0.68 * 1.06, "32 %% out: %.1f s (the chunks alone take %.1f s)", r.t, clean / 0.68);
    CHECK(r.dup < 100, "32 %% out: %llu chunks sent again that the node had", (unsigned long long)r.dup);

    // 3. The link of 2026-12-05 as the model has it: 32 % out, 90 % of reports lost on the way back.
    // The sender of then: 480-535 s, three runs in six "target went silent" with the image there.
    double worst = 0, porch = 0;
    for (uint64_t seed = 1; seed <= 6; seed++) {
        o = Opts();
        o.out = 0.32, o.back = 0.9, o.seed = seed;
        r = runFresh(o);
        char w[48];
        snprintf(w, sizeof w, "32 %% out, 90 %% back, seed %llu", (unsigned long long)seed);
        show(w, r);
        checkLines(r, w);
        CHECK(r.state == "done" && r.imageOk, "%s: %s %s", w, r.state.c_str(), r.err.c_str());
        CHECK(r.t < 280, "%s: %.1f s", w, r.t);
        CHECK(r.pollPeak <= 60, "%s: %llu polls in one second", w, (unsigned long long)r.pollPeak);
        worst = std::max(worst, r.t);
        porch += r.t / 6;
    }

    // 4. Worse: 95 % lost on the way back (the sender of then never finished: "target went silent"
    // every time), and in bursts. At 95 % every answer in the node's 2.5 s DONE window can be lost
    // too (about one send in six in the model); the node then answers the polls with DONE again
    // once it is back from its restart (7): every run hears DONE.
    int heard95 = 0;
    for (uint64_t seed = 1; seed <= 3; seed++) {
        o = Opts();
        o.out = 0.32, o.back = 0.95, o.seed = seed;
        r = runFresh(o);
        show("32 % out, 95 % back", r);
        bool done = r.state == "done" && r.t < 360;
        CHECK(r.imageOk && done, "95 %% back, seed %llu: %s %s at %.1f s", (unsigned long long)seed, r.state.c_str(), r.err.c_str(), r.t);
        heard95 += done;
        o.back = 0.9, o.burst = 8;
        r = runFresh(o);
        show("32 % out, 90 % back, bursts", r);
        CHECK(r.state == "done" && r.imageOk && r.t < 250, "90 %% back in bursts, seed %llu: %s %s at %.1f s", (unsigned long long)seed,
              r.state.c_str(), r.err.c_str(), r.t);
    }

    CHECK(heard95 == 3, "95 %% back: DONE heard in %d runs of 3", heard95);

    // 5. Reports that come late, relayed by a neighbour (older than ones already heard): no harm.
    o = Opts();
    o.out = 0.32, o.back = 0.6, o.echo = 0.5;
    r = runFresh(o);
    show("late relayed reports", r);
    checkLines(r, "late relayed reports");
    CHECK(r.state == "done" && r.imageOk && r.t < 220, "late reports: %s %s at %.1f s", r.state.c_str(), r.err.c_str(), r.t);
    CHECK(r.dup < 150, "late reports: %llu chunks sent again that the node had", (unsigned long long)r.dup);

    // 6. Sizes: one byte, one chunk, one chunk and a byte, a short last chunk.
    for (uint32_t size : {1u, 192u, 193u, 200001u}) {
        o = Opts();
        o.out = 0.2, o.back = 0.2, o.size = size;
        r = runFresh(o);
        CHECK(r.state == "done" && r.imageOk, "%u bytes: %s %s, image %d", size, r.state.c_str(), r.err.c_str(), r.imageOk);
    }

    // 7. The node had it all, checked it and restarted into it, every DONE before the restart lost.
    // Back from the restart (5 s here), the image it restarted into answers the home's polls with
    // DONE again: the home says done soon after (the node of then left it at "target went silent at
    // the end: it may have the update", a minute after). The mark that carried it across the restart
    // is gone from the node's NVS.
    o = Opts();
    o.out = 0.32, o.back = 0.3, o.dropDone = true, o.size = 300000;
    r = runFresh(o);
    show("every DONE lost", r);
    CHECK(r.imageOk && r.nodeDoneS > 0 && r.nodeBackS > r.nodeDoneS, "DONE lost: the node never finished, or never came back (%s)",
          r.state.c_str());
    CHECK(r.state == "done" && r.t >= r.nodeBackS && r.t - r.nodeBackS < 3, "DONE lost: %s \"%s\" %.1f s after the node was back",
          r.state.c_str(), r.err.c_str(), r.t - r.nodeBackS);
    CHECK(!r.markLeft, "DONE lost: the restart's mark still in the node's NVS");

    // ... a slow restart (30 s): done all the same, the home's minute not over.
    o.bootS = 30;
    r = runFresh(o);
    show("every DONE lost, 30 s restart", r);
    CHECK(r.state == "done" && r.imageOk && r.t >= r.nodeBackS && r.t - r.nodeBackS < 3, "DONE lost, slow restart: %s \"%s\" %.1f s after the node was back",
          r.state.c_str(), r.err.c_str(), r.t - r.nodeBackS);

    // ... the bootloader keeping the old image: back, but not on the update, so no DONE from it. The
    // home ends as before, and the mark is gone all the same.
    o.bootS = 5, o.rollback = true;
    r = runFresh(o);
    show("every DONE lost, old image kept", r);
    CHECK(r.nodeBackS > 0 && r.state == "failed" && r.err == "target went silent at the end: it may have the update" &&
              r.t - r.nodeDoneS < 65,
          "DONE lost, old image kept: %s \"%s\" %.1f s after the node finished", r.state.c_str(), r.err.c_str(), r.t - r.nodeDoneS);
    CHECK(!r.markLeft, "DONE lost, old image kept: the restart's mark still in the node's NVS");

    // ... the node never back (power gone at its restart): as before, within a minute and a bit.
    o.rollback = false, o.bootS = -1;
    r = runFresh(o);
    show("every DONE lost, never back", r);
    CHECK(r.state == "failed" && r.err == "target went silent at the end: it may have the update" && r.t - r.nodeDoneS < 65,
          "DONE lost, never back: %s \"%s\" %.1f s after the node finished", r.state.c_str(), r.err.c_str(), r.t - r.nodeDoneS);

    // 8. The node gone half way (power, range): "target went silent", a minute after.
    o = Opts();
    o.out = 0.32, o.back = 0.3, o.nodeOffS = 50;
    r = runFresh(o);
    show("node gone at 50 s", r);
    CHECK(r.state == "failed" && r.err == "target went silent" && r.t > 100 && r.t < 115, "node gone: %s \"%s\" at %.1f s",
          r.state.c_str(), r.err.c_str(), r.t);

    // 9. fwabort half way: the home stops, and the node with it (its ABORT heard).
    o = Opts();
    o.abortS = 30;
    r = runFresh(o);
    show("fwabort at 30 s", r);
    CHECK(r.state == "failed" && r.err == "aborted" && !r.imageOk && !r.nodeBusy, "fwabort: %s \"%s\", node still busy %d",
          r.state.c_str(), r.err.c_str(), r.nodeBusy);
    CHECK(!r.homeBusy, "fwabort: the home still busy");

    // 10. A home with a quick loop (an OUI SPY board's, no screen, no C5): its polls as many as a
    // Recon's at most, however often it comes round; the link of 3.
    o = Opts();
    o.out = 0.32, o.back = 0.9, o.homePassMs = 2;
    r = runFresh(o);
    show("a home looping every 2 ms", r);
    checkLines(r, "a home looping every 2 ms");
    CHECK(r.state == "done" && r.imageOk && r.t < 250, "a quick loop: %s %s at %.1f s", r.state.c_str(), r.err.c_str(), r.t);
    CHECK(r.pollPeak <= 60, "a quick loop: %llu polls in one second", (unsigned long long)r.pollPeak);

    // 11. A node that never takes the offer: "target never answered the offer" after a minute.
    o = Opts();
    o.nodeOffS = 0;
    r = runFresh(o);
    CHECK(r.state == "failed" && r.err == "target never answered the offer" && r.t > 59 && r.t < 62, "no answer: %s \"%s\" at %.1f s",
          r.state.c_str(), r.err.c_str(), r.t);

    // 12. The node back from its restart, poked: its DONE to its home's polls for that session only,
    // for a minute; the radio held on the mesh while they come.
    CHECK(inChild(pokeRestarted), "the node back from its restart: see above");

    // 13. An image for the node's C5 (handed to it: no restart here), every DONE in its 2.5 s lost:
    // after them the node answers the polls with DONE again for a minute.
    o = Opts();
    o.out = 0.32, o.back = 0.3, o.dropDone = true, o.size = 300000, o.c5 = true;
    r = runFresh(o);
    show("C5 image, every DONE lost", r);
    CHECK(r.c5Ok && r.nodeDoneS < 0 && r.state == "done" && r.t > r.c5At + 2.5 && r.t - r.c5At < 6,
          "C5, DONE lost: %s \"%s\" %.1f s after the C5 had it (handed over %d, restarted %d)", r.state.c_str(), r.err.c_str(),
          r.t - r.c5At, r.c5Ok, r.nodeDoneS > 0);

    // 14. The home's PSRAM without a block the image's size (2026-12-08: a Recon refused its own 4.4 MB
    // image, "no PSRAM for the image", the PCAP and BLE SNIFF modes' capture ring and the screens' buffers
    // in it): an image for its own chip goes straight into its spare slot as it comes, every sector erased
    // before it is written, no log let go for it; fwstatus gives the largest free block; the send reads
    // the image from the slot, and the node gets it byte for byte as fast as in 1.
    o = Opts();
    o.homePsram = 1 << 20;
    r = runFresh(o);
    show("home with no PSRAM block", r);
    checkLines(r, "home with no PSRAM block");
    CHECK(r.state == "done" && r.homeImageOk && r.imageOk && !r.badWrites && r.t < 125,
          "no PSRAM block on the home: %s %s at %.1f s, its slot %d, the node's %d, %llu bytes written unerased", r.state.c_str(),
          r.err.c_str(), r.t, r.homeImageOk, r.imageOk, (unsigned long long)r.badWrites);
    CHECK(r.homeReleased == 0, "no PSRAM block on the home: logs let go (%d) for an image that needs no PSRAM", r.homeReleased);
    long largest = -1, psfree = -1;
    for (const std::string &l : r.lines)
        if (jsonStr(l, "state") == "idle") largest = jsonInt(l, "psram_largest"), psfree = jsonInt(l, "psram_free");
    CHECK(largest == 1 << 20 && psfree > largest, "fwstatus: psram_largest %ld, psram_free %ld", largest, psfree);

    // 15. An image for a C5 stays in PSRAM until it goes (never in the spare slot): with no block its
    // size, refused at its first data, naming the largest block, after every log was let go for it in
    // vain; with the wardrive log's 2 MB enough, staged and sent as in 13, the other logs kept.
    o = Opts();
    o.c5 = true, o.size = 300000, o.homePsram = 100 << 10;
    r = runFresh(o);
    CHECK(r.state.rfind("fwdata: no PSRAM for the image (its largest free block is 100 KB, ", 0) == 0 && r.homeReleased == 7,
          "C5 image, no PSRAM: \"%s\", logs let go %d", r.state.c_str(), r.homeReleased);
    o.homePsramWd = 2 << 20;
    r = runFresh(o);
    show("C5 image, the wardrive log let go", r);
    CHECK(r.c5Ok && r.state == "done" && r.homeReleased == 1, "C5 image, room made: %s %s, handed over %d, logs let go %d",
          r.state.c_str(), r.err.c_str(), r.c5Ok, r.homeReleased);

    // 16. A node with no PSRAM block the image's size (an AtomS3 has none; a Recon taking a Recon's
    // image may have none): the chunks go straight into its spare slot, each sector erased just before
    // its first chunk, in whatever order they come (the slot erased whole first: 12 s for this image
    // before its first report, 38 s for a Recon's). With the flash's times; and on the link of 3.
    o = Opts();
    o.nodePsram = 1 << 20, o.flashTiming = true;
    r = runFresh(o);
    show("node with no PSRAM block, flash times", r);
    CHECK(r.state == "done" && r.imageOk && !r.badWrites && r.t < 135, "no PSRAM block on the node: %s %s at %.1f s, image %d, %llu bytes written unerased",
          r.state.c_str(), r.err.c_str(), r.t, r.imageOk, (unsigned long long)r.badWrites);
    CHECK(r.nodeBigErase <= 4096 && r.firstReportS >= 0 && r.firstReportS < 1 && r.reportGapS < 2.5,
          "no PSRAM block on the node: an erase of %llu bytes, its first report %.1f s after the offer, %.1f s at most between reports",
          (unsigned long long)r.nodeBigErase, r.firstReportS, r.reportGapS);
    o.out = 0.32, o.back = 0.9;
    r = runFresh(o);
    show("node with no PSRAM block, 32 % out, 90 % back", r);
    CHECK(r.state == "done" && r.imageOk && !r.badWrites && r.nodeBigErase <= 4096 && r.t < 300,
          "no PSRAM block on the node, lossy: %s %s at %.1f s, image %d, %llu bytes written unerased, an erase of %llu bytes",
          r.state.c_str(), r.err.c_str(), r.t, r.imageOk, (unsigned long long)r.badWrites, (unsigned long long)r.nodeBigErase);

    // 17. A Recon's own image (4.48 MB) to a node with the PSRAM for it, the flash's times: once it has
    // it all the node writes it to its slot, about a minute, a report every second meanwhile (it said
    // nothing those 50 s before, and the home gives up on a target after a minute without one); done,
    // byte for byte.
    o = Opts();
    o.size = 4478560, o.slot = 0x5C0000, o.flashTiming = true;
    r = runFresh(o);
    show("4.48 MB, flash times", r);
    CHECK(r.state == "done" && r.imageOk && !r.badWrites, "4.48 MB: %s %s at %.1f s, image %d", r.state.c_str(), r.err.c_str(), r.t, r.imageOk);
    CHECK(r.nodeFlashS > 40 && r.reportGapS < 2.5, "4.48 MB: its flash held the node %.1f s, %.1f s at most between its reports", r.nodeFlashS,
          r.reportGapS);
    // (polled as at the end of any send while it writes: every 20 ms all that time was 2,200 polls)
    CHECK(r.polls < 600, "4.48 MB: %llu polls", (unsigned long long)r.polls);
    double big = r.t, bigFlash = r.nodeFlashS;

    // ... and the evening of 2026-12-08 end to end: neither board with a PSRAM block that size.
    o.homePsram = 4 << 20, o.nodePsram = 4 << 20;
    r = runFresh(o);
    show("4.48 MB, no PSRAM block on either", r);
    CHECK(r.state == "done" && r.homeImageOk && r.imageOk && !r.badWrites && r.homeReleased == 0 && r.nodeBigErase <= 4096 &&
              r.firstReportS < 1 && r.reportGapS < 2.5,
          "4.48 MB, no PSRAM block: %s %s at %.1f s, slots %d %d, %llu bytes written unerased, logs let go %d, an erase of %llu bytes, "
          "first report %.1f s, %.1f s at most between reports",
          r.state.c_str(), r.err.c_str(), r.t, r.homeImageOk, r.imageOk, (unsigned long long)r.badWrites, r.homeReleased,
          (unsigned long long)r.nodeBigErase, r.firstReportS, r.reportGapS);

    // 18. fwbegin during a send, on either end: refused (the new image would go over the slot the send
    // reads, or the one the node fills); the send goes on to done, byte for byte.
    o = Opts();
    o.restageS = 30;
    r = runFresh(o);
    CHECK(r.restageHome == "the staged image is being sent (fwabort first)" && r.restageNode == "this board is taking an update over the mesh",
          "fwbegin mid-send: the home \"%s\", the node \"%s\"", r.restageHome.c_str(), r.restageNode.c_str());
    CHECK(r.state == "done" && r.imageOk && r.homeImageOk, "fwbegin mid-send: %s %s, slots %d %d", r.state.c_str(), r.err.c_str(),
          r.homeImageOk, r.imageOk);

    // 19. Fast staging status fields ("fast":1, "b64":4096), otaStageReceiving() lifecycle
    // (begin/data/end and abort), and 4096-byte otaStageData chunks end-to-end.
    {
        g_cur = 0;
        g_c5 = false;
        g_homeLines.clear();
        B[0] = Board();
        B[0].part = {"app1", 0x330000, 0, 0x210000};
        B[0].run = {"app0", 0x330000, 0, 0x10000};
        B[0].flash.assign(0x330000, 0xA5);
        B[0].prog.assign(0x330000, 1);
        B[0].psram = 8 << 20;
        B[0].released = 0;
        std::vector<uint8_t> img(10000);
        for (size_t i = 0; i < img.size(); i++) img[i] = (uint8_t)((i * 13 + 7) & 0xFF);
        img[0] = 0x55;
        uint8_t sha[32];
        mbedtls_sha256(img.data(), img.size(), sha, 0);
        String err;

        CHECK(!home::otaStageReceiving(), "otaStageReceiving false before begin");
        bool ok = home::otaStageBegin((uint32_t)img.size(), sha, err);
#if OUISPY_EXP_FAST_USB_FLASH
        CHECK(ok && home::otaStageReceiving(), "otaStageReceiving true after begin: %s", err.c_str());
        ok = home::otaStageData(0, img.data(), 4096, err);
        CHECK(ok && home::otaStageReceiving(), "otaStageReceiving true after 4096 B chunk: %s", err.c_str());
        home::otaSendAbort();
        CHECK(!home::otaStageReceiving(), "otaStageReceiving false after abort");

        // Full 4096 B chunk staging end-to-end
        ok = home::otaStageBegin((uint32_t)img.size(), sha, err);
        for (uint32_t off = 0; ok && off < img.size(); off += 4096) {
            uint16_t n = (uint16_t)std::min<uint32_t>(4096, img.size() - off);
            ok = home::otaStageData(off, img.data() + off, n, err);
        }
        CHECK(ok && home::otaStageReceiving(), "4096 B chunks staged: %s", err.c_str());
        ok = ok && home::otaStageEnd(err);
        CHECK(ok && !home::otaStageReceiving(), "otaStageReceiving false after end: %s", err.c_str());
        CHECK(memcmp(B[0].flash.data(), img.data(), img.size()) == 0, "4096 B staged image matches flash byte-for-byte");

        g_homeLines.clear();
        home::otaPrintStatus();
        long fast = -1, b64 = -1;
        for (const std::string &l : g_homeLines) {
            if (jsonStr(l, "state") == "idle") {
                fast = jsonInt(l, "fast");
                b64 = jsonInt(l, "b64");
            }
        }
        CHECK(fast == 1 && b64 == 4096, "fwstatus advertises fast=%ld b64=%ld", fast, b64);
#else
        CHECK(ok && !home::otaStageReceiving(), "otaStageReceiving false when OUISPY_EXP_FAST_USB_FLASH=0");
        home::otaSendAbort();
        g_homeLines.clear();
        home::otaPrintStatus();
        bool sawFast = false, sawB64 = false;
        for (const std::string &l : g_homeLines) {
            if (jsonStr(l, "state") == "idle") {
                sawFast = l.find("\"fast\"") != std::string::npos;
                sawB64 = l.find("\"b64\"") != std::string::npos;
            }
        }
        CHECK(!sawFast && !sawB64, "fwstatus omits fast/b64 when OUISPY_EXP_FAST_USB_FLASH=0");
#endif
    }

    if (g_fail) {
        printf("%d of %d checks failed\n", g_fail, g_checks);
        return 1;
    }
    printf("%d checks; 1.4 MB clean %.0f s, 32 %% out and 90 %% back %.0f s (worst of 6 %.0f s, each byte for byte); 4.48 MB %.0f s "
           "(its node's flash %.0f s, a report every second)\n",
           g_checks, clean, porch, worst, big, bigFlash);
    return 0;
}
#endif
