/* skey_proto.c - the fleet key by sound and radio: see skey_proto.h. */
#include "skey_proto.h"

#include "chat_core.h"
#include "chat_crypto.h"

#include <string.h>

static const char L_GIVE[] = "OUISPY-SKEY-GIVE";
static const char L_TAKE[] = "OUISPY-SKEY-TAKE";
static const char L_TH1[] = "OUISPY-SKEY-TH1";
static const char L_TH2[] = "OUISPY-SKEY-TH2";
static const char L_KEYS[] = "OUISPY-SKEY-v1 keys";

static void wipe(void *p, size_t n)
{
    volatile uint8_t *v = (volatile uint8_t *)p;
    while (n--) *v++ = 0;
}

/* a == b, in time that does not depend on where they differ */
static bool same(const uint8_t *a, const uint8_t *b, size_t n)
{
    uint8_t d = 0;
    for (size_t i = 0; i < n; ++i) d |= (uint8_t)(a[i] ^ b[i]);
    return d == 0;
}

static int pieces(int len)
{
    return (len + SKEY_PIECE - 1) / SKEY_PIECE;
}

/* SHA-256 of label | a | b | c (each may be absent) */
static void hash3(uint8_t out[32], const char *label, const uint8_t *a, size_t an, const uint8_t *b, size_t bn, const uint8_t *c,
                  size_t cn)
{
    uint8_t buf[128];
    size_t n = strlen(label);
    memcpy(buf, label, n);
    if (a) memcpy(buf + n, a, an), n += an;
    if (b) memcpy(buf + n, b, bn), n += bn;
    if (c) memcpy(buf + n, c, cn), n += cn;
    chat_sha256(out, buf, n);
}

/* HMAC-SHA256(k, label | th), its first 16 bytes */
static void mac16(uint8_t out[16], const uint8_t k[32], const char *label, const uint8_t th[32])
{
    uint8_t msg[8 + 32], h[32];
    size_t n = strlen(label);
    memcpy(msg, label, n);
    memcpy(msg + n, th, 32);
    chat_hmac_sha256(h, k, 32, msg, n + 32);
    memcpy(out, h, 16);
    wipe(h, sizeof h);
}

/* The session's three keys (CONF's MAC, the KEY's seal, the ACK's MAC) from the three secrets
 * (X25519, the taker's encapsulation, the giver's), over the transcript th2. */
static void keys(uint8_t okm[96], const uint8_t ikm[96], const uint8_t th2[32])
{
    chat_hkdf(okm, 96, th2, 32, ikm, 96, (const uint8_t *)L_KEYS, (int)strlen(L_KEYS));
}

static bool key_ok(const char *k, int n)
{
    if (!k || n < 8 || n > SKEY_KEY_PT - 3) return false;
    for (int i = 0; i < n; ++i)
        if ((unsigned char)k[i] <= 0x20 || (unsigned char)k[i] >= 0x7f) return false;
    return true;
}

bool skey_is_frame(const uint8_t *f, int len)
{
    return f && len >= SKEY_HDR && len <= SKEY_FRAME_MAX && f[0] == 'O' && f[1] == 'K' && f[2] == SKEY_VER;
}

static void send_frame(const skey_io_t *io, int type, const uint8_t sid[4], const uint8_t *tid, int idx, int cnt, const uint8_t *data,
                       int n)
{
    uint8_t f[SKEY_FRAME_MAX];
    f[0] = 'O';
    f[1] = 'K';
    f[2] = SKEY_VER;
    f[3] = (uint8_t)type;
    memcpy(f + 4, sid, 4);
    if (tid) memcpy(f + 8, tid, 4);
    else memset(f + 8, 0, 4);
    f[12] = (uint8_t)idx;
    f[13] = (uint8_t)cnt;
    if (n) memcpy(f + SKEY_HDR, data, (size_t)n);
    if (io->send) io->send(io->ctx, f, SKEY_HDR + n);
}

static void send_piece(const skey_io_t *io, int type, const uint8_t sid[4], const uint8_t *tid, const uint8_t *body, int len, int idx)
{
    int off = idx * SKEY_PIECE, n = len - off < SKEY_PIECE ? len - off : SKEY_PIECE;
    send_frame(io, type, sid, tid, idx, pieces(len), body + off, n);
}

