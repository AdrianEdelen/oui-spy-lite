/**
 * quake_net.c - Quake 2's network: to itself, in a game of one, and between Recons through the host's air.
 *
 * In a match one Recon holds the game (seat 0) and plays in it; the others are its clients, as they were over a cable. What
 * the engine sends is up to 1,400 bytes and the air takes DOOM_NET_MOST: so it goes in parts, with one more that makes good
 * for any one that is lost. What is lost after that is lost: the engine's own channel (net_chan.c) is made for it.
 *
 * A part, low byte first: 0 Q2_NET_PACKET; 1 the match (2); 3 from (2 bits), to (2), for the server (1); 4 the message's
 * number; 5 which part (4 bits), how many (4), the extra one is the last and not counted; 6 how long it is in all (2).
 *
 * Quake 2, (C) 1997-2001 Id Software, Inc. GPL, version 2 or any later one (LICENSE).
 */
#if defined(RB_QUAKE) && RB_QUAKE

#include "q2/qcommon/qcommon.h"
#include "quake_int.h"
#include "doom_net.h"

#define LOOPS 4
typedef struct { struct { byte b[MAX_MSGLEN]; int n; } m[LOOPS]; int get, put; } loop_t;
static loop_t s_loop[2];

#define HEAD  8
#define PART  (DOOM_NET_MOST - HEAD)
#define PARTS ((MAX_MSGLEN + PART - 1) / PART)
typedef struct {                        /* a message that is on its way in */
    uint32_t at;                        /* ms, 0: nobody's */
    uint16_t have;
    uint8_t from, no, of;
    int n;
    byte b[(PARTS + 1) * PART];
} part_t;
static struct {
    bool on;
    uint8_t me, no;
    uint16_t match;
    part_t in[6];
    byte out[DOOM_NET_MOST], more[PART];
    uint32_t got, mended, lost;
} N;

void quake_net_on(int me, uint16_t match) {
    memset(&N, 0, sizeof N);
    N.on = true;
    N.me = (uint8_t)me;
    N.match = match;
}
void quake_net_off(void) { N.on = false; }

void NET_Init(void) { }
void NET_Shutdown(void) { }
void NET_Config(qboolean on) { (void)on; }
void NET_Sleep(int ms) { (void)ms; }

qboolean NET_CompareAdr(netadr_t a, netadr_t b) { return a.type == b.type && (a.type == NA_LOOPBACK || a.ip[3] == b.ip[3]); }
qboolean NET_CompareBaseAdr(netadr_t a, netadr_t b) { return NET_CompareAdr(a, b); }
qboolean NET_IsLocalAddress(netadr_t a) { return a.type == NA_LOOPBACK; }
char *NET_AdrToString(netadr_t a) {
    static char s[12];
    if (a.type == NA_LOOPBACK) return "loopback";
    Com_sprintf(s, sizeof s, "seat %i", a.ip[3]);
    return s;
}
static netadr_t seat(int i) {
    netadr_t a;
    memset(&a, 0, sizeof a);
    a.type = NA_IP;
    a.ip[3] = (byte)i;
    a.port = 1;
    return a;
}
qboolean NET_StringToAdr(char *s, netadr_t *a) {        /* "recon": who holds the match */
    *a = seat(0);
    if (strcmp(s, "recon")) a->type = NA_LOOPBACK;
    return a->type == NA_IP || !strcmp(s, "localhost");
}

