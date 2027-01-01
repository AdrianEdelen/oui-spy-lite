/*
 * rb_buzz.h - the board's BUZZER switch, and the one gate every sound of its piezo goes through.
 *
 * One live mute for everything the piezo plays, in every mode and in the shell. The user, 2026-12-08:
 * "some beeps still come through when buzzer muted on recon", and on one Recon the buzzer would not
 * come back on. The shell's own sounds never asked the switch, Flock-You, Axeoff, PCAP and BLE Sniff
 * never did either, and Sky Spy read it once as it started.
 *
 * Muted is silent at once: what sounds is cut as the switch goes, and every write after it is made
 * silent, a mode already running or a tune half played included. On again, the next note sounds.
 *
 * The switch: SETTINGS > BUZZER, the console's `audio <buzzer> <led>`, the phone app and a mesh home
 * (MESH_CMD_AUDIO) all set it through rbmesh_set_buzzer (rb_mesh.cpp), which comes here. Kept in NVS
 * "ouispy-bz" / "on" (on unless set), read once at boot and never again: a later read could only take
 * back what the user set (after a save that failed, say).
 *
 * The gate: every sound is LEDC channel RB_BUZZ_CH routed to the buzzer's pin (low speed, timer 0), or
 * the pin driven high. The shells' notes go through rb_buzz_note. The modes' own calls (the sources
 * under raw/, written for a board with no switch) are mapped to the rb_buzz_ calls below by
 * rb_buzz_modes.h, which each mode's wrapper includes. Each one checks the switch, writes, then checks
 * again: a mute landing between the check and the write (another task, the other core) is put right by
 * the second check, because the mute stores the switch before it silences the channel. The LEDC
 * driver's own lock orders the writes.
 *
 * The channel is shared, so each side finds it as it set it up. A shell note sets the timer up its own
 * way when a mode changed it; a mode's duty after a shell note gets the mode's timer back first (its pitch
 * and resolution, as its last set-up). The Detector sets up 8 bits once as it starts and beeps with a
 * duty of 127, half on; after any shell note (a mesh home's notice for each remote detection) that was
 * 127 of 1024, an eighth on and some 8 dB down, until the mode started again.
 */
#pragma once
#include <Arduino.h>
#include <stdint.h>
#include "driver/ledc.h"

#if defined(ESP_ARDUINO_VERSION_MAJOR) && ESP_ARDUINO_VERSION_MAJOR >= 3
#error "rb_buzz: Arduino core 3 takes a pin, not a channel, in ledcWrite and ledcWriteTone; port the gate first"
#endif

#ifdef BOARD_OUISPY_XIAO
#define RB_BUZZ_PIN 3      /* the OUI SPY board's buzzer (D2) */
#else
#define RB_BUZZ_PIN 40     /* the Recon's: carrier BZ1 (shell.h PIN_BUZZER) */
#endif
#define RB_BUZZ_CH  0      /* its LEDC channel, low speed, on timer 0: every sound, the shells' and the modes' */

#include "rb_piezo.h"   /* RB_PIEZO_HZ: where the piezo is loudest, and the notices' pitches */

/* Another peripheral may have the pin while nothing here sounds (rb_buzz_stream below): on the Recon, whose
 * piezo plays TALK's voices (recon_shell piezo_voice.h), and in any build with the game. A build that wants it
 * on another board says so itself (-DRB_BUZZ_STREAM=1). */
#ifndef RB_BUZZ_STREAM
#if !defined(BOARD_OUISPY_XIAO) || (defined(RB_DOOM) && RB_DOOM) || (defined(PIEZO_VOICE) && PIEZO_VOICE)
#define RB_BUZZ_STREAM 1
#else
#define RB_BUZZ_STREAM 0
#endif
#endif

#include "ouispy_exp.h"

