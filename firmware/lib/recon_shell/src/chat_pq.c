/* chat_pq.c - a direct conversation's key made post-quantum, and vouched for post-quantum (chat_pq.h). */
#include "chat_pq.h"

#include "chat_crypto.h"
#include "ms_time.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define PASSES 2                 /* a round sends every piece twice */
#define CONFIRM_GAP_MS 150       /* the confirm's copies this far apart */
#define CONFIRM_AGAIN_MS 1000    /* the confirm again (the reply still coming, the key before still used) at most this often */
#define ID_ANSWER_MS 1000        /* this board's identity key to a board that asks for it at most this often */
#define ID_ALL ((uint8_t)((1u << CHAT_PQ_ID_N) - 1))
#define HDR0 ((uint8_t)(CHAT_WIRE_VER << 4 | CHAT_F_DM | CHAT_F_EXT))

static const char KEX_INFO[] = "ouispy-chat-kex-v2";
static const char CONFIRM_INFO[] = "ouispy-chat-kex-confirm-v2";
static const char DM_SALT[] = "ouispy-chat-dm-pq-v2";

/* An exchange's phases. Each ML-KEM step is a phase of its own: one a pass of the loop. */
enum {
    PH_ID = 1,     /* init: the other's identity key asked for (this board's own with the ask) */
    PH_KEYGEN,     /* init: the throwaway key pair */
    PH_ENCAPS,     /* init: ss_r to the other's identity key */
    PH_OFFER,      /* init: the offer's rounds, the reply coming in */
    PH_DECAPS_E,   /* init: the reply whole: ss_e opened with the throwaway key */
    PH_DECAPS_I,   /* init: ss_i opened with this board's identity key: the key taken, confirmed */
    PH_GATHER,     /* not init: the offer coming in */
    PH_DECAPS_R,   /* not init: the offer whole: ss_r opened with this board's identity key, once the other's is here */
    PH_ENCAPS_E,   /* not init: ss_e to the throwaway key */
    PH_ENCAPS_I,   /* not init: ss_i to the initiator's identity key: the key kept until it is confirmed */
    PH_REPLY,      /* not init: the reply's rounds */
};

static void wipe(void *p, size_t n)
{
    volatile uint8_t *v = (volatile uint8_t *)p;
    while (n--) *v++ = 0;
}

