/**
 * rb_capture.cpp - every radio at once. See rb_capture.h.
 *
 * Packets arrive from two contexts: the C5's, Wi-Fi, 802.15.4 and Bluetooth, from
 * the shell loop (c5_coscan.cpp, rb_scan.cpp), and the Bluetooth ones of a scan on
 * the S3's own radio from the NimBLE host task (rb_scan.cpp). Both only copy into a
 * PSRAM ring; rb_cap_tick() drains it in the shell loop, where the PKT lines are
 * printed and the file written.
 */
#include <Arduino.h>
#include <Preferences.h>
#include <dirent.h>
#include <esp_heap_caps.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "rb_capture.h"
#include "btle_ll.h"
#include "fox_probe.h"
#include "link_proto.h"
#include "map_tiles.h"
#include "pkt_line.h"
#include "pkt_share.h"
#include "probe_gate.h"
#include "rb_ble.h"
#include "shell.h"
#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console */

#define RING_N      (96 * 1024)      /* PSRAM: a busy second of every radio */
#define FBUF_N      (48 * 1024)      /* PSRAM: file bytes waiting for the card */
#define SD_DIR      "/sd/pcap"
#define PKT_MAX     2400
/* A file's length reaches the card only when it is synced or closed: one whose Recon restarted or
 * lost its power before `cap off` was left at 0 bytes, every packet in it lost. Synced as soon as
 * its header is written, then this often. */
#define SYNC_MS     5000UL
/* The capture's start in PSRAM, for a phone with no card in the board (ring:cap), taken a chunk
 * at a time as it grows: a short capture holds little. The OUI SPY has no card slot at all, so it
 * keeps up to 4 MB; the Recon (a card keeps everything) 1 MB. Past RAM_FREE_N a chunk is taken
 * only while RAM_SPARE stays free in one piece besides it: the wardrive log (2 MB), the PCAP
 * mode's session and an update's image (mesh_ota.cpp) are taken later, and the update frees this
 * copy too when it needs the room (rb_cap_ram_release). */
#ifdef BOARD_OUISPY_XIAO
#define RAM_MAX     (4u * 1024 * 1024)
#else
#define RAM_MAX     (1024u * 1024)
#endif
#define RAM_CHUNK   (256u * 1024)
#define RAM_NCH     (RAM_MAX / RAM_CHUNK)
#define RAM_FREE_N  (1024u * 1024)   /* taken as the 1 MB copy always was */
#define RAM_SPARE   (2u * 1024 * 1024)

enum { R_W2, R_W5, R_ZB, R_BLE, R_N };
static const char *const k_rname[R_N] = { "w2", "w5", "zb", "ble" };

struct __attribute__((packed)) Rec {
    uint8_t r;          /* R_* */
    uint8_t ch;
    int8_t rssi;
    uint8_t rnd;        /* BLE: random address */
    uint8_t evt;        /* BLE: the report's kind (btle_ll.h btle_kind) */
    uint16_t len;
    uint32_t sec, usec;
    uint8_t mac[6];     /* BLE: the advertiser, least significant byte first */
};

static bool s_on;
static uint16_t s_rate = 20;                       /* PKT lines a second */

/* PCAP settings (NVS "cap"): which radios go in, the C5's Wi-Fi plan. */
static RbCapCfg s_cfg = { 0x0f, 0, LINK_FT_MGMT | LINK_FT_CTRL | LINK_FT_DATA, 100 };
static bool s_cfgLoaded;
static void cfgLoad(void)
{
    if (s_cfgLoaded) return;
    s_cfgLoaded = true;
    Preferences p;
    if (!p.begin("cap", true)) return;
    s_cfg.radios = p.getUChar("radios", s_cfg.radios) & 0x0f;
    s_cfg.lock = p.getUChar("lock", 0);
    s_cfg.ft = p.getUChar("ft", s_cfg.ft) & 7;
    s_cfg.dwell = p.getUShort("dwell", 100);
    p.end();
    if (!s_cfg.ft) s_cfg.ft = 7;
    if (s_cfg.lock > 13) s_cfg.lock = 0;
    s_cfg.dwell = constrain(s_cfg.dwell, 50, 1000);
}
const RbCapCfg &rb_cap_cfg(void) { cfgLoad(); return s_cfg; }
void rb_cap_set_cfg(const RbCapCfg &c)
{
    cfgLoad();
    s_cfg = c;
    s_cfg.radios &= 0x0f;
    s_cfg.ft = (c.ft & 7) ? c.ft & 7 : 7;
    if (s_cfg.lock > 13) s_cfg.lock = 0;
    s_cfg.dwell = constrain(c.dwell, 50, 1000);
    Preferences p;
    if (p.begin("cap", false)) {
        p.putUChar("radios", s_cfg.radios);
        p.putUChar("lock", s_cfg.lock);
        p.putUChar("ft", s_cfg.ft);
        p.putUShort("dwell", s_cfg.dwell);
        p.end();
    }
}
static void cfgPrint(void)
{
    cfgLoad();
    Serial.printf("CAPCFG {\"w2\":%d,\"w5\":%d,\"zb\":%d,\"ble\":%d,\"lock\":%u,\"ft\":\"%s%s%s\",\"dwell\":%u}\n",
                  s_cfg.radios & 1 ? 1 : 0, s_cfg.radios & 2 ? 1 : 0, s_cfg.radios & 4 ? 1 : 0, s_cfg.radios & 8 ? 1 : 0, s_cfg.lock,
                  s_cfg.ft & LINK_FT_MGMT ? "m" : "", s_cfg.ft & LINK_FT_CTRL ? "c" : "", s_cfg.ft & LINK_FT_DATA ? "d" : "", s_cfg.dwell);
}
static uint8_t *s_ring;
static size_t s_head, s_tail;                     /* bytes in [tail, head) */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_ringDrop;                        /* lost before the tick (ring full) */

