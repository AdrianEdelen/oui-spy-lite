#pragma once
/**
 * hold_core.h - the vibration motor held by its caller (haptic.cpp haptic_hold): FOXHUNTER's spin
 * sweep hums weak to strong with the signal where the Recon points, and pulses on the strongest
 * spot (fox_hunt.cpp, fox_feel_core.h). Plain C, no hardware, tested on the host
 * (test/host/fox_feel_test.cpp). haptic.cpp runs hold_tick every HOLD_TICK_MS on its esp_timer,
 * under its lock, so a slow pass of the shell loop never stretches a pulse or leaves the motor on.
 *
 *   the beats   off the spot (it was a hum all the time) a beat of HOLD_BEAT_ON_MS at the hum's
 *               duty, HOLD_BEAT_SLOW_MS apart at strength 0 to HOLD_BEAT_FAST_MS at 255.
 *   the hum     the beats' duty: strength 0 is HOLD_FLOOR, 43 % (1.4 V: the motor, an LD-SM-430 ERM rated 2.7 V on
 *               3.3 V, barely turns below about a third), strength 255 the duty of SETTINGS >
 *               VIBRATE's level (LOW 55 %, MED 68 %, HIGH 80 %, the cap), straight between. It moves
 *               HOLD_SLEW a tick at most, so a turn feels smooth and a reading that jumps does not.
 *   the pulses  the hum stops at once; HOLD_PULSE_LEAD_MS later the first pulse, then one every
 *               HOLD_PULSE_MS, each HOLD_PULSE_ON_MS at the level's duty, off between.
 *   from rest   the first tick at FB_KICK_DUTY (75 %), as every buzz starts (feedback_core.h
 *               fb_motor_steps): at the hum's low duties an ERM would not start at all.
 *   counted     each pulse begun counts (pulses), the motor running or not (`motor` off: FOXHUNTER's
 *               VIBE or VIBRATE off), so the lights pulse with the same rhythm (feedback.cpp).
 *   the lease   it lasts HOLD_LEASE_MS past the caller's last hold_set: a caller that stops saying it
 *               (a stalled loop, a screen closed by a path that forgot to) leaves the motor off within
 *               that, never on.
 *   yielded     while a pattern plays (a detection's buzz, a touch's tick: haptic_play) or the boot
 *               hum, the motor is theirs; the hold comes back after them, from rest.
 *
 * Duties are of 255 (haptic.cpp's 8-bit PWM). Times are ms of one clock (haptic.cpp: esp_timer).
 */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HOLD_TICK_MS        10     /* haptic.cpp sets the duty this often */
#define HOLD_LEASE_MS       300    /* the hold lasts this long past the caller's last word */
#define HOLD_CAP            204    /* 80 %: never over it (haptic.cpp HIGH) */
#define HOLD_FLOOR          110    /* 43 %: the weakest hum, strength 0 */
#define HOLD_SLEW           6      /* the hum moves this much a tick at most: the full range in about 0.15 s */
#define HOLD_PULSE_ON_MS    120    /* on the strongest spot: a pulse this long ... */
#define HOLD_PULSE_MS       360    /* ... one every this (2.8 a second) ... */
#define HOLD_PULSE_LEAD_MS  150    /* ... the first this long after the hum stopped, so the change is felt */
#define HOLD_BEAT_ON_MS     60     /* off the spot: a beat this long at the hum's duty ... */
#define HOLD_BEAT_SLOW_MS   1000   /* ... one a second at strength 0 ... */
#define HOLD_BEAT_FAST_MS   170    /* ... about six a second at 255: speed and strength with the signal.
                                    * The user, 2026-12-09: "we want speed/strength pulses not constant
                                    * while hunting" (it hummed all the time) */

typedef struct {
    uint8_t on;          /* held (its lease running) */
    uint8_t motor;       /* the motor turns (else the rhythm only, for the lights) */
    uint8_t pulse;       /* pulses (the strongest spot), else the hum */
    uint8_t strength;    /* 0 .. 255 */
    uint8_t ceiling;     /* the level's duty, HOLD_CAP at most */
    uint8_t duty;        /* on the motor now, 0 at rest */
    uint8_t kick;        /* the last tick was the kick from rest */
    uint32_t until;      /* the lease's end */
    uint32_t pulse_t0;   /* when the pulses began */
    uint32_t pulse_k;    /* the pulses of this run begun so far */
    uint32_t pulses;     /* every pulse begun, all runs (never goes back: the lights compare it) */
    uint32_t beat_next;  /* off the spot: the next beat's start */
    uint32_t beat_end;   /* the beat sounding's end */
} hold_t;

/* The caller says it again (every pass of its loop): the hum at `strength` or the pulses, the motor
 * turning or not, at most `ceiling` (the level's duty; 0, VIBRATE OFF: the rhythm only). */
void hold_set(hold_t *h, uint32_t now, uint8_t strength, bool pulse, bool motor, uint8_t ceiling);
/* Off at once. */
void hold_stop(hold_t *h);
/* The duty now (0 off, or not held), every HOLD_TICK_MS. `yielded`: a pattern has the
 * motor, so nothing of this is written (0 returned), and the hold starts again from rest after it. */
uint8_t hold_tick(hold_t *h, uint32_t now, bool yielded);
/* The hum's duty at a strength under a ceiling (0 for a ceiling of 0). */
uint8_t hold_hum_duty(uint8_t strength, uint8_t ceiling);

#ifdef __cplusplus
}
#endif
