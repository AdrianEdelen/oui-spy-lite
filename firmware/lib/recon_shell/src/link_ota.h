#pragma once
/**
 * link_ota.h - firmware updates for the OUI SPY RECON board's C5 over the
 * display link (an OUI SPY RECON extension of link_proto.h).
 *
 * The C5 is not on the OUI-SPY Mesh (its radio is the FPV receiver or the
 * 5 GHz Remote ID scanner), so its updates come through the display's S3:
 * the S3 gets a C5 image over the mesh or on its console (USB, or the phone
 * app over Bluetooth) and relays it here. Same rules as the mesh nodes
 * (oui_mesh/src/mesh_ota.h): the image goes into the C5's spare OTA slot,
 * its SHA-256 is checked against the one the S3 announced, ESP-IDF validates
 * it, and a freshly updated image only marks itself good once it has heard
 * the display; otherwise it restarts and the bootloader rolls back.
 *
 * Two copies, keep them identical: oui-spy-recon-blue/lib/recon_shell/src
 * (display and sky-spy-c5) and c5vrx/main (C5VRX).
 *
 * Packets (link_proto.h framing):
 *   Display -> C5: 0x21 OTA, a = LINK_OTA_*, b = argument.
 *     QUERY  no payload. Answered with STATUS (a JSON object as text).
 *     BEGIN  size u32, sha256[32]; b = 0: into the spare slot (the next one
 *            after the running image), b = slot + 1: into that slot (not the
 *            running one), so an update lands on the image of its own kind.
 *            The C5 stops its radio work and erases the slot (seconds), then
 *            answers next = 0. Sent again with the same size and hash, it is
 *            answered with where the C5 is.
 *     DATA   offset u32, then up to LINK_OTA_DATA bytes. The image goes in
 *            blocks of LINK_OTA_BLOCK bytes; no packet crosses a block end.
 *            The display sends one block, then waits: the C5 writes it to
 *            flash (nothing it receives meanwhile is safe) and answers OK
 *            with next = the offset of the next block, or RETRY with next =
 *            the start of the block it is missing.
 *     END    The C5 checks the SHA-256 and the image, makes it the boot
 *            image, answers OK and restarts into it.
 *     ABORT  Drop the update and go back to work.
 *     BOOT   b = slot (0 .. LINK_OTA_SLOTS - 1): boot the image already in
 *            that slot (C5VRX, the scanner and ESP-SDR each have one).
 *            A slot's image starts on trial, as an update does: a restart
 *            before it confirms itself goes back to the image that booted
 *            it. Ours confirm on hearing the display; ESP-SDR never does,
 *            so every restart of it (its REBOOT, a power cycle) comes back
 *            here. A build that cannot start it on trial refuses (S_BOOT).
 *   C5 -> display: 0x13 OTA_ACK, a = the request (LINK_OTA_*), b = status
 *     (LINK_OTA_S_*), payload next u32; for QUERY the payload is the STATUS
 *     text instead:
 *       {"run":0,"pend":0,"s0":{"kind":"reconvrx","app":"c5vrx3","ver":"..",
 *        "built":"Nov  5 2026 16:23:40"},"s1":{...}}
 *     run = the slot running, pend = 1 while it runs on trial, unconfirmed
 *     (only from a C5 image before 2026-12-08: a query confirms this one
 *     before it answers, so it says 0),
 *     s0 / s1 = what each slot holds ({} for an empty slot). kind is the
 *     image's OUISPY-KIND marker (as on the S3 images). A C5 with a third
 *     slot sends a second STATUS right after, {"s2":{...}} (three slots do
 *     not fit one packet); the display merges it into the first.
 *
 * C5 firmware without this receiver (C5VRX before it, the first sky-spy-c5)
 * ignores these packets: the display then reports that the C5 needs one
 * USB flash first.
 */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define LINK_T_OTA          0x21u   /* display -> C5 */
#define LINK_T_OTA_ACK      0x13u   /* C5 -> display */

#define LINK_OTA_QUERY      1u
#define LINK_OTA_BEGIN      2u
#define LINK_OTA_DATA_PKT   3u
#define LINK_OTA_END        4u
#define LINK_OTA_ABORT      5u
#define LINK_OTA_BOOT       6u

