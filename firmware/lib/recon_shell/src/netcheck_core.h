#pragma once
/**
 * netcheck_core.h - FREEDRIVER's pure parts (link_proto.h LINK_SCAN_NET), shared by the C5 scanner
 * (sky-spy-c5/src/netcheck.cpp), the S3 (freedriver.cpp) and the host tests (test/host/netcheck):
 * no Arduino, no IDF.
 *
 *   a beacon or probe response read: its BSSID, name and channel, whether the network is open (no
 *   Privacy bit, no RSN or WPA element) and its 802.11u Interworking element (ID 107): the access
 *   network type, Internet (it reaches the internet), ASRA (a portal or terms page before access);
 *   the open networks heard (a small table) and the checks done (BSSID, when, what came of it);
 *   the next network to check: open, named, heard just now, loud enough, due, strongest first (one
 *   whose beacon does not vouch for the internet after the rest, one that names a portal after those,
 *   one more access point of a name just checked last of all);
 *   how long a check may take, from how fast we move (nc_limits), and how long each of its steps has left;
 *   whether a join that failed is tried again (a frame lost on the way is the usual reason);
 *   a DNS question for one name (type A) and its answer's IPv4 addresses;
 *   an HTTP answer's status, Location and length; the host a portal's page sends the browser to;
 *   what each page asked for means (an ordinary one, example.com; gstatic's generate_204; Apple's
 *   hotspot-detect page), which is asked for next, and what they come to;
 *   the lines the C5 sends (NETSEEN, NETRES, NETST), with names as hex;
 *   the screen's order: INTERNET first, then portals, then the rest, the strongest (or, out of
 *   earshot, the nearest) first within each; and which access points are one network to a person.
 */
#include <ctype.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* ---------------------------------------------------------------- results */
enum { NC_NONE = 0, NC_INET, NC_PORTAL, NC_NOUPLINK, NC_NOJOIN, NC_NODHCP, NC_RES_N };

static inline const char *nc_res_name(int r)
{
    static const char *const k[NC_RES_N] = { "", "inet", "portal", "nouplink", "nojoin", "nodhcp" };
    return r > 0 && r < NC_RES_N ? k[r] : "";
}

static inline int nc_res_from(const char *s)
{
    for (int r = 1; r < NC_RES_N; ++r)
        if (s && !strcmp(s, nc_res_name(r))) return r;
    return NC_NONE;
}

/* ------------------------------------------------------- Interworking (107) */
/* The element's first octet, Access Network Options: bits 0-3 the access network type, then
 * Internet, ASRA (additional step required for access), ESR (emergency services reachable), UESA
 * (unauthenticated emergency service accessible). */
#define NC_IW_INET 0x10
#define NC_IW_ASRA 0x20
#define NC_IW_ESR  0x40
#define NC_IW_UESA 0x80

static inline const char *nc_ant_name(int t)
{
    static const char *const k[16] = { "private",  "guest",   "paid public", "free public", "personal", "emergency",
                                       "type 6",   "type 7",  "type 8",      "type 9",      "type 10",  "type 11",
                                       "type 12",  "type 13", "test",        "any" };
    return k[t & 15];
}

/* What a beacon alone says, -1 none: NC_PORTAL (ASRA: a further step before access); NC_NOUPLINK, the
 * Internet bit at 0, which the standard calls unspecified and not no (many access points never set it):
 * a hint that only a check settles; else NC_NONE. */
static inline int nc_iw_says(int iw)
{
    if (iw < 0) return -1;
    if (iw & NC_IW_ASRA) return NC_PORTAL;
    if (!(iw & NC_IW_INET)) return NC_NOUPLINK;
    return NC_NONE;
}

/* --------------------------------------------------------------- a network */
typedef struct {
    uint8_t bssid[6];
    uint8_t ssid[32];
    uint8_t ssid_len;
    uint8_t ch;           /* its own word for its channel: the DS Parameter Set's, else (5 GHz beacons often
                             leave that out) the HT Operation element's primary one; 0 none */
    uint8_t open;         /* no Privacy bit, no RSN element, no WPA element */
    uint8_t hidden;       /* no name to join by (empty, or zero bytes) */
    int16_t iw;           /* the Interworking element's options octet, -1 none */
} nc_bss_t;

/* A beacon (0x80) or probe response (0x50), 802.11 header first, no FCS: 1 read, 0 not one. */
static inline int nc_bss_parse(const uint8_t *f, int len, nc_bss_t *b)
{
    memset(b, 0, sizeof *b);
    b->iw = -1;
    if (len < 36) return 0;
    uint8_t st = f[0] & 0xfc;
    if (st != 0x80 && st != 0x50) return 0;
    memcpy(b->bssid, f + 16, 6);
    const int privacy = (f[34] & 0x10) != 0;     /* capability information, bit 4 */
    int sec = 0, named = 0, ht = 0;
    for (int o = 36; o + 2 <= len;) {
        uint8_t id = f[o], n = f[o + 1];
        const uint8_t *v = f + o + 2;
        if (o + 2 + n > len) break;
        if (id == 0 && !named && n <= 32) {
            memcpy(b->ssid, v, n);
            b->ssid_len = n;
            named = 1;
        } else if (id == 3 && n >= 1) {
            b->ch = v[0];
        } else if (id == 61 && n >= 1) {
            ht = v[0];
        } else if (id == 48) {
            sec = 1;                              /* RSN: WPA2, WPA3, OWE */
        } else if (id == 107 && n >= 1) {
            b->iw = v[0];
        } else if (id == 221 && n >= 4 && v[0] == 0x00 && v[1] == 0x50 && v[2] == 0xf2 && v[3] == 0x01) {
            sec = 1;                              /* WPA (Microsoft's vendor element) */
        }
        o += 2 + n;
    }
    if (!b->ch) b->ch = (uint8_t)ht;
    b->open = !privacy && !sec;
    int zero = 1;
    for (int i = 0; i < b->ssid_len; ++i)
        if (b->ssid[i]) zero = 0;
    b->hidden = b->ssid_len == 0 || zero;
    return 1;
}

