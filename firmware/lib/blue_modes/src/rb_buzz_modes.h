/*
 * rb_buzz_modes.h - a mode's calls that sound the piezo, sent through the board's BUZZER gate
 * (lib/oui_mesh/src/rb_buzz.h). Included by each mode's wrapper (mode_*.cpp) after its own includes,
 * just before the mode's source (the files under raw/, written for a board with no switch), and
 * undone after it by rb_buzz_modes_end.h, so nothing else in the build is touched.
 *
 * Only the buzzer's channel (RB_BUZZ_CH) and pin (RB_BUZZ_PIN) are gated, and the board's LED's pin
 * (RB_LED_PIN: the LED switch's gate, rb_led.h); every other channel and pin goes straight on. tone()
 * and noTone() are played by rb_buzz.cpp in place of the core's task.
 * No include guard: each wrapper is a file of its own, and rb_buzz_modes_end.h undoes it.
 */
#include "rb_buzz.h"   /* (and with it Arduino.h and driver/ledc.h, before the names below change) */

#define ledcWrite           rb_buzz_ledc_write
#define ledcWriteTone       rb_buzz_ledc_write_tone
#define ledcSetup           rb_buzz_ledc_setup
#define ledcAttachPin       rb_buzz_ledc_attach_pin
#define digitalWrite        rb_buzz_digital_write
#define tone                rb_buzz_tone
#define noTone              rb_buzz_no_tone
#define ledc_set_duty       rb_buzz_ledc_set_duty
#define ledc_update_duty    rb_buzz_ledc_update_duty
#define ledc_channel_config rb_buzz_ledc_channel_config
#define ledc_timer_config   rb_buzz_ledc_timer_config
#define ledc_set_freq       rb_buzz_ledc_set_freq
