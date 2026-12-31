/* doom_opl.h - the music chip of an AdLib or Sound Blaster card, Yamaha's YM3812 (OPL2), as DOOM's music was
 * written for it: nine voices of two operators, told what to play through its registers. Its own sample rate, its
 * tables, its envelope steps and its shallow tremolo and vibrato, so a song sounds as it did on the card. What
 * DOOM never asks of it is left out (the drum mode, the timers).
 * No state of its own: it all is in the doom_opl_t given, which wants fast memory (3 KB). */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define DOOM_OPL_HZ     49716           /* its samples a second: 14.318 MHz / 288 */
#define DOOM_OPL_VOICES 9

typedef struct {
    uint32_t phase, step;               /* 19 bits, of which the top ten are the place in the wave; a sample's step */
    uint16_t env;                       /* 0 full on .. 511 off, 0.1875 dB each */
    uint16_t base;                      /* what its total level and its key scale take off */
    uint8_t stage;                      /* attack, decay, sustain, release */
    uint8_t rate[4];                    /* each stage's, with the key's scale: 0 none, else 4 .. 63 */
    uint8_t held;                       /* the level the decay ends at (env >> 4) */
    uint16_t mute, neg;                 /* the wave: where it is silent, where below zero (bits of the place) */
    uint8_t r20, r40, r60, r80;         /* its registers as written */
} doom_opl_op_t;

typedef struct {
    doom_opl_op_t op[2];                /* the modulator, the carrier */
    int16_t last[2];                    /* what the modulator gave out last, and before that */
    uint16_t num;                       /* its pitch: f-number, block */
    uint8_t block, key, feedback, add;
    uint8_t ksv;
} doom_opl_voice_t;

typedef struct {
    uint16_t sine[512];                 /* half a wave, as what it takes off in 1/256 of 6 dB */
    uint16_t exp[256];                  /* ... and back to a level */
    doom_opl_voice_t v[DOOM_OPL_VOICES];
    uint32_t t;                         /* samples so far */
    uint8_t tremPos, trem, vib;
    uint8_t tremShift, vibShift, split, waves;
} doom_opl_t;

void doom_opl_init(doom_opl_t *o);
void doom_opl_write(doom_opl_t *o, uint8_t reg, uint8_t v);
/* n samples (even), added to what `to` holds: each voice gives at most +-4084. */
void doom_opl_run(doom_opl_t *o, int32_t *to, int n);
/* Nothing sounds: a run would add nothing. */
bool doom_opl_quiet(const doom_opl_t *o);

#ifdef __cplusplus
}
#endif
