/**
 * skey_link.h - the sound key on a board (skey_link.cpp): skey_proto.h's protocol and skey_modem.h's
 * tones wired to the radio, the buzzer, the microphone and the OUI SPY's button, for the Recon's
 * screen (app_skey.cpp: MESH > SECURITY > SOUND KEY), the console (`skey`) and the phone app (SKEY
 * lines).
 *
 * Who does what. A Recon gives its fleet key or takes one; an OUI SPY (no microphone, no screen) only
 * gives, started from the app or by holding its button 2 s, and its button (or the app) sends the key
 * when the taker's screen says so. The key never goes into the sound and never onto the radio but
 * sealed for the one taker (skey_proto.h); the taker shows its fingerprint before anything changes.
 *
 * The radio. For the session the mesh lends its radio (rb_mesh.h rbmesh_radio_borrow: no mesh sends,
 * no channel heal, a sniffer paused) and the session's frames go out as ESP-NOW broadcasts on the
 * mesh's channel (the giver's) or the channel the giver's beep names (the taker's). A board whose mesh
 * runs keeps its ESP-NOW and sees the session's frames first (mesh.h meshSetRawRx); a board without
 * one (a Recon with no fleet key yet) starts ESP-NOW itself, with the mesh's Long Range settings, and
 * stops it after. The key taken: rbmesh_join sets it and the fleet's channel, and the mesh comes up on
 * them at once.
 *
 * The sound. A beep is a run of tones on the buzzer (shell.h shell_tones), every step on its time. A
 * Recon listens while its session runs (mic.h MIC_BY_KEY, its own tap): the microphone's task copies
 * each read into a ring, and the loop feeds the modem, so the decoder's stack and time stay in the
 * loop. A giver Recon listens for the taker's TAKE beep; one whose microphone fails gives as an OUI
 * SPY does (SEND on its screen).
 *
 * Memory: the session (17 KB giving, 12 taking), the modem's receiver (19 KB), the sample ring and the
 * frame queue, all on the heap (PSRAM) for the session only, and wiped before they go back.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* What a session is doing, for a screen. */
enum {
    SKL_NONE = 0,
    SKL_G_BEEP,       /* giving: its beep out, waiting for a taker's answer */
    SKL_G_CHECK,      /* a taker answered: the keys checked both ways */
    SKL_G_PRESS,      /* (no microphone) its button sends the key now */
    SKL_G_SEND,       /* the key out, waiting for the taker's word that it came */
    SKL_T_LISTEN,     /* taking: the microphone on, waiting for a giver's beep */
    SKL_T_HEARD,      /* a giver heard: its keys coming */
    SKL_T_CHECK,      /* ours sent: the giver checks them */
    SKL_T_PRESS,      /* checked: the giver's button sends the key */
    SKL_T_KEY,        /* checked: the key coming */
    SKL_T_ASK,        /* the key came: its fingerprint, take it or not */
    SKL_DONE          /* over (end says how) */
};

/* How a session ended: skey_proto.h's SKEY_E_*, and the board's own after them. */
#define SKL_E_MIC 20     /* the microphone stopped (or runs at another rate: `mic rate`) */

typedef struct {
    bool give;           /* giving (else taking): the session running, or the one that ended */
    uint8_t phase;       /* SKL_* */
    uint8_t end;         /* skey_proto.h SKEY_E_* once SKL_DONE */
    bool heard;          /* taker: a giver's beep heard this session */
    bool giverRecon;     /* taker, once heard: the giver has a microphone (a Recon) */
    bool hears;          /* giver: this board hears the taker's beep (its microphone runs) */
    bool joined;         /* taker, after TAKEN: the mesh on the new key */
    uint8_t channel;     /* the radio's channel for the session (0: not known yet) */
    uint8_t meshCh;      /* taker, from ASK on: the fleet's channel that came with the key */
    char fp[9];          /* giver: its key's fingerprint; taker, from ASK on: the key that came's */
    char haveFp[9];      /* taker: the key it holds now ("" none) */
    float level;         /* the microphone's level now, dBFS (-140: off) */
    uint32_t leftS;      /* seconds before the session gives up */
    uint32_t seq;        /* changes with everything above but level and leftS */
} skl_status_t;

/* Start giving this board's fleet key / taking one (a Recon: its microphone). False, with why (for a
 * screen: upper case, short), when it cannot: no key, no microphone, the radio busy, no memory. A new
 * start ends the session before it, and forgets a finished one. */
bool skl_give(const char **why);
bool skl_take(const char **why);
/* The user left: the session ends (the other side is told) and is forgotten. */
void skl_stop(void);
/* The taker's answer in ASK: the key set and the mesh on it (rb_mesh.h rbmesh_join), or not. */
bool skl_accept(const char **why);
void skl_decline(void);
/* The giver's button (an OUI SPY's, a Recon's SEND, the app's): the key goes, if it is time. */
bool skl_press(void);
/* Every loop pass (shell_service_tick): frames, samples, the protocol's timers, the OUI SPY's button. */
void skl_tick(void);
void skl_status(skl_status_t *out);
bool skl_running(void);
/* The Recon's SOUND KEY screen (app_skey.cpp), opened from a menu (back returns to it) or by the
 * console's `skey give|take` (the phone's sheet); nothing when it is already up. */
void skey_open(void);

#ifdef __cplusplus
}
#include <Arduino.h>
/* `skey`: the state (one SKEY {...} line); `skey give|take|stop|go|accept|decline`. Every change of
 * phase also goes out as a SKEY line on its own (the phone app follows them). */
bool skey_console(const String &verb, const String &rest);
#endif
