/**
 * reboot_hold_core.h - USR1 held 5 s restarts the Recon (shell.cpp reboot_watch, on an esp_timer of
 * its own): what each look at the button means. Plain C, no hardware, tested on the host
 * (test/host/reboot_hold_test.cpp).
 *
 *   counts         a press that began after the button was seen up since power-on (a button jammed
 *                  down, the case pressing on it, never restarts the board, let alone over and over)
 *                  and never keyed TALK's push to talk (an over can run longer than 5 s: that press
 *                  is TALK's to its end, even once TALK lets go of it)
 *   from 2 s       the countdown: 3, 2, 1 seconds left (the screen says REBOOT IN n)
 *   at 5 s         RH_FIRE, once: the motor buzzes, the screen says REBOOTING
 *   then           RH_RESTART as the button is let go (a button held at power-on skips the boot
 *                  clip), or REBOOT_HOLD_LATE_MS after RH_FIRE if it is still held
 *   let go sooner  nothing: the countdown goes, the next press starts again
 */
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define REBOOT_HOLD_MS      5000
#define REBOOT_HOLD_WARN_MS 2000
#define REBOOT_HOLD_LATE_MS 3000

enum { RH_NONE, RH_FIRE, RH_RESTART };

typedef struct {
    uint8_t armed;      /* the button seen up since power-on */
    uint8_t spoilt;     /* this press keyed TALK: it never counts */
    uint8_t fired;      /* RH_FIRE given: waiting for the button to be let go */
    uint32_t t0;        /* when this press was first seen down (0: not down) */
    uint32_t fired_ms;
} reboot_hold_t;

/* One look at the button at now (ms, any start, wrapping): down, and whether TALK keys an over with
 * it. *left (may be NULL): the countdown's seconds left, 3..1, 0 once fired, -1 none. */
int reboot_hold_step(reboot_hold_t *h, uint32_t now, int down, int keyed, int8_t *left);

#ifdef __cplusplus
}
#endif