typedef struct {
    int type, idx, cnt, n;
    const uint8_t *sid, *tid, *data;
} frame_t;

static bool parse(const uint8_t *f, int len, frame_t *p)
{
    if (!skey_is_frame(f, len)) return false;
    p->type = f[3];
    p->sid = f + 4;
    p->tid = f + 8;
    p->idx = f[12];
    p->cnt = f[13];
    p->data = f + SKEY_HDR;
    p->n = len - SKEY_HDR;
    return true;
}

/* A piece into body (len bytes in all), its bit into *have: false when it does not fit the
 * message's shape (a piece count or size this message does not have). */
static bool put_piece(uint8_t *body, int len, uint16_t *have, const frame_t *p)
{
    int cnt = pieces(len);
    if (p->cnt != cnt || p->idx >= cnt) return false;
    int off = p->idx * SKEY_PIECE, n = len - off < SKEY_PIECE ? len - off : SKEY_PIECE;
    if (p->n != n) return false;
    memcpy(body + off, p->data, (size_t)n);
    *have |= (uint16_t)(1u << p->idx);
    return true;
}

static bool complete(uint16_t have, int len)
{
    return have == (uint16_t)((1u << pieces(len)) - 1);
}

static const uint8_t k_zero4[4] = { 0, 0, 0, 0 };

/* ---------------------------------------------------------------------------------------------
 * The giver
 */

static void g_wipe(skey_giver_t *g)
{
    wipe(g->key, sizeof g->key);
    wipe(g->xs, sizeof g->xs);
    wipe(g->dk, sizeof g->dk);
    wipe(g->kKey, sizeof g->kKey);
    wipe(g->kAck, sizeof g->kAck);
    wipe(&g->w, sizeof g->w);
    g->keyLen = 0;
}

static void g_end(skey_giver_t *g, int why)
{
    if (g->state == SKEY_G_DONE || g->state == SKEY_G_IDLE) return;
    /* takers still waiting hear it is over (to all: tid 0) */
    if (why != SKEY_E_GIVEN && why != SKEY_E_ABORTED)
        for (int i = 0; i < 3; ++i) send_frame(&g->io, SKEY_M_ABORT, g->sid, NULL, 0, 1, NULL, 0);
    g->end = why;
    g->state = SKEY_G_DONE;
    g_wipe(g);
}

bool skey_give_start(skey_giver_t *g, const skey_io_t *io, const char *key, int meshCh, int radioCh, bool hears, uint32_t now)
{
    int n = key ? (int)strlen(key) : 0;
    memset(g, 0, sizeof *g);
    if (!io || !key_ok(key, n) || radioCh < 1 || radioCh > 14 || meshCh < 0 || meshCh > 14) return false;
    g->io = *io;
    g->hears = hears;
    g->rssiMin = -127;
    g->levelMin = -200.0f;
    g->sel = -1;
    memcpy(g->key, key, (size_t)n);
    g->keyLen = n;
    g->meshCh = meshCh;
    uint8_t *XG = g->offer + 1, *ekG = g->offer + 33, seed[MLKEM768_SEED];
    if (!chat_x25519_keygen(g->xs, XG)) {
        g_wipe(g);
        return false;
    }
    chat_random(seed, sizeof seed);
    mlkem768_keypair(ekG, g->dk, seed, &g->w);
    wipe(seed, sizeof seed);
    g->offer[0] = (uint8_t)(SKEY_B_GIVE << 6 | (hears ? SKEY_B_HEARS : 0) | radioCh);
    uint8_t h[32];
    chat_sha256(g->hO, g->offer, SKEY_OFFER_LEN);
    hash3(h, L_GIVE, g->hO, 32, NULL, 0, NULL, 0);
    g->beep[0] = g->offer[0];
    memcpy(g->beep + 1, h, SKEY_TAG);
    memcpy(g->sid, h, 4);
    g->state = SKEY_G_OFFER;
    g->t0 = g->nextBeep = g->nextSend = now;
    return true;
}

