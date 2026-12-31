/**
 * chat_core.h - CHAT's message and bookkeeping (chat.cpp runs it on the Recon and the OUI SPY):
 * plain C, no hardware, tested on the host (test/host/chat_test.cpp).
 *
 * A message is a mesh frame of type MESH_T_CHAT, sealed under the fleet key as every frame is
 * (AES-256-GCM) and relayed across the fleet. Its body after the sender's node id:
 *   0  vf      version (high 4 bits, CHAT_WIRE_VER) and flags (low 4 bits, below)
 *   1  mid     u32 le: the message's number, at random, the same in each of its copies
 *   5  to      3 bytes: the node it is for (DM), the group (EXT with GRP), 0 0 0 for everyone
 *   8  ext     with the EXT flag, 2 bytes: xk (GRP: to is a group; INFO: a conversation's info)
 *              and the disappearing timer's code (CHAT_TIMER_*, 0 off)
 *   8 or 10    the kind's own bytes
 * The kinds:
 *   text     (DM|EXT)       text: UTF-8, 1 to CHAT_TEXT_MAX bytes
 *   info     EXT+INFO (DM)  a conversation's info as the app makes it (name, icon, members,
 *                           timer): 1 to CHAT_TEXT_MAX bytes, the board only carries it
 *   piece    PIC EXT (DM)   idx, n: piece idx of a picture in n (1 to CHAT_PIECES_MAX); its data,
 *                           CHAT_PIECE bytes, the last piece 1 to CHAT_PIECE
 *   report   ACK DM         n, have: what this node has of message mid, to its sender (to): n 0
 *                           for a text (its receipt), else which of the picture's n pieces, a bit
 *                           each (piece i: bit i % 8 of byte i / 8); all of them is the picture's
 *                           receipt, fewer asks the sender for the rest. Never EXT.
 * A text goes out CHAT_COPIES times a moment apart (on a busy channel about one frame in eight is
 * lost); a receiver keeps the first copy (chat_seen_first) and lets the rest go. A picture's
 * pieces go out once, then again those a report says are missing, round after round.
 * A text to the fleet or to one node with no timer has no EXT: boards from before conversations
 * (0.2.266 to 0.2.268, text alone) read it. They read no flag but DM, so everything else (a
 * group's, a timed one, pieces, reports, info) they carry on and never show; an xk bit or a timer
 * code this version does not know is a later kind, the same.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CHAT_WIRE_VER 1
#define CHAT_F_DM     0x01           /* for one node (to) */
#define CHAT_F_PIC    0x02           /* a piece of a picture */
#define CHAT_F_ACK    0x04           /* a report (a receipt) */
#define CHAT_F_EXT    0x08           /* the 2 ext bytes follow the header */
#define CHAT_X_GRP    0x01           /* ext: to is a group */
#define CHAT_X_INFO   0x02           /* ext: a conversation's info */
#define CHAT_X_SEAL   0x04           /* ext: sealed under the conversation's own key (a group's: its epoch follows) */
#define CHAT_X_KEY    0x08           /* ext: a board's public keys (CHAT_KEY_LEN), or none: a request for them */
#define CHAT_X_BOX    0x10           /* ext: a group's key for one member (sealed under their DM key) */
#define CHAT_BOX_LEN  (3 + 2 + 32)   /* a box's group id, epoch and key */
#define CHAT_KEY_LEN  64            /* a KEY's keys: X25519 (32), then the SHA-256 of the ML-KEM-768 identity key (chat_pq.h) */
#define CHAT_KEY_OLD  32            /* a board from before post-quantum identities says its X25519 key alone */
#define CHAT_TAG_LEN  12            /* a sealed frame's GCM tag: 96 bits (NIST SP 800-38D allows it) */
#define CHAT_SALT_LEN 4             /* a sealed frame's random bytes in its nonce (chat_core.c, nonce_of) */
#define CHAT_HDR_LEN  8
#define CHAT_EXT_LEN  2
#define CHAT_TEXT_MAX 180
#define CHAT_COPIES   3
#define CHAT_PIECE    (CHAT_TEXT_MAX - CHAT_EXT_LEN - 2)   /* 176: a piece's frame is a longest text's */
#define CHAT_PIECES_MAX 128
#define CHAT_PIC_MAX  (CHAT_PIECE * CHAT_PIECES_MAX)       /* 22528 bytes: a picture's most */
#define CHAT_BITS     (CHAT_PIECES_MAX / 8)
#define CHAT_TIMER_MAX 5             /* codes: 0 off, 1 30 s, 2 5 min, 3 1 h, 4 1 day, 5 1 week */

