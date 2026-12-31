/**
 * piezo_voice.h - a voice heard over TALK out of the Recon's own beeper, live, with no phone. The user,
 * 2026-12-12, hearing DOOM from it: "are you sure we can't do voice/recieve on this. it sounds good as fuck",
 * "i believe we can hack this shit together based on what i'm seeing here", "i know we can do this!". The sound
 * itself is piezo_voice_core.h's; this is the board's side of it.
 *
 *   the loop   talk.cpp hands over the floor's talker frame by frame, says when the over is done, and wants quiet
 *              when this board's own button is pressed; piezo_voice_service, every pass, takes everything back once
 *              a voice is over
 *   its task   only while there is a voice (core 1, above the loop): the frames out of the ring, 4 ms of sound at a
 *              time through the core, to I2S_NUM_1's data line, which has the beeper's pin by rb_buzz_stream
 *              (rb_buzz.h): what the Recon itself has to say comes first, and the BUZZER switch silences it
 *   a voice    from a Recon's microphone (ADPCM) or an app's (Opus, lib/opus_dec), as it came over the air
 *   memory     while it plays, about 16 KB of internal RAM (the port's buffers, the task's stack), the rest in
 *              PSRAM; all of it given back after. The radios first: with less than 44 KB left beside it, it waits
 *              0.3 s (a game's sound gives its own back meanwhile), then this voice is not said
 *   the port   I2S_NUM_1 is taken as a voice comes and given back after it. Whatever else uses it (a game's sound)
 *              gives it up while piezo_voice_busy, and takes it again after; till then it is asked for, half a
 *              second long
 *
 * Who plays a voice, the board or an app that hears it too, is talk.cpp's to say (voice_here).
 *
 * Console, for the bench: `voice` (piezo_voice_console).
 */
#pragma once

#include <Arduino.h>
#include <stdbool.h>
#include <stdint.h>

#include "talk_core.h"

#ifndef PIEZO_VOICE
#ifdef BOARD_OUISPY_XIAO
#define PIEZO_VOICE 0               /* the bare OUI SPY: its app plays what it hears */
#else
#define PIEZO_VOICE 1
#endif
#endif

#if PIEZO_VOICE
/* A new over's number: each one's frames are handed over with their own. id: the board it comes from (3 bytes; NULL:
 * nobody's); a talker heard before has his next over moved up, or not, from its first word. */
uint8_t piezo_voice_next(const uint8_t *id);
/* A frame of it, as it came in (its data is copied). */
void piezo_voice_frame(const talk_frame_t &f, uint8_t over);
/* The over is done, whether its END came or not: what is here of it is still said. */
void piezo_voice_end(uint8_t over);
/* Quiet, now. */
void piezo_voice_stop(void);
/* Every pass. */
void piezo_voice_service(uint32_t now);
/* A voice plays, or is about to: what beeps without end waits (the FPV beeper, the motion tracker, Foxhunter), the
 * microphone is off, and I2S_NUM_1 is the voice's. */
bool piezo_voice_busy(void);
/* The number of the over being said; -1: none. */
int piezo_voice_over(void);
bool piezo_voice_console(const String &verb, const String &rest);
#else
static inline uint8_t piezo_voice_next(const uint8_t *) { return 0; }
static inline void piezo_voice_frame(const talk_frame_t &, uint8_t) {}
static inline void piezo_voice_end(uint8_t) {}
static inline void piezo_voice_stop(void) {}
static inline void piezo_voice_service(uint32_t) {}
static inline bool piezo_voice_busy(void) { return false; }
static inline int piezo_voice_over(void) { return -1; }
#endif
