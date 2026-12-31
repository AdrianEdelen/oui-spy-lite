/**
 * chat_pq.h - a direct conversation's key made post-quantum, and vouched for post-quantum: ML-KEM-768
 * (mlkem768.h) mixed with the X25519 key the two boards already share. Nothing of a conversation is
 * ever sealed under the X25519 key alone, and no key is taken that the X25519 key alone vouches for.
 *
 * The X25519 key of two boards (chat_dm_key: their static keys, "K0") never changes: anyone who
 * records the mesh today and has a quantum computer later can work it out from the boards' public
 * keys, and one who had a quantum computer while two boards made their key could stand between them
 * if K0 alone vouched for the exchange. So each board also has an ML-KEM-768 identity key of its own
 * (made once from a seed its host keeps; its hash goes with the board's X25519 key in its KEY, kept
 * the same way, trust on first use, and the safety code covers it), and a conversation's key needs
 * three secrets:
 *
 *   the initiator makes a throwaway ML-KEM-768 key pair and encapsulates a secret (ss_r) to the
 *   other's identity key; its OFFER (2272 bytes in 13 pieces) is the throwaway public key and that
 *   ciphertext. The other opens it with its identity key, encapsulates a secret (ss_e) to the
 *   throwaway key and one (ss_i) to the initiator's identity key; its REPLY (2176 bytes in 13
 *   pieces) is those two ciphertexts. Both then have
 *       key = HKDF-SHA256(salt "ouispy-chat-dm-pq-v2", K0 || ss_e || ss_r || ss_i,
 *                         info  initiator's id || the other's id || exchange id ||
 *                               SHA-256(SHA-256(offer) || SHA-256(reply) || both identity keys' hashes))
 *   and the initiator says so (CONFIRM, sealed under a key made from the new one), after which both
 *   seal with it.
 *
 * Only the other's board can open ss_r, and only the initiator's ss_i: one that could work out K0
 * and stood between them would lack one of the three on each side, so neither board ever takes a key
 * it has. The throwaway key makes each key its own: its private half is wiped as soon as the reply
 * opens, and a key once replaced cannot be made again, from the boards, from a recording, or from
 * the identity keys if they are taken later.
 *
 * A board's identity key is 1184 bytes: the boards give theirs to each other over the mesh (ID, 7
 * pieces) and keep the other's in RAM, taken only once its hash is the one its board's KEY said. The
 * first exchange after this board starts asks for the other's (ID_ASK, this board's own with it: the
 * other answers with its own); later ones have it. This board's goes with an offer when the other may
 * not have it (it restarted), and a board that lacks the initiator's when an offer comes whole asks
 * for it and answers once it is in.
 *
 * What comes in pieces (an offer, a reply, an identity key) goes twice a round, the round again while
 * it is not answered. A board with some of it and no more coming for CHAT_PQ_HAVE_QUIET_MS says which
 * pieces it has (HAVE): the other sends the missing ones again at once, twice each, instead of all of
 * them on its next round, and its next round counts from then. While an exchange runs, a BLE scan on
 * this board's radio is held (chat_wants_air). On the bench (2026-12-04: two boards centimetres apart,
 * about half of the frames lost at the radio) a key was made 3.1-3.8 s after a board restarted (7.7 s
 * without HAVEs), 4-5 s after `chat forget`.
 *
 * Every piece is sealed under a key made from K0 (only the two boards have it: the exchange's frames
 * are theirs), and the key is as strong as the stronger of X25519 and ML-KEM-768. The keys live in
 * RAM only: a board that restarts makes new ones (nothing of them is ever written to flash), and they
 * are made new every CHAT_PQ_REKEY_MS or CHAT_PQ_REKEY_USES keys handed out.
 *
 * A board from before this has no ML-KEM identity: its KEY comes without a hash, so no exchange is
 * begun with it (io.kh -1: SILENT at once, nothing sent to it, not even an ask, and what is for it
 * given up), and it could not answer one anyway (its parser drops the frame kind). Its KEY with a
 * hash (it was updated: chat_pq_identity_heard) ends that. What it sends, under K0 alone, the host
 * refuses: chat_pq_open_keys hands K0 out last, marked CHAT_PQ_K_ZERO, only so the host can tell
 * such a frame from one it cannot open at all.
 *
 * No wait on a first message: the host has keys made ahead of time (chat_pq_prekey) with the boards
 * it talks to while they are around, and drops the keys of a board that restarted (chat_pq_restarted:
 * they are gone on its side), so a new one is on its way before anything is sealed under a key the
 * other no longer has. The ML-KEM steps go one a pass of the loop (each about 35 ms on a board).
 *
 * Frames (a DM's header and ext, xk CHAT_X_KEX | CHAT_X_SEAL, the exchange id in the message
 * number's place): salt[4] type idx n | data | tag[12]; the bytes before the data are the AAD.
 *
 * Plain C over chat_core.h, chat_crypto.h and mlkem768.h: the host runs boards against each other
 * (test/host/chat_pq_test.cpp).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "chat_core.h"
#include "mlkem768.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CHAT_X_KEX 0x20          /* xk: a key exchange's frame (a board from before drops it) */