/* Answer HELLO s: the three secrets, the transcript, the keys, the CONF. */
static void g_answer(skey_giver_t *g, int s, uint32_t now)
{
    skey_hello_t *h = &g->hello[s];
    const uint8_t *XT = h->body, *ekT = h->body + 32, *ctT = h->body + 32 + MLKEM768_EK;
    uint8_t ikm[96], m[32], hH[32], th1[32], hc[32], okm[96];
    bool ok = chat_x25519(ikm, g->xs, XT) && mlkem768_decaps(ikm + 32, ctT, g->dk, &g->w);
    if (ok) {
        chat_random(m, sizeof m);
        ok = mlkem768_encaps(g->conf, ikm + 64, ekT, m, &g->w);
    }
    wipe(m, sizeof m);
    wipe(g->xs, sizeof g->xs);   /* the private keys' work is done, whatever came of it */
    wipe(g->dk, sizeof g->dk);
    wipe(&g->w, sizeof g->w);
    if (!ok) {
        wipe(ikm, sizeof ikm);
        g_end(g, SKEY_E_BAD);
        return;
    }
    chat_sha256(hH, h->body, SKEY_HELLO_LEN);
    hash3(th1, L_TH1, g->hO, 32, h->tid, 4, hH, 32);
    chat_sha256(hc, g->conf, MLKEM768_CT);
    hash3(g->th2, L_TH2, th1, 32, hc, 32, NULL, 0);
    keys(okm, ikm, g->th2);
    wipe(ikm, sizeof ikm);
    mac16(g->conf + MLKEM768_CT, okm, "conf", g->th2);
    memcpy(g->kKey, okm + 32, 32);
    memcpy(g->kAck, okm + 64, 32);
    wipe(okm, sizeof okm);
    g->sel = s;
    g->state = SKEY_G_CONF;
    g->confAt = now;
    g->cursor = 0;
}

/* Go: the key sealed for the HELLO answered, and sent from now on with the CONF. */
static void g_go(skey_giver_t *g)
{
    uint8_t pt[SKEY_KEY_PT], nonce[12];
    memset(pt, 0, sizeof pt);
    memset(nonce, 0, sizeof nonce);   /* the key seals one message, ever */
    pt[0] = (uint8_t)g->keyLen;
    pt[1] = (uint8_t)g->meshCh;
    memcpy(pt + 2, g->key, (size_t)g->keyLen);
    bool ok = chat_gcm_seal(g->kKey, nonce, g->th2, 32, pt, SKEY_KEY_PT, g->msg, g->msg + SKEY_KEY_PT, 16);
    wipe(pt, sizeof pt);
    wipe(g->kKey, sizeof g->kKey);
    wipe(g->key, sizeof g->key);
    if (!ok) {
        wipe(g->msg, sizeof g->msg);
        g_end(g, SKEY_E_BAD);
        return;
    }
    g->state = SKEY_G_KEY;
    g->cursor = 0;
}

void skey_give_tick(skey_giver_t *g, uint32_t now)
{
    if (g->state == SKEY_G_IDLE || g->state == SKEY_G_DONE) return;
    if (now - g->t0 >= SKEY_SESSION_MS) {
        g_end(g, SKEY_E_TIMEOUT);
        return;
    }
    /* the GIVE beep, again while no HELLO has come whole */
    if (g->state == SKEY_G_OFFER && !g->helloSeen && g->beeps < SKEY_BEEPS && (int32_t)(now - g->nextBeep) >= 0) {
        if (g->io.beep) g->io.beep(g->io.ctx, g->beep);
        g->beeps++;
        g->nextBeep = now + SKEY_REBEEP_MS;
    }
    /* a Recon answers the HELLO its TAKE beep names, and goes SKEY_SETTLE_MS after it answers
     * (time for a taker that sees the CONF go to someone else to say so, and for a second TAKE
     * beep to be heard: either stops it) */
    if (g->state == SKEY_G_OFFER && g->hears && g->takeHeard)
        for (int i = 0; i < SKEY_TAKERS; ++i)
            if (g->hello[i].full && same(g->hello[i].tag, g->takeTag, SKEY_TAG)) {
                g_answer(g, i, now);
                break;
            }
    if (g->state == SKEY_G_CONF && g->hears && now - g->confAt >= SKEY_SETTLE_MS) g_go(g);
    if (g->state == SKEY_G_DONE || (int32_t)(now - g->nextSend) < 0) return;
    g->nextSend = now + SKEY_PACE_MS;
    const uint8_t *tid = g->sel >= 0 ? g->hello[g->sel].tid : NULL;
    int nc = pieces(SKEY_CONF_LEN);
    switch (g->state) {
    case SKEY_G_OFFER:
        send_piece(&g->io, SKEY_M_OFFER, g->sid, NULL, g->offer, SKEY_OFFER_LEN, g->cursor++ % pieces(SKEY_OFFER_LEN));
        break;
    case SKEY_G_CONF:
        send_piece(&g->io, SKEY_M_CONF, g->sid, tid, g->conf, SKEY_CONF_LEN, g->cursor++ % nc);
        break;
    case SKEY_G_KEY: /* the KEY every other frame, the CONF's pieces between (the taker may still lack one) */
        if (g->cursor & 1) send_frame(&g->io, SKEY_M_KEY, g->sid, tid, 0, 1, g->msg, SKEY_KEY_LEN);
        else send_piece(&g->io, SKEY_M_CONF, g->sid, tid, g->conf, SKEY_CONF_LEN, (g->cursor / 2) % nc);
        g->cursor++;
        break;
    }
}