#define LINK_OTA_S_OK       0u
#define LINK_OTA_S_RETRY    1u
#define LINK_OTA_S_SIZE     2u      /* does not fit the spare slot */
#define LINK_OTA_S_ERASE    3u      /* esp_ota_begin failed */
#define LINK_OTA_S_WRITE    4u      /* flash write failed */
#define LINK_OTA_S_HASH     5u      /* SHA-256 mismatch */
#define LINK_OTA_S_IMAGE    6u      /* rejected by ESP-IDF (not a C5 app?) */
#define LINK_OTA_S_BOOT     7u      /* could not set the boot partition */
#define LINK_OTA_S_STATE    8u      /* no update open, or not all of it arrived */
#define LINK_OTA_S_SLOT     9u      /* no valid image in that slot */

#define LINK_OTA_DATA       240     /* image bytes per DATA packet (+ 4 offset bytes) */
#define LINK_OTA_BLOCK      4096    /* bytes per flash write, one answer each */
#define LINK_OTA_ESP32C5    0x0017u /* chip id in the image header (byte 12) */
#define LINK_OTA_SLOTS      3u      /* the most OTA slots a C5 has: C5VRX, the scanner, ESP-SDR */

static inline const char *link_ota_status_text(uint8_t s)
{
    switch (s) {
    case LINK_OTA_S_OK: return "ok";
    case LINK_OTA_S_RETRY: return "retry";
    case LINK_OTA_S_SIZE: return "image does not fit the C5's spare slot";
    case LINK_OTA_S_ERASE: return "could not erase the C5's spare slot";
    case LINK_OTA_S_WRITE: return "C5 flash write failed";
    case LINK_OTA_S_HASH: return "SHA-256 mismatch";
    case LINK_OTA_S_IMAGE: return "image rejected by the C5 (not an ESP32-C5 app?)";
    case LINK_OTA_S_BOOT: return "C5 could not set the boot partition";
    case LINK_OTA_S_STATE: return "C5 update out of step";
    case LINK_OTA_S_SLOT: return "no valid image in that C5 slot";
    default: return "C5 error";
    }
}

static inline void link_ota_put32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i));
}

static inline uint32_t link_ota_get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* ------------------------------------------------------------------ SHA-256 */
/* Plain FIPS 180-4, so the C5 needs nothing from mbedTLS (whose hash API
 * differs between ESP-IDF 5, under Arduino, and ESP-IDF 6). */

typedef struct {
    uint32_t h[8];
    uint64_t len;
    uint8_t  buf[64];
    int      n;
} link_sha256_t;