enum { CHAT_PQ_OFFER = 1, CHAT_PQ_REPLY = 2, CHAT_PQ_CONFIRM = 3, CHAT_PQ_ID = 4, CHAT_PQ_ID_ASK = 5, CHAT_PQ_HAVE = 6 };
#define CHAT_PQ_HAVE_LEN 4       /* a HAVE's data: of what (OFFER, REPLY or ID), 0, the pieces in (a bitmap, low byte first) */
#define CHAT_PQ_PIECE 176
#define CHAT_PQ_OFFER_LEN (MLKEM768_EK + MLKEM768_CT)   /* 2272: the throwaway public key, ss_r's ciphertext */
#define CHAT_PQ_REPLY_LEN (2 * MLKEM768_CT)             /* 2176: ss_e's ciphertext, ss_i's */
#define CHAT_PQ_OFFER_N ((CHAT_PQ_OFFER_LEN + CHAT_PQ_PIECE - 1) / CHAT_PQ_PIECE)   /* 13 */
#define CHAT_PQ_REPLY_N ((CHAT_PQ_REPLY_LEN + CHAT_PQ_PIECE - 1) / CHAT_PQ_PIECE)   /* 13 */
#define CHAT_PQ_ID_N ((MLKEM768_EK + CHAT_PQ_PIECE - 1) / CHAT_PQ_PIECE)            /* 7 */
#define CHAT_PQ_HEAD (CHAT_HDR_LEN + CHAT_EXT_LEN + CHAT_SALT_LEN + 3)       /* 17 */
#define CHAT_PQ_FRAME_MAX (CHAT_PQ_HEAD + CHAT_PQ_PIECE + CHAT_TAG_LEN)       /* 205 */
#define CHAT_PQ_CONFIRM_LEN (CHAT_PQ_HEAD + 4 + CHAT_TAG_LEN)                 /* 33 */

#define CHAT_PQ_PEERS 32         /* as many as the boards' keys (CHAT_PEERS) */
#define CHAT_PQ_SLOTS 6          /* exchanges at once (a group's boxes after a restart) */
#define CHAT_PQ_GAP_MS 40        /* an exchange's frames this far apart (the relays get air too) */
#define CHAT_PQ_ROUND_MS 1500    /* an offer's or a reply's pieces again this often, while unanswered */
#define CHAT_PQ_ROUNDS 8         /* then the exchange is given up (this board began it, the other answers) */
#define CHAT_PQ_ROUNDS_SILENT 4  /* ... no piece of an answer at all: a board away, given up sooner */
#define CHAT_PQ_ROUNDS_REPLY 5   /* a reply's rounds while its confirm does not come (the first frame under the key confirms it too) */
#define CHAT_PQ_DEFER_MS 20000   /* ahead of time, of two boards the lower id begins: the higher waits this long for its offer */
#define CHAT_PQ_GONE_MS 60000    /* not heard this long, then back: asked at once (even one that did not answer) */
#define CHAT_PQ_AGAIN_MS 30000   /* an exchange with a board at most this often (something waiting for it) */
#define CHAT_PQ_BACKOFF_MS (8UL * 60 * 1000)    /* behind the scenes: twice as long after each failure, to this */
#define CHAT_PQ_PREV_MS 60000    /* a replaced key still opens what was on its way this long */
#define CHAT_PQ_REKEY_MS (6UL * 60 * 60 * 1000) /* a key made new after this long in use ... */
#define CHAT_PQ_REKEY_USES 256   /* ... or this many times handed out to seal */
#define CHAT_PQ_CONFIRMS 3       /* the confirm's copies */
#define CHAT_PQ_HAVE_QUIET_MS 150   /* part of something in, none more of it this long: a HAVE says which pieces */
#define CHAT_PQ_HAVE_AGAIN_MS 300   /* ... again this often while nothing new of it comes ... */
#ifndef CHAT_PQ_HAVE_TRIES
#define CHAT_PQ_HAVE_TRIES 4        /* ... this many times at most (then its rounds alone; 0: no HAVEs, the host test's "before") */
#endif
#define CHAT_PQ_RESENDS 6           /* the most passes of missing pieces HAVEs begin for one offer, reply or identity key's ID (one played back: bounded) */
#define CHAT_PQ_ID_RESEND_MS 8000   /* an identity key's missing pieces again only this long after its ID began */

