/**
 * app_doom_sound.h - DOOM's sound on the Recon's beeper, while the module is open (app_doom.cpp).
 *
 * The game says what plays (lib/doom/doom_snd.h); a task here makes the samples, 49,716 a second, fits them to the
 * beeper (doom_tune.h) and sends them to its pin as bits, 64 a sample, through the second I2S port. 18 KB of internal
 * RAM while it runs, none when DOOM is closed. Without them the game plays silent.
 *
 * The Recon's own sounds come first (rb_buzz.h, doom_turn): a beep, a detection, a heartbeat has the beeper at once,
 * and the game goes on at 7 percent until a moment after the last of them. SETTINGS > BUZZER off: no sound at all.
 *
 * Console: `doom sound [0|1 | low HZ | note DB | gain DB | push DB | duck PERCENT]`, kept until a restart.
 */
#pragma once
#if defined(RB_DOOM) && RB_DOOM
#include <stddef.h>
#include "doom_snd.h"

typedef struct doom_sound doom_sound_t;

doom_sound_t *doom_sound_start(void);            /* silent until doom_sound_off(.., false). NULL: no memory for it */
doom_snd_t *doom_sound_snd(doom_sound_t *s);     /* doom_host_t's: what the game plays on, */
void doom_sound_hold(doom_sound_t *s, bool on);  /* ... and holds while it does */
void doom_sound_off(doom_sound_t *s, bool off);  /* the game stands still or is not on the screen: its sound too */
void doom_sound_stop(doom_sound_t *s);           /* over, in 60 ms, the pin given back; not from the loop */
void doom_sound_free(doom_sound_t *s);           /* after that */

/* For the `doom` line: the share of its core it took since the last call, how often it came too late, its stack. */
int doom_sound_line(doom_sound_t *s, char *to, size_t n);
bool doom_sound_console(doom_sound_t *s, const char *t);       /* False: no such setting */
#endif
