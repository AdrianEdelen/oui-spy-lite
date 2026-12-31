/**
 * talk.h - TALK, push to talk: a walkie-talkie between Recons, OUI SPYs and the phone and Mac apps
 * (talk.cpp; the Recon's screen app_talk.cpp).
 *
 * Hold the top button or the screen's big button and speak: the display board's microphone (mic.h)
 * goes through talk_core's TX chain (32 to 16 kHz, levelled, gated), out in 40 ms frames of Opus, one
 * every 40 ms (talk_opus.h), as the apps' microphones do; in IMA ADPCM at 8 kHz with `talk codec adpcm`,
 * and when there is no memory or no time for Opus's encoder. Each frame is a mesh frame of type
 * MESH_T_VOICE, sealed under the fleet key (AES-256-GCM, mesh.cpp) on the S3: the key and the voice
 * never leave it.
 *
 * The radio. On the Recon, the C5's (link_proto.h LINK_T_TALK): while TALK is open (the screen, or an
 * app's talk view) the C5 stops its scan and parks on TALK's channel, sends the sealed frames and
 * hands back what it hears. The S3's own radio stays the mesh's and the phone's. The channel is the
 * mesh's own (MESH, the default: every fleet node's S3 hears it, TALK open or not) or any 2.4 GHz
 * channel 1-11 (the US channels; ESP-NOW and its Long Range rate are 2.4 GHz only on the C5). An OUI
 * SPY has no C5: it talks on the mesh's channel with its own radio.
 *
 * What is heard plays on the Recon itself, out of its beeper, with no phone (piezo_voice.h; VOICE on
 * its TALK screen turns that off, and it was not so before 2026-12-12: the piezo only chirped). While
 * an app connected to this board listens to TALK (talk-app protocol: LINK_T_VOICE in link_proto.h and
 * the `talk app|pttapp|up` lines), the phone or the Mac plays it and the board stays at its chirps: an
 * over coming in, the talker's roger when it ends (a low blip when it just stopped), BUSY; CHIRP turns
 * those off. SETTINGS > BUZZER muted silences the voice and the chirps. One side talks at a time
 * (talk_core.h's floor): the microphone is off while a voice plays. The app's microphone can talk too,
 * through this board's radio; with no microphone of its own (OUI SPY) that is the only way.
 *
 * In a conversation. `talk ptt|pttapp on <NODEID|gGROUP>` talks in a direct message or a group: the
 * over's frames go as version 2 (talk_core.h), sealed again under that conversation's own key
 * (chat.cpp chat_voice_tx, chat_core.h's voice seal), so only its boards can open them; a press with
 * no key for it here is refused at once (ERR talk). One heard is opened first (chat_voice_rx): one not
 * for this board is dropped and never takes the floor. Opened, it goes to the app whatever its view
 * (it is this board's own to hear, as a message is); TALKST says each over's conversation ("conv").
 * This board's own button and screen always talk to the fleet.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Who holds the talk button (each its own bit: the screen's finger and the top button together
 * are one press). APP: the app's microphone. */
enum { TALK_BY_SCREEN = 1, TALK_BY_BUTTON = 2, TALK_BY_CONSOLE = 4, TALK_BY_APP = 8 };

void talk_service(void);              /* every shell loop pass (rbmesh_tick), whatever is on screen */
void talk_screen(bool open);          /* the TALK screen open: the microphone warm, the radio TALK's */
void talk_ptt(int who, bool down);
bool talk_button_keyed(void);         /* the top button keys an over now (shell.cpp's restart hold leaves it be) */

int talk_state(void);                 /* talk_core.h: TALK_IDLE, TALK_TX, TALK_RX, TALK_BUSY */
bool talk_refused(void);              /* the press held was refused: let go and press again */
void talk_peer(char out[7]);          /* who talks to us (RX, BUSY), or who did last */
uint32_t talk_over_ms(void);          /* how long this over has gone on (TX, RX) */
uint32_t talk_ago_ms(void);           /* since the last over heard ended (0: none yet) */
float talk_level(void);               /* 0..1: TX the voice going out, RX the signal coming in */
bool talk_tx_from_app(void);          /* the over on the air is the app's microphone (`talk pttapp`) */

/* The channel: 0 MESH (the mesh's own), else 1-11. talk_channel is the one in use, talk_mhz its
 * frequency. Setting another than MESH needs a C5 (false on an OUI SPY). Kept in NVS. */
uint8_t talk_freq(void);
bool talk_set_freq(uint8_t f);
uint8_t talk_channel(void);
uint16_t talk_mhz(void);

/* The radio TALK has now: 0 none (the mesh down, or the C5 not answering on another channel),
 * 1 this board's own (the mesh's channel), 2 the C5 parked on TALK's channel. */
int talk_radio(void);
bool talk_mesh_up(void);              /* the mesh is up */
bool talk_sealed(void);               /* frames sealed under a fleet key (none set: in the clear) */
bool talk_muted(void);                /* SETTINGS > BUZZER muted: no chirps, no voice */
bool talk_chirp(void);
void talk_set_chirp(bool on);         /* kept in NVS */
bool talk_voice(void);                /* what is heard plays on this board's own beeper (piezo_voice.h) */
void talk_set_voice(bool on);         /* kept in NVS */
bool talk_app_plays(void);            /* ... but an app that listens to TALK plays it now */
bool talk_toning(void);               /* a chirp is on, its rests too (any task) */
void talk_chirp_chat(void);           /* chat.cpp: a message came (two quick blips, as CHIRP allows) */
int8_t talk_rssi(void);               /* the newest frame heard, dBm, within 2 s (0: none) */

/* The signal bar's history: the newest n slots of TALK_RF_SLOT_MS first, the strongest frame heard
 * in each (dBm, -128 none) and whether this board sent in it. */
#define TALK_RF_SLOT_MS 100
int talk_rf(int8_t *rssi, uint8_t *sent, int n);

bool talk_holds_radio(void);          /* rb_mesh.cpp: keep the S3's radio on the mesh's channel */
/* The C5 is parked on TALK's channel and scans nothing: TALK is open here, or an over is on the air or was just
 * heard; *phone: for the phone's talk page alone. (c5_coscan.cpp: whose the C5 is, for FREEDRIVER to say.) */
bool talk_has_c5(bool *phone);
bool talk_wants_air(void);            /* rb_ble.cpp: no BLE scan on this radio while voice or a picture is on it */
bool talk_voice_air(void);            /* an over on this radio (or a moment after): chat's pictures wait */

/* The TALK screen's redraw costs, for the `talk` line: canvas us, push us, longest loop gap ms. */
extern uint32_t g_talk_draw_us, g_talk_push_us, g_talk_gap_ms;

#ifdef __cplusplus
#include <Arduino.h>
bool talk_console(const String &verb, const String &rest);
#endif