/* A part came. What it makes whole, or NULL. */
static part_t *part(const byte *p, int n) {
    if (n <= HEAD || p[0] != Q2_NET_PACKET || (p[1] | p[2] << 8) != N.match || (p[3] >> 2 & 3) != N.me || (p[3] >> 4 & 1) != !N.me) return NULL;
    const int from = p[3] & 3, i = p[5] & 15, of = p[5] >> 4, all = p[6] | p[7] << 8;
    if (from == N.me || !of || of > PARTS || i > of || all > MAX_MSGLEN || (all + PART - 1) / PART != of) return NULL;
    if (n - HEAD != (i < of - 1 || (i == of && of > 1) ? PART : all - (of - 1) * PART)) return NULL;
    const uint32_t now = H->ms(H->ctx) | 1;
    part_t *t = NULL, *old = N.in;
    for (int k = 0; k < (int)(sizeof N.in / sizeof *N.in); k++) {
        part_t *const x = &N.in[k];
        if (x->at && x->from == from && x->no == p[4] && x->n == all && now - x->at < 2000) t = x;
        if (!x->at || (old->at && (int32_t)(x->at - old->at) < 0)) old = x;
    }
    if (!t) {
        t = old;
        if (t->at && t->have != 0xffff) N.lost++;
        t->have = 0;
        t->from = (uint8_t)from;
        t->no = p[4];
        t->of = (uint8_t)of;
        t->n = all;
        memset(t->b, 0, sizeof t->b);
    }
    t->at = now;
    if (t->have >> i & 1) return NULL;                  /* (0xffff: it was whole already) */
    memcpy(t->b + i * PART, p + HEAD, (size_t)(n - HEAD));
    t->have |= (uint16_t)(1u << i);
    const unsigned want = (1u << of) - 1, miss = want & ~t->have;
    if (miss) {
        if (miss & (miss - 1) || !(t->have >> of & 1)) return NULL;
        int k = 0;
        while (!(miss >> k & 1)) k++;
        for (int j = 0; j <= of; j++) if (j != k) for (int b = 0; b < PART; b++) t->b[k * PART + b] ^= t->b[j * PART + b];
        N.mended++;
    }
    t->have = 0xffff;
    N.got++;
    return t;
}

qboolean NET_GetPacket(netsrc_t sock, netadr_t *from, sizebuf_t *m) {
    loop_t *const l = &s_loop[sock];
    if (l->put - l->get > LOOPS) l->get = l->put - LOOPS;
    if (l->get < l->put) {
        const int i = l->get++ & (LOOPS - 1);
        memcpy(m->data, l->m[i].b, (size_t)l->m[i].n);
        m->cursize = l->m[i].n;
        memset(from, 0, sizeof *from);
        from->type = NA_LOOPBACK;
        return true;
    }
    if (!N.on || sock != (N.me ? NS_CLIENT : NS_SERVER)) return false;
    for (int n, k = 0; k < 64 && (n = H->recv(H->ctx, N.out, sizeof N.out)) != 0; k++) {
        if (n < 0) continue;
        if (N.out[0] != Q2_NET_PACKET) { quake_match_heard(N.out, n); continue; }
        const part_t *const t = part(N.out, n);
        if (!t) continue;
        memcpy(m->data, t->b, (size_t)t->n);
        m->cursize = t->n;
        *from = seat(t->from);
        return true;
    }
    return false;
}

void NET_SendPacket(netsrc_t sock, int n, void *data, netadr_t to) {
    if (n <= 0 || n > MAX_MSGLEN) return;
    if (to.type == NA_LOOPBACK) {
        loop_t *const l = &s_loop[sock ^ 1];
        const int i = l->put++ & (LOOPS - 1);
        memcpy(l->m[i].b, data, (size_t)n);
        l->m[i].n = n;
        return;
    }
    if (!N.on || to.type != NA_IP || to.ip[3] == N.me) return;
    const int of = (n + PART - 1) / PART;
    const byte *from = data;
    byte *const p = N.out;
    memset(N.more, 0, sizeof N.more);
    p[0] = Q2_NET_PACKET, p[1] = (byte)N.match, p[2] = (byte)(N.match >> 8);
    p[3] = (byte)(N.me | (to.ip[3] & 3) << 2 | (sock == NS_CLIENT) << 4);
    p[4] = N.no++;
    p[6] = (byte)n, p[7] = (byte)(n >> 8);
    for (int i = 0; i < of; i++) {
        const int k = n - i * PART < PART ? n - i * PART : PART;
        p[5] = (byte)(i | of << 4);
        memcpy(p + HEAD, from + i * PART, (size_t)k);
        for (int j = 0; j < k; j++) N.more[j] ^= p[HEAD + j];
        H->send(H->ctx, p, HEAD + k);
    }
    if (of < 2) return;
    p[5] = (byte)(of | of << 4);
    memcpy(p + HEAD, N.more, PART);
    H->send(H->ctx, p, DOOM_NET_MOST);
}

void quake_net_is(uint32_t *got, uint32_t *mended, uint32_t *lost) { *got = N.got, *mended = N.mended, *lost = N.lost; }

#endif
