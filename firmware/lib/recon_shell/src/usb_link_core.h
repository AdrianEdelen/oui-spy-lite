/* usb_link_core.h - a mesh detect on a Recon's USB-C (the Recon's display as USB host): the node's mesh
 * frames to the Recon, as if the Recon had heard them. Header-only, C and C++, nothing beyond the C library
 * and link_proto.h's framing (the C5 link's: A5 5A | type | a | b | len | payload | crc16), so the host
 * tests run it as both boards do.
 *
 * Both ends:
 *   - The Recon (usb_host_link.cpp, `usblink on`) is the USB host; the node's console is its CDC port, the
 *     same one the desktop apps read. The Recon writes UL_ASK_LINE on it every UL_ASK_MS.
 *   - The node (md_bridge.cpp), asked, sends on its USB alone (never Bluetooth) a HELLO every UL_HELLO_MS
 *     and every new mesh frame it takes or sends (mesh.h meshSetFrameTap: sealed as on the air, a copy or
 *     its own frame back never, TALK's voice never) as a FRAME. Its console lines go on as they always do,
 *     between the packets: the CRC keeps text from ever reading as a packet.
 *   - The node stops when no ask came for UL_NODE_HOLD_MS or its USB host goes: a desktop app on that
 *     port then gets lines alone.
 *   - The Recon puts each FRAME into its own mesh's receive queue (mesh.h meshInjectUsbFrame): opened with
 *     the fleet key, deduplicated against what its own radio heard, shown on its screens and sent on to its
 *     phone as any frame is, never relayed (the node next to it carries it on the air).
 *
 * Packets (node -> Recon):
 *   UL_T_FRAME  a = signal (int8, dBm; 0 = sent by the node itself), b = channel, payload = the frame
 *   UL_T_HELLO  a = UL_VERSION, b = 0, payload = node id (3), frames sent (u32 LE), kind (text, no NUL)
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "link_proto.h"

#define UL_VERSION       1u
#define UL_T_FRAME       0x40u
#define UL_T_HELLO       0x41u
#define UL_ASK_LINE      "usblink recon"
#define UL_ASK_MS        3000u     /* the Recon asks this often */
#define UL_HELLO_MS      1000u     /* the node says it is there this often while asked */
#define UL_LOST_MS       4000u     /* no HELLO this long: the Recon takes the node as gone */
#define UL_NODE_HOLD_MS  10000u    /* no ask this long: the node stops sending packets */
#define UL_KIND_MAX      16

/* ------------------------------------------------------------------ packets */
/* A FRAME packet into out (LINK_PKT_MAX bytes): its size, 0 when the frame does not fit one. */
static inline int ul_frame(uint8_t *out, const uint8_t *frame, int len, int8_t rssi, uint8_t ch)
{
    if (!out || !frame || len < 1 || len > LINK_PAYLOAD_MAX) return 0;
    return link_packet(out, UL_T_FRAME, (uint8_t)rssi, ch, frame, len);
}

/* A HELLO packet into out (LINK_PKT_MAX bytes): its size. */
static inline int ul_hello(uint8_t *out, const uint8_t id[3], uint32_t frames, const char *kind)
{
    uint8_t p[3 + 4 + UL_KIND_MAX];
    memcpy(p, id, 3);
    p[3] = (uint8_t)frames;
    p[4] = (uint8_t)(frames >> 8);
    p[5] = (uint8_t)(frames >> 16);
    p[6] = (uint8_t)(frames >> 24);
    size_t k = kind ? strlen(kind) : 0;
    if (k > UL_KIND_MAX) k = UL_KIND_MAX;
    if (k) memcpy(p + 7, kind, k);
    return link_packet(out, UL_T_HELLO, UL_VERSION, 0, p, (int)(7 + k));
}