enum { CHAT_K_TEXT, CHAT_K_PIECE, CHAT_K_REPORT, CHAT_K_INFO, CHAT_K_KEY, CHAT_K_BOX };

typedef struct {
    uint8_t flags;
    uint32_t mid;
    uint8_t to[3];
    const char *text;                /* text, info: textLen bytes, not terminated; piece: its data */
    int textLen;
    uint8_t kind;                    /* CHAT_K_*: chat_parse says; chat_build builds TEXT or INFO */
    uint8_t idx, n;                  /* piece: idx of n; report: n (0 a text's) */
    const uint8_t *have;             /* report: (n + 7) / 8 bytes */
    uint8_t xk, timer;               /* ext: CHAT_X_* and the timer's code (both 0: no ext) */
    /* sealed (xk SEAL): text points at the ciphertext (textLen bytes) until chat_open; tag after it.
     * Its bytes after the ext: a group's epoch (2), the salt (4), a piece's idx and n, the
     * ciphertext, the tag (12); everything before the ciphertext is the AAD. */
    bool sealed;
    uint16_t epoch;                  /* a sealed group frame's key epoch */
    const uint8_t *salt;
    const uint8_t *frame;            /* the whole body (the AAD is its first aadLen bytes) */
    int aadLen;
    const uint8_t *tag;
} chat_msg_t;

/* A disappearing timer's code in seconds (0: off, or a code past CHAT_TIMER_MAX). */
uint32_t chat_timer_s(int code);
/* m is a group's (to: the group's id). */
static inline bool chat_is_grp(const chat_msg_t *m) { return (m->flags & CHAT_F_EXT) && (m->xk & CHAT_X_GRP); }

/* A text or a conversation's info (m->kind) into out (cap bytes); its length, 0 when it does not
 * fit or the text is empty, too long or not UTF-8 (info: any bytes). EXT goes in when m has a
 * group, a timer or is info; a DM and a group at once is neither. */
int chat_build(const chat_msg_t *m, uint8_t *out, int cap);
/* A received body; false when it is not a chat message of this version (another version, a flag
 * this one does not know, a kind's bytes not as they must be). m's pointers point into in. */
bool chat_parse(const uint8_t *in, int n, chat_msg_t *m);

/* A picture's piece idx of n (data: len bytes), its header from head (flags DM, mid, to, xk GRP,
 * timer): the body's length, 0 when it is not one (idx past n, a piece but the last short, ...). */
int chat_build_piece(const chat_msg_t *head, int idx, int n, const uint8_t *data, int len, uint8_t *out, int cap);
/* A report to the sender of message mid: n 0 for a text; else the picture's n pieces, have the
 * bitmap of those had. The body's length, 0 when it does not fit. */
int chat_build_report(uint32_t mid, const uint8_t sender[3], int n, const uint8_t *have, uint8_t *out, int cap);

/* Bitmaps of pieces: piece i is bit i % 8 of byte i / 8. */
static inline bool chat_bit(const uint8_t *b, int i) { return (b[i >> 3] >> (i & 7)) & 1; }
static inline void chat_bit_set(uint8_t *b, int i) { b[i >> 3] |= (uint8_t)(1u << (i & 7)); }
int chat_bits_count(const uint8_t *b, int n);
/* want gains each of the n pieces have lacks; how many have lacks. */
int chat_bits_want(uint8_t *want, const uint8_t *have, int n);