void skey_give_radio(skey_giver_t *g, const uint8_t *f, int len, int rssi, uint32_t now)
{
    frame_t p;
    if (g->state == SKEY_G_IDLE || g->state == SKEY_G_DONE || !parse(f, len, &p) || memcmp(p.sid, g->sid, 4)) return;
    if (p.type == SKEY_M_HELLO) {
        if (g->state == SKEY_G_KEY || rssi < g->rssiMin || !memcmp(p.tid, k_zero4, 4)) return;
        int s = -1, fr = -1;
        for (int i = 0; i < SKEY_TAKERS; ++i) {
            if (g->hello[i].used && !memcmp(g->hello[i].tid, p.tid, 4)) s = i;
            else if (!g->hello[i].used && fr < 0) fr = i;
        }
        if (s < 0) {
            if (fr < 0) {   /* more boards answering than it holds: not one of them gets the key */
                if (!g->hears) g_end(g, SKEY_E_TWO_TAKERS);
                return;
            }
            s = fr;
            g->hello[s].used = true;
            memcpy(g->hello[s].tid, p.tid, 4);
            g->hello[s].have = 0;
        }
        skey_hello_t *h = &g->hello[s];
        if (h->full || !put_piece(h->body, SKEY_HELLO_LEN, &h->have, &p) || !complete(h->have, SKEY_HELLO_LEN)) return;
        h->full = true;
        g->helloSeen = true;
        uint8_t hH[32], t[32];
        chat_sha256(hH, h->body, SKEY_HELLO_LEN);
        hash3(t, L_TAKE, g->beep + 1, SKEY_TAG, h->tid, 4, hH, 32);
        memcpy(h->tag, t, SKEY_TAG);
        if (!g->hears) {
            /* an OUI SPY: it answers the one HELLO; a second, and no one gets the key */
            if (g->sel >= 0) g_end(g, SKEY_E_TWO_TAKERS);
            else g_answer(g, s, now);
        }
        return;
    }
    if (p.type == SKEY_M_ACK) {
        uint8_t m[16];
        if (g->state != SKEY_G_KEY || p.n != SKEY_ACK_LEN || memcmp(p.tid, g->hello[g->sel].tid, 4)) return;
        mac16(m, g->kAck, "ack", g->th2);
        if (same(m, p.data, 16)) g_end(g, SKEY_E_GIVEN);
        return;
    }
    if (p.type == SKEY_M_ABORT) {
        /* anyone's: a taker that saw us answer someone else says so with its own tid, not the one
         * answered (whoever can send can stop a session anyway: the radio can always be jammed) */
        g_end(g, SKEY_E_ABORTED);
    }
}

void skey_give_heard(skey_giver_t *g, const uint8_t pl[SKEY_PAYLOAD], float level_db, uint32_t now)
{
    if (!g->hears || (g->state != SKEY_G_OFFER && g->state != SKEY_G_CONF) || (pl[0] >> 6) != SKEY_B_TAKE || level_db < g->levelMin)
        return;
    if (!g->takeHeard) {
        g->takeHeard = true;
        memcpy(g->takeTag, pl + 1, SKEY_TAG);
        g->takeAt = now;
        return;
    }
    if (!same(g->takeTag, pl + 1, SKEY_TAG)) g_end(g, SKEY_E_TWO_TAKERS);
}

bool skey_give_ready(const skey_giver_t *g, uint32_t now)
{
    return g->state == SKEY_G_CONF && now - g->confAt >= SKEY_PRESS_MIN_MS;
}

