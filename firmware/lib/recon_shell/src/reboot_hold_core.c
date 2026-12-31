/*
 * reboot_hold_core.c - USR1 held 5 s (reboot_hold_core.h): the same steps on the S3 (shell.cpp's
 * timer) as on the host.
 */
#include "reboot_hold_core.h"

int reboot_hold_step(reboot_hold_t *h, uint32_t now, int down, int keyed, int8_t *left)
{
    int8_t l = -1;
    int r = RH_NONE;
    if (h->fired) {
        l = 0;
        if (!down || now - h->fired_ms >= REBOOT_HOLD_LATE_MS) r = RH_RESTART;
    } else if (!down) {                        /* up: the next press may count */
        h->armed = 1;
        h->spoilt = 0;
        h->t0 = 0;
    } else if (h->armed && !h->spoilt) {
        if (keyed) {
            h->spoilt = 1;                     /* push to talk: this press is TALK's to its end */
        } else {
            if (!h->t0) h->t0 = now ? now : 1;
            uint32_t held = now - h->t0;
            if (held >= REBOOT_HOLD_MS) {
                h->fired = 1;
                h->fired_ms = now;
                l = 0;
                r = RH_FIRE;
            } else if (held >= REBOOT_HOLD_WARN_MS) {
                l = (int8_t)((REBOOT_HOLD_MS - held + 999) / 1000);
            }
        }
    }
    if (left) *left = l;
    return r;
}