static uint32_t s_n[R_N], s_shown, s_drop;          /* since the last PKTSTAT */
static uint32_t s_tot[R_N], s_last[R_N];            /* since cap on; the last second (the CAPTURE screen) */

/* The newest PKT lines, summed up for the CAPTURE screen (app_capture.cpp). */
#define ROWS_N 32
/* PSRAM, once, at the first tick of a capture (2.5 KB that sat in internal RAM, which
 * Bluetooth and Wi-Fi need); only the shell loop touches it. */
static RbCapRow *s_rows;                           /* [ROWS_N] */
/* One PKT line, PSRAM too, taken with the rows: 400 bytes hold the longest Wi-Fi line and a
 * Bluetooth advert whole with its scan response (pkt_line.h). */
#define LINE_N 400
static char *s_line;
static uint32_t s_rowSeq;
static uint32_t s_secStart;                        /* the PKT budget: this second's lines, shared out (pkt_share.h) */
static pkt_share_t s_share;
static pkt_name_t *s_names;                        /* [PN_N], PSRAM: the names Bluetooth senders gave */
static uint32_t s_statMs;

static FILE *s_f;
static char s_fname[24];
static uint32_t s_fbytes;
static uint8_t *s_fbuf;
static size_t s_fn;
static uint32_t s_flushMs, s_syncMs;
static bool s_unsynced;                            /* written since the last sync */

static uint8_t *s_ram[RAM_NCH];                    /* the .pcapng in memory: header, then whole blocks */
static uint32_t s_ramN, s_blockStart;
static bool s_ramFull;

/* Probe requests for the phone (probe_gate.h): one gate for the capture's PKT lines and the
 * OUI SPY's own PROBE lines (hl_sniff.cpp). PSRAM, at the first probe; only the shell loop
 * writes it. */
static ProbeGateSlot *s_pg;

bool rb_cap_on(void) { return s_on; }

/* ------------------------------------------------------------------ ring */
static size_t ringUsed(void) { return (s_head + RING_N - s_tail) % RING_N; }

static void ringPut(const Rec &h, const uint8_t *d)
{
    size_t need = sizeof(h) + h.len;
    portENTER_CRITICAL(&s_mux);
    if (!s_ring || RING_N - 1 - ringUsed() < need) {
        s_ringDrop++;
        portEXIT_CRITICAL(&s_mux);
        return;
    }
    const uint8_t *hb = (const uint8_t *)&h;
    for (size_t i = 0; i < sizeof(h); i++) s_ring[(s_head + i) % RING_N] = hb[i];
    s_head = (s_head + sizeof(h)) % RING_N;
    for (size_t i = 0; i < h.len; i++) s_ring[(s_head + i) % RING_N] = d[i];
    s_head = (s_head + h.len) % RING_N;
    portEXIT_CRITICAL(&s_mux);
}

static bool ringGet(Rec &h, uint8_t *d)
{
    portENTER_CRITICAL(&s_mux);
    if (ringUsed() < sizeof(h)) {
        portEXIT_CRITICAL(&s_mux);
        return false;
    }
    uint8_t *hb = (uint8_t *)&h;
    for (size_t i = 0; i < sizeof(h); i++) hb[i] = s_ring[(s_tail + i) % RING_N];
    s_tail = (s_tail + sizeof(h)) % RING_N;
    for (size_t i = 0; i < h.len; i++) d[i] = s_ring[(s_tail + i) % RING_N];
    s_tail = (s_tail + h.len) % RING_N;
    portEXIT_CRITICAL(&s_mux);
    return true;
}

