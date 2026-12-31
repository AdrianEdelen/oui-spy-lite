#pragma once
/**
 * feedback.h - the Recon's lights and motor answering what happens on it (the tables are
 * feedback_core.h's, the light engine fx_core.h's, run on the C5):
 *
 *   the look    the screen in front, a module or a Unified Blue mode (at home the running mode's,
 *               else the theme's), on the two NeoPixels, front and back each their own; sent to the
 *               C5 when it changes and every few seconds (LINK_T_FX SCENE, the level just before it).
 *               FOXHUNTER's clicks quicken as its target's signal grows. Dark while the screen is
 *               off. On the scanner, C5VRX and the Recon's own ESP-SDR (as FX lines over its UART,
 *               sdr_link.cpp: SDR's front is its receiver's signal); the upstream ESP-SDR has none.
 *   the sweep   FOXHUNTER's spin sweep (feedback_hunt, from fox_hunt.cpp every pass while its SWEEP
 *               view hunts, on Foxhunter's screen or FPV's hunt): the signal where the Recon points
 *               as a colour from cold to hot, brighter as it grows, steady on the front and breathing
 *               on the back; on the strongest spot both flash with each pulse of the motor (haptic.h
 *               haptic_hold). Over as soon as it is said to be, or half a second after it stops being said.
 *   WARDRIVE    calm in the theme's colours: the back pings while it scans, amber with no fix to place
 *               a find, dark with the switch off; each new device found glints on the front.
 *   touches     a tap, a button, a page swipe, a module opening or closing: a short light in the
 *               look's colour (LINK_T_FX EVENT) and a tick of the motor at SETTINGS > VIBRATE. The
 *               touches of one pass of the shell loop are one (the one that ranks highest), and a
 *               tick never cuts a detection's buzz short.
 *   detections  a new detection the alert strip shows, or a drone first heard: its kind's light on
 *               both sides and its buzz, one every 3 s at most (a more severe kind after 1 s); never
 *               the fox's own target, never what was there at boot.
 *   FPV finds   SDR's FPV scan marking a transmitter on a channel it had not found (sdr_fpv_finds):
 *               the back light flashes red twice, each flash with a fast pulse of the motor; once a
 *               channel, not every pass over it.
 *   FREEDRIVER  a network found whose internet works (freedriver_finds): both lights flash green three
 *               times, each with a rising note and a pulse of the motor, and its name comes up over the
 *               bottom bar; once for each network, whatever screen is up.
 *   a colour    a screen's own, steady on both (feedback_colour): SENSORS' thermal camera lights them in
 *               the colour on its screen where its crosshair points, with every picture drawn
 *               (feedback_colour_now), or in its hottest pixel's, gliding from one to the next.
 *   the boot    while the power-on clip plays: both lights breathing slowly together, the front in
 *               the theme's accent and the back in its second colour (fb_boot_scene: two colours an
 *               eye tells apart in every theme), the C5 animating it; then the screen's look fades in.
 *   FLASHLIGHT  (app_flashlight.cpp, feedback_torch): the back light the flashlight's colour at full
 *               scale, over every look and light, on the scanner and C5VRX (link_proto.h
 *               LINK_CMD_TORCH, torch_core.h). On its own screen both looks are dark and a touch
 *               lights nothing, so the only light is the one asked for.
 * SETTINGS > LED scales every light but the flashlight; its OFF, the board's LED switch (the top button
 * twice, rb_led.h), darkens every one, the flashlight too. SETTINGS > VIBRATE scales every buzz (OFF:
 * none).
 */
#include <stddef.h>
#include <stdint.h>

void feedback_boot(void);                     /* the boot clip, each frame: both lights breathe, each its own colour */
void feedback_tick(void);                     /* shell_service_tick: the look, new detections */
void feedback_ui(int ev);                     /* a touch this pass (feedback_core.h FB_UI_*) */
void feedback_pass(void);                     /* the shell loop's pass is over: its touch, played */
bool feedback_test(const char *name);         /* `led test <name>`: a touch, a detection, SDR's FPV find, the sound key's end or FREEDRIVER's find now; false: no such name */
void feedback_key(bool ok);                   /* the sound key's end: a key given or taken (green, the motor's taps), or failed (red, one long buzz) */
void feedback_status(char *out, size_t n);    /* for `led`: the look and where it goes */
/* FOXHUNTER's spin sweep, every pass while it hunts: the signal where the Recon points, 0 .. 255, and
 * whether that is the strongest spot; level -1: not hunting (the screen's own look again at once). */
void feedback_hunt(int level, bool spot);
/* A screen's own colour on both lights, steady, said every pass while it shows (SENSORS' thermal camera:
 * the colour of its hottest pixel). A new colour is taken at most every FB_COLOUR_STEP_MS, and the C5 fades
 * each in over FX_XFADE_MS, so one glide ends before the next begins: the lights move without a step.
 * Over half a second after it stops being said, or at once with on false; then the screen's look again. */
#define FB_COLOUR_STEP_MS 400
void feedback_colour(bool on, uint8_t r, uint8_t g, uint8_t b);
/* The same, said with every picture drawn (SENSORS' crosshair): taken at once and sent to the C5 now, shown
 * there at once (FX_SCENE_NOW), so the lights change with the screen; nothing sent when it is the colour
 * already sent. True: sent. Lasts as feedback_colour's (say it again within half a second, or it ends). */
bool feedback_colour_now(uint8_t r, uint8_t g, uint8_t b);
#if defined(RB_DOOM) && RB_DOOM
/* DOOM's two lights (app_doom.cpp, doom_feel.h), front [0] and back [1], said every pass while it has the
 * screen: shown as they change, and the screen's own look again half a second after the last word. flash: an
 * event's, on the front alone (or both sides), over them and under every detection's. */
#include "doom_feel.h"
void feedback_game(const doom_glow_t g[2]);
void feedback_game_flash(const doom_flash_t *f);
bool feedback_game_shows(void);                     /* the lights have them now, not the screen's own look */
#endif
/* FLASHLIGHT: the back light this colour, full scale (0, 0, 0: out, the back its look's again); the
 * C5 told at once, then again every second while it is lit. feedback_torch_by: who shows it now,
 * "the scanner" or "C5VRX", NULL while it is out or no image that takes it has the C5. */
void feedback_torch(uint8_t r, uint8_t g, uint8_t b);
const char *feedback_torch_by(void);
