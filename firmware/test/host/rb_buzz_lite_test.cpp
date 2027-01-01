/*
 * Host unit test for OUI-SPY Lite additions in rb_buzz.cpp:
 *   - perceptual duty scaling (0%, 1%, monotonic 1..100%, 45%, 100%)
 *   - category name <-> enum round-trip and invalid handling
 *   - rb_buzz_classify across all 7 categories + fallback
 *
 * Build & run (from firmware/):
 *   g++ -std=gnu++17 -O1 -Wall -Wextra -I test/host/buzz_stub -I lib/oui_mesh/src \
 *       test/host/rb_buzz_lite_test.cpp -o /tmp/rb_buzz_lite_test && /tmp/rb_buzz_lite_test
 */
#include <cassert>
#include <cstdio>
#include <cstring>

#include "Arduino.h"
#include "Preferences.h"
#include "driver/ledc.h"
#include "esp_rom_gpio.h"
#include "esp_timer.h"
#include "soc/gpio_struct.h"
#include "soc/ledc_periph.h"

#include "ouispy_exp.h"
static_assert(OUISPY_EXPERIMENTAL == 0 || OUISPY_EXPERIMENTAL == 1, "OUISPY_EXPERIMENTAL must be 0 or 1");
static_assert(OUISPY_EXP_PRUNE_SERVICES == OUISPY_EXPERIMENTAL, "OUISPY_EXP_PRUNE_SERVICES must default to OUISPY_EXPERIMENTAL");
static_assert(OUISPY_EXP_DETECTOR_ONLY == OUISPY_EXPERIMENTAL, "OUISPY_EXP_DETECTOR_ONLY must default to OUISPY_EXPERIMENTAL");

/* Minimal globals required by buzz_stub headers */
BuzzNvs g_nvs;
gpio_dev_t GPIO = {};
const ledc_signal_conn_t ledc_periph_signal[1] = { { 0 } };
struct esp_timer { int unused; };

uint32_t esp_get_millis_stub = 0;
uint32_t millis(void) { return esp_get_millis_stub; }
void delay(uint32_t) {}
void pinMode(uint8_t, uint8_t) {}
void digitalWrite(uint8_t, uint8_t) {}
void esp_rom_gpio_connect_out_signal(uint32_t, uint32_t, bool, bool) {}

esp_err_t ledc_timer_config(const ledc_timer_config_t *) { return ESP_OK; }
esp_err_t ledc_channel_config(const ledc_channel_config_t *) { return ESP_OK; }
esp_err_t ledc_set_duty(ledc_mode_t, ledc_channel_t, uint32_t) { return ESP_OK; }
esp_err_t ledc_update_duty(ledc_mode_t, ledc_channel_t) { return ESP_OK; }
uint32_t ledc_get_duty(ledc_mode_t, ledc_channel_t) { return 0; }
esp_err_t ledc_set_freq(ledc_mode_t, ledc_timer_t, uint32_t) { return ESP_OK; }
uint32_t ledc_get_freq(ledc_mode_t, ledc_timer_t) { return 0; }
uint32_t buzz_gpio_enable(void) { return 0; }
uint32_t ledcSetup(uint8_t, uint32_t hz, uint8_t) { return hz; }
void ledcAttachPin(uint8_t, uint8_t) {}
void ledcDetachPin(uint8_t) {}
void ledcWrite(uint8_t, uint32_t) {}
uint32_t ledcWriteTone(uint8_t, uint32_t hz) { return hz; }

esp_err_t esp_timer_create(const esp_timer_create_args_t *, esp_timer_handle_t *out) {
    static esp_timer dummy;
    if (out) *out = &dummy;
    return ESP_OK;
}
esp_err_t esp_timer_start_once(esp_timer_handle_t, uint64_t) { return ESP_OK; }
esp_err_t esp_timer_stop(esp_timer_handle_t) { return ESP_OK; }
esp_err_t esp_timer_delete(esp_timer_handle_t) { return ESP_OK; }
int64_t esp_timer_get_time(void) { return (int64_t)esp_get_millis_stub * 1000LL; }

#include "rb_buzz.cpp"
#include "rb_led.cpp"

int main() {
    /* 1. Volume duty scaling */
    assert(rb_buzz_scale_duty_for_vol(512, 0) == 0);
    assert(rb_buzz_scale_duty_for_vol(0, 100) == 0);
    uint32_t prev = 0;
    for (int v = 1; v <= 100; ++v) {
        uint32_t d = rb_buzz_scale_duty_for_vol(512, (uint8_t)v);
        assert(d >= 1);
        assert(d <= 512);
        assert(d >= prev);
        prev = d;
    }
    uint32_t d1 = rb_buzz_scale_duty_for_vol(512, 1);
    uint32_t d45 = rb_buzz_scale_duty_for_vol(512, 45);
    uint32_t d100 = rb_buzz_scale_duty_for_vol(512, 100);
    assert(d1 >= 1);
    assert(d45 == 24);
    assert(d100 == 512);

    /* 2. Category name <-> enum round-trip */
    for (uint8_t c = 0; c < RB_CAT_COUNT; ++c) {
        const char *name = rb_buzz_cat_name(c);
        assert(name && name[0] != '\0');
        assert(rb_buzz_cat_from_name(name) == (int)c);
    }
    assert(rb_buzz_cat_from_name("alpr") == RB_CAT_FLOCK);
    assert(rb_buzz_cat_from_name("axon") == RB_CAT_POLICE);
    assert(rb_buzz_cat_from_name("meta") == RB_CAT_GLASSES);
    assert(rb_buzz_cat_from_name("airtag") == RB_CAT_TRACKER);
    assert(rb_buzz_cat_from_name("rid") == RB_CAT_DRONE);
    assert(rb_buzz_cat_from_name("following") == RB_CAT_FOLLOW);
    assert(rb_buzz_cat_from_name("other") == RB_CAT_HIT);
    assert(rb_buzz_cat_from_name("nonsense") == -1);
    assert(rb_buzz_cat_from_name("") == -1);
    assert(rb_buzz_cat_from_name(nullptr) == -1);

    /* 3. Classification across categories */
    assert(rb_buzz_classify("Camera", "B41E52") == RB_CAT_FLOCK);
    assert(rb_buzz_classify("Acoustic sensor", "3100") == RB_CAT_FLOCK);
    assert(rb_buzz_classify("Axon Body 4", "0025DF") == RB_CAT_POLICE);
    assert(rb_buzz_classify("Custom match", "FD5F") == RB_CAT_GLASSES);
    assert(rb_buzz_classify("Tracker", "004C:121910") == RB_CAT_TRACKER);
    assert(rb_buzz_classify("Unknown device", "RID") == RB_CAT_DRONE);
    assert(rb_buzz_classify("Generic beacon", "DEADBEEF") == RB_CAT_HIT);

    std::printf("PASS rb_buzz_lite_test (duty@1%%=%u/512, duty@45%%=%u/512, duty@100%%=%u/512)\n",
                (unsigned)d1, (unsigned)d45, (unsigned)d100);
    return 0;
}