static void say(chat_pq_t *t, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static void say(chat_pq_t *t, const char *fmt, ...)
{
    if (!t->io.say) return;
    char line[140];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    t->io.say(t->io.ctx, line);
}

/* Every time here is set under 10 minutes ahead (ms_time.h: one long passed stays passed; a replaced
 * key's window, prevUntil, never opens again 24.8 days on). */
#define PQ_AHEAD_MAX 600000u
static bool later(uint32_t when, uint32_t now) { return ms_ahead(when, now, PQ_AHEAD_MAX); }

/* ms since at (0 for one taken from a later reading of the clock than now), right to 49.7 days (a
 * key in use since 25 days ago is old, not new) */
static uint32_t since(uint32_t now, uint32_t at) { return ms_since(now, at, PQ_AHEAD_MAX); }

static uint32_t le32(const uint8_t *b) { return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24; }

static void put32(uint8_t *b, uint32_t v)
{
    b[0] = (uint8_t)v;
    b[1] = (uint8_t)(v >> 8);
    b[2] = (uint8_t)(v >> 16);
    b[3] = (uint8_t)(v >> 24);
}

/* ---------------------------------------------------------------- keys */
void chat_pq_derive(uint8_t key[32], const uint8_t k0[32], const uint8_t ss[3][32], const uint8_t ini[3], const uint8_t rsp[3],
                    uint32_t kex, const uint8_t offer[CHAT_PQ_OFFER_LEN], const uint8_t reply[CHAT_PQ_REPLY_LEN], const uint8_t khI[32],
                    const uint8_t khR[32])
{
    uint8_t ikm[128], info[3 + 3 + 4 + 32], hh[128];
    memcpy(ikm, k0, 32);
    memcpy(ikm + 32, ss[0], 32);
    memcpy(ikm + 64, ss[1], 32);
    memcpy(ikm + 96, ss[2], 32);
    memcpy(info, ini, 3);
    memcpy(info + 3, rsp, 3);
    put32(info + 6, kex);
    /* the transcript: SHA-256(SHA-256(offer) || SHA-256(reply) || the initiator's identity key's hash || the other's) */
    chat_sha256(hh, offer, CHAT_PQ_OFFER_LEN);
    chat_sha256(hh + 32, reply, CHAT_PQ_REPLY_LEN);
    memcpy(hh + 64, khI, 32);
    memcpy(hh + 96, khR, 32);
    chat_sha256(info + 10, hh, sizeof hh);
    chat_hkdf(key, 32, (const uint8_t *)DM_SALT, (int)sizeof DM_SALT - 1, ikm, sizeof ikm, info, (int)sizeof info);
    wipe(ikm, sizeof ikm);
}

static void frame_key(uint8_t out[32], const uint8_t k0[32])
{
    chat_hmac_sha256(out, k0, 32, (const uint8_t *)KEX_INFO, sizeof KEX_INFO - 1);
}

static void confirm_key(uint8_t out[32], const uint8_t key[32])
{
    chat_hmac_sha256(out, key, 32, (const uint8_t *)CONFIRM_INFO, sizeof CONFIRM_INFO - 1);
}

/* sender || exchange || type and piece || salt: the salt's 32 random bits make each frame's its own */
static void nonce_of(uint8_t n[12], const uint8_t sender[3], const uint8_t *frame)
{
    memcpy(n, sender, 3);
    memcpy(n + 3, frame + 1, 4);
    n[7] = (uint8_t)(frame[CHAT_PQ_HEAD - 3] << 4 | (frame[CHAT_PQ_HEAD - 2] & 0x0F));
    memcpy(n + 8, frame + CHAT_HDR_LEN + CHAT_EXT_LEN, CHAT_SALT_LEN);
}

static int build(uint8_t *out, const uint8_t self[3], const uint8_t to[3], uint32_t kex, int type, int idx, int n, const uint8_t *data,
                 int len, const uint8_t key[32])
{
    out[0] = HDR0;
    put32(out + 1, kex);
    memcpy(out + 5, to, 3);
    out[8] = CHAT_X_KEX | CHAT_X_SEAL;
    out[9] = 0;
    chat_random(out + 10, CHAT_SALT_LEN);
    out[14] = (uint8_t)type;
    out[15] = (uint8_t)idx;
    out[16] = (uint8_t)n;
    uint8_t nonce[12];
    nonce_of(nonce, self, out);
    if (!chat_gcm_seal(key, nonce, out, CHAT_PQ_HEAD, data, (size_t)len, out + CHAT_PQ_HEAD, out + CHAT_PQ_HEAD + len, CHAT_TAG_LEN))
        return 0;
    return CHAT_PQ_HEAD + len + CHAT_TAG_LEN;
}

/* A type's bytes in all (0: not a type in pieces). */
static int total_of(int type)
{
    switch (type) {
    case CHAT_PQ_OFFER: return CHAT_PQ_OFFER_LEN;
    case CHAT_PQ_REPLY: return CHAT_PQ_REPLY_LEN;
    case CHAT_PQ_ID:
    case CHAT_PQ_ID_ASK: return MLKEM768_EK;
    default: return 0;
    }
}

/* Piece idx of n of a frame of type: its length (0: not one of that type's). */
static int piece_len(int type, int idx, int n)
{
    if (type == CHAT_PQ_CONFIRM) return n == 1 && idx == 0 ? 4 : 0;
    if (type == CHAT_PQ_HAVE) return n == 1 && idx == 0 ? CHAT_PQ_HAVE_LEN : 0;
    int total = total_of(type);
    if (!total || n != (total + CHAT_PQ_PIECE - 1) / CHAT_PQ_PIECE || idx < 0 || idx >= n) return 0;
    return idx < n - 1 ? CHAT_PQ_PIECE : total - CHAT_PQ_PIECE * (n - 1);
}

int chat_pq_frame(uint8_t out[CHAT_PQ_FRAME_MAX], const uint8_t self[3], const uint8_t to[3], const uint8_t k0[32], uint32_t kex, int type,
                  int idx, int n, const uint8_t *data, int len)
{
    if (type == CHAT_PQ_CONFIRM || piece_len(type, idx, n) != len) return 0;
    uint8_t fk[32];
    frame_key(fk, k0);
    int fl = build(out, self, to, kex, type, idx, n, data, len, fk);
    wipe(fk, sizeof fk);
    return fl;
}

/* ---------------------------------------------------------------- tables */
static chat_pq_peer_t *peer_find(chat_pq_t *t, const uint8_t id[3])
{
    for (int i = 0; i < CHAT_PQ_PEERS; ++i)
        if (t->peers[i].used && memcmp(t->peers[i].id, id, 3) == 0) return &t->peers[i];
    return NULL;
}

static chat_pq_kex_t *kex_of(chat_pq_t *t, const uint8_t peer[3])
{
    for (int i = 0; i < CHAT_PQ_SLOTS; ++i)
        if (t->kex[i].used && memcmp(t->kex[i].peer, peer, 3) == 0) return &t->kex[i];
    return NULL;
}

static void slot_free(chat_pq_kex_t *k) { wipe(k, sizeof *k); }

/* A free place for an exchange (none: all busy, the caller tries again later; one never pushes
 * another out, or none might ever end). */
static chat_pq_kex_t *slot_new(chat_pq_t *t)
{
    for (int i = 0; i < CHAT_PQ_SLOTS; ++i)
        if (!t->kex[i].used) {
            slot_free(&t->kex[i]);
            return &t->kex[i];
        }
    return NULL;
}

static void conf_drop(chat_pq_t *t, const uint8_t peer[3])
{
    for (int i = 0; i < CHAT_PQ_SLOTS; ++i)
        if (t->conf[i].left && memcmp(t->conf[i].peer, peer, 3) == 0) wipe(&t->conf[i], sizeof t->conf[i]);
}

static void idtx_drop(chat_pq_t *t, const uint8_t peer[3])
{
    for (int i = 0; i < CHAT_PQ_SLOTS; ++i)
        if (t->idtx[i].used && memcmp(t->idtx[i].peer, peer, 3) == 0) wipe(&t->idtx[i], sizeof t->idtx[i]);
}

/* Peer's place, made when it has none (pushed out for it, when all are taken: one with no key and
 * nothing known of it, else one with no key, else the first). */
static chat_pq_peer_t *peer_get(chat_pq_t *t, const uint8_t id[3])
{
    chat_pq_peer_t *p = peer_find(t, id), *pick = NULL;
    if (p) return p;
    for (int i = 0; i < CHAT_PQ_PEERS && !pick; ++i)
        if (!t->peers[i].used) pick = &t->peers[i];
    for (int i = 0; i < CHAT_PQ_PEERS && !pick; ++i)
        if (!t->peers[i].hasCur && !t->peers[i].hasPend && !t->peers[i].capable) pick = &t->peers[i];
    for (int i = 0; i < CHAT_PQ_PEERS && !pick; ++i)
        if (!t->peers[i].hasCur && !t->peers[i].hasPend) pick = &t->peers[i];
    if (!pick) pick = &t->peers[0];
    if (pick->used) {
        chat_pq_kex_t *k = kex_of(t, pick->id);
        if (k) slot_free(k);
        conf_drop(t, pick->id);
        idtx_drop(t, pick->id);
    }
    wipe(pick, sizeof *pick);
    memcpy(pick->id, id, 3);
    pick->used = true;
    pick->capable = t->io.known && t->io.known(t->io.ctx, id);
    return pick;
}

int chat_pq_state(const chat_pq_t *t, const uint8_t peer[3], uint32_t now)
{
    (void)now;
    chat_pq_t *w = (chat_pq_t *)t;
    const chat_pq_peer_t *p = peer_find(w, peer);
    if (p && p->hasCur) return CHAT_PQ_UP;
    if (kex_of(w, peer) || (p && p->hasPend)) return CHAT_PQ_MAKING;
    if (p && p->silent) return CHAT_PQ_SILENT;
    return CHAT_PQ_NONE;
}

const char *chat_pq_state_name(int state)
{
    return state == CHAT_PQ_UP ? "up" : state == CHAT_PQ_SILENT ? "silent" : state == CHAT_PQ_MAKING ? "making" : "none";
}

static void changed(chat_pq_t *t, const chat_pq_peer_t *p, uint32_t now)
{
    if (t->io.changed) t->io.changed(t->io.ctx, p->id, chat_pq_state(t, p->id, now), p->capable);
}

bool chat_pq_busy(const chat_pq_t *t)
{
    for (int i = 0; i < CHAT_PQ_SLOTS; ++i)
        if (t->kex[i].used || t->conf[i].left || t->idtx[i].used) return true;
    return false;
}

/* ---------------------------------------------------------------- identity keys */
/* The hash kept for p's identity key: 1, 0 not known yet (the host asks for its KEY), -1 its board
 * said its X25519 key alone (from before identity keys). */
static int kh_of(chat_pq_t *t, const uint8_t id[3], uint8_t kh[32])
{
    return t->io.kh ? t->io.kh(t->io.ctx, id, kh) : 0;
}

/* p's identity key whole, and its hash the one kept for it: true. A whole one whose hash is not is
 * dropped (made up, or pieces of two: the next comes whole); one taken before the board's keys
 * changed (a change trusted) is not its any more. */
static bool id_ready(chat_pq_t *t, chat_pq_peer_t *p)
{
    uint8_t kh[32], h[32];
    if (kh_of(t, p->id, kh) != 1) return false;
    if (p->idOk) {
        if (memcmp(p->idKh, kh, 32) == 0) return true;
        p->idOk = false;
        p->idHave = 0;
    }
    if (p->idHave != ID_ALL) return false;
    chat_sha256(h, p->idk, MLKEM768_EK);
    if (memcmp(h, kh, 32) != 0) {
        p->idHave = 0;
        t->idsBad++;
        say(t, "pq %02X%02X%02X: an identity key not the one its KEY said: dropped", p->id[0], p->id[1], p->id[2]);
        return false;
    }
    memcpy(p->idKh, kh, 32);
    p->idOk = true;
    t->idsIn++;
    say(t, "pq %02X%02X%02X: its identity key here", p->id[0], p->id[1], p->id[2]);
    return true;
}

static void id_piece(chat_pq_peer_t *p, int idx, const uint8_t *data, int len)
{
    if (p->idOk || ((p->idHave >> idx) & 1)) return;   /* taken already, or a copy */
    memcpy(p->idk + idx * CHAT_PQ_PIECE, data, (size_t)len);
    p->idHave |= (uint8_t)(1u << idx);
}

/* This board's identity key to peer (ID, or ID_ASK: the peer's asked for with it), unless it is on
 * its way to it already (an ask then stays one). False: no place now. */
static bool idtx_queue(chat_pq_t *t, const uint8_t peer[3], int type, uint32_t now)
{
    chat_pq_peer_t *p = peer_find(t, peer);
    chat_pq_idtx_t *j = NULL;
    for (int i = 0; i < CHAT_PQ_SLOTS; ++i)
        if (t->idtx[i].used && memcmp(t->idtx[i].peer, peer, 3) == 0) {
            j = &t->idtx[i];
            if (type == CHAT_PQ_ID_ASK) j->type = CHAT_PQ_ID_ASK;   /* (its pieces from here on ask) */
            if (j->want) {   /* only some again (a HAVE's): the whole now */
                j->want = 0;
                j->cursor = 0;
                if (p) {
                    p->idTxAt = ms_stamp(now);
                    p->idResends = 0;
                }
            }
            if (p) p->idTxType = j->type;
            return true;
        }
    for (int i = 0; i < CHAT_PQ_SLOTS && !j; ++i)
        if (!t->idtx[i].used) j = &t->idtx[i];
    if (!j) return false;
    wipe(j, sizeof *j);
    j->used = true;
    memcpy(j->peer, peer, 3);
    j->type = (uint8_t)type;
    do chat_random((uint8_t *)&j->rid, sizeof j->rid);
    while (!j->rid);
    j->nextAt = now;
    if (p) {   /* (a HAVE for it, under its id, gets its missing pieces again) */
        p->idTxRid = j->rid;
        p->idTxType = j->type;
        p->idTxAt = ms_stamp(now);
        p->idResends = 0;
    }
    return true;
}

/* p's HAVE for this board's identity key (the ID under rid): the pieces it lacks again, twice each, at
 * once (an ID still going: only those, from here on). False: not this board's last ID to it, too late
 * or too often (a HAVE played back), or no place now. */
static bool idtx_again(chat_pq_t *t, chat_pq_peer_t *p, uint32_t rid, uint8_t have, uint32_t now)
{
    uint8_t miss = (uint8_t)(ID_ALL & ~have);
    if (!t->hasId || !miss || !p->idTxRid || rid != p->idTxRid || since(now, p->idTxAt) > CHAT_PQ_ID_RESEND_MS ||
        p->idResends >= CHAT_PQ_RESENDS || (p->idResAt && since(now, p->idResAt) < CHAT_PQ_HAVE_AGAIN_MS / 2))
        return false;
    chat_pq_idtx_t *j = NULL;
    for (int i = 0; i < CHAT_PQ_SLOTS && !j; ++i)
        if (t->idtx[i].used && memcmp(t->idtx[i].peer, p->id, 3) == 0) j = &t->idtx[i];
    for (int i = 0; i < CHAT_PQ_SLOTS && !j; ++i)
        if (!t->idtx[i].used) {
            j = &t->idtx[i];
            wipe(j, sizeof *j);
            j->used = true;
            memcpy(j->peer, p->id, 3);
            j->type = p->idTxType ? p->idTxType : (uint8_t)CHAT_PQ_ID;
            j->rid = rid;
        }
    if (!j) return false;
    j->want = miss;
    j->cursor = 0;
    j->nextAt = now;
    p->idResAt = ms_stamp(now);
    p->idResends++;
    t->again++;
    say(t, "pq %02X%02X%02X: %d pieces of this board's identity key again (its HAVE)", p->id[0], p->id[1], p->id[2], __builtin_popcount(miss));
    return true;
}

static void idtx_send(chat_pq_t *t, chat_pq_idtx_t *j, uint32_t now)
{
    if (later(j->nextAt, now)) return;
    while (j->want && j->cursor < PASSES * CHAT_PQ_ID_N && !((j->want >> (j->cursor % CHAT_PQ_ID_N)) & 1)) j->cursor++;   /* (only what it lacks) */
    if (j->cursor >= PASSES * CHAT_PQ_ID_N) {
        wipe(j, sizeof *j);
        return;
    }
    uint8_t k0[32], f[CHAT_PQ_FRAME_MAX];
    if (t->io.k0(t->io.ctx, j->peer, k0, false) != 1) {   /* (its board's key gone meanwhile: nothing to seal under) */
        wipe(j, sizeof *j);
        return;
    }
    int idx = j->cursor % CHAT_PQ_ID_N;
    int fl = chat_pq_frame(f, t->self, j->peer, k0, j->rid, j->type, idx, CHAT_PQ_ID_N, t->idEk + idx * CHAT_PQ_PIECE,
                           piece_len(j->type, idx, CHAT_PQ_ID_N));
    wipe(k0, sizeof k0);
    if (!fl || !t->io.send(t->io.ctx, j->peer, f, fl)) return;   /* the mesh's queue full: the next pass */
    t->sent++;
    j->cursor++;
    j->nextAt = now + CHAT_PQ_GAP_MS;
}

/* ---------------------------------------------------------------- the host's */
void chat_pq_init(chat_pq_t *t, const chat_pq_io_t *io, const uint8_t self[3])
{
    t->io = *io;
    memcpy(t->self, self, 3);
}

void chat_pq_set_identity(chat_pq_t *t, const uint8_t seed[MLKEM768_SEED])
{
    mlkem768_keypair(t->idEk, t->idDk, seed, &t->work);
    chat_sha256(t->idKh, t->idEk, MLKEM768_EK);
    t->hasId = true;
}

const uint8_t *chat_pq_identity_hash(const chat_pq_t *t) { return t->hasId ? t->idKh : NULL; }

void chat_pq_set_capable(chat_pq_t *t, const uint8_t peer[3], bool capable)
{
    chat_pq_peer_t *p = capable ? peer_get(t, peer) : peer_find(t, peer);
    if (p) p->capable = capable;
}

bool chat_pq_capable(const chat_pq_t *t, const uint8_t peer[3])
{
    const chat_pq_peer_t *p = peer_find((chat_pq_t *)t, peer);
    return p && p->capable;
}

bool chat_pq_has_identity(const chat_pq_t *t, const uint8_t peer[3])
{
    const chat_pq_peer_t *p = peer_find((chat_pq_t *)t, peer);
    return p && p->idOk;
}

void chat_pq_identity_heard(chat_pq_t *t, const uint8_t peer[3], uint32_t now)
{
    chat_pq_peer_t *p = peer_find(t, peer);
    if (!p) return;
    bool was = p->silent;
    p->silent = false;
    p->fails = 0;
    p->lastTry = 0;
    p->wantAt = 0;
    p->idOk = false;   /* (one taken before is checked again against the hash now kept) */
    p->idHave = 0;
    if (was) changed(t, p, now);
}

void chat_pq_forget(chat_pq_t *t, const uint8_t peer[3])
{
    chat_pq_kex_t *k = kex_of(t, peer);
    if (k) slot_free(k);
    conf_drop(t, peer);
    idtx_drop(t, peer);
    chat_pq_peer_t *p = peer_find(t, peer);
    if (p) wipe(p, sizeof *p);
}

/* ---------------------------------------------------------------- exchanges */
static void round_start(chat_pq_kex_t *k, uint32_t now)
{
    k->roundAt = ms_stamp(now);
    k->rounds++;
    k->cursor = 0;
    k->want = 0;   /* (a round: all of it) */
    k->nextAt = now;
}

/* The pause after a try before the next: something waiting for it, CHAT_PQ_AGAIN_MS; behind the
 * scenes (ahead of time, a key made new), doubled by each exchange given up in a row. */
static uint32_t pause_of(const chat_pq_peer_t *p, bool urgent)
{
    uint32_t ms = CHAT_PQ_AGAIN_MS;
    for (int i = 0; !urgent && i < p->fails && ms < CHAT_PQ_BACKOFF_MS; ++i) ms *= 2;
    return ms < CHAT_PQ_BACKOFF_MS ? ms : CHAT_PQ_BACKOFF_MS;
}

/* The other's identity key asked for (this board's own with the ask). */
static void id_ask(chat_pq_t *t, chat_pq_peer_t *p, uint32_t now)
{
    if (idtx_queue(t, p->id, CHAT_PQ_ID_ASK, now)) p->idAskAt = ms_stamp(now);
}

/* An exchange begun with p, unless one is on its way, its pause is not over or no place is free. */
static void start(chat_pq_t *t, chat_pq_peer_t *p, uint32_t now, bool urgent)
{
    if (!t->hasId || kex_of(t, p->id)) return;
    if (p->lastTry && since(now, p->lastTry) < pause_of(p, urgent)) return;
    uint8_t k0[32], kh[32];
    if (t->io.k0(t->io.ctx, p->id, k0, false) != 1) return;   /* its board's key not here: the host asked for it */
    wipe(k0, sizeof k0);
    int kr = kh_of(t, p->id, kh);
    if (kr != 1) {
        if (kr < 0 && !p->silent) {   /* a board from before identity keys: nothing ever goes to it */
            p->silent = true;
            say(t, "pq %02X%02X%02X: no identity key (firmware from before): nothing goes to it", p->id[0], p->id[1], p->id[2]);
            changed(t, p, now);
        }
        return;   /* (not known yet: the host asked for its KEY) */
    }
    chat_pq_kex_t *k = slot_new(t);
    if (!k) return;
    k->used = true;
    k->init = true;
    memcpy(k->peer, p->id, 3);
    do chat_random((uint8_t *)&k->kex, sizeof k->kex);
    while (!k->kex || k->kex == p->curKex || k->kex == p->pendKex);
    k->startedAt = ms_stamp(now);
    p->lastTry = ms_stamp(now);
    if (id_ready(t, p)) {
        k->phase = PH_KEYGEN;
    } else {
        k->phase = PH_ID;
        round_start(k, now);
        id_ask(t, p, now);
    }
    say(t, "pq %02X%02X%02X: exchange %08lX begun%s", p->id[0], p->id[1], p->id[2], (unsigned long)k->kex,
        k->phase == PH_ID ? " (its identity key asked for)" : "");
    changed(t, p, now);
}

/* k's next frame (its offer's or its reply's), when its time has come. */
static void send_next(chat_pq_t *t, chat_pq_kex_t *k, uint32_t now)
{
    int n = k->init ? CHAT_PQ_OFFER_N : CHAT_PQ_REPLY_N, type = k->init ? CHAT_PQ_OFFER : CHAT_PQ_REPLY;
    while (k->want && k->cursor < PASSES * n && !((k->want >> (k->cursor % n)) & 1)) k->cursor++;   /* (only what the other lacks) */
    if (k->cursor >= PASSES * n || later(k->nextAt, now)) return;
    uint8_t k0[32], f[CHAT_PQ_FRAME_MAX];
    if (t->io.k0(t->io.ctx, k->peer, k0, false) != 1) return;
    int idx = k->cursor % n;
    const uint8_t *data = (k->init ? k->offer : k->reply) + idx * CHAT_PQ_PIECE;
    int fl = chat_pq_frame(f, t->self, k->peer, k0, k->kex, type, idx, n, data, piece_len(type, idx, n));
    wipe(k0, sizeof k0);
    if (!fl || !t->io.send(t->io.ctx, k->peer, f, fl)) return;   /* the mesh's queue full: the next pass */
    t->sent++;
    k->cursor++;
    k->nextAt = now + CHAT_PQ_GAP_MS;
}

/* p's confirm (this board began cur's exchange) on its way: CHAT_PQ_CONFIRMS copies. */
static void confirm_queue(chat_pq_t *t, chat_pq_peer_t *p, uint32_t now)
{
    chat_pq_confirm_t *c = NULL;
    for (int i = 0; i < CHAT_PQ_SLOTS && !c; ++i)
        if (t->conf[i].left && memcmp(t->conf[i].peer, p->id, 3) == 0) c = &t->conf[i];
    for (int i = 0; i < CHAT_PQ_SLOTS && !c; ++i)
        if (!t->conf[i].left) c = &t->conf[i];
    if (!c) c = &t->conf[0];
    uint8_t ck[32], data[4];
    put32(data, p->curKex);
    confirm_key(ck, p->cur);
    int len = build(c->frame, t->self, p->id, p->curKex, CHAT_PQ_CONFIRM, 0, 1, data, 4, ck);
    wipe(ck, sizeof ck);
    memcpy(c->peer, p->id, 3);
    c->len = (uint8_t)len;
    c->left = len ? CHAT_PQ_CONFIRMS : 0;
    c->nextAt = now;
    p->confAt = ms_stamp(now);
}

static void take_key(chat_pq_t *t, chat_pq_peer_t *p, const uint8_t key[32], uint32_t kex, bool init, uint32_t now)
{
    if (p->hasCur) {
        memcpy(p->prev, p->cur, 32);
        p->prevUntil = (now + CHAT_PQ_PREV_MS) | 1;
    }
    memcpy(p->cur, key, 32);
    p->hasCur = true;
    p->curKex = kex;
    p->curInit = init;
    p->curAt = ms_stamp(now);
    p->uses = 0;
    p->silent = false;
    p->fails = 0;
    p->wantAt = 0;
    p->capable = true;
    t->made++;
}

static void give_up(chat_pq_t *t, chat_pq_kex_t *k, chat_pq_peer_t *p, uint32_t now)
{
    bool answer = k->replied || k->heard;
    say(t, "pq %02X%02X%02X: exchange %08lX given up%s", k->peer[0], k->peer[1], k->peer[2], (unsigned long)k->kex,
        k->init && !answer ? " (no answer)" : "");
    if (k->init) {
        if (!answer) p->silent = true;   /* away, or a board from before ML-KEM */
        if (p->fails < 255) p->fails++;
        t->failed++;
    }
    slot_free(k);   /* (a reply's key, never confirmed, is kept: the other's first frame under it confirms it) */
    changed(t, p, now);
}

static void promote(chat_pq_t *t, chat_pq_peer_t *p, uint32_t now)
{
    uint32_t kex = p->pendKex;
    uint8_t key[32];
    memcpy(key, p->pend, 32);
    wipe(p->pend, sizeof p->pend);
    p->hasPend = false;
    take_key(t, p, key, kex, false, now);
    wipe(key, sizeof key);
    p->idGiven = true;   /* (it made the same key: ss_r went to this board's identity key) */
    chat_pq_kex_t *k = kex_of(t, p->id);
    if (k && !k->init && k->kex == kex) slot_free(k);
    say(t, "pq %02X%02X%02X: key confirmed (exchange %08lX)", p->id[0], p->id[1], p->id[2], (unsigned long)kex);
    changed(t, p, now);
}

static bool answered(const chat_pq_peer_t *p, uint32_t kex)
{
    for (int i = 0; i < 4; ++i)
        if (p->done[i] == kex) return true;
    return p->hasCur && p->curKex == kex;
}

static void offer_piece(chat_pq_t *t, chat_pq_peer_t *p, chat_pq_kex_t *k, uint32_t kex, int idx, const uint8_t *data, int len,
                        uint32_t now)
{
    if (!t->hasId) return;   /* (no identity key here: nothing answered) */
    if (answered(p, kex) && !(k && !k->init && k->kex == kex)) return;   /* made already: a late copy, or one played back */
    if (k && k->init) {
        if (memcmp(t->self, p->id, 3) < 0) return;   /* both began at once: the lower id's offer stands ... */
        slot_free(k);                                /* ... and the other answers it */
        k = NULL;
    }
    if (k && k->kex != kex) {   /* a newer offer: the one before is gone (its key never confirmed) */
        if (p->hasPend && p->pendKex == k->kex) {
            wipe(p->pend, sizeof p->pend);
            p->hasPend = false;
        }
        slot_free(k);
        k = NULL;
    }
    if (!k) {
        k = slot_new(t);
        if (!k) return;   /* all busy: its next round */
        k->used = true;
        memcpy(k->peer, p->id, 3);
        k->kex = kex;
        k->startedAt = ms_stamp(now);
        k->phase = PH_GATHER;
        round_start(k, now);   /* (an offer that never comes whole is given up as a reply is) */
    }
    if (k->phase != PH_GATHER) {   /* whole already; replying: the offer again means the reply is not there yet */
        if (k->phase == PH_REPLY && k->cursor >= PASSES * CHAT_PQ_REPLY_N && since(now, k->roundAt) >= CHAT_PQ_ROUND_MS / 3)
            round_start(k, now);
        return;
    }
    if (!((k->have >> idx) & 1)) k->haveTries = 0;   /* (a new piece: its HAVEs anew) */
    k->inAt = ms_stamp(now);
    memcpy(k->offer + idx * CHAT_PQ_PIECE, data, (size_t)len);
    k->have |= (uint16_t)(1u << idx);
    if (k->have == (1u << CHAT_PQ_OFFER_N) - 1) {
        k->phase = PH_DECAPS_R;
        k->rounds = 0;   /* (from here: the asks for its identity key, if it is not here) */
        k->roundAt = ms_stamp(now);
    }
}

static void reply_piece(chat_pq_t *t, chat_pq_peer_t *p, chat_pq_kex_t *k, uint32_t kex, int idx, const uint8_t *data, int len,
                        uint32_t now)
{
    if (k && k->init && k->kex == kex) {
        if (k->phase != PH_OFFER) return;
        if (!((k->have >> idx) & 1)) k->haveTries = 0;
        k->inAt = ms_stamp(now);
        memcpy(k->reply + idx * CHAT_PQ_PIECE, data, (size_t)len);
        k->have |= (uint16_t)(1u << idx);
        k->replied = true;   /* (the offer is there: no more of it) */
        if (k->have == (1u << CHAT_PQ_REPLY_N) - 1) k->phase = PH_DECAPS_E;
        return;
    }
    /* the reply to an exchange this board ended: its confirm did not get there */
    if (p->hasCur && p->curInit && p->curKex == kex && since(now, p->confAt) >= CONFIRM_AGAIN_MS) confirm_queue(t, p, now);
}

/* A HAVE to peer: which pieces of what (OFFER, REPLY or ID) are in here, under id (the exchange's, or
 * the ID's they came under). */
static bool have_send(chat_pq_t *t, const uint8_t peer[3], uint32_t id, int what, uint16_t have)
{
    uint8_t k0[32], f[CHAT_PQ_FRAME_MAX], d[CHAT_PQ_HAVE_LEN] = { (uint8_t)what, 0, (uint8_t)have, (uint8_t)(have >> 8) };
    if (t->io.k0(t->io.ctx, peer, k0, false) != 1) return false;
    int fl = chat_pq_frame(f, t->self, peer, k0, id, CHAT_PQ_HAVE, 0, 1, d, CHAT_PQ_HAVE_LEN);
    wipe(k0, sizeof k0);
    if (!fl || !t->io.send(t->io.ctx, peer, f, fl)) return false;   /* (the mesh's queue full: the next pass) */
    t->sent++;
    t->haves++;
    int n = what == CHAT_PQ_ID ? CHAT_PQ_ID_N : what == CHAT_PQ_OFFER ? CHAT_PQ_OFFER_N : CHAT_PQ_REPLY_N;
    say(t, "pq %02X%02X%02X: HAVE for its %s: %d of %d pieces", peer[0], peer[1], peer[2],
        what == CHAT_PQ_ID ? "identity key" : what == CHAT_PQ_OFFER ? "offer" : "reply", __builtin_popcount(have), n);
    return true;
}

/* Something coming in pieces (have of all, its last piece in at inAt): a HAVE for it due now? */
static bool have_due(uint16_t have, uint16_t all, uint32_t inAt, uint32_t haveAt, uint8_t tries, uint32_t now)
{
    return have && have != all && inAt && since(now, inAt) >= CHAT_PQ_HAVE_QUIET_MS && tries < CHAT_PQ_HAVE_TRIES &&
           (!haveAt || since(now, haveAt) >= CHAT_PQ_HAVE_AGAIN_MS);
}

/* p's HAVE (d) for what this board sends it, under id: the pieces it lacks again, at once. Only for
 * what is on its way now (this exchange's offer before the reply, its reply before the confirm, this
 * board's last ID), and CHAT_PQ_RESENDS times at most (one played back changes nothing more). */
static void have_in(chat_pq_t *t, chat_pq_peer_t *p, chat_pq_kex_t *k, uint32_t id, const uint8_t d[CHAT_PQ_HAVE_LEN], uint32_t now)
{
    uint16_t have = (uint16_t)(d[2] | d[3] << 8);
    if (d[0] == CHAT_PQ_ID) {
        idtx_again(t, p, id, (uint8_t)have, now);
        return;
    }
    if (d[0] != CHAT_PQ_OFFER && d[0] != CHAT_PQ_REPLY) return;
    bool offer = d[0] == CHAT_PQ_OFFER;
    if (!k || k->kex != id || k->init != offer) return;
    if (offer ? (k->phase != PH_OFFER || k->replied) : (k->phase != PH_REPLY)) return;
    int n = offer ? CHAT_PQ_OFFER_N : CHAT_PQ_REPLY_N;
    uint16_t miss = (uint16_t)(((1u << n) - 1) & ~have);
    if (!miss) {   /* all there: the rest of this pass is not needed */
        k->cursor = (uint8_t)(PASSES * n);
        return;
    }
    if (k->resends >= CHAT_PQ_RESENDS || (k->want == miss && k->cursor < PASSES * n)) return;   /* (those on their way already) */
    k->want = miss;
    k->cursor = 0;
    k->nextAt = now;
    k->roundAt = ms_stamp(now);   /* (its next round from now: these may be all it needs) */
    k->resends++;
    t->again++;
    say(t, "pq %02X%02X%02X: %d pieces of the %s again (its HAVE)", p->id[0], p->id[1], p->id[2], __builtin_popcount(miss), offer ? "offer" : "reply");
}

void chat_pq_in(chat_pq_t *t, const uint8_t from[3], const uint8_t *in, int len, uint32_t now)
{
    if (len < CHAT_PQ_HEAD + 1 + CHAT_TAG_LEN || len > CHAT_PQ_FRAME_MAX) return;
    if (in[0] != HDR0 || in[8] != (CHAT_X_KEX | CHAT_X_SEAL) || in[9] != 0) return;
    if (memcmp(in + 5, t->self, 3) != 0 || memcmp(from, t->self, 3) == 0) return;
    int type = in[14], idx = in[15], n = in[16], dl = len - CHAT_PQ_HEAD - CHAT_TAG_LEN;
    if (piece_len(type, idx, n) != dl) return;
    uint32_t kex = le32(in + 1);
    uint8_t nonce[12], key[32], plain[CHAT_PQ_PIECE];
    nonce_of(nonce, from, in);
    if (type == CHAT_PQ_CONFIRM) {   /* sealed under a key made from the new one: only the other has it */
        chat_pq_peer_t *p = peer_find(t, from);
        if (!p || !p->hasPend || p->pendKex != kex) return;
        confirm_key(key, p->pend);
        bool ok = chat_gcm_open(key, nonce, in, CHAT_PQ_HEAD, in + CHAT_PQ_HEAD, 4, in + CHAT_PQ_HEAD + 4, CHAT_TAG_LEN, plain);
        wipe(key, sizeof key);
        if (ok) t->got++;
        if (ok && le32(plain) == kex) promote(t, p, now);
        return;
    }
    uint8_t k0[32];
    if (t->io.k0(t->io.ctx, from, k0, true) != 1) return;   /* its key not here (asked) or not now: its next round */
    frame_key(key, k0);
    wipe(k0, sizeof k0);
    bool ok = chat_gcm_open(key, nonce, in, CHAT_PQ_HEAD, in + CHAT_PQ_HEAD, (size_t)dl, in + CHAT_PQ_HEAD + dl, CHAT_TAG_LEN, plain);
    wipe(key, sizeof key);
    if (!ok) return;
    t->got++;
    chat_pq_peer_t *p = peer_get(t, from);
    p->fails = 0;   /* (it is there) */
    p->silent = false;
    if (!p->capable) {
        p->capable = true;
        if (!p->hasCur) p->lastTry = 0;   /* (a message for it need not wait out the pause) */
        say(t, "pq %02X%02X%02X: has ML-KEM", from[0], from[1], from[2]);
        changed(t, p, now);
    }
    chat_pq_kex_t *k = kex_of(t, from);
    if (k && k->init) k->heard = true;
    if (type == CHAT_PQ_HAVE) {
        have_in(t, p, k, kex, plain, now);
    } else if (type == CHAT_PQ_ID || type == CHAT_PQ_ID_ASK) {
        if (!p->idOk && !((p->idHave >> idx) & 1)) p->idHaveTries = 0;   /* (a new piece: its HAVEs anew) */
        p->idInAt = ms_stamp(now);
        p->idInRid = kex;
        id_piece(p, idx, plain, dl);
        if (type == CHAT_PQ_ID_ASK) {   /* it lacks this board's: given, once an ask (one played back: nothing) */
            bool seen = false;
            for (int i = 0; i < 4; ++i) seen |= p->asks[i] == kex;
            if (!seen) {
                p->idGiven = false;
                if (t->hasId && (!p->idAnsAt || since(now, p->idAnsAt) >= ID_ANSWER_MS) && idtx_queue(t, from, CHAT_PQ_ID, now)) {
                    p->idAnsAt = ms_stamp(now);
                    p->asks[p->askNext++ & 3] = kex;
                }
            }
        } else if (k && k->init && k->phase == PH_ID) {
            p->idGiven = true;   /* its answer to this board's ask, which had this board's own */
        }
    } else if (type == CHAT_PQ_OFFER) {
        offer_piece(t, p, k, kex, idx, plain, dl, now);
    } else {
        reply_piece(t, p, k, kex, idx, plain, dl, now);
    }
    wipe(plain, sizeof plain);
}

/* ---------------------------------------------------------------- sealing and opening */
int chat_pq_send_key(chat_pq_t *t, const uint8_t peer[3], uint32_t now, uint8_t key[32])
{
    chat_pq_peer_t *p = peer_get(t, peer);
    if (p->hasCur) {
        if (since(now, p->curAt) >= CHAT_PQ_REKEY_MS || p->uses >= CHAT_PQ_REKEY_USES) start(t, p, now, false);   /* a new one behind the scenes */
        if (p->uses < 0xFFFF) p->uses++;
        memcpy(key, p->cur, 32);
        return CHAT_PQ_UP;
    }
    start(t, p, now, true);   /* what is for it waits for its key (never K0 alone) */
    return 0;
}

void chat_pq_heard(chat_pq_t *t, const uint8_t peer[3], uint32_t now)
{
    if (memcmp(peer, t->self, 3) == 0) return;
    chat_pq_peer_t *p = peer_get(t, peer);
    if (p->heardAt && since(now, p->heardAt) >= CHAT_PQ_GONE_MS) {   /* back after a while: asked at once */
        p->fails = 0;
        p->lastTry = 0;
        p->wantAt = 0;
        p->silent = false;
    }
    p->heardAt = ms_stamp(now);
}

bool chat_pq_prekey(chat_pq_t *t, const uint8_t peer[3], uint32_t now)
{
    if (memcmp(peer, t->self, 3) == 0) return false;
    chat_pq_heard(t, peer, now);
    chat_pq_peer_t *p = peer_get(t, peer);
    if (p->hasCur || p->hasPend || kex_of(t, p->id)) {   /* a key, or one on its way */
        p->wantAt = 0;
        return false;
    }
    if (p->silent && !p->capable) return false;   /* asked, no answer: from before, or away (again once it restarts or is back) */
    if (!p->wantAt) p->wantAt = ms_stamp(now);
    if (memcmp(t->self, p->id, 3) > 0 && since(now, p->wantAt) < CHAT_PQ_DEFER_MS) return false;   /* the lower id begins */
    start(t, p, now, false);
    return kex_of(t, p->id) != NULL;
}

void chat_pq_restarted(chat_pq_t *t, const uint8_t peer[3], uint32_t now)
{
    chat_pq_peer_t *p = peer_find(t, peer);
    if (!p) return;
    bool had = p->hasCur || p->hasPend;
    wipe(p->cur, sizeof p->cur);
    wipe(p->pend, sizeof p->pend);
    wipe(p->prev, sizeof p->prev);
    p->hasCur = p->hasPend = false;
    p->curKex = p->pendKex = 0;
    p->prevUntil = 0;
    p->silent = false;   /* (it may run other firmware now: asked again) */
    p->fails = 0;
    p->lastTry = 0;      /* (no pause: a key at once) */
    p->wantAt = 0;
    p->idGiven = false;  /* (this board's identity key went with its RAM) */
    conf_drop(t, peer);
    chat_pq_kex_t *k = kex_of(t, peer);
    if (k && !k->init) slot_free(k);   /* its offer's throwaway key went with it: no reply of this board's can be used */
    say(t, "pq %02X%02X%02X: restarted, its keys gone", peer[0], peer[1], peer[2]);
    if (had) changed(t, p, now);
}

int chat_pq_open_keys(chat_pq_t *t, const uint8_t peer[3], uint32_t now, bool paced, uint8_t keys[4][32], uint8_t kinds[4])
{
    int n = 0;
    chat_pq_peer_t *p = peer_find(t, peer);
    if (p && p->hasCur) {
        memcpy(keys[n], p->cur, 32);
        kinds[n++] = CHAT_PQ_K_CUR;
    }
    if (p && p->hasPend) {
        memcpy(keys[n], p->pend, 32);
        kinds[n++] = CHAT_PQ_K_PEND;
    }
    if (p && p->prevUntil && later(p->prevUntil, now)) {
        memcpy(keys[n], p->prev, 32);
        kinds[n++] = CHAT_PQ_K_PREV;
    }
    int r = t->io.k0(t->io.ctx, peer, keys[n], paced);
    if (r < 0) return -1;   /* (K0 is worked out before any key of a conversation's own: none here yet) */
    if (r == 1) kinds[n++] = CHAT_PQ_K_ZERO;
    return n;
}

void chat_pq_opened(chat_pq_t *t, const uint8_t peer[3], uint8_t kind, uint32_t now)
{
    if (kind == CHAT_PQ_K_ZERO) return;   /* (refused by the host: a board from before ML-KEM) */
    chat_pq_peer_t *p = peer_find(t, peer);
    if (!p) return;
    p->fails = 0;
    if (kind == CHAT_PQ_K_PEND && p->hasPend) {
        promote(t, p, now);   /* the other's first frame under the new key: it has it (its confirm lost) */
    } else if (kind == CHAT_PQ_K_PREV) {
        /* it still seals under the key before: the confirm (this board's to give) again */
        if (p->hasCur && p->curInit && since(now, p->confAt) >= CONFIRM_AGAIN_MS) confirm_queue(t, p, now);
    }
}

void chat_pq_unopened(chat_pq_t *t, const uint8_t peer[3], uint32_t now)
{
    chat_pq_peer_t *p = peer_get(t, peer);
    if (p->capable) start(t, p, now, false);   /* it may have a key this board lost in a restart */
}

/* ---------------------------------------------------------------- time */
/* k's ML-KEM step (its phase is one): done, its next phase set. */
static void step(chat_pq_t *t, chat_pq_kex_t *k, chat_pq_peer_t *p, uint32_t now)
{
    uint8_t m[32], k0[32], key[32];
    switch (k->phase) {
    case PH_KEYGEN: {   /* the throwaway key pair: its public key the offer's first part */
        uint8_t seed[MLKEM768_SEED];
        chat_random(seed, sizeof seed);
        mlkem768_keypair(k->offer, k->dk, seed, &t->work);
        wipe(seed, sizeof seed);
        k->phase = PH_ENCAPS;
        return;
    }
    case PH_ENCAPS: {   /* ss_r to the other's identity key: the offer's second part */
        bool ok = id_ready(t, p);
        chat_random(m, sizeof m);
        ok = ok && mlkem768_encaps(k->offer + MLKEM768_EK, k->ss[1], p->idk, m, &t->work);
        wipe(m, sizeof m);
        if (!ok) {   /* (its identity key went, its board's keys changed meanwhile; or not a key) */
            p->idOk = false;
            p->idHave = 0;
            give_up(t, k, p, now);
            return;
        }
        k->phase = PH_OFFER;
        k->rounds = 0;
        k->have = 0;
        round_start(k, now);
        if (!p->idGiven) idtx_queue(t, p->id, CHAT_PQ_ID, now);   /* this board's identity key with it: the other may not have it */
        return;
    }
    case PH_DECAPS_E: {   /* the reply whole: ss_e, and the throwaway key wiped */
        bool ok = mlkem768_decaps(k->ss[0], k->reply, k->dk, &t->work);
        wipe(k->dk, sizeof k->dk);
        if (!ok) {
            give_up(t, k, p, now);
            return;
        }
        k->phase = PH_DECAPS_I;
        return;
    }
    case PH_DECAPS_I: {   /* ss_i: the key taken, and confirmed */
        bool ok = mlkem768_decaps(k->ss[2], k->reply + MLKEM768_CT, t->idDk, &t->work) && id_ready(t, p) &&
                  t->io.k0(t->io.ctx, p->id, k0, false) == 1;
        if (ok) {
            chat_pq_derive(key, k0, k->ss, t->self, p->id, k->kex, k->offer, k->reply, t->idKh, p->idKh);
            if (p->hasPend) {   /* an older exchange's, never confirmed: this one stands */
                wipe(p->pend, sizeof p->pend);
                p->hasPend = false;
            }
            take_key(t, p, key, k->kex, true, now);
            p->idGiven = true;   /* (it made ss_i to this board's identity key: it has it) */
            confirm_queue(t, p, now);
            say(t, "pq %02X%02X%02X: key made (exchange %08lX)", p->id[0], p->id[1], p->id[2], (unsigned long)k->kex);
        }
        wipe(k0, sizeof k0);
        wipe(key, sizeof key);
        slot_free(k);
        changed(t, p, now);
        return;
    }
    case PH_DECAPS_R:   /* the offer whole, the initiator's identity key here: ss_r */
        mlkem768_decaps(k->ss[1], k->offer + MLKEM768_EK, t->idDk, &t->work);   /* (this board's own key: always a secret) */
        k->phase = PH_ENCAPS_E;
        return;
    case PH_ENCAPS_E: {   /* ss_e to the throwaway key: the reply's first part */
        chat_random(m, sizeof m);
        bool ok = mlkem768_encaps(k->reply, k->ss[0], k->offer, m, &t->work);
        wipe(m, sizeof m);
        if (!ok) {   /* not a key (a coefficient past q): nothing more of it */
            say(t, "pq %02X%02X%02X: offer %08lX not a key", p->id[0], p->id[1], p->id[2], (unsigned long)k->kex);
            slot_free(k);
            return;
        }
        k->phase = PH_ENCAPS_I;
        return;
    }
    case PH_ENCAPS_I: {   /* ss_i to the initiator's identity key: the reply's second part, the key kept until confirmed */
        bool ok = id_ready(t, p) && t->io.k0(t->io.ctx, p->id, k0, false) == 1;
        chat_random(m, sizeof m);
        ok = ok && mlkem768_encaps(k->reply + MLKEM768_CT, k->ss[2], p->idk, m, &t->work);
        wipe(m, sizeof m);
        if (!ok) {
            wipe(k0, sizeof k0);
            slot_free(k);
            changed(t, p, now);
            return;
        }
        chat_pq_derive(p->pend, k0, k->ss, p->id, t->self, k->kex, k->offer, k->reply, p->idKh, t->idKh);
        wipe(k0, sizeof k0);
        wipe(k->ss, sizeof k->ss);
        p->hasPend = true;
        p->pendKex = k->kex;
        p->done[p->doneNext++ & 3] = k->kex;
        k->phase = PH_REPLY;
        k->rounds = 0;
        round_start(k, now);
        t->answered++;
        say(t, "pq %02X%02X%02X: offer %08lX answered", p->id[0], p->id[1], p->id[2], (unsigned long)k->kex);
        return;
    }
    default:
        return;
    }
}

static bool heavy_phase(int ph)
{
    return ph == PH_KEYGEN || ph == PH_ENCAPS || ph == PH_DECAPS_E || ph == PH_DECAPS_I || ph == PH_DECAPS_R || ph == PH_ENCAPS_E ||
           ph == PH_ENCAPS_I;
}

void chat_pq_service(chat_pq_t *t, uint32_t now)
{
    bool heavy = false;
    for (int i = 0; i < CHAT_PQ_SLOTS; ++i) {
        chat_pq_kex_t *k = &t->kex[i];
        if (!k->used) continue;
        chat_pq_peer_t *p = peer_find(t, k->peer);
        if (!p) {
            slot_free(k);
            continue;
        }
        if (k->phase == PH_ID) {   /* the other's identity key asked for: on once it is here */
            if (id_ready(t, p)) {
                k->phase = PH_KEYGEN;
            } else {
                if (since(now, k->roundAt) < CHAT_PQ_ROUND_MS) continue;
                if (k->rounds >= (k->heard ? CHAT_PQ_ROUNDS : CHAT_PQ_ROUNDS_SILENT)) {
                    give_up(t, k, p, now);
                    continue;
                }
                round_start(k, now);
                id_ask(t, p, now);
                continue;
            }
        }
        if (k->phase == PH_DECAPS_R && !id_ready(t, p)) {   /* the initiator's identity key not here: asked for */
            if (since(now, k->roundAt) < CHAT_PQ_ROUND_MS && k->rounds) continue;
            if (k->rounds >= CHAT_PQ_ROUNDS_REPLY) {
                say(t, "pq %02X%02X%02X: offer %08lX given up (its identity key did not come)", p->id[0], p->id[1], p->id[2],
                    (unsigned long)k->kex);
                slot_free(k);
                continue;
            }
            k->rounds++;
            k->roundAt = ms_stamp(now);
            id_ask(t, p, now);
            continue;
        }
        if (heavy_phase(k->phase)) {   /* one ML-KEM step a pass: the loop's other work gets its turn */
            if (heavy) continue;
            heavy = true;
            step(t, k, p, now);
            continue;
        }
        if (k->phase == PH_GATHER) {   /* an offer that never comes whole: given up as a reply is */
            if (have_due(k->have, (uint16_t)((1u << CHAT_PQ_OFFER_N) - 1), k->inAt, k->haveAt, k->haveTries, now) &&
                have_send(t, k->peer, k->kex, CHAT_PQ_OFFER, k->have)) {
                k->haveAt = ms_stamp(now);
                k->haveTries++;
            }
            if (since(now, k->roundAt) < CHAT_PQ_ROUND_MS) continue;
            if (k->rounds >= CHAT_PQ_ROUNDS_REPLY) {
                slot_free(k);
                continue;
            }
            round_start(k, now);
            continue;
        }
        /* PH_OFFER (until a piece of the reply comes) or PH_REPLY: its rounds */
        if (k->init && k->replied && have_due(k->have, (uint16_t)((1u << CHAT_PQ_REPLY_N) - 1), k->inAt, k->haveAt, k->haveTries, now) &&
            have_send(t, k->peer, k->kex, CHAT_PQ_REPLY, k->have)) {
            k->haveAt = ms_stamp(now);
            k->haveTries++;
        }
        bool sending = k->init ? !k->replied : true;
        if (sending && k->cursor < PASSES * (k->init ? CHAT_PQ_OFFER_N : CHAT_PQ_REPLY_N)) {
            send_next(t, k, now);
            continue;
        }
        if (since(now, k->roundAt) < CHAT_PQ_ROUND_MS) continue;
        if (k->rounds >= (k->init ? (k->replied || k->heard ? CHAT_PQ_ROUNDS : CHAT_PQ_ROUNDS_SILENT) : CHAT_PQ_ROUNDS_REPLY)) {
            give_up(t, k, p, now);
            continue;
        }
        round_start(k, now);
    }
    for (int i = 0; i < CHAT_PQ_SLOTS; ++i) {
        chat_pq_confirm_t *c = &t->conf[i];
        if (!c->left || later(c->nextAt, now)) continue;
        if (!t->io.send(t->io.ctx, c->peer, c->frame, c->len)) continue;
        t->sent++;
        if (--c->left == 0) wipe(c, sizeof *c);
        else c->nextAt = now + CONFIRM_GAP_MS;
    }
    for (int i = 0; i < CHAT_PQ_SLOTS; ++i)
        if (t->idtx[i].used) idtx_send(t, &t->idtx[i], now);
    for (int i = 0; i < CHAT_PQ_PEERS; ++i) {   /* identity keys coming in: their HAVEs */
        chat_pq_peer_t *p = &t->peers[i];
        if (!p->used || p->idOk || !have_due(p->idHave, ID_ALL, p->idInAt, p->idHaveAt, p->idHaveTries, now)) continue;
        if (have_send(t, p->id, p->idInRid, CHAT_PQ_ID, p->idHave)) {
            p->idHaveAt = ms_stamp(now);
            p->idHaveTries++;
        }
    }
}