/* ----------------------------------------------------- the open networks heard */
typedef struct {
    nc_bss_t b;
    uint8_t rxch;         /* the channel it was heard on */
    int8_t rssi;          /* the last frame's */
    uint32_t ms;          /* when it was last heard, 0 a free slot */
    uint32_t sentMs;      /* when it was last told (NETSEEN), 0 never */
} nc_seen_t;

/* The channel to join it on: its own word for it, else where it was heard. */
static inline uint8_t nc_seen_ch(const nc_seen_t *s)
{
    return s->b.ch ? s->b.ch : s->rxch;
}

/* An open network heard: its slot (the same BSSID's, else a free one, else the one heard longest ago),
 * brought up to date. */
static inline int nc_seen_put(nc_seen_t *t, int n, const nc_bss_t *b, int8_t rssi, uint8_t rxch, uint32_t now)
{
    int slot = -1, freeSlot = -1, oldest = -1;
    for (int i = 0; i < n; ++i) {
        if (!t[i].ms) {
            if (freeSlot < 0) freeSlot = i;
            continue;
        }
        if (!memcmp(t[i].b.bssid, b->bssid, 6)) {
            slot = i;
            break;
        }
        if (oldest < 0 || (int32_t)(t[oldest].ms - t[i].ms) > 0) oldest = i;
    }
    if (slot < 0) {
        slot = freeSlot >= 0 ? freeSlot : oldest;
        if (slot < 0) return -1;                  /* n == 0 */
        t[slot].sentMs = 0;
    }
    t[slot].b = *b;
    t[slot].rxch = rxch;
    t[slot].rssi = rssi;
    t[slot].ms = now ? now : 1;
    return slot;
}

/* --------------------------------------------------------------- the checks */
#define NC_CK_N 256                               /* a power of two */
#define NC_FAIL_RETRY_MS 300000u                  /* one that led nowhere (too far off, perhaps, or down for now): 5 minutes at most */

#define NC_SAME_MS 600000u                        /* a name checked this lately: its other access points wait for new names */
#define NC_PAST_RETRY_MS 60000u                   /* one cut short as we drove past it: a minute, then two, four, NC_FAIL_RETRY_MS */
#define NC_CK_PAST 0x80                           /* nc_ck_t res: that, and how often in a row (1 .. 4) */

typedef struct {
    uint32_t key[NC_CK_N];                        /* nc_key of the BSSID, 0 a free slot */
    uint32_t name[NC_CK_N];                       /* nc_hash of its name */
    uint32_t ms[NC_CK_N];
    uint8_t res[NC_CK_N];                         /* NC_*, or NC_CK_PAST | n */
} nc_ck_t;

static inline uint32_t nc_hash(const uint8_t *p, int n)
{
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; ++i) h = (h ^ p[i]) * 16777619u;
    return h ? h : 1;
}

static inline uint32_t nc_key(const uint8_t *b) { return nc_hash(b, 6); }

static inline void nc_ck_put(nc_ck_t *c, const nc_bss_t *b, uint32_t now, int res)
{
    uint32_t k = nc_key(b->bssid);
    int s = (int)(k & (NC_CK_N - 1));
    c->key[s] = k;
    c->name[s] = nc_hash(b->ssid, b->ssid_len);
    c->ms[s] = now;
    c->res[s] = (uint8_t)res;
}

/* A check cut short (nc_cut): nothing learned, so it is soon tried again, less soon each time in a row. */
static inline void nc_ck_past(nc_ck_t *c, const nc_bss_t *b, uint32_t now)
{
    const uint32_t k = nc_key(b->bssid);
    const int s = (int)(k & (NC_CK_N - 1));
    const int n = c->key[s] == k && (c->res[s] & NC_CK_PAST) ? c->res[s] & 0x0f : 0;
    nc_ck_put(c, b, now, NC_CK_PAST | (n < 4 ? n + 1 : 4));
}

/* Another access point of this name was joined and told of lately (its internet, a portal, no way out):
 * this one most likely leads to the same. */
static inline int nc_name_known(const nc_ck_t *c, const nc_bss_t *b, uint32_t now)
{
    const uint32_t h = nc_hash(b->ssid, b->ssid_len);
    for (int s = 0; s < NC_CK_N; ++s)
        if (c->key[s] && c->name[s] == h && now - c->ms[s] < NC_SAME_MS &&
            (c->res[s] == NC_INET || c->res[s] == NC_PORTAL || c->res[s] == NC_NOUPLINK))
            return 1;
    return 0;
}

