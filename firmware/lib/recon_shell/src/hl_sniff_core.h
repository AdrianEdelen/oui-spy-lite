#pragma once
/*
 * hl_sniff_core.h - the rules of hl_sniff.cpp, the OUI SPY board's own 2.4 GHz sniffing: the
 * channels its hop follows, and FOXHUNTER on Wi-Fi. Pure C++ with no Arduino:
 * test/host/hl_sniff_core_test.cpp builds it on the host.
 *
 * FOXHUNTER on Wi-Fi. On the Recon the C5 listens for a Wi-Fi target (fox_hunt.cpp,
 * fox_hunt_c5_frame); the OUI SPY has no C5, so its S3 listens itself, 2.4 GHz only:
 *  - a frame is the target's when its address 2, who sent it, is the target: any management or
 *    data frame (a probe request, a beacon, a station's data and null frames); never a control
 *    frame (an ACK or a CTS names no sender), as the C5's frames are matched;
 *  - not heard yet, or lost (nothing on its channel for HS_FOX_LOST_MS), it is looked for on every
 *    channel, 1-13, the hop's dwell on each;
 *  - heard, it is listened for on its channel alone:
 *    - an access point's beacon or probe response names its channel (the DS Parameter Set), taken
 *      at once: a strong one is heard a channel or two away too;
 *    - any other frame (a phone's probe requests, a station's data) gives only the channel the radio
 *      was on, and a strong one is heard on the neighbours too, so the look goes on for
 *      HS_FOX_SETTLE_MS after the first and takes the channel it was loudest on;
 *  - on its channel, only frames heard there are the hunt's signal: one heard while the mesh
 *    visits its own channel (rb_mesh.cpp's radio share) is a neighbour's echo, weaker, and would
 *    make the signal jump;
 *  - a target the board's BLE scan hears (Foxhunter tracks it, and Wi-Fi has not heard it) is a
 *    Bluetooth device: the hunt stops listening on Wi-Fi for it until the target changes, so the
 *    radio is the BLE scan's and the phone's. (The Recon's C5 stands aside while the BLE scan
 *    hears it and looks again when it does not: the C5's radio is its own.)
 *
 * A probe hunt (fox_probe.h: the device that asks for one network, by the name it asks for,
 * whatever address it uses) has the same channel, its requests for the name as the frames, whoever
 * sent them (hl_sniff.cpp matches them). They name no channel of their own (a request's DS element
 * says where it was sent, not where anything lives), so the look always takes the loudest. Two
 * rules are its own, set when the hunt starts (hs_fox_reset, HS_HUNT_PROBE):
 *  - nothing on its channel for HS_FOX_PROBE_LOST_MS, not HS_FOX_LOST_MS, starts a look again: a
 *    phone asks when it scans, seconds or tens of seconds apart, where an access point sends ten
 *    frames a second;
 *  - it is Wi-Fi's from the start: probe requests are Wi-Fi frames, so it is never left to the BLE
 *    scan, even when Foxhunter tracks it before this radio has heard it (a capture's frames).
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define HS_CH_MAX        13u                 /* channels 1-13; a plan's bit 0 is channel 1 */
#define HS_ALL           0x1FFFu             /* every one */
#define HS_FOX_LOST_MS   20000u              /* a MAC target: nothing on its channel this long, looked for again */
#define HS_FOX_PROBE_LOST_MS 60000u          /* a probe hunt's (fox_probe_core.h FP_LOCK_MS, the Recon's C5's) */
#define HS_FOX_SETTLE_MS 3500u               /* a whole sweep from the first frame: 13 channels at 200 ms, the mesh's visits */

/* ------------------------------------------------------------------------ the hop */
/* The channel after [cur] in [plan] (0 starts at channel 1), round from 13 to 1; [cur] itself
 * when it is the plan's only one, or the plan has none. */
static inline uint8_t hs_next_ch(uint16_t plan, uint8_t cur)
{
    for (unsigned i = 1; i <= HS_CH_MAX; i++) {
        uint8_t c = (uint8_t)((cur + i - 1) % HS_CH_MAX + 1);
        if (plan & (1u << (c - 1))) return c;
    }
    return cur;
}