static void stamp(Rec &h)
{
    struct timeval tv;
    gettimeofday(&tv, nullptr);
    h.sec = (uint32_t)tv.tv_sec;
    h.usec = (uint32_t)tv.tv_usec;
}

void rb_cap_frame(uint8_t phy, uint8_t ch, int8_t rssi, uint8_t rate, const uint8_t *d, uint16_t len)
{
    if (!s_on || !d || !len || len > PKT_MAX) return;
    Rec h = {};
    h.r = phy == LINK_PHY_154 ? R_ZB : ch > 14 ? R_W5 : R_W2;
    if (!(s_cfg.radios & (1 << h.r))) return;       /* that radio is left out (PCAP > RADIOS) */
    h.ch = ch;
    h.rssi = rssi;
    h.len = len;
    stamp(h);
    ringPut(h, d);
}

bool rb_cap_ble_on(void) { return s_on && (s_cfg.radios & 8); }

void rb_cap_ble(const uint8_t addr[6], uint8_t addrType, uint8_t evt, int8_t rssi, const uint8_t *adv, uint8_t len)
{
    if (!rb_cap_ble_on() || len > 249) return;
    Rec h = {};
    h.r = R_BLE;
    h.ch = 37;              /* the scan doesn't say which advertising channel */
    h.rssi = rssi;
    h.rnd = addrType & 1;   /* 0 public, 1 random, 2 and 3 the same of a paired device */
    h.evt = evt;
    h.len = adv ? len : 0;
    memcpy(h.mac, addr, 6);
    stamp(h);
    ringPut(h, adv);
}

/* -------------------------------------------------------------- pcapng */
/* The chunk that holds byte [at] of the memory copy, taken now if it is not yet: up to
 * RAM_FREE_N as the copy always was, past it only with RAM_SPARE left in one piece. */
static uint8_t *ramChunk(uint32_t at)
{
    uint32_t i = at / RAM_CHUNK;
    if (i >= RAM_NCH) return nullptr;
    if (!s_ram[i]) {
        if (at >= RAM_FREE_N && heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) < RAM_CHUNK + RAM_SPARE) return nullptr;
        s_ram[i] = (uint8_t *)heap_caps_malloc(RAM_CHUNK, MALLOC_CAP_SPIRAM);
    }
    return s_ram[i];
}

/* The memory copy's chunks given back; [full]: none taken again until the next cap on. */
static void ramDrop(bool full)
{
    for (uint32_t i = 0; i < RAM_NCH; i++) {
        heap_caps_free(s_ram[i]);
        s_ram[i] = nullptr;
    }
    s_ramN = s_blockStart = 0;
    s_ramFull = full;
}

/* Every block goes to memory (until it is full: then no more blocks, so the copy stays
 * a valid file) and to the card when there is one. */
static void ramPut(const void *p, size_t n)
{
    if (s_ramFull) return;
    const uint8_t *b = (const uint8_t *)p;
    while (n) {
        uint8_t *c = s_ramN < RAM_MAX ? ramChunk(s_ramN) : nullptr;
        if (!c) {
            s_ramFull = true;
            s_ramN = s_blockStart;               /* drop the half-written block */
            return;
        }
        uint32_t off = s_ramN % RAM_CHUNK;
        size_t k = RAM_CHUNK - off < n ? RAM_CHUNK - off : n;
        memcpy(c + off, b, k);
        s_ramN += k;
        b += k;
        n -= k;
    }
}

static void fput(const void *p, size_t n)
{
    ramPut(p, n);
    if (!s_f || !s_fbuf) return;
    if (s_fn + n > FBUF_N) return;              /* the card fell behind: this one is lost */
    memcpy(s_fbuf + s_fn, p, n);
    s_fn += n;
}

static void fflushCard(void)
{
    if (!s_f || !s_fn) return;
    shell_spi_lock();
    size_t w = fwrite(s_fbuf, 1, s_fn, s_f);
    fflush(s_f);
    shell_spi_unlock();
    s_fbytes += w;
    s_fn = 0;
    s_unsynced = true;
}

static void fsyncCard(void)
{
    shell_spi_lock();
    fsync(fileno(s_f));
    shell_spi_unlock();
    s_unsynced = false;
}

static void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static void put16(uint8_t *p, uint16_t v) { memcpy(p, &v, 2); }

