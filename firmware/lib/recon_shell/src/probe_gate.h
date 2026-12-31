#pragma once
/*
 * probe_gate.h - which Wi-Fi probe requests go to the phone at once, for its PCAP > Probes page.
 *
 * A device's first ask for a network goes straight away; the same ask goes again once a minute
 * while the device keeps asking. A pair is the address and the network asked for (none for a
 * wildcard probe), so a device asking for five networks has all five on the phone at once.
 * Without the gate a probe request was only one of a busy second's packets: the capture's line
 * budget (`cap rate`) let a sample through, and the Recon's C5 survey named a device once a
 * minute with the first network it heard it ask for.
 *
 * Never at the cost of the link: a first ask goes while less than PG_NEW_QUEUED bytes wait for
 * the phone, a repeat only while less than PG_AGAIN_QUEUED wait, so the live lines (detections,
 * the feed) never queue behind probes. One refused is not marked: the device's next probe (they
 * come in bursts, on every channel) carries it.
 *
 * The pairs sent: PG_SETS sets of PG_WAYS, a pair's set by its hash; a new pair takes an empty
 * way, else the one sent longest ago (past the minute it costs nothing). Only more than PG_WAYS
 * pairs of one set asking within the same minute send a pair again early: a line more, nothing
 * lost. Pure C++ with no Arduino: test/host/probe_gate_test.cpp builds it on the host.
 *
 * Where they come from: the OUI SPY's own radio (hl_sniff.cpp), a capture's frames
 * (rb_capture.cpp) and, on the Recon, its C5 scanner (sky-spy-c5), which sends every probe
 * request it hears as a PROBE packet over the link (link_proto.h) whatever its role, or, an
 * older scanner image, its survey's DEV lines (c5_coscan.cpp). The end of this file is the
 * C5's side: its hold on a burst's repeats (ph_*) and the packet (pr_*).
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "link_proto.h"

#define PG_SETS         1024u
#define PG_WAYS         8u
#define PG_SLOTS        (PG_SETS * PG_WAYS)   /* pairs remembered: 64 KB */
#define PG_AGAIN_MS     60000u                /* the same pair again after this */
#define PG_NEW_QUEUED   (8u * 1024)           /* bytes waiting for the phone: a first ask still goes */
#define PG_AGAIN_QUEUED (2u * 1024)           /* ... a repeat only under this */

struct ProbeGateSlot {
    uint32_t key;
    uint32_t ms;                       /* when it last went; 0: empty */
};

/* FNV-1a over the address and the network name; never 0. */
static inline uint32_t pg_key(const uint8_t sa[6], const uint8_t *ssid, size_t n)
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < 6; i++) h = (h ^ sa[i]) * 16777619u;
    h = (h ^ 0x100u) * 16777619u;      /* between the two: no name ever hashes like an address */
    for (size_t i = 0; i < n; i++) h = (h ^ ssid[i]) * 16777619u;
    return h ? h : 1;
}

static inline const ProbeGateSlot *pg_find(const ProbeGateSlot *t, uint32_t key)
{
    const ProbeGateSlot *set = t + (key & (PG_SETS - 1)) * PG_WAYS;
    for (unsigned i = 0; i < PG_WAYS; i++)
        if (set[i].ms && set[i].key == key) return &set[i];
    return nullptr;
}

enum { PG_RECENT = 0, PG_NEW = 1, PG_AGAIN = 2 };

/* The pair now: PG_NEW (never sent, or its way went to another pair since), PG_AGAIN (sent
 * PG_AGAIN_MS ago or more), PG_RECENT (sent within the minute). */
static inline int pg_state(const ProbeGateSlot *t, uint32_t key, uint32_t now)
{
    const ProbeGateSlot *s = pg_find(t, key);
    if (!s) return PG_NEW;
    return now - s->ms >= PG_AGAIN_MS ? PG_AGAIN : PG_RECENT;
}

/* Whether it goes now, [queued] bytes waiting for the phone. */
static inline bool pg_due(const ProbeGateSlot *t, uint32_t key, uint32_t now, size_t queued)
{
    switch (pg_state(t, key, now)) {
    case PG_NEW: return queued < PG_NEW_QUEUED;
    case PG_AGAIN: return queued < PG_AGAIN_QUEUED;
    default: return false;
    }
}

