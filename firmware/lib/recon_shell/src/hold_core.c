/*
 * hold_core.c - the motor held by its caller (hold_core.h): the same duty on the S3 (in haptic.cpp's
 * timer, under its lock) as on the host.
 */
#include "hold_core.h"

#include "feedback_core.h"   /* FB_KICK_DUTY: every buzz's kick from rest */

uint8_t hold_hum_duty(uint8_t strength, uint8_t ceiling)
{
    if (ceiling > HOLD_CAP) ceiling = HOLD_CAP;
    if (ceiling <= HOLD_FLOOR) return ceiling;            /* 0 (OFF) stays 0 */
    return (uint8_t)(HOLD_FLOOR + ((ceiling - HOLD_FLOOR) * strength + 127) / 255);
}

void hold_set(hold_t *h, uint32_t now, uint8_t strength, bool pulse, bool motor, uint8_t ceiling)
{
    if (!h->on) {                                         /* a new hold: from rest */
        h->duty = 0;
        h->kick = 0;
        h->pulse = 0;
        h->beat_next = now;                               /* the first beat at once */
        h->beat_end = now;
    }
    if (!pulse && h->pulse) h->beat_next = h->beat_end = now;   /* off the spot: beats again at once */
    if (pulse && !h->pulse) {                             /* the pulses begin: the hum stops now */
        h->pulse_t0 = now;
        h->pulse_k = 0;
    }
    h->on = 1;
    h->pulse = pulse;
    h->motor = motor;
    h->strength = strength;
    h->ceiling = ceiling > HOLD_CAP ? HOLD_CAP : ceiling;
    h->until = now + HOLD_LEASE_MS;
}

void hold_stop(hold_t *h)
{
    h->on = 0;
    h->pulse = 0;
    h->duty = 0;
    h->kick = 0;
}

/* Toward `target` from what turns now: a kick first from rest, then straight to it; the hum (slew)
 * moving HOLD_SLEW a tick at most once it runs. */
static uint8_t drive(hold_t *h, uint8_t target, bool slew)
{
    if (!target) {
        h->duty = 0;
        h->kick = 0;
        return 0;
    }
    if (!h->duty) {                                       /* from rest */
        if (target < FB_KICK_DUTY) {
            h->duty = FB_KICK_DUTY;
            h->kick = 1;
            return h->duty;
        }
        h->duty = target;
        return target;
    }
    if (h->kick || !slew) {                               /* after the kick: the duty asked, at once */
        h->kick = 0;
        h->duty = target;
        return target;
    }
    int d = h->duty;
    if (target > d + HOLD_SLEW) d += HOLD_SLEW;
    else if (target + HOLD_SLEW < d) d -= HOLD_SLEW;
    else d = target;
    h->duty = (uint8_t)d;
    return h->duty;
}

uint8_t hold_tick(hold_t *h, uint32_t now, bool yielded)
{
    if (!h->on) {
        h->duty = 0;
        return 0;
    }
    if ((int32_t)(now - h->until) >= 0) {                 /* the caller went quiet: off */
        hold_stop(h);
        return 0;
    }
    uint8_t ceiling = h->motor ? h->ceiling : 0;
    uint8_t target;
    bool slew = true;
    if (h->pulse) {
        uint32_t t = now - h->pulse_t0;
        bool on = false;
        if (t >= HOLD_PULSE_LEAD_MS) {
            uint32_t at = t - HOLD_PULSE_LEAD_MS;
            uint32_t k = at / HOLD_PULSE_MS;
            on = at % HOLD_PULSE_MS < HOLD_PULSE_ON_MS;
            if (on && k + 1 > h->pulse_k) {               /* a pulse begins: counted, the motor turning or not */
                h->pulse_k = k + 1;
                h->pulses++;
            }
        }
        target = on ? ceiling : 0;
        slew = false;                                     /* a pulse is the level's duty at once */
    } else {
        /* a beat, its speed and strength by the signal (never a hum all the time) */
        if ((int32_t)(now - h->beat_next) >= 0) {
            uint32_t every = HOLD_BEAT_SLOW_MS - (uint32_t)(HOLD_BEAT_SLOW_MS - HOLD_BEAT_FAST_MS) * h->strength / 255u;
            h->beat_end = now + HOLD_BEAT_ON_MS;
            h->beat_next = now + every;
        }
        bool on = (int32_t)(now - h->beat_end) < 0;
        target = on ? hold_hum_duty(h->strength, ceiling) : 0;
        slew = false;
    }
    if (yielded) {                                        /* a pattern has it: from rest after it */
        h->duty = 0;
        h->kick = 0;
        h->beat_next = h->beat_end = now;                 /* and a beat at once when it is over */
        return 0;
    }
    return drive(h, target, slew);
}
