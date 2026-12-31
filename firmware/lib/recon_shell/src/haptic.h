/**
 * haptic.h - the vibration motor of the production OUI SPY Recon board: M1, a
 * LEADER LD-SM-430 ERM, on the display S3's GPIO41 (MTDI) through the MOSFET Q1
 * (hardware/xiao147-carrier/README.md, "Haptics"). It runs off the display's
 * 3.3 V and is rated 2.7 V (2.3-3.2 V operating), so what runs on (the levels,
 * the hums) never passes 80 % duty (HIGH); LOW is 55 %, MED 68 %. A notice's
 * buzz (haptic_alert) is full on, 97 %, 3.2 V, the top of its operating range,
 * in pulses of 300 ms at most. A board without the motor (the hand-wired test
 * units) has nothing on GPIO41 but a test point: the pin switches and nothing
 * happens.
 *
 * The level, OFF / LOW / MED / HIGH, is SETTINGS > VIBRATE or `vib`, kept in
 * NVS (recon-ui/vib). What it plays is feedback.cpp's (feedback_core.h): a
 * short tick for a touch, a page, a module opening or closing, at the level set,
 * and a notice's buzz, full on, of its own for each kind of new detection (a
 * drone, a police body cam, an ALPR camera, a tracker, a Meshtastic node, a
 * detector's match), one in 3 s at most and never for the fox's own target, for
 * SDR's FPV find and the sound key's end. FOXHUNTER's hunt screen buzzes with
 * the target's signal through haptic_pulse_at (its own VIBE switch); its spin
 * sweep holds a hum that follows the signal where the Recon points and pulses
 * on the strongest spot (haptic_hold, hold_core.h). Every
 * on-step starts with a short kick at 75 % (an ERM needs it to start from rest;
 * a tick at LOW would barely turn it), then the level's duty. Patterns run on
 * an esp_timer, so a slow pass of the shell loop never leaves the motor running.
 *
 * At power-on the motor is still through the boot clip (boot_art.cpp): its pin
 * is driven low first thing in shell_init. Once the first screen is drawn
 * (shell.cpp) it pulses with the boot chime's three notes, full on, none of it
 * while OFF (boot_chime_core.h).
 */
#pragma once

#include <Arduino.h>
#include <stdint.h>

#define PIN_VIB 41

enum { HAPTIC_OFF, HAPTIC_LOW, HAPTIC_MED, HAPTIC_HIGH, HAPTIC_LEVELS };

void haptic_init(void);                    /* first in shell_init: the pin low, the level from NVS */
int  haptic_level(void);                   /* HAPTIC_OFF .. HAPTIC_HIGH */
void haptic_set_level(int level);          /* kept, and one buzz at it (none for OFF) */
const char *haptic_level_name(int level);  /* "OFF" "LOW" "MED" "HIGH" */
/* A pattern at the level set (nothing while OFF): on, off, on ... ms, at most 8 steps. It takes
 * over from one playing. */
void haptic_play(const uint16_t *ms, int n);
/* A notice's pattern (a detection, an FPV find, the sound key's end): the same, full on whatever the
 * level (feedback_core.h FB_ALERT_DUTY), nothing while OFF. */
void haptic_alert(const uint16_t *ms, int n);
/* Still, whatever asks (the boot clip plays: shell.cpp): a pattern or a hold asked for meanwhile is
 * dropped. Off with the first screen, before its chime. */
void haptic_quiet(bool on);
/* A pattern still playing (a touch's tick waits for nothing and is dropped). */
bool haptic_busy(void);
/* One pulse at this level, whatever the switch says (the fox's VIBE, the test). */
void haptic_pulse_at(int level, uint16_t ms);
/* The first screen drawn (shell.cpp): the boot chime's pulses, full on, at once, in step with its
 * notes (nothing while OFF). True when the motor is on with the first. */
bool haptic_boot_chime(void);
/* The motor's first turn since power-up, esp_timer us (0: none yet), and GPIO41 as haptic_init found
 * it before driving it: level 0 / 1 (-1: its input off), pulls 1 up, 2 down. The [BOOT] line. */
int64_t haptic_first_on_us(void);
void haptic_pin_first(int8_t *level, uint8_t *pull);
/* A hum its caller holds (FOXHUNTER's spin sweep, fox_hunt.cpp; hold_core.h): said again every pass,
 * it lasts 300 ms past the last word, so a caller that stops leaves the motor off. The hum's strength
 * 0 .. 255 runs from 43 % (where the motor still turns) up to the level's duty; `pulse`: pulses at the
 * level's duty instead (120 ms, one every 360 ms, the first 150 ms after the hum stops). `motor` false
 * (or VIBRATE OFF): the rhythm alone, for the lights (haptic_hold_pulses). A pattern (haptic_play,
 * haptic_pulse_at: a detection's buzz, a touch's tick) has the motor while it plays; the hold comes
 * back after it. haptic_busy() does not count it. */
void haptic_hold(uint8_t strength, bool pulse, bool motor);
void haptic_hold_stop(void);               /* off at once */
bool haptic_holding(void);
uint32_t haptic_hold_pulses(void);         /* the hold's pulses begun so far: the lights flash with each */
#if defined(RB_DOOM) && RB_DOOM
/* A game's buzzes (app_doom.cpp; doom_feel.h has the mixer: the strongest of those running has the motor, each
 * fades out on its own, full on for a moment at most). From any task. A pattern (a detection's buzz) or a hold
 * has the motor over them. At the level set; nothing while OFF. */
#include "doom_feel.h"
void haptic_game_buzz(const doom_buzz_t *b);
void haptic_game_stop(void);               /* off at once */
#endif
bool haptic_console(const String &verb, const String &rest);   /* vib [off|low|med|high|0-3|test] */