/* The channels the hop follows; the first of these that asks keeps the radio:
 *  - a capture taking Wi-Fi ([cap]) locked on a channel ([capLock], 1-13, 0 none), then the PCAP
 *    mode's lock ([pcapLock]);
 *  - FOXHUNTER's target on its channel ([fox]: hs_fox_plan, 0 while the hunt does not listen),
 *    over the wardriver's hop; not while a capture takes Wi-Fi: the capture's frames are the
 *    hunt's then, as on the Recon, where the C5 captures for it;
 *  - else every channel the wardriver hops ([wd]), the PCAP mode's ([pcap]) and, while FOXHUNTER
 *    looks for its target, all of them; all of them when nothing asks for any. */
static inline uint16_t hs_plan(bool cap, uint8_t capLock, uint8_t pcapLock, uint16_t wd, uint16_t pcap, uint16_t fox)
{
    if (cap && capLock >= 1 && capLock <= HS_CH_MAX) return (uint16_t)(1u << (capLock - 1));
    if (pcapLock >= 1 && pcapLock <= HS_CH_MAX) return (uint16_t)(1u << (pcapLock - 1));
    uint16_t p = (uint16_t)((wd | pcap) & HS_ALL);
    fox &= HS_ALL;
    if (!cap && fox) {
        if (!(fox & (fox - 1))) return fox;  /* its channel */
        p |= fox;
    }
    return p ? p : (uint16_t)HS_ALL;
}

/* ------------------------------------------------------------- FOXHUNTER's frames */
/* True when the 802.11 frame [f] ([len] bytes, no FCS) was sent by [mac]: its address 2, in any
 * management or data frame. Never a control frame, nor an extension frame (another layout). */
static inline bool hs_fox_from(const uint8_t *f, size_t len, const uint8_t mac[6])
{
    if (!f || !mac || len < 16) return false;
    unsigned type = (f[0] >> 2) & 3u;
    if (type == 1 || type == 3) return false;
    return !memcmp(f + 10, mac, 6);
}

/* The channel an access point names in its beacon or probe response (the DS Parameter Set
 * element, after the 24-byte header and 12 fixed bytes): 1-13. 0 for any other frame, none named,
 * a channel past 13, or the elements cut short before it. */
static inline uint8_t hs_ds_channel(const uint8_t *f, size_t len)
{
    if (!f || len < 36 || (f[0] & 0x0C) != 0) return 0;          /* management only */
    unsigned sub = f[0] >> 4;
    if (sub != 8 && sub != 5) return 0;                          /* beacon, probe response */
    for (size_t o = 36; o + 2 <= len;) {
        uint8_t id = f[o], n = f[o + 1];
        if (o + 2 + n > len) return 0;
        if (id == 3) return n == 1 && f[o + 2] >= 1 && f[o + 2] <= HS_CH_MAX ? f[o + 2] : 0;
        o += 2 + (size_t)n;
    }
    return 0;
}

/* "AA:BB:CC:DD:EE:FF" (either case; fox_target gives it so) as 6 bytes. False for anything else,
 * "" among them, and nothing read past its end. */
static inline bool hs_parse_mac(const char *s, uint8_t out[6])
{
    if (!s) return false;
    uint8_t m[6];
    for (int i = 0; i < 6; i++) {
        unsigned v = 0;
        for (int k = 0; k < 2; k++) {
            char c = s[i * 3 + k];
            unsigned d = c >= '0' && c <= '9' ? (unsigned)(c - '0')
                       : c >= 'a' && c <= 'f' ? (unsigned)(c - 'a' + 10)
                       : c >= 'A' && c <= 'F' ? (unsigned)(c - 'A' + 10) : 16u;
            if (d > 15) return false;
            v = v << 4 | d;
        }
        if (s[i * 3 + 2] != (i < 5 ? ':' : '\0')) return false;
        m[i] = (uint8_t)v;
    }
    memcpy(out, m, 6);
    return true;
}

/* ------------------------------------------------------------- FOXHUNTER's channel */
enum { HS_FOX_ANY = 0, HS_FOX_WIFI = 1, HS_FOX_BLE = 2 };    /* what this hunt's target was heard on */
enum { HS_HUNT_MAC = 0, HS_HUNT_PROBE = 1 };                /* what is hunted: a MAC's frames, a network's probe requests */