/* ------------------------------------------------- categories & volume */
#if OUISPY_EXP_CUSTOM_ALERT_TONES
#include "rb_alert_catalog_gen.h"
#else
enum RbAlertCat : uint8_t {
    RB_CAT_HIT     = 0,
    RB_CAT_FLOCK   = 1,
    RB_CAT_POLICE  = 2,
    RB_CAT_GLASSES = 3,
    RB_CAT_TRACKER = 4,
    RB_CAT_DRONE   = 5,
    RB_CAT_FOLLOW  = 6,
    RB_CAT_COUNT   = 7,
};
#define RB_CAT_MASK_ALL ((uint16_t)((1u << RB_CAT_COUNT) - 1u))
#endif

/* ------------------------------------------------------------ the switch */
bool rb_buzz_on(void);
/* From NVS, the first call only (the shell's start, then rb_mesh's; a set first makes it do nothing). */
void rb_buzz_load(void);
/* Live at once (a mute cuts what sounds now), then saved. False when the save failed: the switch
 * holds until a restart. */
bool rb_buzz_set(bool on);
/* Moves on at every set: a player that writes only on a change writes again. */
uint32_t rb_buzz_epoch(void);

#if OUISPY_EXP_CUSTOM_ALERT_TONES
/* Hardware piezo volume (0..100, default 45) and 32-bit category mute mask (default RB_CAT_MASK_DEFAULT). */
uint8_t rb_buzz_vol(void);
bool rb_buzz_set_vol(uint8_t pct);
uint32_t rb_buzz_cat_mask(void);
bool rb_buzz_cat_on(uint8_t cat);
bool rb_buzz_set_cat(uint8_t cat, bool on);
bool rb_buzz_set_cat_mask(uint32_t mask);
uint8_t rb_buzz_cat_count(void);
const RbAlertCatDef *rb_buzz_cat_def(uint8_t cat);
uint8_t rb_buzz_cat_priority(uint8_t cat);
uint8_t rb_buzz_tone_count(void);
const RbToneDef *rb_buzz_tone_def(uint8_t toneIdx);
int rb_buzz_tone_from_name(const char *name);
uint8_t rb_buzz_cat_tone(uint8_t cat);
const char *rb_buzz_cat_tone_name(uint8_t cat);
bool rb_buzz_set_cat_tone(uint8_t cat, uint8_t toneIdx);
bool rb_buzz_reset_cat_tones(void);
int rb_buzz_parse_seq(const char *spec, RbNote *out, uint8_t maxNotes);
#else
/* Hardware piezo volume (0..100, default 45) and 7-bit category mute mask (default RB_CAT_MASK_ALL). */
uint8_t rb_buzz_vol(void);
bool rb_buzz_set_vol(uint8_t pct);
uint16_t rb_buzz_cat_mask(void);
bool rb_buzz_cat_on(uint8_t cat);
bool rb_buzz_set_cat(uint8_t cat, bool on);
bool rb_buzz_set_cat_mask(uint16_t mask);
#endif
uint8_t rb_buzz_classify(const char *desc, const char *match);
int rb_buzz_cat_from_name(const char *name);
const char *rb_buzz_cat_name(uint8_t cat);
uint32_t rb_buzz_scale_duty_for_vol(uint32_t duty, uint8_t vol_pct);

/* ------------------------------------------------------- the shells' notes */
/* A note at hz with the 10-bit duty given (512, half on, is full; quieter is narrower), or silence
 * (hz 0). From silence, or after anything else set the channel up, the timer is set up afresh; while
 * a note sounds, a new pitch only changes its divider, so the wave is not cut short at every note
 * (a rasp under the tracker's 10 ms notes). The pin put back on the channel if it is elsewhere.
 * One caller at a time: the shell's buzzer timer (shell.cpp), or the OUI SPY's loop and its run's
 * timer, which take turns (hl_shell.cpp). */
void rb_buzz_note(uint16_t hz, uint16_t duty);
/* When the first of them sounded since power-up (esp_timer us; 0: none yet): the Recon's [BOOT] line
 * says nothing came before its boot chime. */
