#pragma once
/**
 * torch_core.h - FLASHLIGHT (app_flashlight.cpp): the back NeoPixel (LED2) as a flashlight, white or
 * red, from the dimmest the LED shows to its brightest. Plain C, no hardware; host-tested
 * (test/host/torch_test.cpp).
 *
 * Brightness: TORCH_LEVELS steps that look even. Level 1 is 1 of 255, the least the LED shows, and
 * level 10 is 255, its most. Between them each step adds the same lightness (CIE L*, about 10 of its
 * 100 a step), so every step looks as big as the one before:
 * 1, 5, 11, 23, 40, 64, 96, 138, 191, 255. White lights the three channels alike, red the red one
 * alone. The colour is full scale: the lights' level (SETTINGS > LED) does not scale it. The board's LED
 * switch off (SETTINGS > LED OFF, the top button twice: lib/oui_mesh/src/rb_led.h) puts it out with
 * every other light: feedback.cpp sends it black until the switch comes back on.
 *
 * The C5 shows it (link_proto.h LINK_CMD_TORCH). The back LED holds the colour over every look and
 * one-shot while it keeps coming, LINK_TORCH_HOLD_MS at most after the last; black gives the back to
 * its look at once. torch_tx_due says when the display sends:
 *   - at once when the colour changes, or when the C5's image does;
 *   - again every TORCH_RESEND_MS while the light is on;
 *   - black once when it goes out, to the image that has it lit (any other lets it lapse, or never
 *     had it).
 * Only the scanner and C5VRX take it. ESP-SDR has no such command, and it never holds the C5 while
 * FLASHLIGHT is open: SDR gives the C5 back as it closes.
 */
#include <stdbool.h>
#include <stdint.h>

#include "fx_core.h"

#ifdef __cplusplus
extern "C" {
#endif

#define TORCH_LEVELS     10
#define TORCH_LEVEL_DFLT 7       /* 96 of 255: a first use is bright without the most the LED draws */
#define TORCH_RESEND_MS  1000u   /* lit: the colour again this often (the C5 holds it LINK_TORCH_HOLD_MS) */

/* A level in range: 1 .. TORCH_LEVELS. */
int torch_level_ok(int level);
/* The LED's value at a level (kept in range): 1 .. 255. */
uint8_t torch_value(int level);
/* The colour at a level, full scale: white or red. */
fx_rgb_t torch_colour(int level, bool red);

/* What the display last told the C5. */
typedef struct {
    bool sent;          /* the image `img` has `rgb`, as far as the display knows */
    fx_rgb_t rgb;
    int img;
    uint32_t ms;        /* when it went */
} torch_tx_t;

/* Whether to send `want` (black: the light out) now. img: the C5 image that takes LINK_CMD_TORCH and
 * may be told now (coscan's image number), or -1 when none may: no image heard yet, ESP-SDR, an update
 * or a switch under way. True: send it; *t already says it went. */
bool torch_tx_due(torch_tx_t *t, fx_rgb_t want, int img, uint32_t now);

#ifdef __cplusplus
}
#endif