static inline void nc_ck_forget(nc_ck_t *c, const uint8_t *b)
{
    uint32_t k = nc_key(b);
    int s = (int)(k & (NC_CK_N - 1));
    if (c->key[s] == k) c->key[s] = 0;
}

/* Due for a check: never checked, or its wait is over. */
static inline int nc_ck_due(const nc_ck_t *c, const uint8_t *b, uint32_t now, uint32_t retry_ms)
{
    uint32_t k = nc_key(b);
    int s = (int)(k & (NC_CK_N - 1));
    if (c->key[s] != k) return 1;
    uint32_t wait = retry_ms, most = NC_FAIL_RETRY_MS;
    if (c->res[s] & NC_CK_PAST) {
        const uint32_t w = NC_PAST_RETRY_MS << ((c->res[s] & 0x0f) - 1);
        if (w < most) most = w;
    }
    if (c->res[s] != NC_INET && c->res[s] != NC_PORTAL && wait > most) wait = most;
    return now - c->ms[s] >= wait;
}

/* May it be checked at all now: open, named, heard in the last fresh_ms, at least min_rssi loud, due. */
static inline int nc_checkable(const nc_seen_t *s, const nc_ck_t *ck, uint32_t now, int min_rssi, uint32_t retry_ms,
                               uint32_t fresh_ms)
{
    if (!s->ms || !s->b.open || s->b.hidden) return 0;
    if (now - s->ms > fresh_ms || s->rssi < min_rssi) return 0;
    return nc_ck_due(ck, s->b.bssid, now, retry_ms);
}

/* Why a check ended with nothing learned of the network: we drove out of its reach, or (our speed not known) the
 * time it had beside a wardrive ran out (nc_limits). NETRES's "why", with "nojoin", which a display from before
 * these shows as it is. */
#define NC_WHY_PAST "drove past it"
#define NC_WHY_LATE "no answer in time"
static inline int nc_cut(int res, const char *why)
{
    return res == NC_NOJOIN && why && (!strcmp(why, NC_WHY_PAST) || !strcmp(why, NC_WHY_LATE));
}

/* A check that did not get onto the network says nothing of what one before it found there: passing the
 * edge of its reach again does not undo its internet. */
static inline int nc_tells_less(int res, int before)
{
    return (res == NC_NOJOIN || res == NC_NODHCP) && (before == NC_INET || before == NC_PORTAL || before == NC_NOUPLINK);
}

/* The next to check, -1 none: the strongest checkable one; those whose beacon does not vouch for the
 * internet (Internet bit 0) after the rest, then those that name a portal, and the other access points
 * of a name just checked after them all (a mall's twenty are one network to a person). */
static inline int nc_pick(const nc_seen_t *t, int n, const nc_ck_t *ck, uint32_t now, int min_rssi, uint32_t retry_ms,
                          uint32_t fresh_ms)
{
    int best = -1, score = 0;
    for (int i = 0; i < n; ++i) {
        if (!nc_checkable(&t[i], ck, now, min_rssi, retry_ms, fresh_ms)) continue;
        int says = nc_iw_says(t[i].b.iw);
        int sc = t[i].rssi - (says == NC_PORTAL ? 400 : says == NC_NOUPLINK ? 200 : 0);   /* (an rssi spans 128) */
        if (nc_name_known(ck, &t[i].b, now)) sc -= 800;
        if (best < 0 || sc > score) {
            best = i;
            score = sc;
        }
    }
    return best;
}

/* The slot of the one a check listens for, -1 not heard (open still) since then. */
static inline int nc_heard_since(const nc_seen_t *t, int n, const uint8_t *bssid, uint32_t since)
{
    for (int i = 0; i < n; ++i)
        if (t[i].ms && !memcmp(t[i].b.bssid, bssid, 6)) return (int32_t)(t[i].ms - since) >= 0 ? i : -1;
    return -1;
}

/* The slot of the one asked for by hand, -1 when it is not in the table, or not heard in the last ms
 * (its signal, its last check and the rest do not count: a person asked). */
static inline int nc_one(const nc_seen_t *t, int n, const uint8_t *bssid, uint32_t now, uint32_t within_ms)
{
    for (int i = 0; i < n; ++i)
        if (t[i].ms && !memcmp(t[i].b.bssid, bssid, 6))
            return t[i].b.open && !t[i].b.hidden && now - t[i].ms <= within_ms ? i : -1;
    return -1;
}

/* ------------------------------------------------ how long a check may take */
/* Standing, or on foot, a check has all the time its steps can need. Moving, the network is behind us soon, and
 * the scan stands on its one channel meanwhile: NC_REACH_M of the way, in time NC_WHOLE_MIN to NC_WHOLE_MAX.
 * Speeds are m/s rounded up, as the display says them every second (link_net_ask_t), and read anew at every
 * step: a check begun at a red light is cut short soon after the car drives off. */
#define NC_JOIN_TRIES  3
#define NC_JOIN_LOOK   500u                       /* of a try: how long it listens for the network on its channel */
#define NC_JOIN_MS     2700u                      /* one try: that, then the driver's second for each of its two answers */
#define NC_JOIN_ALL_MS 9000u                      /* all of them, and the moments between */
#define NC_OFF_MS      1400u                      /* the BLE scan stands still for a listen and a try this long at most, then goes on beside them */
#define NC_SPEED_NONE  0xffu                      /* not known, or not said (LINK_NET_SPEED_NONE) */
#define NC_SPEED_FOOT  2u
#define NC_REACH_M     60u
#define NC_WHOLE_MIN   3500u                      /* a network close by answers in some 2.4 s */
#define NC_WHOLE_MAX   9000u
#define NC_WHOLE_SIDE  6000u                      /* speed not known, the checks beside something else */
#define NC_FRESH_MS    6000u                      /* a network to check was heard this lately: one sweep of every channel */
#define NC_FRESH_M     40u                        /* ... moving: no further back than this, NC_FRESH_MIN ms at least */
#define NC_FRESH_MIN   2500u