static void pcapngHeader(void)
{
    uint8_t shb[28] = {};
    put32(shb, 0x0A0D0D0A);
    put32(shb + 4, 28);
    put32(shb + 8, 0x1A2B3C4D);
    put16(shb + 12, 1);                          /* version 1.0 */
    put16(shb + 14, 0);
    put32(shb + 16, 0xFFFFFFFF);                 /* section length unknown */
    put32(shb + 20, 0xFFFFFFFF);
    put32(shb + 24, 28);
    fput(shb, sizeof shb);
    /* one interface per radio, in R_* order (radiotap Wi-Fi twice: 2.4 and 5 GHz) */
    static const uint16_t k_link[R_N] = { 127, 127, 230, BTLE_LINKTYPE };
    for (int i = 0; i < R_N; i++) {
        uint8_t idb[20] = {};
        put32(idb, 1);
        put32(idb + 4, 20);
        put16(idb + 8, k_link[i]);
        put32(idb + 12, 0);                      /* no snap length */
        put32(idb + 16, 20);
        fput(idb, sizeof idb);
    }
}

static uint16_t wifiFreq(uint8_t ch)
{
    if (ch == 14) return 2484;
    if (ch <= 13) return 2407 + 5 * ch;
    return 5000 + 5 * ch;
}

static void pcapngPacket(const Rec &h, const uint8_t *d)
{
    uint8_t wpre[13];
    const uint8_t *pre = wpre;                   /* the radio's own header before the frame */
    size_t pn = 0;
    btle_rec_t b;                                /* Bluetooth: what goes round its data (btle_ll.h) */
    if (h.r == R_W2 || h.r == R_W5) {
        /* radiotap: channel (frequency, flags) and signal */
        memset(wpre, 0, sizeof wpre);
        put16(wpre + 2, 13);
        put32(wpre + 4, (1u << 3) | (1u << 5));
        put16(wpre + 8, wifiFreq(h.ch));
        put16(wpre + 10, h.r == R_W5 ? 0x0100 : 0x0080);
        wpre[12] = (uint8_t)h.rssi;
        pn = sizeof wpre;
    } else if (h.r == R_BLE) {
        btle_rec(&b, h.mac, h.rnd, h.evt, h.rssi, d, (uint8_t)h.len);
        pre = b.pre;
        pn = BTLE_PRE;
    }
    const size_t ncrc = h.r == R_BLE ? b.ncrc : 0;
    const size_t caplen = h.r == R_BLE ? b.cap : pn + h.len, origlen = h.r == R_BLE ? b.orig : caplen;
    size_t pad = (4 - caplen % 4) % 4;
    uint32_t blen = 32 + caplen + pad;
    uint64_t ts = (uint64_t)h.sec * 1000000ull + h.usec;
    if (!s_ramFull) s_blockStart = s_ramN;
    uint8_t epb[28];
    put32(epb, 6);
    put32(epb + 4, blen);
    put32(epb + 8, h.r);
    put32(epb + 12, (uint32_t)(ts >> 32));
    put32(epb + 16, (uint32_t)ts);
    put32(epb + 20, caplen);
    put32(epb + 24, origlen);
    fput(epb, sizeof epb);
    if (pn) fput(pre, pn);
    if (caplen > pn + ncrc) fput(d, caplen - pn - ncrc);
    if (ncrc) fput(b.crc, ncrc);
    static const uint8_t zeros[4] = {};
    if (pad) fput(zeros, pad);
    uint8_t tail[4];
    put32(tail, blen);
    fput(tail, 4);
    if (!s_ramFull) s_blockStart = s_ramN;
}

uint32_t rb_cap_ram_size(void) { return s_ramN; }

size_t rb_cap_ram_read(uint32_t off, uint8_t *buf, size_t n)
{
    if (off >= s_ramN) return 0;
    if (n > s_ramN - off) n = s_ramN - off;
    size_t done = 0;
    while (done < n) {
        uint32_t at = off + (uint32_t)done, o = at % RAM_CHUNK;
        const uint8_t *c = s_ram[at / RAM_CHUNK];
        if (!c) break;
        size_t k = RAM_CHUNK - o < n - done ? RAM_CHUNK - o : n - done;
        memcpy(buf + done, c + o, k);
        done += k;
    }
    return done;
}

void rb_cap_ram_release(void) { ramDrop(true); }

bool rb_cap_ram_delete(void)
{
    if (s_on || !s_ramN) return false;
    ramDrop(false);
    return true;
}

/* The next capture's number: one past the highest on the card, so the files stay in the order they
 * were made. One pass over the folder (trying every name in turn took longer with each file). */
static int nextNum(void)
{
    int most = 0;
    if (DIR *dir = opendir(SD_DIR)) {
        while (dirent *e = readdir(dir)) {
            int n = 0;
            if (sscanf(e->d_name, "cap-%d.pcapng", &n) == 1 && n > most && n < 1000000) most = n;
        }
        closedir(dir);
    }
    return most + 1;
}