void skey_give_button(skey_giver_t *g, uint32_t now)
{
    if (!g->hears && skey_give_ready(g, now)) g_go(g);
}

void skey_give_stop(skey_giver_t *g)
{
    g_end(g, SKEY_E_STOPPED);
    g_wipe(g);
}

/* ---------------------------------------------------------------------------------------------
 * The taker
 */

static void t_wipe(skey_taker_t *t)
{
    wipe(t->xs, sizeof t->xs);
    wipe(t->dk, sizeof t->dk);
    wipe(t->ssX, sizeof t->ssX);
    wipe(t->ssT, sizeof t->ssT);
    wipe(t->kKey, sizeof t->kKey);
    wipe(t->kAck, sizeof t->kAck);
    wipe(t->key, sizeof t->key);
    wipe(&t->w, sizeof t->w);
}

static void t_end(skey_taker_t *t, int why)
{
    if (t->state == SKEY_T_DONE || t->state == SKEY_T_IDLE) return;
    t->end = why;
    t->state = SKEY_T_DONE;
    t_wipe(t);
}

/* Over, and the giver told (a few times: one lost frame should not keep it going). */
static void t_abort(skey_taker_t *t, int why)
{
    if (t->state == SKEY_T_DONE || t->state == SKEY_T_IDLE) return;
    if (t->heard)
        for (int i = 0; i < 3; ++i) send_frame(&t->io, SKEY_M_ABORT, t->sid, t->tid, 0, 1, NULL, 0);
    t_end(t, why);
}

void skey_take_start(skey_taker_t *t, const skey_io_t *io, uint32_t now)
{
    memset(t, 0, sizeof *t);
    if (!io) return;
    t->io = *io;
    t->levelMin = -200.0f;
    do chat_random(t->tid, 4);
    while (!memcmp(t->tid, k_zero4, 4));
    t->state = SKEY_T_LISTEN;
    t->t0 = now;
}

void skey_take_heard(skey_taker_t *t, const uint8_t pl[SKEY_PAYLOAD], float level_db, uint32_t now)
{
    (void)now;
    if (t->state == SKEY_T_IDLE || t->state == SKEY_T_DONE || (pl[0] >> 6) != SKEY_B_GIVE || level_db < t->levelMin) return;
    if (t->heard) {
        /* the same giver beeps again; another giver, and we cannot tell which is in the hand */
        if (memcmp(pl, t->give, SKEY_PAYLOAD)) t_abort(t, SKEY_E_TWO_GIVERS);
        return;
    }
    int ch = pl[0] & 0x0f;
    if (ch < 1 || ch > 14 || (pl[0] & 0x10)) return;
    t->heard = true;
    memcpy(t->give, pl, SKEY_PAYLOAD);
    memcpy(t->sid, pl + 1, 4);
    t->channel = ch;
    t->giverHears = (pl[0] & SKEY_B_HEARS) != 0;
    if (t->io.tune) t->io.tune(t->io.ctx, ch);
    t->state = SKEY_T_OFFER;
}

/* The OFFER whole: believed only if its hash is the beep's tag; then our keys and the HELLO. */
static void t_offer(skey_taker_t *t, uint32_t now)
{
    uint8_t hO[32], h[32];
    chat_sha256(hO, t->offer, SKEY_OFFER_LEN);
    hash3(h, L_GIVE, hO, 32, NULL, 0, NULL, 0);
    if (t->offer[0] != t->give[0] || !same(h, t->give + 1, SKEY_TAG)) {
        t->offerHave = 0;   /* not the beep's (someone else's pieces among them): wait for a clean round */
        return;
    }
    const uint8_t *XG = t->offer + 1, *ekG = t->offer + 33;
    uint8_t *XT = t->hello, *ekT = t->hello + 32, *ctT = t->hello + 32 + MLKEM768_EK;
    uint8_t seed[MLKEM768_SEED], m[32];
    bool ok = chat_x25519_keygen(t->xs, XT) && chat_x25519(t->ssX, t->xs, XG);
    if (ok) {
        chat_random(seed, sizeof seed);
        mlkem768_keypair(ekT, t->dk, seed, &t->w);
        chat_random(m, sizeof m);
        ok = mlkem768_encaps(ctT, t->ssT, ekG, m, &t->w);
    }
    wipe(seed, sizeof seed);
    wipe(m, sizeof m);
    if (!ok) {
        t_abort(t, SKEY_E_BAD);
        return;
    }
    uint8_t hH[32], tag[32];
    chat_sha256(hH, t->hello, SKEY_HELLO_LEN);
    hash3(t->th1, L_TH1, hO, 32, t->tid, 4, hH, 32);
    hash3(tag, L_TAKE, t->give + 1, SKEY_TAG, t->tid, 4, hH, 32);
    t->take[0] = SKEY_B_TAKE << 6;
    memcpy(t->take + 1, tag, SKEY_TAG);
    t->state = SKEY_T_HELLO;
    t->cursor = 0;
    t->nextSend = now;
    t->nextBeep = now + SKEY_TAKE_DELAY;
    t->beeps = 0;
}

