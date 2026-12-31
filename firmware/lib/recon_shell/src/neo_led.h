/**
 * neo_led.h - how bright the Recon's lights are, and whether they are on. The production OUI SPY Recon
 * board has two NeoPixels, LED1 on the front and LED2 on the back, on the C5's GPIO23, lighting the
 * art: the scanner and C5VRX play the look of the screen in front and a light for each touch and
 * detection (feedback.cpp, fx_core.h), C5VRX its FPV receiver's state on the front while FPV is open.
 * The Recon's own ESP-SDR plays them too (FX lines, sdr_link.cpp), its receiver's signal on the front
 * while SDR is open; the upstream ESP-SDR leaves them dark. The display board has its own small LED
 * (GPIO21, the mesh's identify blink).
 *
 * On or off: the board's LED switch (lib/oui_mesh/src/rb_led.h), every light at once: the top button
 * twice, SETTINGS > LED (OFF), `led on|off|toggle`, the phone's LED switch. Off, the level sent is OFF
 * (0): the C5 keeps both NeoPixels dark, FLASHLIGHT's colour too, and the display board's LED is let go.
 * The brightness while on, LOW / MED / HIGH, is SETTINGS > LED or `led low|med|high`, which turns the
 * lights on too; kept in NVS (recon-ui/nled). MED is the brightness they always had. The level goes to
 * the C5 (LINK_CMD_LED: before every look, every 10 s, and at once when the switch moves), which keeps
 * it too (c5led/lvl, every image), so the lights come up as they were left after a restart, dark from
 * power-on when off.
 *
 * Console: led [on|off|toggle|low|med|high|0-3]; led test <tap|press|swipe|open|close|drone|police|alpr|
 * tracker|meshtastic|detection> plays one now (its light and its buzz, at the levels set); led alone
 * says the level, the look and where it goes.
 */
#pragma once

#include <Arduino.h>

enum { NEO_OFF, NEO_LOW, NEO_MED, NEO_HIGH, NEO_LEVELS };

void neo_led_init(void);                   /* the switch and the level from NVS, at boot, before any light */
int  neo_led_level(void);                  /* what the lights show: OFF while the switch is off */
void neo_led_refresh(void);               /* the level to the C5 again */
/* BATTERY SAVE went on or off (shell.cpp): on, the lights dark (until one is turned on again: a level,
 * `led on`, the top button twice, the phone's switch, each wins over the saver); either way sent now. */
void neo_led_saver(bool on);
int  neo_led_brightness(void);             /* the level while on: LOW, MED or HIGH */
/* OFF: the switch off (the brightness kept); else that, on. False: the switch not saved, as below. */
bool neo_led_set_level(int level);
/* The switch, every light (rb_led.h), live at once: the C5 hears it now. False: not saved (NVS full),
 * it holds until a restart. */
bool neo_led_switch(bool on);
const char *neo_led_level_name(int level); /* "OFF" "LOW" "MED" "HIGH" */
void neo_led_tick(void);                   /* from the shell loop: the level to the C5 again now and then */
bool neo_led_console(const String &verb, const String &rest);   /* led [on|off|toggle|low|med|high|0-3|test <name>] */
