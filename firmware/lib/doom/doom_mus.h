/* doom_mus.h - DOOM's songs on the music chip (doom_opl.h), played the way DOOM 1.9's own driver for an AdLib or
 * Sound Blaster did (its sound library, DMX): the game file's D_ lumps (MUS: notes for sixteen channels, 140 ticks a
 * second) with the instruments of its GENMIDI lump, nine notes at a time at most. Which note gives way when there
 * are more, how loud a channel is, how an instrument of two voices is detuned: all as that driver had it.
 * No state of its own. A song is read where it lies, and any file will do: a broken one ends early. */
#pragma once
#include "doom_opl.h"
#ifdef __cplusplus
extern "C" {
#endif

#define DOOM_MUS_HZ 140                 /* ticks a second */

typedef struct {
    doom_opl_t opl;
    const uint8_t *bank;                /* GENMIDI's instruments: 128, and 47 drums (NULL: none, no sound) */
    const uint8_t *song;
    int len, start, at;
    int32_t wait;                       /* until the next events: 140ths of a sample */
    bool playing, paused, loop;
    uint8_t volume;                     /* the player's, 0 .. 127: the most a channel can have */
    struct { uint8_t instr, base, volume, velocity; int8_t bend; } ch[16];
    struct {
        uint8_t ch, key, note, instr, second, loud;
        bool set;                       /* it has that instrument's registers */
        uint8_t car, mod;               /* its two level registers as written */
        uint16_t freq;
    } v[DOOM_OPL_VOICES];
    uint8_t used[DOOM_OPL_VOICES], free[DOOM_OPL_VOICES], usedN, freeN;         /* in the order taken, let go */
} doom_mus_t;

/* genmidi: the lump, n bytes of it (it stays where it is). False: not one, and there is no music. */
bool doom_mus_init(doom_mus_t *m, const uint8_t *genmidi, int n);
/* A song from its start, n bytes that stay where they are until it is stopped. False: not one. */
bool doom_mus_play(doom_mus_t *m, const uint8_t *song, int n, bool loop);
void doom_mus_stop(doom_mus_t *m);      /* its last notes ring out */
void doom_mus_pause(doom_mus_t *m, bool on);
void doom_mus_volume(doom_mus_t *m, int volume);
/* n samples (even) at DOOM_OPL_HZ, added to what `to` holds. */
void doom_mus_run(doom_mus_t *m, int32_t *to, int n);
/* The time of n samples goes by unheard: the song goes on, no sample is made. */
void doom_mus_skip(doom_mus_t *m, int n);

#ifdef __cplusplus
}
#endif