int64_t rb_buzz_first_note_us(void);

/* ------------------------------------------------------------ the modes */
/* The start (the Recon's shell): the mode that comes up behind the boot clip is silent, and stays so until
 * the boot chime has played out: on, nothing a mode does reaches the channel or its timer, so its start-up
 * beeps are not heard and the chime is whole. Its set-up is kept, and put back before its first sound after.
 * Later, a voice over TALK (piezo_voice.cpp): Foxhunter's beeps wait for its end. What a mode sounds as it goes
 * on ends there (from the loop, where the modes run). */
void rb_buzz_modes_hold(bool on);

/* What rb_buzz_modes.h maps the modes' calls to. Only RB_BUZZ_CH (and RB_BUZZ_PIN for digitalWrite) is
 * gated; any other channel or pin is passed straight on, but for the board's LED (RB_LED_PIN), whose
 * digitalWrite goes through the LED switch's gate (rb_led.h). */
void rb_buzz_ledc_write(uint8_t ch, uint32_t duty);
uint32_t rb_buzz_ledc_write_tone(uint8_t ch, uint32_t hz);
uint32_t rb_buzz_ledc_setup(uint8_t ch, uint32_t hz, uint8_t bits);
void rb_buzz_ledc_attach_pin(uint8_t pin, uint8_t ch);
void rb_buzz_digital_write(uint8_t pin, uint8_t val);
esp_err_t rb_buzz_ledc_set_duty(ledc_mode_t mode, ledc_channel_t ch, uint32_t duty);
esp_err_t rb_buzz_ledc_update_duty(ledc_mode_t mode, ledc_channel_t ch);
esp_err_t rb_buzz_ledc_channel_config(const ledc_channel_config_t *conf);
esp_err_t rb_buzz_ledc_timer_config(const ledc_timer_config_t *conf);
esp_err_t rb_buzz_ledc_set_freq(ledc_mode_t mode, ledc_timer_t timer, uint32_t hz);

#if RB_BUZZ_STREAM
/* ------------------------------------------- another peripheral's stream */
/* Another peripheral's output signal on the buzzer's pin, while the switch is on and nothing of the Recon's own
 * sounds: those always come first. One task feeds that peripheral, and asks here before every few milliseconds of
 * it whether the pin is to have it (take). A shell's note has the pin back at once, and a mute; a mode's sound by the
 * next time this is asked. Returns what there is now. */
enum { RB_BUZZ_MUTED, RB_BUZZ_OWN, RB_BUZZ_FREE };   /* the switch is off; something sounds; nothing does */
int rb_buzz_stream(uint32_t sig, bool take);
/* Whether it has the pin still: false when something sounded since, and may be over by now. */
bool rb_buzz_streaming(uint32_t sig);
#endif

/* Arduino's tone() and noTone(), as its core plays them (one after another; a tone with a time holds
 * the next until it ends), on a timer of this file's own in place of the core's task: the core's
 * task wrote the channel itself, past any gate, and a tone queued there played out after a mute. */
void rb_buzz_tone(uint8_t pin, unsigned int hz, unsigned long ms = 0);
void rb_buzz_no_tone(uint8_t pin);
/* A mode stopping: its tones still to come dropped and the one sounding cut. */
void rb_buzz_tones_stop(void);

/* The running mode's pitches, up n octaves (0 to 3; mode_manager.cpp sets them as each mode starts,
 * 0 as it stops). Each note goes up as many of the n as keep it at or under RB_PIEZO_TOP, so a note
 * already high goes up fewer. Every pitch a mode sets goes through: ledcSetup, ledcWriteTone, tone(),
 * IDF's timer config and its frequency. Nothing moves where RB_PIEZO_HZ is 0. The shells' notes
 * (rb_buzz_note) are their own. */
void rb_buzz_mode_octaves(uint8_t n);
uint32_t rb_buzz_mode_hz(uint32_t hz);   /* a mode's pitch as it sounds */
