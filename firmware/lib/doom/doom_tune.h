/* doom_tune.h - the game's sound (doom_snd.h) made fit for the Recon's beeper, and the bits that play it there.
 *
 * The beeper is a piezo of 12 mm on a pin that is either on or off. Switched 100,000 times a second, which no one
 * hears, and on for more or less of each turn, the pin gives it any voltage in between: 32 steps, and what each
 * rounds off goes into the next, so that what is left of it lies above what the piezo can do.
 *
 * It is loud around 4 kHz and next to dumb under 1 kHz, and its voltage goes no further than the battery lets it. So,
 * in this order:
 *   low     what is under it is taken out: nobody would hear it, and it would take up most of the voltage
 *   note    the piezo's own note is turned down, or all there is would ring like it
 *   gain    up, as far as this, and never past the end: a look ahead of 1.3 ms turns it down before a shot, not
 *           at it, and it comes back up after
 *   push    ... and this much past it, the tops rounded: the same notes, half as loud again all in all
 *   duck    what is left of it while something of the Recon's own sounds (the user: 7 percent)
 * DOOM's own volumes are between the music and the effects as ever; with both turned down all of it is (doom_tune_loud),
 * or the gain would bring it back up.
 * Who has the beeper when is doom_turn's. No state of its own; plain C, the same on the host. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define DOOM_TUNE_N 64                  /* samples at a time, DOOM_OPL_HZ a second */

typedef struct {
    float low;                          /* Hz */
    float note;                         /* dB */
    float gain;                         /* dB */
    float push;                         /* dB */
    float duck;                         /* 0 .. 1 */
} doom_tune_set_t;
#define DOOM_TUNE_SET { 1000, 3, 32, 9, 0.07f }

typedef struct { float b0, b1, b2, a1, a2, z1, z2; } doom_biquad_t;

typedef struct {
    doom_tune_set_t set;
    doom_biquad_t low, note;
    float up, push;                     /* the gain, and samples to 1; the push */
    float loud;                         /* all of it: 0 .. 1 */
    float late[DOOM_TUNE_N];            /* the samples before, on their way out */
    float room, held;                   /* what those may be multiplied with; where the limiter is */
    float level, mid;                   /* where the ducking is; 0 the pin is off, 1 it stands in the middle */
    int32_t e1, e2;                     /* what the last steps rounded off */
} doom_tune_t;

enum { DOOM_TUNE_OFF, DOOM_TUNE_DUCK, DOOM_TUNE_ON };         /* silent, and the pin low 20 ms on; as low as duck; as it is */

void doom_tune_init(doom_tune_t *t, const doom_tune_set_t *set);
void doom_tune_sets(doom_tune_t *t, const doom_tune_set_t *set);             /* while it plays */
static inline void doom_tune_loud(doom_tune_t *t, float loud) { t->loud = loud < 0 ? 0 : loud > 1 ? 1 : loud; }
/* n samples in (whole DOOM_TUNE_Ns), two words a sample out: the pin, the top bit first. */
void doom_tune_run(doom_tune_t *t, const int32_t *in, uint32_t *bits, int n, int how);
static inline bool doom_tune_still(const doom_tune_t *t) { return t->mid <= 0; }         /* silent, and the pin low */

/* Whose the beeper is. What the Recon has to say comes first: while that sounds it has the pin; the game goes on
 * turned down, in between and for a moment after, and then comes back up. The pin is taken and given back only while
 * what comes out is low, as it is without the game: anything else would be a click. */
#define DOOM_TURN_KEEP 300              /* ms of nothing more until the game is let up again */
#define DOOM_TURN_WAY  8                /* blocks on their way to the pin */
typedef struct {
    uint32_t last;                      /* when something of the Recon's sounded last, */
    bool own, dip;                      /* ... not long ago; the game has to go down to low before it may have the pin */
    uint16_t high;                      /* the blocks on their way that are not low, the last made the lowest bit */
} doom_turn_t;
/* Before each block. off: the game is to be silent; mute: so is the beeper; own: something of the Recon's sounds;
 * low: the block before ended low (doom_tune_still); now: ms. How this one is to be (DOOM_TUNE_*), and whether the pin
 * is to be the game's. */
int doom_turn(doom_turn_t *t, bool off, bool mute, bool own, bool low, uint32_t now, bool *pin);
static inline bool doom_turn_over(const doom_turn_t *t) { return !(t->high << (16 - DOOM_TURN_WAY) & 0xffff); }   /* all that is on its way is low */

#ifdef __cplusplus
}
#endif