/* It went: as its own line, or as one of the capture's budget. Its own way, else an empty one,
 * else the one sent longest ago. */
static inline void pg_sent(ProbeGateSlot *t, uint32_t key, uint32_t now)
{
    ProbeGateSlot *set = t + (key & (PG_SETS - 1)) * PG_WAYS, *use = &set[0];
    for (unsigned i = 0; i < PG_WAYS; i++) {
        ProbeGateSlot *s = &set[i];
        if (s->ms && s->key == key) {
            use = s;
            break;
        }
        if (!s->ms) {
            if (use->ms) use = s;
        } else if (use->ms && now - s->ms > now - use->ms) {
            use = s;
        }
    }
    use->key = key;
    use->ms = now ? now : 1;
}

/* A probe request's network name: the SSID element right after the 24-byte header (a wildcard
 * probe's is empty). False when the frame is no probe request or its element is malformed. */
static inline bool pg_probe_ssid(const uint8_t *f, size_t len, const uint8_t **ssid, size_t *n)
{
    if (len < 26 || (f[0] & 0xFC) != 0x40) return false;        /* management, subtype 4 */
    if (f[24] != 0 || f[25] > 32 || 26u + f[25] > len) return false;
    *ssid = f + 26;
    *n = f[25];
    return true;
}

/* ------------------------------------------------------------ the C5's side (sky-spy-c5)
 * A device asking for networks sends a burst: the same probe request on every channel, often
 * twice on each. The C5 sends a pair (the address and the network asked for) at most once every
 * PH_HOLD_MS, so the link and the display's loop see one of a burst's repeats, not all of them;
 * the display's gate above decides what goes to the phone. One table of [n] slots, a pair's slot
 * by its key (a collision sends a pair again early: a packet more, nothing lost); only the Wi-Fi
 * task touches it. */
#define PH_HOLD_MS 2000u

struct ProbeHold {
    uint32_t key;
    uint32_t ms;                       /* when it last went; 0: empty */
};

/* true: the pair went within PH_HOLD_MS (a repeat, held back); false: it goes now, marked. */
static inline bool ph_held(ProbeHold *t, size_t n, uint32_t key, uint32_t now)
{
    if (!t || !n) return false;
    ProbeHold *s = &t[key % n];
    if (s->ms && s->key == key && now - s->ms < PH_HOLD_MS) return true;
    s->key = key;
    s->ms = now ? now : 1;
    return false;
}

/* It did not go after all (the queue to the link was full): the device's next probe takes it. */
static inline void ph_unmark(ProbeHold *t, size_t n, uint32_t key)
{
    if (!t || !n) return;
    ProbeHold *s = &t[key % n];
    if (s->key == key) s->ms = 0;
}

/* A PROBE packet's payload for a probe request: link_probe_t, then the name's [n] bytes (32 at
 * most, as the SSID element). The payload's length; 0 when [cap] is too small. */
static inline int pr_pack(uint8_t *out, size_t cap, const uint8_t sa[6], int8_t rssi, uint8_t ch, const uint8_t *ssid,
                          size_t n)
{
    if (n > 32) n = 32;
    if (!out || cap < sizeof(link_probe_t) + n) return 0;
    link_probe_t h;
    memcpy(h.sa, sa, 6);
    h.rssi = rssi;
    h.ch = ch;
    memcpy(out, &h, sizeof h);
    if (n) memcpy(out + sizeof h, ssid, n);
    return (int)(sizeof h + n);
}

/* A PROBE packet read: true for a probe request (its name [*ssid], [*n] bytes, 0 for a wildcard
 * probe; pointers into [p]); false for LINK_PROBE_ON alone or anything malformed (a name over
 * 32 bytes). */
static inline bool pr_unpack(const uint8_t *p, size_t len, link_probe_t *h, const uint8_t **ssid, size_t *n)
{
    if (!p || len < sizeof(link_probe_t) || len > sizeof(link_probe_t) + 32) return false;
    memcpy(h, p, sizeof *h);
    *ssid = p + sizeof *h;
    *n = len - sizeof *h;
    return true;
}