/* A conversation's info (the INFO kind's bytes), as the apps make it and the boards read it:
 *   0 ver u16 le (a later one wins)  2 icon  3 colour  4 timer code  5 n members  6 members, 3
 *   bytes each (a group's; none for the fleet or a node)  then the name, UTF-8, CHAT_NAME_MAX at most
 * A board listed in a group's members is in it; one an update leaves out is not any more. */
#define CHAT_MEMBERS_MAX 16
#define CHAT_NAME_MAX 48
#define CHAT_INFO_HDR 6
typedef struct {
    uint16_t ver;
    uint8_t icon, colour, timer, n;
    uint8_t members[CHAT_MEMBERS_MAX][3];
    const char *name;                /* nameLen bytes, not terminated */
    int nameLen;
} chat_info_t;
/* i into out: its length, 0 when it does not fit, has too many members, a timer past the last or
 * a name too long or not UTF-8. */
int chat_info_build(const chat_info_t *i, uint8_t *out, int cap);
bool chat_info_parse(const uint8_t *in, int n, chat_info_t *i);
bool chat_info_has(const chat_info_t *i, const uint8_t id[3]);

/* ---- keys of a conversation's own (chat_crypto.h for the primitives) ---- */

/* HKDF-SHA256 (RFC 5869): n bytes (255 * 32 at most) into out. */
void chat_hkdf(uint8_t *out, int n, const uint8_t *salt, int saltLen, const uint8_t *ikm, int ikmLen, const uint8_t *info, int infoLen);
/* The key of the direct messages between nodes a and b, from their X25519 shared secret: the same
 * at both ends (the ids in order). */
void chat_dm_key(uint8_t key[32], const uint8_t shared[32], const uint8_t a[3], const uint8_t b[3]);
/* A board's fingerprint (the safety code is both of a DM's): the first 8 bytes of the SHA-256 of its
 * X25519 key and its ML-KEM-768 identity key's hash (kh), so the code covers both; kh null (a board from
 * before, its X25519 key alone): of the X25519 key alone. */
void chat_key_fp(uint8_t fp[8], const uint8_t pk[32], const uint8_t *kh);

/* A text or an info (m->kind; m's header as chat_build's), sealed under key by sender: the body's
 * length, 0 when it does not fit. A group's carries epoch. */
int chat_build_sealed(const chat_msg_t *m, const uint8_t key[32], uint16_t epoch, const uint8_t sender[3], uint8_t *out, int cap);
/* A picture's piece, sealed (its idx and n in the clear, its data sealed). */
int chat_build_piece_sealed(const chat_msg_t *head, const uint8_t key[32], uint16_t epoch, const uint8_t sender[3], int idx, int n,
                            const uint8_t *data, int len, uint8_t *out, int cap);
/* A sealed frame chat_parse read, opened with key (from sender): its text (or piece's data) into
 * plain (CHAT_TEXT_MAX bytes), m->text pointed at it; false when the key is not the one (or the
 * frame was changed on the way). */
bool chat_open(chat_msg_t *m, const uint8_t key[32], const uint8_t sender[3], uint8_t *plain);

/* A BOX: group grp's key of epoch for node to, sealed under their DM key by sender. */
int chat_build_box(uint32_t mid, const uint8_t to[3], const uint8_t dmKey[32], const uint8_t sender[3], const uint8_t grp[3],
                   uint16_t epoch, const uint8_t key[32], uint8_t *out, int cap);
/* A BOX chat_parse read, opened with the DM key: the group, its epoch, its key. */
bool chat_open_box(chat_msg_t *m, const uint8_t dmKey[32], const uint8_t sender[3], uint8_t grp[3], uint16_t *epoch, uint8_t key[32]);