static const uint32_t k_link_sha_k[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

static inline uint32_t link_sha_ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

static inline void link_sha256_block(link_sha256_t *s, const uint8_t *p)
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = ((uint32_t)p[4 * i] << 24) | ((uint32_t)p[4 * i + 1] << 16) | ((uint32_t)p[4 * i + 2] << 8) | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = link_sha_ror(w[i - 15], 7) ^ link_sha_ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = link_sha_ror(w[i - 2], 17) ^ link_sha_ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4], f = s->h[5], g = s->h[6], h = s->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = h + (link_sha_ror(e, 6) ^ link_sha_ror(e, 11) ^ link_sha_ror(e, 25)) + ((e & f) ^ (~e & g)) + k_link_sha_k[i] + w[i];
        uint32_t t2 = (link_sha_ror(a, 2) ^ link_sha_ror(a, 13) ^ link_sha_ror(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d;
    s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}

static inline void link_sha256_init(link_sha256_t *s)
{
    static const uint32_t k_h0[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                      0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    memcpy(s->h, k_h0, sizeof(k_h0));
    s->len = 0;
    s->n = 0;
}

static inline void link_sha256_update(link_sha256_t *s, const uint8_t *p, uint32_t n)
{
    s->len += n;
    while (n > 0) {
        if (s->n == 0 && n >= 64) {
            link_sha256_block(s, p);
            p += 64;
            n -= 64;
            continue;
        }
        uint32_t take = 64u - (uint32_t)s->n;
        if (take > n) take = n;
        memcpy(s->buf + s->n, p, take);
        s->n += (int)take;
        p += take;
        n -= take;
        if (s->n == 64) {
            link_sha256_block(s, s->buf);
            s->n = 0;
        }
    }
}

static inline void link_sha256_finish(link_sha256_t *s, uint8_t out[32])
{
    uint64_t bits = s->len * 8u;
    uint8_t pad = 0x80;
    link_sha256_update(s, &pad, 1);
    pad = 0;
    while (s->n != 56) link_sha256_update(s, &pad, 1);
    uint8_t l[8];
    for (int i = 0; i < 8; i++) l[i] = (uint8_t)(bits >> (56 - 8 * i));
    link_sha256_update(s, l, 8);
    for (int i = 0; i < 8; i++) {
        out[4 * i] = (uint8_t)(s->h[i] >> 24);
        out[4 * i + 1] = (uint8_t)(s->h[i] >> 16);
        out[4 * i + 2] = (uint8_t)(s->h[i] >> 8);
        out[4 * i + 3] = (uint8_t)s->h[i];
    }
}

/* ------------------------------------------------------------------ the C5 side */
/* Define LINK_OTA_RECEIVER before including this in exactly one C5 source.
 * The firmware supplies three hooks:
 *   write(pkt, n)  send a link packet to the display (whole packet, one call)
 *   pause(on)      stop (true) or resume (false) its radio work and its own
 *                  link traffic, so the update has the link and the CPU
 *   kind           its OUISPY-KIND marker string, "OUISPY-KIND=<kind>"
 * and calls link_ota_rx_packet() for every LINK_T_OTA packet and
 * link_ota_rx_tick() at least every 100 ms. */
#ifdef LINK_OTA_RECEIVER

#include <stdio.h>

#include "esp_app_desc.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_timer.h"

typedef void (*link_ota_write_fn)(const uint8_t *pkt, int n);
typedef void (*link_ota_pause_fn)(bool on);

static struct {
    link_ota_write_fn write;
    link_ota_pause_fn pause;
    const char *kind;                   /* "OUISPY-KIND=..." of this image */
    bool active, done, paused, heard, settled, nak;
    bool gave_up;                                      /* rolling back after 3 minutes alone tried, once */
    const esp_partition_t *part;
    esp_ota_handle_t handle;
    uint32_t size, next, fill;
    uint8_t sha[32];
    link_sha256_t ctx;
    uint8_t block[LINK_OTA_BLOCK];
    int64_t last_us, restart_us;
    char slot_kind[LINK_OTA_SLOTS][17];
    bool slot_scanned[LINK_OTA_SLOTS];
} s_lo;

static inline int64_t link_ota_now_ms(void) { return esp_timer_get_time() / 1000; }

static void link_ota_ack(uint8_t req, uint8_t status, uint32_t next)
{
    uint8_t pkt[8 + 4];
    link_ota_put32(pkt + 6, next);
    int n = link_packet_seal(pkt, LINK_T_OTA_ACK, req, status, 4);
    if (s_lo.write) s_lo.write(pkt, n);
}

static void link_ota_set_pause(bool on)
{
    if (s_lo.paused == on) return;
    s_lo.paused = on;
    if (s_lo.pause) s_lo.pause(on);
}

static void link_ota_drop(void)
{
    if (s_lo.active && !s_lo.done) esp_ota_abort(s_lo.handle);
    s_lo.active = false;
    s_lo.done = false;
    link_ota_set_pause(false);
}

/* This image confirmed: the display has talked to it. Its first start after a switch or an update
 * is on trial until then (the bootloader takes a restart before it as a failed start and goes back
 * to the image before). ESP-IDF's esp_ota_mark_app_valid_cancel_rollback() confirms the otadata
 * entry the NEXT start takes, not the running image's own, so this confirms only while those are
 * one. A switch already written makes the next start another image, and confirming then made that
 * one permanent: the scanner, on trial and asked for ESP-SDR before its confirmation ran,
 * confirmed ESP-SDR instead (which never confirms itself, so it should always start on trial),
 * and was itself dropped as a failed start. The C5 came back in ESP-SDR after every restart, its
 * REBOOT and power cycles too, and only its USB got the scanner back. So every packet from the
 * display confirms this image first (link_ota_rx_packet), before what it asks can write otadata. */
static void link_ota_settle(void)
{
    if (s_lo.settled) return;
    s_lo.settled = true;
    const esp_partition_t *run = esp_ota_get_running_partition();
    const esp_partition_t *next = esp_ota_get_boot_partition();
    esp_ota_img_states_t st;
    if (!run || next != run) return;                 /* the next start is another image's */
    if (esp_ota_get_state_partition(run, &st) != ESP_OK || st != ESP_OTA_IMG_PENDING_VERIFY) return;
    esp_ota_mark_app_valid_cancel_rollback();
    printf("[OTA] new firmware confirmed (the display answered)\n");
}

/* The OUISPY-KIND marker of the image in an OTA slot: read the slot until
 * the marker or the end of the image (once per boot per slot). */
static const char *link_ota_slot_kind(int slot, const esp_partition_t *p, const esp_partition_t *running)
{
    if (p == running) {
        const char *k = s_lo.kind ? strchr(s_lo.kind, '=') : NULL;
        return k ? k + 1 : "";
    }
    if (s_lo.slot_scanned[slot]) return s_lo.slot_kind[slot];
    s_lo.slot_scanned[slot] = true;
    s_lo.slot_kind[slot][0] = '\0';
    static const char k_mark[] = "OUISPY-KIND=";
    const int mlen = (int)sizeof(k_mark) - 1;
    static uint8_t buf[1024 + 32];
    int carry = 0;
    for (uint32_t off = 0; off < p->size; off += 1024) {
        if (esp_partition_read(p, off, buf + carry, 1024) != ESP_OK) break;
        int n = carry + 1024;
        bool erased = true;
        for (int i = carry; i < n && erased; i += 64) erased = buf[i] == 0xff;
        for (int i = 0; i + mlen + 16 <= n; i++) {
            if (buf[i] != 'O' || memcmp(buf + i, k_mark, (size_t)mlen) != 0) continue;
            int j = 0;
            while (j < 16 && buf[i + mlen + j] >= 'a' && buf[i + mlen + j] <= 'z') {
                s_lo.slot_kind[slot][j] = (char)buf[i + mlen + j];
                j++;
            }
            s_lo.slot_kind[slot][j] = '\0';
            return s_lo.slot_kind[slot];
        }
        if (erased) break;                       /* past the end of the image */
        carry = mlen + 16;
        memmove(buf, buf + n - carry, (size_t)carry);
    }
    return s_lo.slot_kind[slot];
}

static void link_ota_json_str(char *out, size_t cap, const char *in, size_t max)
{
    size_t j = 0;
    for (size_t i = 0; in[i] && i < max && j + 1 < cap; i++) {
        char c = in[i];
        if (c == '"' || c == '\\' || (unsigned char)c < 0x20 || (unsigned char)c > 0x7e) c = '_';
        out[j++] = c;
    }
    out[j] = '\0';
}

static int link_ota_slot_json(char *out, size_t cap, int slot, const esp_partition_t *running)
{
    const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP,
                                                        (esp_partition_subtype_t)(ESP_PARTITION_SUBTYPE_APP_OTA_0 + slot), NULL);
    esp_app_desc_t d;
    if (!p || esp_ota_get_partition_description(p, &d) != ESP_OK) return snprintf(out, cap, "{}");
    char app[17], ver[17], date[16], tm[16];       /* sized so the STATUS text fits one packet */
    link_ota_json_str(app, sizeof(app), d.project_name, 16);
    link_ota_json_str(ver, sizeof(ver), d.version, 16);
    link_ota_json_str(date, sizeof(date), d.date, 11);
    link_ota_json_str(tm, sizeof(tm), d.time, 8);
    return snprintf(out, cap, "{\"kind\":\"%s\",\"app\":\"%s\",\"ver\":\"%s\",\"built\":\"%s %s\"}",
                    link_ota_slot_kind(slot, p, running), app, ver, date, tm);
}

/* Each slot's build, exactly: its ELF's SHA-256 (in its app description, set when it was built),
 * the first 4 bytes in hex, slot 0 to 2, by commas ("" an empty slot). An Arduino build says only
 * its library's name, version and date: this tells one of ours from the next, so an app can tell
 * whether a slot holds the image it carries. */
static void link_ota_slot_shas(char *out, size_t cap)
{
    size_t o = 0;
    out[0] = '\0';
    for (int slot = 0; slot < 3; slot++) {
        const esp_partition_t *p = esp_partition_find_first(ESP_PARTITION_TYPE_APP,
                                                            (esp_partition_subtype_t)(ESP_PARTITION_SUBTYPE_APP_OTA_0 + slot), NULL);
        esp_app_desc_t d;
        int w;
        if (p && esp_ota_get_partition_description(p, &d) == ESP_OK)
            w = snprintf(out + o, cap - o, "%s%02x%02x%02x%02x", slot ? "," : "", d.app_elf_sha256[0], d.app_elf_sha256[1],
                         d.app_elf_sha256[2], d.app_elf_sha256[3]);
        else
            w = snprintf(out + o, cap - o, "%s", slot ? "," : "");
        if (w < 0 || (size_t)w >= cap - o) return;
        o += (size_t)w;
    }
}

static void link_ota_status(void)
{
    const esp_partition_t *run = esp_ota_get_running_partition();
    esp_ota_img_states_t st = ESP_OTA_IMG_UNDEFINED;
    if (run) esp_ota_get_state_partition(run, &st);
    int run_slot = run && run->subtype >= ESP_PARTITION_SUBTYPE_APP_OTA_0 && run->subtype <= ESP_PARTITION_SUBTYPE_APP_OTA_MAX
                       ? (int)(run->subtype - ESP_PARTITION_SUBTYPE_APP_OTA_0) : -1;
    char s0[128], s1[128];
    link_ota_slot_json(s0, sizeof(s0), 0, run);
    link_ota_slot_json(s1, sizeof(s1), 1, run);
    uint8_t pkt[LINK_PKT_MAX];
    int n = snprintf((char *)pkt + LINK_HEADER, LINK_PAYLOAD_MAX + 1, "{\"run\":%d,\"pend\":%d,\"s0\":%s,\"s1\":%s}",
                     run_slot, st == ESP_OTA_IMG_PENDING_VERIFY && !s_lo.settled ? 1 : 0, s0, s1);
    if (n > LINK_PAYLOAD_MAX) n = LINK_PAYLOAD_MAX;
    if (n < 0) return;
    int m = link_packet_seal(pkt, LINK_T_OTA_ACK, LINK_OTA_QUERY, LINK_OTA_S_OK, n);
    if (s_lo.write) s_lo.write(pkt, m);
    /* a third slot: its own packet, right after (three do not fit one) */
    if (!esp_partition_find_first(ESP_PARTITION_TYPE_APP, (esp_partition_subtype_t)(ESP_PARTITION_SUBTYPE_APP_OTA_0 + 2), NULL))
        return;
    char s2[128], sha[40];
    link_ota_slot_json(s2, sizeof(s2), 2, run);
    link_ota_slot_shas(sha, sizeof(sha));   /* in this packet: an S3 merges all of it into the first's */
    n = snprintf((char *)pkt + LINK_HEADER, LINK_PAYLOAD_MAX + 1, "{\"s2\":%s,\"sha\":\"%s\"}", s2, sha);
    if (n > LINK_PAYLOAD_MAX) n = LINK_PAYLOAD_MAX;
    if (n < 0) return;
    m = link_packet_seal(pkt, LINK_T_OTA_ACK, LINK_OTA_QUERY, LINK_OTA_S_OK, n);
    if (s_lo.write) s_lo.write(pkt, m);
}

static void link_ota_begin(uint8_t target, const uint8_t *p, int len)
{
    if (len < 36) return;
    uint32_t size = link_ota_get32(p);
    if (s_lo.active && size == s_lo.size && memcmp(p + 4, s_lo.sha, 32) == 0) {
        link_ota_ack(LINK_OTA_BEGIN, LINK_OTA_S_OK, s_lo.next);       /* a repeat: where we are */
        return;
    }
    link_ota_drop();
    const esp_partition_t *part = NULL;
    if (target == 0) {
        part = esp_ota_get_next_update_partition(NULL);      /* the spare, as before */
    } else {
        if (target <= LINK_OTA_SLOTS)
            part = esp_partition_find_first(ESP_PARTITION_TYPE_APP,
                                            (esp_partition_subtype_t)(ESP_PARTITION_SUBTYPE_APP_OTA_0 + target - 1), NULL);
        if (part && part == esp_ota_get_running_partition()) part = NULL;   /* never the image running */
        if (!part) {                                         /* no such slot, or the one running */
            link_ota_ack(LINK_OTA_BEGIN, LINK_OTA_S_SLOT, 0);
            return;
        }
    }
    if (!part || size == 0 || size > part->size) {
        link_ota_ack(LINK_OTA_BEGIN, LINK_OTA_S_SIZE, 0);
        return;
    }
    link_ota_set_pause(true);
    printf("[OTA] receiving a %lu-byte update from the display into %s\n", (unsigned long)size, part->label);
    if (esp_ota_begin(part, size, &s_lo.handle) != ESP_OK) {       /* erases the image's span */
        link_ota_set_pause(false);
        link_ota_ack(LINK_OTA_BEGIN, LINK_OTA_S_ERASE, 0);
        return;
    }
    s_lo.part = part;
    s_lo.size = size;
    s_lo.next = s_lo.fill = 0;
    memcpy(s_lo.sha, p + 4, 32);
    link_sha256_init(&s_lo.ctx);
    s_lo.active = true;
    s_lo.done = false;
    s_lo.nak = false;
    s_lo.last_us = esp_timer_get_time();
    memset(s_lo.slot_scanned, 0, sizeof(s_lo.slot_scanned));
    link_ota_ack(LINK_OTA_BEGIN, LINK_OTA_S_OK, 0);
}

static void link_ota_data(const uint8_t *p, int len)
{
    if (!s_lo.active || s_lo.done) {
        link_ota_ack(LINK_OTA_DATA_PKT, LINK_OTA_S_STATE, 0);
        return;
    }
    if (len < 5) return;
    s_lo.last_us = esp_timer_get_time();
    uint32_t off = link_ota_get32(p);
    uint32_t n = (uint32_t)len - 4u;
    if (off < s_lo.next) {
        /* A block already written, sent again: our answer was lost. */
        if (off % LINK_OTA_BLOCK == 0u) link_ota_ack(LINK_OTA_DATA_PKT, LINK_OTA_S_OK, s_lo.next);
        return;
    }
    if (off == s_lo.next) s_lo.fill = 0;               /* the block from its start: (re)start it */
    if (off != s_lo.next + s_lo.fill || s_lo.fill + n > LINK_OTA_BLOCK || off + n > s_lo.size) {
        /* A packet went missing: drop the partial block, ask for it again (once). */
        s_lo.fill = 0;
        if (!s_lo.nak) link_ota_ack(LINK_OTA_DATA_PKT, LINK_OTA_S_RETRY, s_lo.next);
        s_lo.nak = true;
        return;
    }
    s_lo.nak = false;
    memcpy(s_lo.block + s_lo.fill, p + 4, n);
    s_lo.fill += n;
    if (s_lo.fill < LINK_OTA_BLOCK && s_lo.next + s_lo.fill < s_lo.size) return;
    if (esp_ota_write(s_lo.handle, s_lo.block, s_lo.fill) != ESP_OK) {
        link_ota_ack(LINK_OTA_DATA_PKT, LINK_OTA_S_WRITE, s_lo.next);
        link_ota_drop();
        return;
    }
    link_sha256_update(&s_lo.ctx, s_lo.block, s_lo.fill);
    s_lo.next += s_lo.fill;
    s_lo.fill = 0;
    link_ota_ack(LINK_OTA_DATA_PKT, LINK_OTA_S_OK, s_lo.next);
}

/* This image the next start again, confirmed: a switch still on its way is taken back (or the
 * bootloader started this image in place of one it could not load). ESP-IDF writes the start into
 * the otadata sector the next start does not take, here the one this image started from, and the
 * confirmation marks it VALID again (the display is talking to it). The other sector, the switch's
 * entry, is erased: left there, older, it would start ESP-SDR unasked should this one ever fail. */
static bool link_ota_take_back(const esp_partition_t *run)
{
    if (!run || esp_ota_set_boot_partition(run) != ESP_OK) return false;
    esp_ota_mark_app_valid_cancel_rollback();
    esp_ota_invalidate_inactive_ota_data_slot();
    if (s_lo.restart_us) printf("[OTA] staying on %s\n", run->label);
    s_lo.restart_us = 0;
    link_ota_set_pause(false);
    return true;
}

/* This image's own entry the next start's, before another start is written over it: one switch at a
 * time. Written over one on its way, a second would leave two entries for its start (ESP-IDF 5.5
 * writes even the same slot again, into the other sector, over this image's own), and ESP-SDR
 * would take both, a restart of it coming back to it once more. */
static bool link_ota_own_next(void)
{
    const esp_partition_t *run = esp_ota_get_running_partition();
    return esp_ota_get_boot_partition() == run || link_ota_take_back(run);
}

/* A start of p just written: true when it is one the C5 would not come back from, and then taken
 * back. An image of ours (its OUISPY-KIND marker) hears the display, which switches it back, so it
 * may start any way. One without (ESP-SDR) never confirms itself, so its start must be a trial
 * (NEW): the bootloader takes it once, and any restart of it, its REBOOT or a power cycle, goes back
 * to the image before it. A build without the bootloader's rollback writes no trial; from it, such
 * a start would be the C5's image for good. */
static bool link_ota_one_way(const esp_partition_t *p)
{
    const esp_partition_t *run = esp_ota_get_running_partition();
    int slot = (int)p->subtype - (int)ESP_PARTITION_SUBTYPE_APP_OTA_0;
    if (slot < 0 || slot >= (int)LINK_OTA_SLOTS || link_ota_slot_kind(slot, p, run)[0]) return false;
    esp_ota_img_states_t st;
    if (esp_ota_get_state_partition(p, &st) == ESP_OK && st == ESP_OTA_IMG_NEW) return false;
    link_ota_take_back(run);
    printf("[OTA] not starting %s: it never confirms itself, and this build cannot start it on trial\n", p->label);
    return true;
}

static void link_ota_end(void)
{
    if (s_lo.done) {                                   /* a repeat: the answer was lost */
        link_ota_ack(LINK_OTA_END, LINK_OTA_S_OK, s_lo.size);
        return;
    }
    if (!s_lo.active || s_lo.next != s_lo.size) {
        link_ota_ack(LINK_OTA_END, LINK_OTA_S_STATE, s_lo.active ? s_lo.next : 0);
        return;
    }
    uint8_t got[32];
    link_sha256_finish(&s_lo.ctx, got);
    uint8_t status = LINK_OTA_S_OK;
    if (memcmp(got, s_lo.sha, 32) != 0) {
        status = LINK_OTA_S_HASH;
        esp_ota_abort(s_lo.handle);
    } else if (esp_ota_end(s_lo.handle) != ESP_OK) {
        status = LINK_OTA_S_IMAGE;
    } else if (!link_ota_own_next() || esp_ota_set_boot_partition(s_lo.part) != ESP_OK || link_ota_one_way(s_lo.part)) {
        status = LINK_OTA_S_BOOT;
    }
    link_ota_ack(LINK_OTA_END, status, s_lo.size);
    if (status != LINK_OTA_S_OK) {
        printf("[OTA] update failed: %s\n", link_ota_status_text(status));
        s_lo.active = false;
        link_ota_set_pause(false);
        return;
    }
    printf("[OTA] update verified, restarting into %s\n", s_lo.part->label);
    s_lo.done = true;
    s_lo.restart_us = esp_timer_get_time() + 500000;   /* let the answer (and repeats of it) out */
}

static void link_ota_boot(uint8_t slot)
{
    const esp_partition_t *p = slot < LINK_OTA_SLOTS ? esp_partition_find_first(ESP_PARTITION_TYPE_APP,
                                   (esp_partition_subtype_t)(ESP_PARTITION_SUBTYPE_APP_OTA_0 + slot), NULL) : NULL;
    esp_app_desc_t d;
    if (!p || s_lo.active || esp_ota_get_partition_description(p, &d) != ESP_OK) {
        link_ota_ack(LINK_OTA_BOOT, LINK_OTA_S_SLOT, slot);
        return;
    }
    if (s_lo.restart_us && esp_ota_get_boot_partition() == p) {   /* a repeat: that switch is on its way */
        link_ota_ack(LINK_OTA_BOOT, LINK_OTA_S_OK, slot);
        return;
    }
    if (!link_ota_own_next()) {                        /* another switch on its way: taken back first */
        link_ota_ack(LINK_OTA_BOOT, LINK_OTA_S_BOOT, slot);
        return;
    }
    if (p == esp_ota_get_running_partition()) {        /* this one: it stays */
        link_ota_ack(LINK_OTA_BOOT, LINK_OTA_S_OK, slot);
        return;
    }
    if (esp_ota_set_boot_partition(p) != ESP_OK) {     /* checks the image first */
        link_ota_ack(LINK_OTA_BOOT, LINK_OTA_S_SLOT, slot);
        return;
    }
    if (link_ota_one_way(p)) {
        link_ota_ack(LINK_OTA_BOOT, LINK_OTA_S_BOOT, slot);
        return;
    }
    link_ota_ack(LINK_OTA_BOOT, LINK_OTA_S_OK, slot);
    printf("[OTA] switching to %s (%s)\n", p->label, d.project_name);
    link_ota_set_pause(true);
    s_lo.restart_us = esp_timer_get_time() + 300000;
}

static inline void link_ota_rx_init(link_ota_write_fn write, link_ota_pause_fn pause, const char *kind)
{
    memset(&s_lo, 0, sizeof(s_lo));
    s_lo.write = write;
    s_lo.pause = pause;
    s_lo.kind = kind;
}

static inline bool link_ota_rx_busy(void) { return s_lo.paused; }

static inline void link_ota_rx_packet(uint8_t a, uint8_t b, const uint8_t *p, int len)
{
    s_lo.heard = true;                                 /* the display is talking to us: */
    link_ota_settle();                                 /* this image confirmed, before anything below writes otadata */
    switch (a) {
    case LINK_OTA_QUERY: link_ota_status(); break;
    case LINK_OTA_BEGIN: link_ota_begin(b, p, len); break;
    case LINK_OTA_DATA_PKT: link_ota_data(p, len); break;
    case LINK_OTA_END: link_ota_end(); break;
    case LINK_OTA_ABORT:
        link_ota_drop();
        link_ota_ack(LINK_OTA_ABORT, LINK_OTA_S_OK, 0);
        break;
    case LINK_OTA_BOOT: link_ota_boot(b); break;
    default: break;
    }
}

/* Restart after an update or a slot switch, drop an update the display
 * abandoned, and roll back an image on trial that never heard the display
 * (the display queries it every few seconds while the link is up, and its
 * first packet confirms it: link_ota_settle). */
static inline void link_ota_rx_tick(void)
{
    int64_t now = esp_timer_get_time();
    if (s_lo.restart_us && now > s_lo.restart_us) {
        fflush(stdout);
        esp_restart();
    }
    if (s_lo.active && !s_lo.done && now - s_lo.last_us > 30000000) {
        printf("[OTA] update abandoned (no data for 30 s)\n");
        link_ota_drop();
    }
    if (s_lo.settled || s_lo.gave_up) return;
    const esp_partition_t *run = esp_ota_get_running_partition();
    esp_ota_img_states_t st;
    if (!run || esp_ota_get_state_partition(run, &st) != ESP_OK || st != ESP_OTA_IMG_PENDING_VERIFY) {
        s_lo.settled = true;                           /* flashed over USB, or already confirmed */
        return;
    }
    if (link_ota_now_ms() > 180000) {
        /* never heard, so nothing here wrote otadata: the entry this marks is this image's own. Once: it
         * restarts, or there is nothing to go back to and it runs on, still on trial, until the
         * display's first packet confirms it (link_ota_settle). */
        s_lo.gave_up = true;
        printf("[OTA] new firmware never heard the display: rolling back\n");
        fflush(stdout);
        esp_ota_mark_app_invalid_rollback_and_reboot();
    }
}

#endif /* LINK_OTA_RECEIVER */