/* Where a board's conversation with a peer is: a key of its own (UP), one on its way (MAKING), none
 * and the last exchange this board began had no answer at all (SILENT: away, or a board from before
 * ML-KEM), or none yet (NONE). */
enum { CHAT_PQ_NONE = 0, CHAT_PQ_UP = 1, CHAT_PQ_SILENT = 2, CHAT_PQ_MAKING = 3 };

/* The key kinds open_keys hands out, in the order to try them (K_ZERO: K0 alone, what a board from
 * before ML-KEM seals under: never taken). */
enum { CHAT_PQ_K_CUR = 1, CHAT_PQ_K_PEND = 2, CHAT_PQ_K_PREV = 3, CHAT_PQ_K_ZERO = 4 };

typedef struct {
    void *ctx;
    /* K0 with peer: 1 into key, 0 its board's key not here (the host asks for it), -1 not now */
    int (*k0)(void *ctx, const uint8_t peer[3], uint8_t key[32], bool paced);
    /* the hash of peer's identity key as kept with its board's keys: 1 into kh, 0 not known yet (its
     * KEY not heard with one: the host asks for it), -1 its KEY came without one (a board from before
     * identity keys: nothing goes to it until its KEY comes with one, chat_pq_identity_heard) */
    int (*kh)(void *ctx, const uint8_t peer[3], uint8_t kh[32]);
    /* a frame to peer, now; false: the mesh's queue is full (tried again on the next pass) */
    bool (*send)(void *ctx, const uint8_t peer[3], const uint8_t *frame, int len);
    /* a peer's state changed (CHAT_PQ_*), or it answered for the first time (capable: keep it) */
    void (*changed)(void *ctx, const uint8_t peer[3], int state, bool capable);
    /* what the host kept: peer answered an exchange once (may be NULL: none known) */
    bool (*known)(void *ctx, const uint8_t peer[3]);
    void (*say)(void *ctx, const char *line);   /* a line for the console's diagnostics (may be NULL) */
} chat_pq_io_t;

typedef struct {
    uint8_t id[3];
    bool used, capable, hasCur, hasPend, curInit;   /* curInit: this board began cur's exchange */
    bool silent;                 /* the last exchange this board began had no answer at all */
    uint8_t fails;               /* exchanges given up in a row (behind the scenes: the pause between doubles) */
    uint8_t cur[32], pend[32], prev[32];
    uint32_t curKex, pendKex;
    uint32_t done[4];            /* the last offers answered: one again (a recording played back) is not */
    uint32_t curAt, prevUntil, lastTry, confAt;
    uint32_t wantAt;             /* first wanted ahead of time (chat_pq_prekey), while it has no key */
    uint32_t heardAt;            /* last heard on the mesh (chat_pq_heard) */
    uint16_t uses;
    uint8_t doneNext;
    /* its identity key, as it gave it: taken (idOk) once whole and its hash the one kept for it */
    uint8_t idk[MLKEM768_EK];
    uint8_t idKh[32];            /* the hash it was taken with (a change of the one kept drops it) */
    uint8_t idHave;              /* its pieces in (a bitmap) */
    bool idOk;
    bool idGiven;                /* it has this board's (it answered with it in hand); false once it restarts or asks */
    uint32_t idAskAt, idAnsAt;   /* this board's last ask; its last answer to one of the other's */
    uint32_t asks[4];            /* the other's last asks answered (their ids): one again (played back) is not */
    uint8_t askNext;
    /* its identity key coming in: the last piece's time and ID, this board's last HAVE for it, HAVEs since a new piece */
    uint32_t idInAt, idInRid, idHaveAt;
    uint8_t idHaveTries;
    /* this board's identity key's last ID to it (its id, type, when begun), and the passes of missing pieces its HAVEs began */
    uint8_t idTxType, idResends;
    uint32_t idTxRid, idTxAt, idResAt;
} chat_pq_peer_t;