/* A KEY frame: this board's public keys (its X25519 key pk, its ML-KEM-768 identity key's hash kh),
 * or (pk null) a request for the to node's (to all: every node's). kh null: pk alone (as a board from
 * before says it; the tests). */
int chat_build_key(uint32_t mid, const uint8_t to[3], const uint8_t *pk, const uint8_t *kh, uint8_t *out, int cap);

/* ---- a conversation's voice (TALK's version 2 frames, talk_core.h) ----
 * An over in a direct message or a group, sealed under the conversation's own key: its voice key
 * (chat_voice_key: an HMAC of it), so a voice frame and a message never share a nonce under one
 * key. On the air: the plain header (9 bytes: vc sess seq flags ck to, talk_core.h TALK_V2_HDR), a
 * group's key epoch (u16 le), 4 random bytes, the codec's bytes sealed, a 12-byte tag; the
 * additional data is every byte before the sealed ones. The nonce: the sender's id, sess, seq (u16
 * le), 0x56, 0, the 4 random bytes. */
#define CHAT_VOICE_HDR 9
#define CHAT_VOICE_DM  1             /* the header's ck (talk_core.h TALK_CK_DM, TALK_CK_GRP) */
#define CHAT_VOICE_GRP 2
/* A conversation key's voice key: HMAC-SHA256(key, "ouispy-chat-voice-v1"). */
void chat_voice_key(const uint8_t key[32], uint8_t vk[32]);
/* A plain voice body (its 9-byte header, then the codec's bytes) sealed by sender into out: its
 * length, 0 when it is not one or does not fit. epoch: a group's key's. salt: its 4 random bytes
 * (null: drawn here; a test gives its own). */
int chat_voice_seal(const uint8_t vk[32], const uint8_t sender[3], const uint8_t *plain, int n, uint16_t epoch, const uint8_t *salt,
                    uint8_t *out, int cap);
/* A sealed voice frame from sender opened into plain (its header, then the codec's bytes): its
 * length, 0 when it does not open (another key, changed on the way) or does not fit. */
int chat_voice_open(const uint8_t vk[32], const uint8_t sender[3], const uint8_t *in, int n, uint8_t *plain, int cap);
/* A sealed voice frame's header, read to pick its key: its conversation (ck, to) and a group's
 * epoch (0 for a direct message); false when it is not one. */
bool chat_voice_peek(const uint8_t *in, int n, uint8_t *ck, uint8_t to[3], uint16_t *epoch);

/* The boards' public keys as first heard (trust on first use): a board's X25519 key and its ML-KEM-768
 * identity key's hash, kept together. A later different one (either half) is kept aside as a change to
 * say, and the keys first heard stay the ones used until the change is trusted with its fingerprint: a
 * forged key alone cuts no conversation off, and the keys trusted are the ones the safety code was
 * compared with. The hash heard for the first time with the X25519 key kept (a board kept before its
 * KEY said one) is kept with it. A full table takes no new node: a key kept is never pushed out (a board
 * flooding made-up ids could otherwise have a node's key heard "first" again). */
#define CHAT_PEERS 32
typedef struct {
    uint8_t id[3];
    uint8_t pk[32];
    uint8_t next[32];                /* a different key heard since (changed) */
    uint8_t kh[32];                  /* its ML-KEM-768 identity key's hash (hasKh) */
    uint8_t nextKh[32];              /* the change's (nextHasKh) */
    bool used, changed;
    bool hasKh, nextHasKh;
    bool pq;                         /* its board answered a post-quantum exchange (chat_pq.h): it has ML-KEM (silent: away) */
    bool saidOld;                    /* (RAM only) its KEY came without an identity key's hash, and none with one since:
                                      * firmware from before, which nothing goes to (asked again once it restarts) */
} chat_peer_t;
typedef struct {
    chat_peer_t p[CHAT_PEERS];
    int next;
} chat_peers_t;
/* Keys heard for node id (kh null: a board from before said its X25519 key alone): 1 new (kept), 2 the
 * identity key's hash for the first time with the X25519 key kept (kept with it), 0 nothing new (the
 * keys kept, or the change already kept aside), -1 a different one (a change: kept aside, the keys
 * kept still used), -2 a new node with the table full (not kept). */
