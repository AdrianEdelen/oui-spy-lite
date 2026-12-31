/*
 * pkt_share.h - which of the capture's packets get a PKT line (rb_capture.cpp), and the name a
 * Bluetooth packet goes under.
 *
 * The lines: at most `cap rate` a second, shared out between the radios. Bluetooth alone sends
 * several times what the others do, so first come, first served filled the list with adverts, and
 * hardly a Zigbee frame ever showed. Each second's lines are planned from what every radio has
 * sent lately: equal shares, what one has no use for going to those that have, and one line for a
 * radio that was heard before and is quiet now, so a rare frame always shows. A radio's very first
 * packet shows whatever is left. Wi-Fi comes in bursts, as the scanner goes round its channels, so
 * a share is kept for a few seconds after a burst, and is let go to whoever has packets as its
 * second runs out: hardly a line goes unused.
 *
 * The names: most Bluetooth devices give theirs in the scan response, a packet of its own, so an
 * advert goes under the name its sender gave last.
 *
 * Plain C with no Arduino, for the host tests (test/host/pkt_share_test.cpp).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define PS_N 4                    /* the radios: w2, w5, zb, ble */

typedef struct {
    uint32_t asked[PS_N];         /* the packets that asked for a line this second */
    uint32_t want[PS_N];          /* ... and lately: the most in a second, a quarter less each one since */
    uint16_t left[PS_N];          /* what each radio has left of its share */
    uint16_t lines;               /* the lines left this second */
    bool ever[PS_N];              /* it has sent something since the capture began */
} pkt_share_t;

/* A new second of [rate] lines. */
static inline void ps_second(pkt_share_t *s, uint16_t rate)
{
    uint16_t n = s->lines = rate;
    for (int r = 0; r < PS_N; r++) {
        s->want[r] -= s->want[r] / 4 + (s->want[r] % 4 != 0);
        if (s->asked[r] > s->want[r]) s->want[r] = s->asked[r];
        s->asked[r] = 0;
        s->left[r] = 0;
        if (s->ever[r] && !s->want[r] && n > PS_N) s->left[r] = 1, n--;
    }
    for (bool more = true; n && more;) {
        more = false;
        for (int r = 0; r < PS_N && n; r++)
            if (s->left[r] < s->want[r]) s->left[r]++, n--, more = true;
    }
}

/* A packet of radio [r], [ms] into the second (0 .. 999): does it get a line? It does while there
 * are more of them than the others' shares keep at that time; a radio's first does always. */
static inline bool ps_take(pkt_share_t *s, int r, uint32_t ms)
{
    uint32_t keep = 0;
    const bool first = !s->ever[r];
    s->asked[r]++;
    s->ever[r] = true;
    if (ms > 999) ms = 999;
    for (int q = 0; q < PS_N; q++)
        if (q != r) keep += (s->left[q] * (1000 - ms) + 999) / 1000;
    if (s->lines <= keep && !first) return false;
    if (s->lines) s->lines--;
    if (s->left[r]) s->left[r]--;
    return true;
}

#define PN_N 128                  /* the addresses whose names are kept; a newer one takes an older one's place */
typedef struct {
    uint8_t addr[6];
    char name[33];                /* "" for none */
} pkt_name_t;

static inline unsigned pn_slot(const uint8_t a[6])
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < 6; i++) h = (h ^ a[i]) * 16777619u;
    return (h ^ h >> 15) % PN_N;
}

static inline void pn_put(pkt_name_t t[PN_N], const uint8_t a[6], const char *name)
{
    pkt_name_t *e = &t[pn_slot(a)];
    size_t n = strlen(name);
    if (n > sizeof e->name - 1) n = sizeof e->name - 1;
    memcpy(e->addr, a, 6);
    memcpy(e->name, name, n);
    e->name[n] = 0;
}

static inline const char *pn_get(const pkt_name_t t[PN_N], const uint8_t a[6])
{
    const pkt_name_t *e = &t[pn_slot(a)];
    return e->name[0] && !memcmp(e->addr, a, 6) ? e->name : "";
}
