/**
 * skey_proto.h - the fleet key handed from one board to another by sound and radio ("sound key").
 *
 * The giver holds the fleet key: a Recon, or a bare OUI SPY (a buzzer and a button, no screen,
 * no microphone). The taker is a Recon (a microphone and a screen) that wants it. The two are held
 * side by side. The key never goes into the sound, and never onto the radio but sealed for the
 * one taker.
 *
 * What each channel is worth. The radio (ESP-NOW, broadcast on the giver's channel) carries
 * everything, both ways, but anyone within a few hundred metres hears it and can send on it. The
 * sound (skey_modem.h: 11 bytes in 1.64 s, buzzer to microphone) carries little and is public too,
 * but it only reaches about a metre indoors, so what a board hears is, as a rule, what the board in
 * the user's hand played. So the sound carries tags: 80 bits of a hash of the player's public keys.
 * A key on the radio is believed only when its hash matches a tag heard: no one can make a key to
 * match an 80-bit tag (a second preimage) in the seconds a session lasts.
 *
 * The keys. Every session makes new ones, on both boards: X25519 and ML-KEM-768 (FIPS 203), so
 * the key exchange holds if either does, against a quantum computer too. The taker encapsulates to
 * the giver's ML-KEM key and the giver to the taker's, and the session's keys come from all three
 * secrets (HKDF over the transcript): only the giver (its ML-KEM private key) can make the CONF
 * and the KEY the taker will open, and only the taker can open them. Sound tags are hashes, which
 * a quantum computer does not help with in time.
 *
 *   giver                                       taker (GET KEY open: microphone on)
 *   GIVE beep: hdr | tagG ------ sound ------>  heard: the radio onto the beep's channel
 *   OFFER: hdr, X25519 G, ML-KEM ek G --radio-> believed when its hash is tagG
 *         <-- radio -- HELLO: X25519 T, ML-KEM ek T, ct T (encapsulated to ek G)
 *         <-- sound -- TAKE beep: tagT (a hash of the HELLO), when the giver can hear
 *   which HELLO: the one whose hash is the TAKE beep heard (a Recon), or the only one that came
 *   (an OUI SPY; two: no one gets the key)
 *   CONF: ct G (encapsulated to ek T), MAC ---> checked: the giver holds this taker's HELLO
 *   go: a Recon giver, by itself SKEY_SETTLE_MS after its CONF starts; an OUI SPY, when its button
 *   is pressed (the taker's screen says when: only after the CONF checks)
 *   KEY: the fleet key sealed (AES-256-GCM) --> opened; its fingerprint shown; ACCEPT or not
 *         <-- radio -- ACK (a MAC): the giver knows it arrived
 *
 * What stops whom.
 *  - Someone listening (radio and sound): the key goes only sealed under keys from X25519 and
 *    ML-KEM secrets they never see.
 *  - Someone on the radio offering their own keys to the taker (to hand it their key, or to sit in
 *    the middle): their OFFER's hash is not the tag the taker heard. To the giver: a Recon takes
 *    only the HELLO its TAKE beep names; an OUI SPY takes the only HELLO, and when the taker sees
 *    a CONF or KEY for anyone else (another tid) it stops, says so (don't press the button) and
 *    sends ABORT, which stops the giver. A taker sees the CONF of whoever the giver answered: the
 *    giver sends it at once, and its button counts only SKEY_PRESS_MIN_MS later.
 *  - Someone in the room with a speaker: a second giver's beep (different tag) stops the taker; a
 *    second TAKE beep stops a Recon giver. Optional floors (the beep's level, the radio's RSSI)
 *    hold the exchange to boards a hand's width apart.
 *  - Replay: every session's keys are new; an old session's frames match nothing.
 * What is left: someone in the room with a speaker, a microphone and a radio jammer, who wins a
 * race and blocks the taker's warning, AND a user who presses an OUI SPY's button without the
 * taker's word. The taker shows the incoming key's fingerprint and asks before it replaces
 * anything; the firmware can also check the new key opens the fleet's frames heard around it.
 *
 * Radio frames: 'O' 'K' (the mesh's are 'O' 'S'), version, type, sid (the session: tagG's first
 * 4 bytes), tid (the taker's, at random; 0 from the giver to all), piece, pieces, then up to
 * SKEY_PIECE bytes of the message. Messages are sent piece by piece, round after round, until the
 * next step shows they arrived: on a lossy channel nothing waits on one frame.
 *
 * Plain C over chat_crypto.h (X25519, HMAC, SHA-256, AES-GCM, randomness), chat_core.h's HKDF and
 * mlkem768.h: the boards and the host run the same code (test/host/skey_proto_test.cpp runs the
 * protocol with made-up keys over a lossy radio, through the modem, and with attackers). Nothing
 * here touches hardware: the firmware feeds it radio frames, beeps heard and button presses, ticks
 * it, and does what its io says (send a frame, play a beep, move the radio). A giver's state is
 * about 17 KB, a taker's 12 (ML-KEM's keys and working memory), and a board that listens holds the
 * modem's receiver too (23 KB): on a board, the heap, for the session only.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mlkem768.h"
#include "skey_modem.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SKEY_VER          1
#define SKEY_HDR          14                                 /* a radio frame's header */
#define SKEY_PIECE        232                                /* message bytes a frame */
#define SKEY_FRAME_MAX    (SKEY_HDR + SKEY_PIECE)            /* 246: ESP-NOW takes 250 */
#define SKEY_TAG          10                                 /* a beep's tag: 80 bits */