int chat_peer_heard(chat_peers_t *t, const uint8_t id[3], const uint8_t pk[32], const uint8_t *kh);
/* The key kept for id (the one first heard, while a change waits to be trusted); null when none. */
const uint8_t *chat_peer_key(const chat_peers_t *t, const uint8_t id[3]);
chat_peer_t *chat_peer_find(chat_peers_t *t, const uint8_t id[3]);
/* The change trusted, given its fingerprint (chat_key_fp: the one its safety code showed): its keys
 * are the ones kept from now on. False when there is no change, or fp is another key's. */
bool chat_peer_trust(chat_peers_t *t, const uint8_t id[3], const uint8_t fp[8]);

/* A picture coming in, piece by piece (buf: the caller's CHAT_PIC_MAX bytes). */
typedef struct {
    uint8_t from[3];
    uint32_t mid;
    uint8_t to[3];                   /* the node or the group it is for, 0 0 0 for everyone */
    bool dm, grp;
    uint8_t timer;
    uint8_t n;
    uint8_t have[CHAT_BITS];
    uint16_t lastLen;                /* the last piece's bytes, once it came */
    uint8_t *buf;
} chat_pic_t;
/* Starts r on the picture m is a piece of (from: its sender). */
void chat_pic_start(chat_pic_t *r, const uint8_t from[3], const chat_msg_t *m);
/* Whether m is a piece of r's picture (the same sender, number, count and conversation). */
bool chat_pic_of(const chat_pic_t *r, const uint8_t from[3], const chat_msg_t *m);
/* A piece of r's picture in: true when it is one r did not have. */
bool chat_pic_put(chat_pic_t *r, const chat_msg_t *m);
bool chat_pic_done(const chat_pic_t *r);
/* The picture's bytes, once done; 0 before. */
int chat_pic_size(const chat_pic_t *r);

/* Whether n bytes are UTF-8 (no broken sequence, no overlong form, no surrogate). */
bool chat_utf8_ok(const char *s, int n);

/* The messages already had, by sender and number: the last CHAT_SEEN_N. */
#define CHAT_SEEN_N 32
typedef struct {
    uint8_t id[3];
    uint32_t mid, conv;
    bool used;
} chat_seen_ent_t;
typedef struct {
    chat_seen_ent_t e[CHAT_SEEN_N];
    int next;
} chat_seen_t;
/* True the first time (id, mid) comes in conversation conv (chat_conv_tag), and it is kept; false
 * for a copy. (A group's member cannot pass a frame off as one of a DM's copies: another conversation.) */
bool chat_seen_first(chat_seen_t *s, const uint8_t id[3], uint32_t mid, uint32_t conv);
/* m's conversation as a number: the fleet's room 0, a DM 1 and its node, a group 2 and its id. */
static inline uint32_t chat_conv_tag(const chat_msg_t *m)
{
    uint32_t k = (m->flags & CHAT_F_DM) ? 1u : chat_is_grp(m) ? 2u : 0u;
    return k ? (k << 24 | (uint32_t)m->to[0] << 16 | (uint32_t)m->to[1] << 8 | m->to[2]) : 0;
}

/* n bytes of text as the inside of a JSON string: quotes, backslashes and control characters
 * escaped, UTF-8 kept, a byte that is not UTF-8 written as '?'. Into out (cap bytes, terminated);
 * the length written, short of cap. */
int chat_json_escape(const char *text, int n, char *out, int cap);

#ifdef __cplusplus
}
#endif