/* ------------------------------------------------------------------ the Recon's reader */
typedef struct {
    void (*frame)(void *ctx, const uint8_t *frame, int len, int8_t rssi, uint8_t ch);
    void (*hello)(void *ctx, const uint8_t id[3], uint32_t frames, const char *kind);
    void *ctx;
} ul_sink_t;

typedef struct {
    link_parser_t p;
    const ul_sink_t *sink;
    uint32_t frames, hellos, other;   /* packets: frames, hellos, any other kind (ignored) */
} ul_rx_t;

static inline void ul__packet(void *ctx, uint8_t type, uint8_t a, uint8_t b, const uint8_t *pl, int len)
{
    ul_rx_t *r = (ul_rx_t *)ctx;
    if (type == UL_T_FRAME && len >= 1) {
        r->frames++;
        if (r->sink && r->sink->frame) r->sink->frame(r->sink->ctx, pl, len, (int8_t)a, b);
    } else if (type == UL_T_HELLO && len >= 7) {
        r->hellos++;
        char kind[UL_KIND_MAX + 1];
        int k = len - 7 > UL_KIND_MAX ? UL_KIND_MAX : len - 7;
        int w = 0;
        for (int i = 0; i < k; i++)
            if (pl[7 + i] >= 0x20 && pl[7 + i] < 0x7f) kind[w++] = (char)pl[7 + i];
        kind[w] = 0;
        uint32_t frames = (uint32_t)pl[3] | ((uint32_t)pl[4] << 8) | ((uint32_t)pl[5] << 16) | ((uint32_t)pl[6] << 24);
        if (r->sink && r->sink->hello) r->sink->hello(r->sink->ctx, pl, frames, kind);
    } else {
        r->other++;
    }
}

static inline void ul_rx_init(ul_rx_t *r, const ul_sink_t *sink)
{
    memset(r, 0, sizeof *r);
    link_parser_init(&r->p);
    r->sink = sink;
}

/* Bytes from the node's port, any split, console text between the packets. */
static inline void ul_rx_feed(ul_rx_t *r, const uint8_t *data, int n) { link_parser_feed(&r->p, data, n, ul__packet, r); }

/* ------------------------------------------------------------------ the Recon's view of the node */
typedef struct {
    bool linked;          /* a HELLO within UL_LOST_MS */
    bool asked;           /* an ask ever sent */
    uint32_t helloAt, askAt;
    uint32_t links, losses;
} ul_peer_t;

/* Every pass: true when the ask line is to be written now; the link's state follows its HELLOs. */
static inline bool ul_peer_tick(ul_peer_t *p, uint32_t now)
{
    if (p->linked && now - p->helloAt > UL_LOST_MS) {
        p->linked = false;
        p->losses++;
    }
    if (!p->asked || now - p->askAt >= UL_ASK_MS) {
        p->asked = true;
        p->askAt = now;
        return true;
    }
    return false;
}

static inline void ul_peer_hello(ul_peer_t *p, uint32_t now)
{
    if (!p->linked) p->links++;
    p->linked = true;
    p->helloAt = now;
}

/* ------------------------------------------------------------------ the node's side */
typedef struct {
    bool on;              /* sending packets */
    bool helloNow;        /* just asked after a pause: a HELLO at once */
    uint32_t askAt, helloAt;
    uint32_t frames, dropped, asks;
} ul_node_t;

/* An ask came (the console line UL_ASK_LINE). */
static inline void ul_node_ask(ul_node_t *n, uint32_t now)
{
    if (!n->on) n->helloNow = true;
    n->on = true;
    n->askAt = now;
    n->asks++;
}

/* Every pass, usbHost: a USB host is on the node's port. True when a HELLO is due now. */
static inline bool ul_node_tick(ul_node_t *n, bool usbHost, uint32_t now)
{
    if (n->on && (!usbHost || now - n->askAt > UL_NODE_HOLD_MS)) n->on = false;
    if (!n->on || (!n->helloNow && now - n->helloAt < UL_HELLO_MS)) return false;
    n->helloNow = false;
    n->helloAt = now;
    return true;
}