/* The CONF whole: the giver's secret out of it, the keys, its MAC checked. A CONF for us that does
 * not check was not the giver's (it sends one CONF, to the HELLO it answered): someone is at work. */
static void t_conf(skey_taker_t *t)
{
    uint8_t ikm[96], hc[32], okm[96], m[16];
    memcpy(ikm, t->ssX, 32);
    memcpy(ikm + 32, t->ssT, 32);
    bool ok = mlkem768_decaps(ikm + 64, t->conf, t->dk, &t->w);
    wipe(t->ssX, sizeof t->ssX);
    wipe(t->ssT, sizeof t->ssT);
    wipe(t->xs, sizeof t->xs);
    wipe(t->dk, sizeof t->dk);
    wipe(&t->w, sizeof t->w);
    if (!ok) {
        wipe(ikm, sizeof ikm);
        t_abort(t, SKEY_E_BAD);
        return;
    }
    chat_sha256(hc, t->conf, MLKEM768_CT);
    hash3(t->th2, L_TH2, t->th1, 32, hc, 32, NULL, 0);
    keys(okm, ikm, t->th2);
    wipe(ikm, sizeof ikm);
    mac16(m, okm, "conf", t->th2);
    ok = same(m, t->conf + MLKEM768_CT, 16);
    memcpy(t->kKey, okm + 32, 32);
    memcpy(t->kAck, okm + 64, 32);
    wipe(okm, sizeof okm);
    if (!ok) {
        t_abort(t, SKEY_E_STRANGER);
        return;
    }
    t->state = SKEY_T_KEY;
}

static void t_ack(skey_taker_t *t)
{
    uint8_t m[16];
    mac16(m, t->kAck, "ack", t->th2);
    send_frame(&t->io, SKEY_M_ACK, t->sid, t->tid, 0, 1, m, 16);
}

static void t_key(skey_taker_t *t, const frame_t *p, uint32_t now)
{
    uint8_t pt[SKEY_KEY_PT], nonce[12];
    if (p->n != SKEY_KEY_LEN || p->idx != 0 || p->cnt != 1) return;
    memset(nonce, 0, sizeof nonce);
    if (!chat_gcm_open(t->kKey, nonce, t->th2, 32, p->data, SKEY_KEY_PT, p->data + SKEY_KEY_PT, 16, pt)) {
        wipe(pt, sizeof pt);   /* not sealed by the giver: let it go */
        return;
    }
    int n = pt[0];
    bool ok = n >= 8 && n <= SKEY_KEY_PT - 3 && pt[1] <= 14 && pt[SKEY_KEY_PT - 1] == 0;
    for (int i = 0; ok && i < SKEY_KEY_PT - 3; ++i) {
        uint8_t c = pt[2 + i];
        ok = i < n ? (c > 0x20 && c < 0x7f) : c == 0;
    }
    if (!ok) {
        wipe(pt, sizeof pt);
        t_abort(t, SKEY_E_BAD_KEY);
        return;
    }
    memcpy(t->key, pt + 2, (size_t)n);
    t->key[n] = '\0';
    t->meshCh = pt[1];
    wipe(pt, sizeof pt);
    wipe(t->kKey, sizeof t->kKey);
    skey_key_fp(t->key, t->fp);
    t->state = SKEY_T_ASK;
    t->askAt = now;
    t_ack(t);
}

