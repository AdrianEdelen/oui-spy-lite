/*
 * btle_ll.h - a Bluetooth advertising packet as a capture file keeps it: link type 256
 * (LINKTYPE_BLUETOOTH_LE_LL_WITH_PHDR), the packet as it was on the air behind a 10-byte header
 * that says how strong it was heard. The all-radio capture (recon_shell rb_capture.cpp) writes
 * its whole record with it, BLE SNIFF (blue_modes raw/blesniff.cpp) its packets' checksum.
 *
 * A scan hands over a report, not the packet: the kind, the address, the data and the signal.
 * The rest is put back here:
 *   - the access address, the same for every advertising packet;
 *   - the packet's header: its kind, whether its address is a random one, its length;
 *   - its checksum, which follows from the bytes before it (the radio reports only packets whose
 *     own was right). It used to be left at zero, and Wireshark marked every Bluetooth packet as
 *     a bad one.
 * What a report does not say: the channel (written as the first advertising one, 37), the header's
 * channel selection bit (written 0), and whom a directed advert is for: such a packet is written
 * cut short after its sender, its whole length beside it.
 *
 * Plain C with no Arduino, for the host tests (test/host/btle_ll_test.cpp).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define BTLE_LINKTYPE   256
#define BTLE_ACCESS     0x8E89BED6u      /* every advertising packet's access address */
#define BTLE_PHDR       10               /* the header before the packet */
#define BTLE_PRE        22               /* ... with the access address, the packet's header and the sender */
#define BTLE_CRC_START  0xAAAAAAu        /* advertising channels: 0x555555, its bits turned round */
/* the header's flags: dewhitened, signal valid, reference access address valid, CRC checked and valid */
#define BTLE_FLAGS      0x0C13u

/* CRC-24 (x^24 + x^10 + x^9 + x^6 + x^4 + x^3 + x + 1) over the packet's header and payload, bit
 * by bit as sent, from BTLE_CRC_START; its low byte goes out first. */
static inline uint32_t btle_crc24(uint32_t crc, const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        uint8_t b = p[i];
        for (int k = 0; k < 8; k++, b >>= 1) {
            uint32_t bit = (crc ^ b) & 1u;
            crc >>= 1;
            if (bit) crc = (crc | 0x800000u) ^ 0x5A6000u;
        }
    }
    return crc;
}

static inline void btle_crc_put(uint8_t o[3], uint32_t crc)
{
    o[0] = (uint8_t)crc;
    o[1] = (uint8_t)(crc >> 8);
    o[2] = (uint8_t)(crc >> 16);
}

/* The packet's kind on the air, from a report's: 0 ADV_IND, 1 ADV_DIRECT_IND, 2 ADV_SCAN_IND,
 * 3 ADV_NONCONN_IND, 4 SCAN_RSP. */
static inline uint8_t btle_kind(uint8_t evt)
{
    static const uint8_t k[5] = { 0, 1, 6, 2, 4 };
    return evt < 5 ? k[evt] : 0;
}

/* What the capture's PKT lines and the Recon's screen call it. */
#define BTLE_EVT_DIRECT   1
#define BTLE_EVT_SCAN_RSP 4
static inline const char *btle_name(uint8_t evt) { return evt == BTLE_EVT_SCAN_RSP ? "scan-rsp" : "adv"; }

/* A record's bytes around the data: [pre], then the data, then [crc] (ncrc bytes of it). [cap]
 * bytes in all, of [orig] the packet has. */
typedef struct {
    uint8_t pre[BTLE_PRE];
    uint8_t crc[3];
    uint8_t ncrc;
    uint16_t cap, orig;
} btle_rec_t;

/* [addr] least significant byte first, as it goes out and as a report has it; [len] 249 at most. */
static inline void btle_rec(btle_rec_t *o, const uint8_t addr[6], bool rnd, uint8_t evt, int8_t rssi, const uint8_t *d,
                            uint8_t len)
{
    const bool direct = evt == BTLE_EVT_DIRECT;
    uint8_t *p = o->pre;
    memset(o, 0, sizeof *o);
    p[0] = 0;                                  /* 2402 MHz: advertising channel 37 */
    p[1] = (uint8_t)rssi;
    for (int i = 0; i < 4; i++) p[4 + i] = p[BTLE_PHDR + i] = (uint8_t)(BTLE_ACCESS >> (8 * i));
    p[8] = (uint8_t)BTLE_FLAGS;
    p[9] = (uint8_t)(BTLE_FLAGS >> 8);
    uint8_t *h = p + BTLE_PHDR + 4;
    if (direct) len = 0;                       /* it carries no data: its sender and whom it is for */
    h[0] = (uint8_t)(btle_kind(evt) | (rnd ? 0x40 : 0));
    h[1] = (uint8_t)(6 + (direct ? 6 : len));
    memcpy(h + 2, addr, 6);
    o->cap = (uint16_t)(BTLE_PRE + len);
    o->orig = (uint16_t)(BTLE_PRE + (direct ? 6 : len) + 3);
    if (direct) return;                        /* whom it is for is not known, so neither is the checksum */
    uint32_t crc = btle_crc24(BTLE_CRC_START, h, 8);
    if (len) crc = btle_crc24(crc, d, len);
    btle_crc_put(o->crc, crc);
    o->ncrc = 3;
    o->cap = (uint16_t)(o->cap + 3);
}
