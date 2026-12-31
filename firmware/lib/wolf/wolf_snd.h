/**
 * wolf_snd.h - Wolfenstein 3D as it sounded on a PC with a Sound Blaster: its recorded voices and shots (VSWAP's last
 * pages, 7,042 bytes a second), its sound card effects and its music, both of them on one chip as they were there (the
 * effects on its first voice, the music on the rest), or the PC's speaker. Mixed by DOOM's mixer (doom_snd.h), which
 * makes one channel of it for the Recon's beeper. Plain C, tested on the host.
 *
 * ID_SD. Wolfenstein 3D, (C) 1992 Id Software, Inc.; Wolf4SDL (C) 2007-2011 Moritz "Ripper" Kroll; Intenseflow
 * (C) 2010-2026 Fabian Greffrath. GPL, version 2 or any later one (LICENSE).
 */
#pragma once
#include "doom_snd.h"
#include "wolf_data.h"
#ifdef __cplusplus
extern "C" {
#endif

/* The songs, as the file has them (those of the free episode). */
enum {
    WOLF_MUS_NONE = -1, WOLF_MUS_CORNER = 0, WOLF_MUS_WARMARCH = 2, WOLF_MUS_GETTHEM = 3, WOLF_MUS_NAZI_NOR = 7, WOLF_MUS_POW = 9,
    WOLF_MUS_SEARCHN = 11, WOLF_MUS_SUSPENSE = 12, WOLF_MUS_WONDERIN = 14, WOLF_MUS_ENDLEVEL = 16, WOLF_MUS_ROSTER = 23, WOLF_MUS_URAHERO = 24,
    WOLF_SONGS = 27,
};
enum { WOLF_FX_NONE, WOLF_FX_SPEAKER, WOLF_FX_ADLIB };  /* Sound's first three */

typedef struct {
    doom_snd_t *s;                      /* NULL: there is no sound; everything below is still right */
    void (*hold)(void *ctx, bool on);   /* keeps the task that plays out, (true) .. (false) */
    void *ctx;
    const wolf_data_t *d;
    const uint8_t *audio;               /* AUDIOT.WL1 */
    uint8_t effects, digital, music;    /* WOLF_FX_*; the recorded ones; the songs: on or off */
    int8_t song;
    uint8_t next;                       /* which of the mixer's channels is the next one's */
    struct { int8_t sound; bool at; int32_t x, y; } ch[DOOM_SND_FX];       /* what plays on it, and where in the level */
    /* the player's own task reads and writes from here on, under hold */
    const uint8_t *mus, *musAt;         /* register, value, and so many 700ths of a second until the next */
    uint32_t musLen, musLeft, musWait;
    const uint8_t *fx;                  /* a byte each 140th of a second: a pitch */
    uint32_t fxLeft;
    uint8_t block, fifth;
    bool pc;                            /* it is the speaker's */
    uint32_t pcStep, pcPhase;
    uint32_t tick;                      /* samples until the next 700th, x 700 */
    volatile uint16_t priority;         /* the running effect's; 0: none runs */
} wolf_snd_t;

void wolf_snd_open(wolf_snd_t *w, doom_snd_t *s, void (*hold)(void *, bool), void *ctx, const wolf_data_t *d, const uint8_t *audio);
void wolf_snd_close(wolf_snd_t *w);
/* Sound's three pages. What is off stops. */
void wolf_snd_set(wolf_snd_t *w, int effects, bool digital, bool music);

typedef struct { int32_t x, y; int16_t angle; } wolf_ear_t;      /* where he who hears it stands */
/* A sound (WOLF_SND_*) right here, or out in the level at x, y. Returns how long it lasts, ms; 0: nothing is to be heard. */
int wolf_snd_play(wolf_snd_t *w, int sound);
int wolf_snd_at(wolf_snd_t *w, int sound, const wolf_ear_t *ear, int32_t x, int32_t y);
/* He has moved: those out in the level are as loud as they are from here. */
void wolf_snd_ear(wolf_snd_t *w, const wolf_ear_t *ear);
void wolf_snd_song(wolf_snd_t *w, int song);             /* WOLF_MUS_*, over and over; the one that plays goes on */
bool wolf_snd_on(const wolf_snd_t *w);                   /* an effect or a voice is to be heard */
int wolf_snd_ms(const wolf_snd_t *w, int sound);         /* how long it would last */

#ifdef __cplusplus
}
#endif