/* An exchange: this board's (init: it began it) or the other's, through its phases (chat_pq.c). */
typedef struct {
    bool used, init;             /* init: this board began it */
    bool replied;                /* init: a piece of the reply came (no more offers) */
    bool heard;                  /* init: anything of the other's came while it was on (its identity, the reply) */
    uint8_t phase, rounds, cursor;
    uint8_t peer[3];
    uint32_t kex, startedAt, roundAt, nextAt;
    uint16_t have;               /* the other's pieces in (a bitmap) */
    uint16_t want;               /* the pieces this pass sends (0: all; the other's HAVE said it has the rest) */
    uint32_t inAt, haveAt;       /* the last of the other's pieces in; this board's last HAVE for them */
    uint8_t haveTries, resends;  /* HAVEs since a new piece; passes of missing pieces the other's HAVEs began */
    uint8_t dk[MLKEM768_DK];     /* init: the throwaway private key, wiped once the reply opens */
    uint8_t ss[3][32];           /* ss_e, ss_r, ss_i as they are made */
    uint8_t offer[CHAT_PQ_OFFER_LEN];
    uint8_t reply[CHAT_PQ_REPLY_LEN];
} chat_pq_kex_t;

typedef struct {
    uint8_t peer[3];
    uint8_t left, len;
    uint32_t nextAt;
    uint8_t frame[CHAT_PQ_CONFIRM_LEN];
} chat_pq_confirm_t;

/* This board's identity key on its way to a peer (ID, or ID_ASK: the peer's asked for with it). */
typedef struct {
    bool used;
    uint8_t peer[3];
    uint8_t type, cursor;
    uint8_t want;                /* the pieces this pass sends (0: all; the peer's HAVE said it has the rest) */
    uint32_t rid, nextAt;
} chat_pq_idtx_t;

typedef struct {
    chat_pq_io_t io;
    uint8_t self[3];
    bool hasId;                  /* this board's identity key set (chat_pq_set_identity): none, no exchange */
    uint8_t idEk[MLKEM768_EK], idDk[MLKEM768_DK], idKh[32];
    chat_pq_peer_t peers[CHAT_PQ_PEERS];
    chat_pq_kex_t kex[CHAT_PQ_SLOTS];
    chat_pq_confirm_t conf[CHAT_PQ_SLOTS];
    chat_pq_idtx_t idtx[CHAT_PQ_SLOTS];
    mlkem768_work_t work;
    uint32_t made, answered, failed, sent;   /* (counts, for `chat pq`) */
    uint32_t idsIn, idsBad;      /* identity keys taken, and refused (their hash not the one kept) */
    uint32_t haves, again;       /* HAVEs this board sent; passes of missing pieces the others' HAVEs began here */
    uint32_t got;                /* frames in (opened: the other's, whole) */
} chat_pq_t;

/* t zeroed by the caller (about 90 KB: PSRAM on a board), then its io and self. */
void chat_pq_init(chat_pq_t *t, const chat_pq_io_t *io, const uint8_t self[3]);

/* This board's identity key, made from seed (the host makes the seed once and keeps it): before any
 * exchange (none begins or is answered without it). Its hash (the KEY's second half) after. */
void chat_pq_set_identity(chat_pq_t *t, const uint8_t seed[MLKEM768_SEED]);
const uint8_t *chat_pq_identity_hash(const chat_pq_t *t);   /* NULL before */

/* peer has ML-KEM (or, false, nothing is known of it: its keys and exchanges kept). */
void chat_pq_set_capable(chat_pq_t *t, const uint8_t peer[3], bool capable);
bool chat_pq_capable(const chat_pq_t *t, const uint8_t peer[3]);
/* peer's identity key is here, whole and its hash the one kept (for `chat pq`). */
bool chat_pq_has_identity(const chat_pq_t *t, const uint8_t peer[3]);

/* The key to seal something for peer with: CHAT_PQ_UP (key: the conversation's own), or 0 (none yet:
 * an exchange begun, or on its way, or not begun yet for want of K0 or of its pause). A key past its
 * time or its uses is made new behind the scenes, the old one used until then. */