typedef struct {
    uint32_t whole;       /* from the listen to the address, 0: no limit but each step's own. Not 0: the short kind */
    uint32_t hear;        /* the listen: a beacon of the network's own within this, or it is out of reach */
    uint32_t join;        /* one try to join it */
    uint32_t again;       /* ... another only if those before it took less than this */
    uint32_t addr;        /* the address */
    uint32_t web;         /* DNS and the pages; the short kind: at least this once there is an address */
    uint32_t dns;         /* one DNS question */
    uint32_t fresh;       /* worth a listen: heard this lately */
    int tries;            /* to join, at most */
    const char *cut;      /* the short kind, over its time: why nothing was learned (nc_cut); else "" */
} nc_limits_t;

static inline uint32_t nc_within(uint32_t v, uint32_t lo, uint32_t hi) { return v < lo ? lo : v > hi ? hi : v; }

/* side: LINK_NET_F_SIDE. one: a person pressed this network's CHECK NOW: as long as any may take. */
static inline void nc_limits(unsigned speed, int side, int one, nc_limits_t *l)
{
    const int known = speed != NC_SPEED_NONE, moving = known && speed > NC_SPEED_FOOT;
    if (!moving && (known || !side || one)) {
        const nc_limits_t full = { 0, 600, NC_JOIN_MS, NC_JOIN_ALL_MS, 9000, 16000, 1500, NC_FRESH_MS, NC_JOIN_TRIES, "" };
        *l = full;
        return;
    }
    const nc_limits_t brief = { NC_WHOLE_SIDE, 400, 1300, 700, NC_WHOLE_MAX, 2000, 700, NC_FRESH_MS, 2, NC_WHY_LATE };
    *l = brief;
    if (moving) {
        l->cut = NC_WHY_PAST;
        l->whole = nc_within(NC_REACH_M * 1000u / speed, NC_WHOLE_MIN, NC_WHOLE_MAX);
        l->fresh = nc_within(NC_FRESH_M * 1000u / speed, NC_FRESH_MIN, NC_FRESH_MS);
    }
    if (one) l->whole = NC_WHOLE_MAX, l->again = 3000, l->tries = NC_JOIN_TRIES;
}

/* How much longer a step may go on, 0: it is over. all, at: when the check, and this step, began. */
enum { NC_HEAR = 0, NC_JOIN, NC_ADDR, NC_WEB };
static inline uint32_t nc_left(const nc_limits_t *l, int step, uint32_t all, uint32_t at, uint32_t now)
{
    const uint32_t most = step == NC_HEAR ? l->hear : step == NC_JOIN ? l->join : step == NC_ADDR ? l->addr : l->web;
    const uint32_t in = now - at, out = now - all, own = in < most ? most - in : 0;
    if (!l->whole) return own;
    const uint32_t rest = out < l->whole ? l->whole - out : 0;
    if (step == NC_WEB) return rest > own ? rest : own;   /* (it gave us an address: the pages get their time) */
    return rest < own ? rest : own;
}

/* A join's failure (the driver's reason) that is the network's own word of itself: full, not for this radio, not
 * open any more. It would only say it again. */
static inline int nc_join_no(unsigned reason)
{
    return reason == 5 || reason == 10 || reason == 11 || reason == 210 || reason == 211;
}

/* A try to join that came to nothing (the driver's reason, 0: no word in its time): is another worth it?
 * One frame lost on the way is enough to fail a try, and a busy access point, or one that steers clients
 * to its other band, turns the first away and takes the next. tries: made so far, ms: spent on them. */
static inline int nc_join_again(const nc_limits_t *l, unsigned reason, int tries, uint32_t ms)
{
    return tries < l->tries && ms < l->again && !nc_join_no(reason);
}

/* The name it gives the network (DHCP's option 12), from 18 random bytes, new for each join: of the kinds
 * phones and laptops give, so that neither a name of our own nor the lack of one says what joined. Letters,
 * digits and hyphens, at most 24 characters and a zero; its length. */