static void fileOpen(void)
{
    s_f = nullptr;
    s_fname[0] = 0;
    s_fbytes = 0;
    s_fn = 0;
    s_unsynced = false;
    if (!map_sd_ready()) return;
    if (!s_fbuf && !(s_fbuf = (uint8_t *)heap_caps_malloc(FBUF_N, MALLOC_CAP_SPIRAM))) return;
    char p[48];
    shell_spi_lock();
    mkdir(SD_DIR, 0777);
    snprintf(s_fname, sizeof s_fname, "cap-%04d.pcapng", nextNum());
    snprintf(p, sizeof p, SD_DIR "/%s", s_fname);
    s_f = fopen(p, "w");
    shell_spi_unlock();
    if (!s_f) {
        s_fname[0] = 0;
        return;
    }
    pcapngHeader();
    s_flushMs = millis() - 2000;                 /* on the card, and synced, in the next passes */
    s_syncMs = millis() - SYNC_MS;
}

static void fileClose(void)
{
    if (!s_f) return;
    fflushCard();
    shell_spi_lock();
    fclose(s_f);
    shell_spi_unlock();
    s_f = nullptr;
}

/* --------------------------------------------------------------- summary */
static void macStr(char *o, const uint8_t *m) { sprintf(o, "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]); }

/* A name a Bluetooth packet gives is kept for its sender's other packets (pkt_share.h). */
static void nameNote(const Rec &h, const uint8_t *d)
{
    char nm[33];
    if (s_names && h.r == R_BLE && pkt_ble_name(d, h.len, nm, sizeof nm) && nm[0]) pn_put(s_names, h.mac, nm);
}

static const char *wifiType(uint8_t fc0)
{
    uint8_t type = (fc0 >> 2) & 3, sub = fc0 >> 4;
    if (type == 0) {
        static const char *const m[16] = { "assoc-req", "assoc-resp", "reassoc-req", "reassoc-resp", "probe-req",
                                           "probe-resp", "timing", "mgmt", "beacon", "atim", "disassoc", "auth",
                                           "deauth", "action", "action-noack", "mgmt" };
        return m[sub];
    }
    if (type == 1) return sub == 11 ? "rts" : sub == 12 ? "cts" : sub == 13 ? "ack" : sub == 9 ? "block-ack" : "ctrl";
    if (type == 2) return (sub & 8) ? (sub & 4 ? "qos-null" : "qos-data") : (sub & 4 ? "null" : "data");
    return "ext";
}

static void printPkt(const Rec &h, const uint8_t *d)
{
    char *line = s_line;                           /* LINE_N bytes, taken by rb_cap_tick */
    char a[18], b[18], c[18], ss[70];
    RbCapRow &row = s_rows[s_rowSeq % ROWS_N];
    memset(&row, 0, sizeof row);
    row.r = h.r;
    row.ch = h.ch;
    row.rssi = h.rssi;
    row.len = h.len;
    row.ms = millis();
    if (h.r == R_BLE) {
        /* its address, its name and its bytes, so the phone can read the advert out */
        uint8_t be[6];
        for (int i = 0; i < 6; i++) be[i] = h.mac[5 - i];
        pkt_ble_line(line, LINE_N, h.ch, h.rssi, btle_name(h.evt), be, h.rnd, d, h.len, s_names ? pn_get(s_names, h.mac) : "",
                     row.name, sizeof row.name);
        strlcpy(row.t, btle_name(h.evt), sizeof row.t);
        macStr(a, be);
        strlcpy(row.addr, a, sizeof row.addr);
        s_rowSeq++;
        Serial.println(line);
        return;
    }
    int n = pkt_add(line, LINE_N, 0, "PKT {\"r\":\"%s\",\"ch\":%u,\"rssi\":%d", k_rname[h.r], h.ch, h.rssi);
    if (h.r == R_W2 || h.r == R_W5) {
        if (h.len >= 10) {
            uint8_t fc0 = d[0], type = (fc0 >> 2) & 3, sub = fc0 >> 4;
            n = pkt_add(line, LINE_N, n, ",\"t\":\"%s\"", wifiType(fc0));
            strlcpy(row.t, wifiType(fc0), sizeof row.t);
            macStr(a, d + 4);
            strlcpy(row.addr, a, sizeof row.addr);
            n = pkt_add(line, LINE_N, n, ",\"da\":\"%s\"", a);
            if (h.len >= 16 && !(type == 1 && (sub == 12 || sub == 13))) {
                macStr(b, d + 10);
                n = pkt_add(line, LINE_N, n, ",\"sa\":\"%s\"", b);
                strlcpy(row.addr, b, sizeof row.addr);
            }
            if (h.len >= 22 && type != 1) {
                macStr(c, d + 16);
                n = pkt_add(line, LINE_N, n, ",\"bss\":\"%s\"", c);
            }
            /* the SSID element: beacons and probe responses after 12 fixed bytes, probe requests at once */
            int ie = type == 0 && (sub == 8 || sub == 5) ? 36 : type == 0 && sub == 4 ? 24 : -1;
            if (ie > 0 && ie + 2 <= h.len && d[ie] == 0 && ie + 2 + d[ie + 1] <= h.len && d[ie + 1] <= 32) {
                pkt_json_str(ss, sizeof ss, d + ie + 2, d[ie + 1]);
                n = pkt_add(line, LINE_N, n, ",\"ssid\":\"%s\"", ss);
                strlcpy(row.name, ss, sizeof row.name);
            }
        }
    } else if (h.r == R_ZB) {
        if (h.len >= 3) {
            uint8_t ft = d[0] & 7;
            static const char *const z[8] = { "beacon", "data", "ack", "cmd", "reserved", "multipurpose", "frag", "ext" };
            n = pkt_add(line, LINE_N, n, ",\"t\":\"%s\",\"seq\":%u", z[ft], d[2]);
            strlcpy(row.t, z[ft], sizeof row.t);
            uint8_t dm = (d[1] >> 2) & 3, sm = (d[1] >> 6) & 3;
            bool panComp = d[0] & 0x40;
            int q = 3;
            if (dm) {
                if (q + 2 <= h.len) {
                    n = pkt_add(line, LINE_N, n, ",\"pan\":\"%04X\"", d[q] | (d[q + 1] << 8));
                    snprintf(row.addr, sizeof row.addr, "PAN %04X", d[q] | (d[q + 1] << 8));
                }
                q += 2;
                if (dm == 2 && q + 2 <= h.len) n = pkt_add(line, LINE_N, n, ",\"da\":\"%04X\"", d[q] | (d[q + 1] << 8)), q += 2;
                else if (dm == 3) q += 8;
            }
            if (sm) {
                if (!panComp) q += 2;
                if (sm == 2 && q + 2 <= h.len) n = pkt_add(line, LINE_N, n, ",\"sa\":\"%04X\"", d[q] | (d[q + 1] << 8));
                else if (sm == 3 && q + 8 <= h.len) {
                    char e[24];
                    sprintf(e, "%02X%02X%02X%02X%02X%02X%02X%02X", d[q + 7], d[q + 6], d[q + 5], d[q + 4], d[q + 3], d[q + 2], d[q + 1], d[q]);
                    n = pkt_add(line, LINE_N, n, ",\"sa\":\"%s\"", e);
                }
            }
        }
    }
    pkt_add(line, LINE_N, n, ",\"len\":%u}", h.len);
    s_rowSeq++;
    Serial.println(line);
}

/* ---------------------------------------------------------------- probes */
static ProbeGateSlot *gate(void)
{
    if (!s_pg) s_pg = (ProbeGateSlot *)heap_caps_calloc(PG_SLOTS, sizeof(ProbeGateSlot), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return s_pg;
}

bool rb_probe_recent(const uint8_t sa[6], const uint8_t *ssid, size_t n)
{
    const ProbeGateSlot *t = s_pg;
    return t && pg_state(t, pg_key(sa, ssid, n), millis()) == PG_RECENT;
}

/* What the gate did with the probe requests offered it since the start (`probes`). */
static uint32_t s_pgOffered, s_pgSent, s_pgRepeat, s_pgHeld;

bool rb_probe_offer(const uint8_t sa[6], const uint8_t *ssid, size_t n, int8_t rssi, uint8_t ch)
{
    ProbeGateSlot *t = gate();
    if (!t) return false;
    uint32_t key = pg_key(sa, ssid, n), now = millis();
    s_pgOffered++;
    if (!pg_due(t, key, now, rb_ble_queued())) {
        if (pg_state(t, key, now) == PG_RECENT) s_pgRepeat++;
        else s_pgHeld++;                         /* the link's backlog: the device's next probe takes it */
        return false;
    }
    s_pgSent++;
    char line[160], a[18], ss[70] = "";
    macStr(a, sa);
    if (n) pkt_json_str(ss, sizeof ss, ssid, (int)n);
    snprintf(line, sizeof line, "PROBE {\"mac\":\"%s\",\"rssi\":%d,\"ch\":%u,\"band\":\"%s\"%s%s%s}", a, rssi, ch,
             ch > 14 ? "5g" : "2g", n ? ",\"ssid\":\"" : "", ss, n ? "\"" : "");
    Serial.println(line);
    pg_sent(t, key, now);
    return true;
}

/* ------------------------------------------------------------------ tick */
static void stat(void)
{
    Serial.printf("PKTSTAT {\"on\":%d,\"w2\":%lu,\"w5\":%lu,\"zb\":%lu,\"ble\":%lu,\"shown\":%lu,\"drop\":%lu,"
                  "\"rate\":%u,\"file\":\"%s\",\"fbytes\":%lu,\"ram\":%lu%s%s}\n",
                  s_on, (unsigned long)s_n[R_W2], (unsigned long)s_n[R_W5], (unsigned long)s_n[R_ZB],
                  (unsigned long)s_n[R_BLE], (unsigned long)s_shown, (unsigned long)(s_drop + s_ringDrop),
                  s_rate, s_fname, (unsigned long)s_fbytes, (unsigned long)rb_cap_ram_size(),
                  s_ramFull ? ",\"ramfull\":1" : "", s_on && !s_fname[0] ? ",\"card\":0" : "");
    memcpy(s_last, s_n, sizeof s_last);
    memset(s_n, 0, sizeof s_n);
    s_shown = s_drop = s_ringDrop = 0;
}

uint32_t rb_cap_seq(void) { return s_rowSeq; }

bool rb_cap_row(int i, RbCapRow *o)
{
    if (!s_rows || i < 0 || i >= ROWS_N || (uint32_t)i >= s_rowSeq) return false;
    *o = s_rows[(s_rowSeq - 1 - i) % ROWS_N];
    return true;
}

void rb_cap_counts(uint32_t tot[4], uint32_t last[4])
{
    memcpy(tot, s_tot, sizeof s_tot);
    memcpy(last, s_last, sizeof s_last);
}

const char *rb_cap_file(void) { return s_fname; }

void rb_cap_tick(void)
{
    if (!s_on) return;
    /* the packet being handled and the CAPTURE screen's rows: PSRAM, once (about 5 KB
     * that sat in internal RAM, which Bluetooth and Wi-Fi need); only this loop touches
     * them. With no memory the packets wait in the ring, which drops when full. */
    static uint8_t *d;
    if (!d) {
        d = (uint8_t *)heap_caps_malloc(PKT_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!d) d = (uint8_t *)heap_caps_malloc(PKT_MAX, MALLOC_CAP_8BIT);
    }
    if (!s_rows) {
        s_rows = (RbCapRow *)heap_caps_calloc(ROWS_N, sizeof(RbCapRow), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_rows) s_rows = (RbCapRow *)heap_caps_calloc(ROWS_N, sizeof(RbCapRow), MALLOC_CAP_8BIT);
    }
    if (!s_line) {
        s_line = (char *)heap_caps_malloc(LINE_N, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_line) s_line = (char *)heap_caps_malloc(LINE_N, MALLOC_CAP_8BIT);
    }
    if (!d || !s_rows || !s_line) return;
    if (!s_names) s_names = (pkt_name_t *)heap_caps_calloc(PN_N, sizeof(pkt_name_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint32_t now = millis();
    Rec h;
    for (int budget = 64; budget > 0 && ringGet(h, d); budget--) {
        s_n[h.r]++;
        s_tot[h.r]++;
        pcapngPacket(h, d);
        nameNote(h, d);
        if (now - s_secStart >= 1000) s_secStart = now, ps_second(&s_share, s_rate);
        /* a probe request the phone's Probes page has not had goes past the budget (probe_gate.h) */
        const uint8_t *ss = nullptr;
        size_t sn = 0;
        bool probe = (h.r == R_W2 || h.r == R_W5) && pg_probe_ssid(d, h.len, &ss, &sn);
        /* FOXHUNTER's probe hunt hears its network's here while the capture has Wi-Fi (the C5 sends no
         * PROBE packets then, the OUI SPY's sniffer queues none): held 2 s a device by fox_probe.cpp */
        if (probe) fox_probe_heard(d + 10, ss, sn, h.rssi, h.ch, false);
        ProbeGateSlot *pg = probe ? gate() : nullptr;
        uint32_t pk = pg ? pg_key(d + 10, ss, sn) : 0;
        if (pg && pg_due(pg, pk, now, rb_ble_queued())) {
            s_shown++;
            printPkt(h, d);
            pg_sent(pg, pk, now);
        } else if (ps_take(&s_share, h.r, now - s_secStart)) {
            s_shown++;
            printPkt(h, d);
            if (pg) pg_sent(pg, pk, now);
        } else {
            s_drop++;
        }
    }
    if (s_f && (s_fn > FBUF_N / 2 || now - s_flushMs > 1000)) {
        s_flushMs = now;
        fflushCard();
    } else if (s_f && s_unsynced && now - s_syncMs >= SYNC_MS) {   /* (a pass of its own) */
        s_syncMs = now;
        fsyncCard();
    }
    if (now - s_statMs >= 1000) {
        s_statMs = now;
        stat();
    }
}

void rb_cap_set(bool on)
{
    if (on == s_on) return;
    cfgLoad();
    if (on) {
        if (!s_ring && !(s_ring = (uint8_t *)heap_caps_malloc(RING_N, MALLOC_CAP_SPIRAM))) {
            Serial.println("ERR cap: no memory");
            return;
        }
        s_head = s_tail = 0;
        memset(s_n, 0, sizeof s_n);
        memset(s_tot, 0, sizeof s_tot);
        memset(s_last, 0, sizeof s_last);
        s_shown = s_drop = s_ringDrop = 0;
        s_rowSeq = 0;
        memset(&s_share, 0, sizeof s_share);     /* the first second's lines go to whatever comes */
        s_secStart = millis() - 1000;
        ramDrop(false);                          /* the last capture's copy goes: this one takes what it needs */
        fileOpen();
        if (!s_f) pcapngHeader();                /* no card: the header goes to memory only */
        s_on = true;
    } else {
        s_on = false;
        fileClose();
        stat();
        memset(s_last, 0, sizeof s_last);
    }
}

/* The Recon's C5 scanner's part in `probes` (c5_coscan.cpp); absent on the OUI SPY. */
void coscan_probe_note(char *o, size_t n) __attribute__((weak));

bool rb_cap_console(const String &verb, const String &rest)
{
    if (verb == "probes") {                        /* the probe gate since the start: what was offered, and what went */
        char c5[64] = "";
        if (coscan_probe_note) coscan_probe_note(c5, sizeof c5);
        Serial.printf("OK probes offered %lu sent %lu repeat %lu held %lu%s\n", (unsigned long)s_pgOffered,
                      (unsigned long)s_pgSent, (unsigned long)s_pgRepeat, (unsigned long)s_pgHeld, c5);
        return true;
    }
    if (verb != "cap") return false;
    String a = rest, b;
    int sp = rest.indexOf(' ');
    if (sp > 0) a = rest.substring(0, sp), b = rest.substring(sp + 1);
    a.trim();
    b.trim();
    if (a == "on" || a == "off") {
        rb_cap_set(a == "on");
        Serial.printf("OK cap %s%s%s\n", s_on ? "on" : "off", s_on && s_fname[0] ? " file " : "", s_on ? s_fname : "");
    } else if (a == "rate") {
        int r = b.toInt();
        if (r < 1 || r > 200) { Serial.println("ERR usage: cap rate 1-200"); return true; }
        s_rate = (uint16_t)r;
        Serial.printf("OK cap rate %u\n", s_rate);
    } else if (a == "radio") {                     /* cap radio w2|w5|zb|ble 0|1 */
        int sp2 = b.indexOf(' ');
        String r = sp2 > 0 ? b.substring(0, sp2) : b, v = sp2 > 0 ? b.substring(sp2 + 1) : "";
        int bit = r == "w2" ? 1 : r == "w5" ? 2 : r == "zb" ? 4 : r == "ble" ? 8 : 0;
        if (!bit || !v.length()) { Serial.println("ERR usage: cap radio w2|w5|zb|ble 0|1"); return true; }
        RbCapCfg c = rb_cap_cfg();
        c.radios = v.toInt() ? c.radios | bit : c.radios & ~bit;
        rb_cap_set_cfg(c);
        cfgPrint();
    } else if (a == "ch") {                        /* cap ch hop | 1-13 (2.4 GHz lock) */
        RbCapCfg c = rb_cap_cfg();
        int n = b == "hop" ? 0 : b.toInt();
        if (b != "hop" && (n < 1 || n > 13)) { Serial.println("ERR usage: cap ch hop|1-13"); return true; }
        c.lock = (uint8_t)n;
        rb_cap_set_cfg(c);
        cfgPrint();
    } else if (a == "ft") {                        /* cap ft m|mc|md|d|mcd (management, control, data) */
        uint8_t f = 0;
        for (char ch : b) f |= ch == 'm' ? LINK_FT_MGMT : ch == 'c' ? LINK_FT_CTRL : ch == 'd' ? LINK_FT_DATA : 0;
        if (!f) { Serial.println("ERR usage: cap ft m|c|d (any of them)"); return true; }
        RbCapCfg c = rb_cap_cfg();
        c.ft = f;
        rb_cap_set_cfg(c);
        cfgPrint();
    } else if (a == "dwell") {                     /* cap dwell 50-1000 (ms a Wi-Fi channel) */
        RbCapCfg c = rb_cap_cfg();
        c.dwell = (uint16_t)b.toInt();
        rb_cap_set_cfg(c);
        cfgPrint();
    } else if (a == "cfg") {
        cfgPrint();
    } else if (a == "" || a == "status") {
        Serial.printf("OK cap %s rate %u file %s bytes %lu\n", s_on ? "on" : "off", s_rate, s_fname[0] ? s_fname : "-",
                      (unsigned long)s_fbytes);
    } else {
        Serial.println("ERR usage: cap on|off|status|rate <1-200>|radio <r> 0|1|ch hop|1-13|ft mcd|dwell <ms>|cfg");
    }
    return true;
}
