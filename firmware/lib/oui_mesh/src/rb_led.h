/*
 * rb_led.h - the board's LED switch, and the one gate every light goes through.
 *
 * The user, 2026-12-09: "if we double click usr 1, that will mute all leds across the board, double
 * click again, leds come back". One live switch for every light the board has, the screen's backlight
 * not among them:
 *   - the NeoPixels, LED1 on the front and LED2 on the back, through the C5: while the switch is off the
 *     level they are sent is off (neo_led.cpp), and every C5 image keeps them dark at that level, its own
 *     lights (SIGGEN's red, a colour sent as it is) and FLASHLIGHT's included;
 *   - FLASHLIGHT, sent black while the switch is off (feedback.cpp), lit again as it comes back if its
 *     screen still has it on;
 *   - the board's own LED on GPIO21 (the display board's, the OUI SPY board's user LED).
 *
 * The switch: the top button twice (shell.cpp), SETTINGS > LED (OFF), the console's `led` and `audio
 * <buzzer> <led>`, the phone app's LED switch and a mesh home (MESH_CMD_AUDIO) all set it through
 * rbmesh_set_led (rb_mesh.cpp), which comes here and tells the phone at once; the mesh's status says it
 * (bit 1). Kept in NVS "ouispy-mesh" / "led" (on unless set: the key the mesh's LED switch always had),
 * read once at boot, before any light, and never again: a later read could only take back a set.
 *
 * GPIO21: every write to it comes here (rb_led_pin_write): the mesh's blinks (identify, locate), the
 * sound key's, and the modes' own (rb_buzz_modes.h maps their digitalWrite to rb_buzz_digital_write,
 * which sends this pin here). While the switch is off a write low (lit) is written high, and the pin is
 * dark and let go (an input, pulled up) as the switch goes off; a mode that makes it an output again
 * drives the high last written, and rb_led_hold lets it go again within a pass. Each write checks the
 * switch, writes, then checks again: a switch going off between the two (another task, the other core)
 * is put right by the second, as the switch is stored before the pin is darkened.
 */
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define RB_LED_PIN 21      /* the board's own LED: the display board's, the OUI SPY board's; low = on */

/* Every light allowed (the switch on). */
bool rb_led_on(void);
/* From NVS, the first call only (the shell's start, before any light; rb_mesh's then does nothing). */
void rb_led_load(void);
/* Live at once (off: the board's LED dark now, the NeoPixels and FLASHLIGHT within a pass of the shell's
 * loop), then saved. False when the save failed: the switch holds until a restart. */
bool rb_led_set(bool on);
/* Moves on at every set and load: what sends the lights sends them again (neo_led.cpp). */
uint32_t rb_led_epoch(void);
/* A write to RB_LED_PIN, LOW lit: lit only while the switch is on. */
void rb_led_pin_write(uint8_t val);
/* Every pass (rbmesh_tick): while the switch is off, the pin let go again if something made it an output. */
void rb_led_hold(void);