#define SKEY_OFFER_LEN    (1 + 32 + MLKEM768_EK)             /* 1217: hdr, X25519, ML-KEM ek */
#define SKEY_HELLO_LEN    (32 + MLKEM768_EK + MLKEM768_CT)   /* 2304: X25519, ek, ct */
#define SKEY_CONF_LEN     (MLKEM768_CT + 16)                 /* 1104: ct, MAC */
#define SKEY_KEY_PT       66                                 /* length, channel, key (63, zero padded), 0 */
#define SKEY_KEY_LEN      (SKEY_KEY_PT + 16)                 /* 82: sealed, the GCM tag */
#define SKEY_ACK_LEN      16

/* message types */
#define SKEY_M_OFFER 1
#define SKEY_M_HELLO 2
#define SKEY_M_CONF  3
#define SKEY_M_KEY   4
#define SKEY_M_ACK   5
#define SKEY_M_ABORT 6

/* a beep's first byte: kind (top 2 bits), the giver can hear (0x20), the radio's channel (low 4) */
#define SKEY_B_GIVE  0
#define SKEY_B_TAKE  1
#define SKEY_B_HEARS 0x20

/* timing (ms) */
#define SKEY_PACE_MS      12      /* a radio frame each */
#define SKEY_REBEEP_MS    4000    /* a beep again, while what it asks for has not come */
#define SKEY_BEEPS        4       /* beeps at most, each kind */
#define SKEY_TAKE_DELAY   300     /* the TAKE beep after the HELLO starts going out */
#define SKEY_SETTLE_MS    3000    /* a Recon giver: the KEY this long after its CONF, if nothing stopped it */
#define SKEY_PRESS_MIN_MS 1000    /* an OUI SPY giver: its button counts this long after its CONF starts */
#define SKEY_SESSION_MS   90000   /* a session, start to end */
#define SKEY_ASK_MS       60000   /* the taker's question, after the key came */
#define SKEY_TAKERS       3       /* HELLOs a giver holds at once */

/* how a session ended */
enum {
    SKEY_E_NONE = 0,      /* still going */
    SKEY_E_GIVEN,         /* giver: the taker has the key (its ACK) */
    SKEY_E_TAKEN,         /* taker: the key accepted (and wiped from here: the caller has it) */
    SKEY_E_DECLINED,      /* taker: the user said no */
    SKEY_E_TIMEOUT,
    SKEY_E_STOPPED,       /* the user left the screen */
    SKEY_E_TWO_GIVERS,    /* taker: two different GIVE beeps */
    SKEY_E_TWO_TAKERS,    /* giver: two TAKE beeps, or two HELLOs to an OUI SPY */
    SKEY_E_STRANGER,      /* taker: the giver answered another board (a CONF not ours) */
    SKEY_E_LEAKED,        /* taker: the giver sent the key to another board: change the fleet key */
    SKEY_E_ABORTED,       /* the other side (or someone) sent ABORT */
    SKEY_E_BAD,           /* a key that is not one (X25519 or ML-KEM refused it) */
    SKEY_E_BAD_KEY        /* taker: what came is not a fleet key */
};

/* What the protocol asks of the board. */
typedef struct {
    void *ctx;
    void (*send)(void *ctx, const uint8_t *frame, int len);                /* broadcast one radio frame */
    void (*beep)(void *ctx, const uint8_t payload[SKEY_PAYLOAD]);          /* play a beep (skey_encode) */
    void (*tune)(void *ctx, int channel);                                   /* taker: the radio onto this channel */
} skey_io_t;

/* giver states */
enum { SKEY_G_IDLE = 0, SKEY_G_OFFER, SKEY_G_CONF, SKEY_G_KEY, SKEY_G_DONE };

typedef struct {
    bool used, full;
    uint8_t tid[4];
    uint16_t have;
    uint8_t tag[SKEY_TAG];
    uint8_t body[SKEY_HELLO_LEN];
} skey_hello_t;