int chat_pq_send_key(chat_pq_t *t, const uint8_t peer[3], uint32_t now, uint8_t key[32]);

/* Peer heard on the mesh now (the host says so every few seconds while it is): one not heard for
 * CHAT_PQ_GONE_MS and back is asked at once, its pause forgotten, even one that did not answer before
 * (it may have been away). */
void chat_pq_heard(chat_pq_t *t, const uint8_t peer[3], uint32_t now);

/* A key wanted ahead of time with peer (a board this one talks to, heard now: chat_pq_heard too): an
 * exchange begun now when it has no key and none on its way, unless the lower id is peer's (it waits
 * CHAT_PQ_DEFER_MS for that board's offer first), a pause is not over, or the last one this board began
 * with a board not known to have ML-KEM had no answer (asked again once it restarts, or is back after a
 * while; what waits for it asks once more, chat_pq_send_key). true: one begun. */
bool chat_pq_prekey(chat_pq_t *t, const uint8_t peer[3], uint32_t now);

/* Peer restarted (its frames say so): the keys it had with this board are gone on its side, so here
 * too, and an exchange it was answering with it (the next is begun ahead of time, or by what waits).
 * Its identity key, kept here, stays (its board keeps it); this board's, there, went with the restart. */
void chat_pq_restarted(chat_pq_t *t, const uint8_t peer[3], uint32_t now);

/* The keys a frame from peer may be sealed under, in the order to try them (kinds[i]: CHAT_PQ_K_*),
 * K0 last: their count; 0 none (K0 not here: the host asked), -1 not now (paced: K0 not worked out
 * yet, the frame waits a pass). */
int chat_pq_open_keys(chat_pq_t *t, const uint8_t peer[3], uint32_t now, bool paced, uint8_t keys[4][32], uint8_t kinds[4]);
/* The frame opened with a key of kind: one not yet confirmed is taken as confirmed (K_ZERO: nothing,
 * the host refuses it). */
void chat_pq_opened(chat_pq_t *t, const uint8_t peer[3], uint8_t kind, uint32_t now);
/* None of the keys opened a frame from peer: an exchange now and then (it may have a key this board
 * lost in a restart). */
void chat_pq_unopened(chat_pq_t *t, const uint8_t peer[3], uint32_t now);

/* A frame with xk CHAT_X_KEX from peer. */
void chat_pq_in(chat_pq_t *t, const uint8_t from[3], const uint8_t *frame, int len, uint32_t now);

/* Rounds, the ML-KEM steps, give-ups, confirms, identity keys: every pass. */
void chat_pq_service(chat_pq_t *t, uint32_t now);
/* An exchange (or its confirm, or an identity key) on its way: the radio stays on the mesh's channel. */
bool chat_pq_busy(const chat_pq_t *t);

/* Peer's board key changed (or it was forgotten): its keys, exchanges and what is known of it gone. */
void chat_pq_forget(chat_pq_t *t, const uint8_t peer[3]);
/* Peer's KEY came with its identity key's hash for the first time (a board updated): asked at once. */
void chat_pq_identity_heard(chat_pq_t *t, const uint8_t peer[3], uint32_t now);

int chat_pq_state(const chat_pq_t *t, const uint8_t peer[3], uint32_t now);
const char *chat_pq_state_name(int state);

/* The key a new exchange gives (exposed for the tests): ss ss_e, ss_r, ss_i; ini the initiator's id,
 * rsp the other's; khI, khR their identity keys' hashes. */
void chat_pq_derive(uint8_t key[32], const uint8_t k0[32], const uint8_t ss[3][32], const uint8_t ini[3], const uint8_t rsp[3],
                    uint32_t kex, const uint8_t offer[CHAT_PQ_OFFER_LEN], const uint8_t reply[CHAT_PQ_REPLY_LEN], const uint8_t khI[32],
                    const uint8_t khR[32]);

/* The frame of an exchange's piece, sealed under the key made from k0 (exposed for the tests: a
 * board that has K0 standing between two others): its length, 0 when it is not one. */
int chat_pq_frame(uint8_t out[CHAT_PQ_FRAME_MAX], const uint8_t self[3], const uint8_t to[3], const uint8_t k0[32], uint32_t kex, int type,
                  int idx, int n, const uint8_t *data, int len);

#ifdef __cplusplus
}
#endif
