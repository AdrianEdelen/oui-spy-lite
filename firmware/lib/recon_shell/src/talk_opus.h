/**
 * talk_opus.h - this Recon's own microphone as Opus (lib/opus_enc): what the apps' microphones send over TALK, so
 * every board and app that plays theirs plays this one. As ADPCM a voice came out of the other Recon's beeper as a
 * hiss: that is loud from 2.5 to 5 kHz only, where ADPCM's own noise is nearly as loud as the voice.
 *
 *   its task   made as the button is pressed and gone, with all it took, once the over's last frame is packed. Core 0,
 *              under the radios and over the maps: core 1 has the loop, the microphone and a voice being said. The
 *              frames are talk.cpp's, in its ring, 16 kHz (talk_core.h talk_wide_run): they wait there for it, so
 *              what is said while it starts is not lost
 *   memory     PSRAM: 36 KB of stack (esp_expression_with_stack.h: the task goes over to it and comes back before it
 *              ends) and 10 KB of Opus's own; internal RAM: 4 KB. The radios first: with less than 44 KB left beside
 *              it there is none, and the over goes as ADPCM. (What a voice being said has, it gives back as the
 *              button is pressed: that is waited for, 150 ms at the most)
 *   behind     with three frames waiting it does the next ones the quick way, till it has caught up. One that still
 *              waits after a quarter of a second, or with no encoder here, talk.cpp packs itself, as ADPCM
 *
 * While flash is written a stack in PSRAM is not there: nothing in the task writes any, or may.
 *
 * Console: `talk codec` (talk.cpp), `talk codec time` here.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifndef TALK_OPUS_TX
#ifdef BOARD_OUISPY_XIAO
#define TALK_OPUS_TX 0              /* the bare OUI SPY has no microphone */
#else
#define TALK_OPUS_TX 1
#endif
#endif

#if TALK_OPUS_TX
/* The loop's. A voice is about to come: the encoder for it, or false, there is no memory (one that is still here from
 * the voice before does). */
bool talk_opus_start(void);
/* No more of it comes, and all of it is packed (or is not to be): it goes. */
void talk_opus_stop(void);
/* What waits will be packed: it is here, or about to be. */
bool talk_opus_here(void);
/* Every pass: memory taken, and given back. */
void talk_opus_service(uint32_t now);
/* Its numbers since the start, for the status line: a JSON object. */
void talk_opus_numbers(char *out, size_t cap);
/* `talk codec time [<0-10>]`: two seconds and a half of a made-up voice, a frame each 40 ms as the microphone has
 * them, timed; the answer comes when it is done. False: a voice is being packed, or no memory. */
bool talk_opus_time(int complexity);

/* talk.cpp's. An encoder starts: at the oldest frame there is. */
void talk_opus_begins(void);
/* ... called from its task: the next frame that waits (false: none does), and the packet of it. */
typedef struct {
    const int16_t *pcm;             /* TALK_WIDE_N samples */
    bool first;                     /* a voice begins with it */
    int behind;                     /* how many wait after it */
    uint32_t ms;                    /* when its last sample came in */
} talk_opus_in_t;
bool talk_opus_next(talk_opus_in_t *f);
void talk_opus_packed(const uint8_t *packet, int n);
#else
static inline bool talk_opus_here(void) { return false; }
#endif