typedef struct {
    uint8_t kind;                  /* HS_FOX_* */
    uint8_t ch;                    /* its channel, listened on alone; 0 looked for on every channel */
    uint32_t heard;                /* when its last frame counted, 0 never */
    uint32_t first;                /* looking: when it was first heard in this look, 0 not yet */
    uint8_t best;                  /* ... the channel it was loudest on since */
    int8_t bestRssi;
    uint32_t lostMs;               /* nothing on its channel this long: looked for again (by the hunt, hs_fox_reset;
                                    * 0, a state never reset: a MAC target's) */
} hs_fox_t;

static inline uint32_t hs_stamp(uint32_t now) { return now ? now : 1; }   /* 0 means never */

/* A new hunt ([hunt] HS_HUNT_*): its target not heard on anything yet, looked for on every channel,
 * and lost after its kind's time with nothing on its channel. A probe hunt is Wi-Fi's from the start. */
static inline void hs_fox_reset(hs_fox_t *h, int hunt = HS_HUNT_MAC)
{
    memset(h, 0, sizeof *h);
    h->lostMs = hunt == HS_HUNT_PROBE ? HS_FOX_PROBE_LOST_MS : HS_FOX_LOST_MS;
    if (hunt == HS_HUNT_PROBE) h->kind = HS_FOX_WIFI;
}

/* A frame of the target ([rx] the channel the radio was on, [ds] the channel the frame names,
 * hs_ds_channel, 0 none): true when it is the hunt's signal (fox_feed, the fox track). */
static inline bool hs_fox_frame(hs_fox_t *h, uint8_t rx, uint8_t ds, int8_t rssi, uint32_t now)
{
    h->kind = HS_FOX_WIFI;
    if (h->ch) {
        if (ds && ds != h->ch) {                 /* an access point named another channel: it moved, heard next door */
            h->ch = ds;
            h->heard = hs_stamp(now);
            return true;
        }
        if (rx != h->ch) return false;           /* heard off its channel (the mesh's visit): an echo */
        h->heard = hs_stamp(now);
        return true;
    }
    h->heard = hs_stamp(now);
    if (ds) {                                    /* an access point names its channel: taken at once */
        h->ch = ds;
        h->first = 0;
        return true;
    }
    if (rx >= 1 && rx <= HS_CH_MAX && (!h->first || rssi > h->bestRssi)) {
        h->best = rx;
        h->bestRssi = rssi;
        if (!h->first) h->first = hs_stamp(now);
    }
    return true;
}

/* Every pass: a look takes the channel it was loudest on HS_FOX_SETTLE_MS after the first frame;
 * on its channel, nothing for the hunt's lost time (HS_FOX_LOST_MS, a probe hunt's
 * HS_FOX_PROBE_LOST_MS) starts a look again. */
static inline void hs_fox_tick(hs_fox_t *h, uint32_t now)
{
    if (!h->ch) {
        if (h->first && now - h->first >= HS_FOX_SETTLE_MS) {
            h->ch = h->best;
            h->first = 0;
        }
    } else if (now - h->heard >= (h->lostMs ? h->lostMs : HS_FOX_LOST_MS)) {
        h->ch = 0;
        h->first = 0;
    }
}

/* The hunt's channels: its own, or all of them while it is looked for. */
static inline uint16_t hs_fox_plan(const hs_fox_t *h)
{
    return h->ch >= 1 && h->ch <= HS_CH_MAX ? (uint16_t)(1u << (h->ch - 1)) : (uint16_t)HS_ALL;
}

/* Whether the hunt listens on Wi-Fi, [tracking] that Foxhunter heard its target in the last 5 s
 * (fox_tracking: its BLE scan, or this radio). Heard on Wi-Fi this hunt: yes, on its channel or
 * looking again. Heard while Wi-Fi never did: the BLE scan's, a Bluetooth device, so no, for the
 * rest of the hunt. Neither yet: yes, looking. A probe hunt: always yes (Wi-Fi's from the start). */
static inline bool hs_fox_listens(hs_fox_t *h, bool tracking)
{
    if (h->kind == HS_FOX_ANY && tracking) h->kind = HS_FOX_BLE;
    return h->kind != HS_FOX_BLE;
}