typedef struct {
    skey_io_t io;
    int state, end;
    bool hears;              /* a microphone (a Recon): the TAKE beep picks the HELLO */
    int rssiMin;             /* HELLO frames weaker than this are not taken (-127: any) */
    float levelMin;          /* TAKE beeps quieter than this (dBFS) are not heard (-200: any) */
    uint32_t t0, confAt, takeAt, nextBeep, nextSend;
    int beeps, cursor;
    bool helloSeen, takeHeard;
    uint8_t takeTag[SKEY_TAG];
    int sel;                 /* the HELLO answered, -1 none */
    uint8_t key[SKEY_KEY_PT - 3];
    int keyLen, meshCh;
    uint8_t xs[32];
    uint8_t dk[MLKEM768_DK];
    uint8_t offer[SKEY_OFFER_LEN];
    uint8_t beep[SKEY_PAYLOAD];
    uint8_t sid[4], hO[32];
    skey_hello_t hello[SKEY_TAKERS];
    uint8_t conf[SKEY_CONF_LEN];
    uint8_t msg[SKEY_KEY_LEN];
    uint8_t th2[32], kKey[32], kAck[32];
    mlkem768_work_t w;
} skey_giver_t;

/* taker states */
enum { SKEY_T_IDLE = 0, SKEY_T_LISTEN, SKEY_T_OFFER, SKEY_T_HELLO, SKEY_T_KEY, SKEY_T_ASK, SKEY_T_DONE };

typedef struct {
    skey_io_t io;
    int state, end;
    float levelMin;          /* GIVE beeps quieter than this (dBFS) are not heard (-200: any) */
    uint32_t t0, askAt, nextBeep, nextSend;
    int beeps, cursor;
    bool heard, giverHears;
    int channel;
    uint8_t give[SKEY_PAYLOAD];       /* the GIVE beep */
    uint8_t take[SKEY_PAYLOAD];       /* ours */
    uint8_t sid[4], tid[4];
    uint8_t offer[SKEY_OFFER_LEN];
    uint16_t offerHave;
    uint8_t xs[32];
    uint8_t dk[MLKEM768_DK];
    uint8_t hello[SKEY_HELLO_LEN];
    uint8_t ssX[32], ssT[32];
    uint8_t conf[SKEY_CONF_LEN];
    uint16_t confHave;
    uint8_t th1[32], th2[32], kKey[32], kAck[32];
    char key[SKEY_KEY_PT - 2];        /* the key that came (in ASK) */
    int meshCh;
    char fp[9];                       /* its fingerprint, 8 hex digits */
    mlkem768_work_t w;
} skey_taker_t;

/* Either side's state all zero is idle: ticks, frames and beeps do nothing until it starts.
 *
 * The giver. start: false when key is not a fleet key (8 to 63 characters, printable, no spaces).
 * radioCh: the channel it is on (its mesh's, 1 to 13), meshCh: the fleet's, handed with the key.
 * hears: a microphone (a Recon). */
bool skey_give_start(skey_giver_t *g, const skey_io_t *io, const char *key, int meshCh, int radioCh, bool hears, uint32_t now);
void skey_give_tick(skey_giver_t *g, uint32_t now);
void skey_give_radio(skey_giver_t *g, const uint8_t *frame, int len, int rssi, uint32_t now);
void skey_give_heard(skey_giver_t *g, const uint8_t payload[SKEY_PAYLOAD], float level_db, uint32_t now);
void skey_give_button(skey_giver_t *g, uint32_t now);
/* An OUI SPY: whether its button counts now (light its LED). */
bool skey_give_ready(const skey_giver_t *g, uint32_t now);
void skey_give_stop(skey_giver_t *g);

/* The taker: start when GET KEY opens (the microphone on). */
void skey_take_start(skey_taker_t *t, const skey_io_t *io, uint32_t now);
void skey_take_tick(skey_taker_t *t, uint32_t now);
void skey_take_radio(skey_taker_t *t, const uint8_t *frame, int len, int rssi, uint32_t now);
void skey_take_heard(skey_taker_t *t, const uint8_t payload[SKEY_PAYLOAD], float level_db, uint32_t now);
/* Whether to show "press the button on the OUI SPY": the giver answered us and waits for it. */
bool skey_take_press(const skey_taker_t *t);
/* In SKEY_T_ASK: the key out (key[64]) and its channel, the session over and wiped. */
bool skey_take_accept(skey_taker_t *t, char key[SKEY_KEY_PT - 2], int *meshCh);
void skey_take_decline(skey_taker_t *t);
void skey_take_stop(skey_taker_t *t);

/* A fleet key's fingerprint as the boards show it: SHA-256("OUISPY-KEY-FP" | key), its first 4
 * bytes in hex (rb_mesh.cpp's keyFingerprint). */
void skey_key_fp(const char *key, char out[9]);
/* Whether a radio frame is this protocol's (the ESP-NOW receive hook, before the mesh's checks). */
bool skey_is_frame(const uint8_t *frame, int len);
const char *skey_end_name(int end);

#ifdef __cplusplus
}
#endif