#define NC_NAME_CAP 25
static inline int nc_join_name(const uint8_t r[18], char out[NC_NAME_CAP])
{
    static const char k_an[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ", k_hex[] = "0123456789abcdef";
    static const char *const k_phone[] = { "iPhone",     "iPad",       "Pixel-6a",   "Pixel-7",    "Pixel-8",    "Pixel-9",
                                           "Galaxy-S21", "Galaxy-S22", "Galaxy-S23", "Galaxy-S24", "Galaxy-A14", "Galaxy-A54" };
    const int kind = r[0] & 3;
    const char *head = kind == 0 ? "DESKTOP-" : kind == 1 ? "LAPTOP-" : kind == 2 ? "android-" : k_phone[r[1] % 12u];
    const int tail = kind == 0 ? 7 : kind == 1 ? 8 : kind == 2 ? 16 : 0;
    int n = 0;
    while (*head) out[n++] = *head++;
    for (int i = 0; i < tail; ++i) out[n++] = kind == 2 ? k_hex[r[2 + i] & 15] : k_an[r[2 + i] % 36u];
    out[n] = 0;
    return n;
}

/* How long the scan has the radio to itself after a check that took took ms, before the next: as long as
 * that, 4 s at least; with the checks beside something else (LINK_NET_F_SIDE: a wardrive) three times as
 * long, 8 s at least. After one that cost it a moment alone (the network no longer heard, or a no at once)
 * 1 s and 2 s: the car passes many whose last beacon was heard a street back. */
#define NC_MOMENT_MS 1000u
static inline uint32_t nc_gap(uint32_t took, int side)
{
    const uint32_t least = (took <= NC_MOMENT_MS ? 1000u : 4000u) * (side ? 2u : 1u), g = side ? took * 3u : took;
    return g > least ? g : least;
}

/* ------------------------------------------------------------------- hex */
static inline void nc_hex(char *out, const uint8_t *p, int n)
{
    static const char hx[] = "0123456789abcdef";
    for (int i = 0; i < n; ++i) {
        out[2 * i] = hx[p[i] >> 4];
        out[2 * i + 1] = hx[p[i] & 15];
    }
    out[2 * n] = 0;
}

static inline int nc_nib(char c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* Hex digits to bytes: how many, -1 not hex (an odd count, a stray character, more than max). */
static inline int nc_unhex(const char *s, uint8_t *out, int max)
{
    int n = 0;
    while (s[0] && s[1]) {
        int h = nc_nib(s[0]), l = nc_nib(s[1]);
        if (h < 0 || l < 0 || n >= max) return -1;
        out[n++] = (uint8_t)(h << 4 | l);
        s += 2;
    }
    return s[0] ? -1 : n;
}

/* ------------------------------------------------------------------- DNS */
/* A recursive question for name's A record: its length, 0 if it will not fit or a label is bad. */
static inline int nc_dns_query(uint8_t *q, int cap, uint16_t id, const char *name)
{
    int need = 12 + (int)strlen(name) + 2 + 4;
    if (cap < need) return 0;
    memset(q, 0, 12);
    q[0] = (uint8_t)(id >> 8);
    q[1] = (uint8_t)id;
    q[2] = 0x01;                                  /* recursion desired */
    q[5] = 1;                                     /* one question */
    int n = 12;
    const char *p = name;
    while (*p) {
        const char *dot = strchr(p, '.');
        int l = dot ? (int)(dot - p) : (int)strlen(p);
        if (l < 1 || l > 63) return 0;
        q[n++] = (uint8_t)l;
        memcpy(q + n, p, (size_t)l);
        n += l;
        p += l;
        if (*p == '.') ++p;
    }
    q[n++] = 0;
    q[n++] = 0, q[n++] = 1;                       /* A */
    q[n++] = 0, q[n++] = 1;                       /* IN */
    return n;
}

/* Past a name at o (labels, ended by a zero or a pointer); -1 malformed. */
static inline int nc_dns_skip(const uint8_t *p, int n, int o)
{
    for (int guard = 0; guard < 128; ++guard) {
        if (o >= n) return -1;
        uint8_t l = p[o];
        if (l == 0) return o + 1;
        if ((l & 0xc0) == 0xc0) return o + 2 <= n ? o + 2 : -1;
        if (l & 0xc0) return -1;
        o += 1 + l;
    }
    return -1;
}

/* The answer to question id: its IPv4 addresses in the order given (a.b.c.d as a << 24 | ... | d),
 * how many; *rcode the answer's code (0 fine, 2 server failure, 3 no such name, 5 refused), -1 when
 * this is not the answer to id. */
static inline int nc_dns_answer(const uint8_t *p, int n, uint16_t id, uint32_t *ip, int max, int *rcode)
{
    *rcode = -1;
    if (n < 12 || (uint16_t)(p[0] << 8 | p[1]) != id || !(p[2] & 0x80)) return 0;
    *rcode = p[3] & 0x0f;
    int qd = p[4] << 8 | p[5], an = p[6] << 8 | p[7];
    int o = 12;
    for (int i = 0; i < qd; ++i) {
        o = nc_dns_skip(p, n, o);
        if (o < 0 || o + 4 > n) return 0;
        o += 4;
    }
    int got = 0;
    for (int i = 0; i < an && got < max; ++i) {
        o = nc_dns_skip(p, n, o);
        if (o < 0 || o + 10 > n) break;
        int type = p[o] << 8 | p[o + 1], cls = p[o + 2] << 8 | p[o + 3], rdl = p[o + 8] << 8 | p[o + 9];
        o += 10;
        if (o + rdl > n) break;
        if (type == 1 && cls == 1 && rdl == 4)
            ip[got++] = (uint32_t)p[o] << 24 | (uint32_t)p[o + 1] << 16 | (uint32_t)p[o + 2] << 8 | p[o + 3];
        o += rdl;
    }
    return got;
}

/* A local address (private, link-local, loopback, this network, shared CGN space): a public name
 * answered with one is a portal's DNS answering for every name. */
static inline int nc_ip_local(uint32_t a)
{
    uint8_t b0 = (uint8_t)(a >> 24), b1 = (uint8_t)(a >> 16);
    return b0 == 10 || b0 == 127 || b0 == 0 || (b0 == 172 && (b1 & 0xf0) == 16) || (b0 == 192 && b1 == 168) ||
           (b0 == 169 && b1 == 254) || (b0 == 100 && (b1 & 0xc0) == 64);
}

/* ------------------------------------------------------------------ HTTP */
typedef struct {
    int code;             /* the status, 0 none (no whole status line, or not HTTP) */
    int clen;             /* Content-Length, -1 not given */
    int hdr_end;          /* where the body starts (past the blank line), 0 the headers are not all in */
    char loc[128];        /* Location, as sent (cut to fit) */
} nc_http_t;

static inline int nc_istarts(const char *s, const char *e, const char *pre)
{
    for (; *pre; ++s, ++pre)
        if (s >= e || tolower((unsigned char)*s) != *pre) return 0;
    return 1;
}

/* An answer's head, as much as has come (buf need not be NUL-terminated). */
static inline void nc_http_parse(const char *buf, int n, nc_http_t *h)
{
    memset(h, 0, sizeof *h);
    h->clen = -1;
    const char *e = buf + n, *p = buf;
    if (n < 12 || memcmp(buf, "HTTP/1.", 7)) return;
    const char *nl = (const char *)memchr(buf, '\n', (size_t)n);
    if (!nl) return;
    if (buf[8] != ' ' || !isdigit((unsigned char)buf[9]) || !isdigit((unsigned char)buf[10]) ||
        !isdigit((unsigned char)buf[11]))
        return;
    h->code = (buf[9] - '0') * 100 + (buf[10] - '0') * 10 + (buf[11] - '0');
    p = nl + 1;
    while (p < e) {
        const char *le = (const char *)memchr(p, '\n', (size_t)(e - p));
        if (!le) return;                          /* a header line not all in yet */
        const char *ve = le > p && le[-1] == '\r' ? le - 1 : le;
        if (ve == p) {                            /* the blank line */
            h->hdr_end = (int)(le + 1 - buf);
            return;
        }
        if (nc_istarts(p, ve, "location:")) {
            const char *v = p + 9;
            while (v < ve && (*v == ' ' || *v == '\t')) ++v;
            int k = (int)(ve - v);
            if (k > (int)sizeof h->loc - 1) k = (int)sizeof h->loc - 1;
            memcpy(h->loc, v, (size_t)k);
            h->loc[k] = 0;
        } else if (nc_istarts(p, ve, "content-length:")) {
            const char *v = p + 15;
            while (v < ve && (*v == ' ' || *v == '\t')) ++v;
            int x = 0, any = 0;
            while (v < ve && isdigit((unsigned char)*v) && x < 100000000) x = x * 10 + (*v++ - '0'), any = 1;
            if (any) h->clen = x;
        }
        p = le + 1;
    }
}

/* The host a URL names ("http://host:port/path", "https://..", "//host/.."), lower case; 0 when it
 * names none (a path alone). Only a host's characters are taken (letters, digits, '.', '-', '_'). */
static inline int nc_url_host(const char *u, char *out, int cap)
{
    out[0] = 0;
    const char *p = u;
    while (*p == ' ' || *p == '\'' || *p == '"') ++p;
    const char *s = strstr(p, "://");
    if (s && s - p <= 8) {
        for (const char *q = p; q < s; ++q)       /* a scheme: letters alone */
            if (!isalpha((unsigned char)*q)) return 0;
        p = s + 3;
    } else if (p[0] == '/' && p[1] == '/') {
        p += 2;
    } else {
        return 0;
    }
    const char *end = p;
    while (*end && !strchr("/?#\"' >\\", *end)) ++end;
    for (const char *q = p; q < end; ++q)
        if (*q == '@') p = q + 1;                 /* past any user information */
    int n = 0;
    for (const char *q = p; q < end && *q != ':' && n < cap - 1; ++q) {
        char c = *q;
        if (!isalnum((unsigned char)c) && c != '.' && c != '-' && c != '_') break;
        out[n++] = (char)tolower((unsigned char)c);
    }
    out[n] = 0;
    return n;
}

/* A case-blind search for pat (lower case) in b. */
static inline const char *nc_ifind(const char *b, const char *pat)
{
    size_t m = strlen(pat);
    for (; *b; ++b) {
        size_t i = 0;
        while (i < m && b[i] && tolower((unsigned char)b[i]) == pat[i]) ++i;
        if (i == m) return b;
    }
    return 0;
}

/* The host a portal's page (served in place of the answer) sends the browser to: its meta refresh's
 * url=, else a script's location / location.href / window.location = "..." or location.replace(".."),
 * else a form's action="http://..". body: NUL-terminated. */
static inline int nc_body_host(const char *body, char *out, int cap)
{
    out[0] = 0;
    const char *r = nc_ifind(body, "http-equiv");
    if (r) {
        const char *u = nc_ifind(r, "url=");
        if (u && nc_url_host(u + 4, out, cap)) return 1;
    }
    for (const char *p = body; (p = nc_ifind(p, "location")) != 0; p += 8) {
        const char *q = p + 8;
        if (nc_istarts(q, q + 5, ".href")) q += 5;
        else if (nc_istarts(q, q + 9, ".replace(")) q += 8;
        else if (nc_istarts(q, q + 8, ".assign(")) q += 7;
        while (*q == ' ') ++q;
        if (*q != '=' && *q != '(') continue;
        ++q;
        while (*q == ' ') ++q;
        if (*q != '"' && *q != '\'') continue;
        if (nc_url_host(q, out, cap)) return 1;
    }
    const char *a = nc_ifind(body, "action=");
    if (a && nc_url_host(a + 7, out, cap)) return 1;
    return 0;
}

/* --------------------------------------------------------------- verdicts */
/* The pages a check asks for: example.com's, an ordinary one that nobody lets through before a sign-in;
 * gstatic's generate_204 and Apple's hotspot-detect page, which every phone asks for and which some
 * portals answer, or let through, so that the phone takes the network for a working one. */
enum { NC_PROBE_E = 0, NC_PROBE_G, NC_PROBE_A, NC_PROBES };

/* What one page's answer means: NC_INET, NC_PORTAL, or NC_NONE (it says nothing: an error status,
 * not HTTP). body: what came after the head, NUL-terminated (perhaps not all of it); closed: the
 * server closed the connection after it (it is all there is). */
static inline int nc_probe_verdict(int probe, const nc_http_t *h, const char *body, int body_len, int closed)
{
    if (!h->code) return NC_NONE;
    if (h->code == 511) return NC_PORTAL;         /* Network Authentication Required (RFC 6585): a portal's own word */
    /* all of the page, or enough of it to tell whose it is: one cut off by a slow network says nothing */
    const int whole = closed || body_len >= 512 || (h->clen >= 0 && body_len >= h->clen);
    if (probe == NC_PROBE_E) {
        if (h->code == 200) return strstr(body, "Example Domain") ? NC_INET : whole ? NC_PORTAL : NC_NONE;
        if (h->code > 200 && h->code < 400) {
            char to[80];                          /* sent on to its own https or www.: the page itself, not a portal */
            if (nc_url_host(h->loc, to, sizeof to) && (!strcmp(to, "example.com") || !strcmp(to, "www.example.com")))
                return NC_NONE;
            return NC_PORTAL;
        }
        return NC_NONE;
    }
    if (probe == NC_PROBE_G) {
        if (h->code == 204) return NC_INET;
        if (h->code == 200 && (h->clen == 0 || (h->clen < 0 && closed && body_len == 0))) return NC_INET;
        if (h->code >= 200 && h->code < 400) return NC_PORTAL;
        return NC_NONE;
    }
    if (h->code == 200) return strstr(body, "Success") ? NC_INET : whole ? NC_PORTAL : NC_NONE;
    if (h->code > 200 && h->code < 400) return NC_PORTAL;
    return NC_NONE;
}

/* Which page to ask for next, -1 enough is known. got[]: each one's answer so far (NC_INET, NC_PORTAL,
 * NC_NONE it said nothing), -1 not asked. The ordinary page settles it by itself, the internet or a
 * portal's page in its place. When it says nothing, gstatic's is asked: a portal, or nothing again, is
 * the answer; its 204 alone is not (the portals above), so Apple's decides. */
static inline int nc_probe_next(const int8_t got[NC_PROBES])
{
    if (got[NC_PROBE_E] < 0) return NC_PROBE_E;
    if (got[NC_PROBE_E] != NC_NONE) return -1;
    if (got[NC_PROBE_G] < 0) return NC_PROBE_G;
    if (got[NC_PROBE_G] != NC_INET) return -1;
    return got[NC_PROBE_A] < 0 ? NC_PROBE_A : -1;
}

/* What they come to: NC_INET (the ordinary page, or both the others), NC_PORTAL, NC_NONE no way out. */
static inline int nc_probes_say(const int8_t got[NC_PROBES])
{
    if (got[NC_PROBE_E] > NC_NONE) return got[NC_PROBE_E];
    if (got[NC_PROBE_G] == NC_PORTAL) return NC_PORTAL;
    if (got[NC_PROBE_G] != NC_INET) return NC_NONE;
    return got[NC_PROBE_A] > NC_NONE ? got[NC_PROBE_A] : NC_NONE;
}

/* ------------------------------------------------------------- the lines */
/* NETSEEN: {"b","s","ch","r","iw"}. The length, 0 if it did not fit. */
static inline int nc_seen_line(char *out, int cap, const nc_seen_t *s)
{
    char b[13], ss[65];
    nc_hex(b, s->b.bssid, 6);
    nc_hex(ss, s->b.ssid, s->b.ssid_len);
    int n = snprintf(out, (size_t)cap, "{\"b\":\"%s\",\"s\":\"%s\",\"ch\":%u,\"r\":%d,\"iw\":%d}", b, ss,
                     (unsigned)nc_seen_ch(s), (int)s->rssi, (int)s->b.iw);
    return n > 0 && n < cap ? n : 0;
}

/* Why a join failed, from the driver's disconnect reason (wifi_err_reason_t), in words a person can read and 20
 * characters at most (NETRES "why"); the number where it says something more. 0, no word from the driver in a
 * try's time: it was still looking, so the network was not heard (one heard that gives no answer is 2 or 4). */
static inline void nc_join_why(unsigned reason, char *out, int cap)
{
    if (!reason || reason == 201 || reason == 212) snprintf(out, (size_t)cap, "not heard any more");
    else if (reason == 210 || reason == 211) snprintf(out, (size_t)cap, "not open any more");
    else if (reason == 5) snprintf(out, (size_t)cap, "it is full");
    else if (reason == 2 || reason == 4) snprintf(out, (size_t)cap, "did not answer (%u)", reason);
    else snprintf(out, (size_t)cap, "join refused (%u)", reason);
}

/* NETRES: NETSEEN's fields and "res", "h" (a portal's host, up to 64 characters), "ms" (up to 99999),
 * "why" (what went wrong, in words, up to 20 characters: "DNS does not answer", "join refused (203)";
 * left out with a host, which says where the portal is), "dh", "t" (tries to join). The length, 0 if it
 * did not fit: at their longest the fields come to 239 bytes, under the link's 255. */
static inline int nc_res_line(char *out, int cap, const nc_seen_t *s, int res, const char *host, uint32_t ms,
                              const char *why, int dh, int tries)
{
    char b[13], ss[65];
    nc_hex(b, s->b.bssid, 6);
    nc_hex(ss, s->b.ssid, s->b.ssid_len);
    int n = snprintf(out, (size_t)cap,
                     "{\"b\":\"%s\",\"s\":\"%s\",\"ch\":%u,\"r\":%d,\"iw\":%d,\"res\":\"%s\",\"h\":\"%.64s\",\"ms\":%lu,"
                     "\"why\":\"%.20s\",\"dh\":%d,\"t\":%d}",
                     b, ss, (unsigned)nc_seen_ch(s), (int)s->rssi, (int)s->b.iw, nc_res_name(res), host ? host : "",
                     (unsigned long)(ms > 99999u ? 99999u : ms), why && !(host && host[0]) ? why : "", dh ? 1 : 0,
                     tries < 0 ? 0 : tries > 9 ? 9 : tries);
    return n > 0 && n < cap ? n : 0;
}

/* NETST: {"st","b","s","n","open","q","e","t"}: the state's word; the network being checked (NULL none);
 * checks done; open networks heard lately, and how many of them are due; the last failure of our own,
 * in words; which try to join it is (0 not joining). The length, 0 if it did not fit. */
static inline int nc_st_line(char *out, int cap, const char *st, const nc_seen_t *cur, uint32_t n_checks, int open, int due,
                             const char *err, int tries)
{
    char b[13] = "", ss[65] = "";
    if (cur) {
        nc_hex(b, cur->b.bssid, 6);
        nc_hex(ss, cur->b.ssid, cur->b.ssid_len);
    }
    int n = snprintf(out, (size_t)cap,
                     "{\"st\":\"%s\",\"b\":\"%s\",\"s\":\"%s\",\"n\":%lu,\"open\":%d,\"q\":%d,\"e\":\"%.23s\",\"t\":%d}", st,
                     b, ss, (unsigned long)n_checks, open, due, err ? err : "", tries);
    return n > 0 && n < cap ? n : 0;
}

/* ------------------------------------------------------------- the order */
/* A row's group on the screen: INTERNET, a portal (checked or named by its beacon), no uplink, a lease
 * that never came, a join that failed, then open networks not yet known. */
static inline int nc_group(int res, int iw)
{
    switch (res) {
    case NC_INET: return 0;
    case NC_PORTAL: return 1;
    case NC_NOUPLINK: return 2;
    case NC_NODHCP: return 3;
    case NC_NOJOIN: return 4;
    default: break;
    }
    return nc_iw_says(iw) == NC_PORTAL ? 1 : 5;
}

typedef struct {
    uint8_t group;        /* nc_group */
    uint8_t heard;        /* heard just now */
    int8_t rssi;          /* the last heard */
    float dist;           /* metres from here to where it was checked (or heard), < 0 not known */
    uint32_t ms;          /* when it was last heard or checked */
} nc_rank_t;

/* < 0: a goes before b. Within a group: those heard just now first, the strongest first; then the
 * nearest (those with no distance after); then the newest. */
static inline int nc_rank_cmp(const nc_rank_t *a, const nc_rank_t *b)
{
    if (a->group != b->group) return (int)a->group - (int)b->group;
    if (a->heard != b->heard) return (int)b->heard - (int)a->heard;
    if (a->heard) {
        if (a->rssi != b->rssi) return (int)b->rssi - (int)a->rssi;
    } else {
        int ka = a->dist >= 0, kb = b->dist >= 0;
        if (ka != kb) return kb - ka;
        if (ka && a->dist != b->dist) return a->dist < b->dist ? -1 : 1;
    }
    if (a->ms != b->ms) return (int32_t)(a->ms - b->ms) > 0 ? -1 : 1;
    return 0;
}

/* One network to a person: two access points of one name, near each other. Both heard now; else their
 * places (where each was checked or heard loudest) within NC_NEAR_M of each other, dist metres (< 0 when
 * one has none); else heard within NC_SAME_MS of each other. */
#define NC_NEAR_M 300.0f
static inline int nc_one_net(const char *na, const char *nb, int heard_a, int heard_b, float dist, uint32_t ms_a, uint32_t ms_b)
{
    if (!na[0] || strcmp(na, nb)) return 0;       /* (one with no name is only ever itself) */
    if (heard_a && heard_b) return 1;
    if (dist >= 0) return dist <= NC_NEAR_M;
    const uint32_t d = (int32_t)(ms_a - ms_b) > 0 ? ms_a - ms_b : ms_b - ms_a;
    return d <= NC_SAME_MS;
}