void skey_take_radio(skey_taker_t *t, const uint8_t *f, int len, int rssi, uint32_t now)
{
    frame_t p;
    (void)rssi;
    if (t->state < SKEY_T_OFFER || t->state == SKEY_T_DONE || !parse(f, len, &p) || memcmp(p.sid, t->sid, 4)) return;
    bool ours = !memcmp(p.tid, t->tid, 4);
    switch (p.type) {
    case SKEY_M_OFFER:
        if (t->state == SKEY_T_OFFER && put_piece(t->offer, SKEY_OFFER_LEN, &t->offerHave, &p) && complete(t->offerHave, SKEY_OFFER_LEN))
            t_offer(t, now);
        break;
    case SKEY_M_CONF:
        /* the giver answered another board: stop it before its button does anything */
        if (!ours) t_abort(t, SKEY_E_STRANGER);
        else if (t->state == SKEY_T_HELLO && put_piece(t->conf, SKEY_CONF_LEN, &t->confHave, &p) && complete(t->confHave, SKEY_CONF_LEN))
            t_conf(t);
        break;
    case SKEY_M_KEY:
        if (!ours) t_abort(t, SKEY_E_LEAKED);
        else if (t->state == SKEY_T_KEY) t_key(t, &p, now);
        else if (t->state == SKEY_T_ASK) t_ack(t);   /* our ACK was lost: again */
        break;
    case SKEY_M_ABORT:
        if (ours || !memcmp(p.tid, k_zero4, 4)) t_end(t, SKEY_E_ABORTED);
        break;
    }
}

void skey_take_tick(skey_taker_t *t, uint32_t now)
{
    if (t->state == SKEY_T_IDLE || t->state == SKEY_T_DONE) return;
    if (t->state == SKEY_T_ASK ? now - t->askAt >= SKEY_ASK_MS : now - t->t0 >= SKEY_SESSION_MS) {
        t_abort(t, SKEY_E_TIMEOUT);
        return;
    }
    if (t->state != SKEY_T_HELLO) return;
    if (t->giverHears && t->beeps < SKEY_BEEPS && (int32_t)(now - t->nextBeep) >= 0) {
        if (t->io.beep) t->io.beep(t->io.ctx, t->take);
        t->beeps++;
        t->nextBeep = now + SKEY_REBEEP_MS;
    }
    if ((int32_t)(now - t->nextSend) >= 0) {
        t->nextSend = now + SKEY_PACE_MS;
        send_piece(&t->io, SKEY_M_HELLO, t->sid, t->tid, t->hello, SKEY_HELLO_LEN, t->cursor++ % pieces(SKEY_HELLO_LEN));
    }
}

bool skey_take_press(const skey_taker_t *t)
{
    return t->state == SKEY_T_KEY && !t->giverHears;
}

bool skey_take_accept(skey_taker_t *t, char key[SKEY_KEY_PT - 2], int *meshCh)
{
    if (t->state != SKEY_T_ASK) return false;
    memcpy(key, t->key, sizeof t->key);
    if (meshCh) *meshCh = t->meshCh;
    t_end(t, SKEY_E_TAKEN);
    return true;
}

void skey_take_decline(skey_taker_t *t)
{
    t_abort(t, SKEY_E_DECLINED);
}

void skey_take_stop(skey_taker_t *t)
{
    t_abort(t, SKEY_E_STOPPED);
    t_wipe(t);
}

/* --------------------------------------------------------------------------------------------- */

void skey_key_fp(const char *key, char out[9])
{
    static const char hex[] = "0123456789ABCDEF";
    uint8_t buf[13 + 64], h[32];
    size_t n = key ? strlen(key) : 0;
    if (n > 64) n = 64;
    memcpy(buf, "OUISPY-KEY-FP", 13);
    if (n) memcpy(buf + 13, key, n);
    chat_sha256(h, buf, 13 + n);
    wipe(buf, sizeof buf);
    for (int i = 0; i < 4; ++i) {
        out[2 * i] = hex[h[i] >> 4];
        out[2 * i + 1] = hex[h[i] & 15];
    }
    out[8] = '\0';
}

const char *skey_end_name(int end)
{
    static const char *const names[] = { "going",          "given",          "taken",      "declined",
                                         "timed out",      "stopped",        "two givers", "two takers",
                                         "someone else answered", "the key went to another board", "aborted",
                                         "bad key exchange", "not a fleet key" };
    return end >= 0 && end < (int)(sizeof names / sizeof names[0]) ? names[end] : "?";
}
