/* doom_snd.h - DOOM as it sounds on a PC with a Sound Blaster: its recorded effects (the game file's DS lumps),
 * eight at a time, and its music on the card's chip (doom_mus.h), in one channel, DOOM_OPL_HZ samples a second.
 * How loud each effect is is DOOM 1.9's; the songs, which are not all as loud, are brought to one level against them. What
 * the Recon's beeper makes of it is doom_tune.h's.
 * No state of its own: all of it is in the doom_snd_t given, which wants fast memory (3 KB). It has no lock either:
 * whoever runs it on another task than the one that starts and stops sounds keeps the two apart. */
#pragma once
#include "doom_mus.h"
#ifdef __cplusplus
extern "C" {
#endif

#define DOOM_SND_FX 8

typedef struct {
    doom_mus_t mus;
    struct {
        const uint8_t *at, *end;        /* its next byte; NULL: nothing on this one */
        uint32_t frac, step;            /* 16ths of 16 bits of a byte; a sample's */
        const uint8_t *again;           /* from here on over and over (doom_snd_again), NULL: once */
        int32_t soft;                   /* the low-pass behind it, */
        uint16_t by;                    /* ... how quickly it follows: 32768 at once */
        uint8_t volume;                 /* 0 .. 127 */
    } fx[DOOM_SND_FX];
    uint8_t full;                       /* DOOM's volume for the effects, 0 .. 127, 64 as it comes (each has its own besides) */
    int32_t was;                        /* the music: its last sample, */
    float steps, up;                    /* ... how far it goes from one to the next of late, what it is multiplied with */
    /* Another game's music, in place of DOOM's songs: it adds its next n samples to what `to` holds (NULL: their time
     * goes by unheard), on mus.opl or anything else. NULL: DOOM's. */
    void (*tune)(void *ctx, int32_t *to, int n);
    void *tuneCtx;
} doom_snd_t;

/* genmidi: the game file's lump of that name, n bytes that stay where they are. False: no music without it. */
bool doom_snd_init(doom_snd_t *s, const uint8_t *genmidi, int n);
/* An effect from its start: a DS lump, n bytes that stay where they are until it is over or stopped. False: not one. */
bool doom_snd_start(doom_snd_t *s, int ch, const uint8_t *lump, int n, int volume);
/* The same of n bytes as they are, with no header, hz of them a second. */
bool doom_snd_raw(doom_snd_t *s, int ch, const uint8_t *from, int n, uint32_t hz, int volume);
/* What ch plays goes on from `from`, a place in it, whenever it comes to its end. */
void doom_snd_again(doom_snd_t *s, int ch, const uint8_t *from);
void doom_snd_volume(doom_snd_t *s, int ch, int volume);
void doom_snd_stop(doom_snd_t *s, int ch);
static inline bool doom_snd_on(const doom_snd_t *s, int ch) { return s->fx[ch].at != 0; }
/* Everything stops; nothing it was given is looked at again (the music's last notes ring out). */
void doom_snd_drop(doom_snd_t *s);
/* The next n samples (even): +-32768 is a sample at its loudest; more than that when much sounds at once. */
void doom_snd_run(doom_snd_t *s, int32_t *to, int n);
/* Their time goes by unheard. */
void doom_snd_skip(doom_snd_t *s, int n);
/* How loud all of it is to be, 0 .. 1 (doom_tune_loud): the louder of DOOM's two volumes, whole from the middle up. */
float doom_snd_loud(const doom_snd_t *s);

#ifdef __cplusplus
}
#endif
