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
static_assert(OUISPY_EXP_CUSTOM_ALERT_TONES == OUISPY_EXPERIMENTAL, "OUISPY_EXP_CUSTOM_ALERT_TONES must default to OUISPY_EXPERIMENTAL");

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

#if OUISPY_EXP_CUSTOM_ALERT_TONES
    assert(rb_buzz_cat_count() == RB_CAT_COUNT);
    assert(rb_buzz_tone_count() == RB_TONE_COUNT);
    for (uint8_t t = 0; t < rb_buzz_tone_count(); ++t) {
        const RbToneDef *td = rb_buzz_tone_def(t);
        assert(td && td->id && td->label);
        assert(rb_buzz_tone_from_name(td->id) == (int)t);
    }
    assert(rb_buzz_tone_from_name("nonsense") == -1);
    assert(rb_buzz_cat_priority(RB_CAT_FOLLOW) > rb_buzz_cat_priority(RB_CAT_FLOCK));
    assert(rb_buzz_cat_priority(RB_CAT_FLOCK) > rb_buzz_cat_priority(RB_CAT_POLICE));
    assert(rb_buzz_classify("Camera", "B4:1E:52") == RB_CAT_FLOCK);
    assert(rb_buzz_classify("Bridge controller", "DEADBEEF") == RB_CAT_HIT);
    assert(rb_buzz_classify("Police gear: Genetec plate reader", "00:BF:15") == RB_CAT_FLOCK);
    assert(rb_buzz_classify("Police gear: Vuzix CID (smart glasses, HUDs)", "060C") == RB_CAT_GLASSES);
    assert(rb_buzz_classify("Police gear: FutureRadio X9", "AABBCC") == RB_CAT_POLICE);
    assert(rb_buzz_classify("Wearable cam: FutureLens", "112233") == RB_CAT_GLASSES);
    assert(rb_buzz_classify("Tracker: FutureTag", "445566") == RB_CAT_TRACKER);

    /* 4. Tone assignment persistence across simulated reboot & default-key cleanup */
    g_nvs = BuzzNvs();
    s_loaded = false;
    rb_buzz_load();
    const uint8_t flockDef = rb_buzz_cat_def(RB_CAT_FLOCK)->default_tone;
    const int trillIdx = rb_buzz_tone_from_name("quick_trill");
    assert(trillIdx >= 0 && (uint8_t)trillIdx != flockDef);
    assert(rb_buzz_cat_tone(RB_CAT_FLOCK) == flockDef);
    assert(rb_buzz_set_cat_tone(RB_CAT_FLOCK, (uint8_t)trillIdx));
    assert(rb_buzz_cat_tone(RB_CAT_FLOCK) == (uint8_t)trillIdx);
    assert(std::strcmp(rb_buzz_cat_tone_name(RB_CAT_FLOCK), "quick_trill") == 0);
    assert(g_nvs.str_ns["ouispy-bz"].count("t_flock") == 1);

    s_loaded = false;
    s_catToneInit = false;
    rb_buzz_load();
    assert(rb_buzz_cat_tone(RB_CAT_FLOCK) == (uint8_t)trillIdx);

    assert(rb_buzz_set_cat_tone(RB_CAT_FLOCK, flockDef));
    assert(g_nvs.str_ns["ouispy-bz"].count("t_flock") == 0);
    assert(rb_buzz_cat_tone(RB_CAT_FLOCK) == flockDef);

    assert(rb_buzz_set_cat_tone(RB_CAT_POLICE, rb_buzz_tone_from_name("low_chirp")));
    assert(rb_buzz_reset_cat_tones());
    assert(g_nvs.str_ns["ouispy-bz"].count("t_police") == 0);
    assert(rb_buzz_cat_tone(RB_CAT_POLICE) == rb_buzz_cat_def(RB_CAT_POLICE)->default_tone);

    /* 5. Legacy 16-bit cmask migration to 32-bit cmask32 */
    g_nvs = BuzzNvs();
    g_nvs.ns["ouispy-bz"]["cmask"] = 0x55u;
    s_loaded = false;
    rb_buzz_load();
    assert(rb_buzz_cat_mask() == 0x55u);
    assert(rb_buzz_set_cat(RB_CAT_FLOCK, false));
    assert(g_nvs.ns["ouispy-bz"]["cmask32"] == 0x55u);
    assert(g_nvs.ns["ouispy-bz"]["cmask"] == 0x55u);
    assert(rb_buzz_set_cat(RB_CAT_HIT, false));
    assert(rb_buzz_cat_mask() == 0x54u);
    assert(g_nvs.ns["ouispy-bz"]["cmask32"] == 0x54u);

    /* 6. rb_buzz_parse_seq validation */
    RbNote notes[RB_SEQ_MAX_NOTES];
    assert(rb_buzz_parse_seq("1400:65, 0:25, 2350:100", notes, RB_SEQ_MAX_NOTES) == 3);
    assert(notes[0].hz == 1400 && notes[0].ms == 65);
    assert(notes[1].hz == 0 && notes[1].ms == 25);
    assert(notes[2].hz == 2350 && notes[2].ms == 100);
    assert(rb_buzz_parse_seq("", notes, RB_SEQ_MAX_NOTES) == -1);
    assert(rb_buzz_parse_seq("   ", notes, RB_SEQ_MAX_NOTES) == -1);
    assert(rb_buzz_parse_seq("1400:65,", notes, RB_SEQ_MAX_NOTES) == -1);
    assert(rb_buzz_parse_seq("50:100", notes, RB_SEQ_MAX_NOTES) == -1);
    assert(rb_buzz_parse_seq("9000:100", notes, RB_SEQ_MAX_NOTES) == -1);
    assert(rb_buzz_parse_seq("1000:5", notes, RB_SEQ_MAX_NOTES) == -1);
    assert(rb_buzz_parse_seq("1000:1500", notes, RB_SEQ_MAX_NOTES) == -1);
    assert(rb_buzz_parse_seq("1000:900,1000:900,1000:900,1000:400", notes, RB_SEQ_MAX_NOTES) == -1);
    assert(rb_buzz_parse_seq("bad:100", notes, RB_SEQ_MAX_NOTES) == -1);
    assert(rb_buzz_parse_seq("1000:100,1200:100", notes, 1) == -1);
    assert(rb_buzz_parse_seq(
               "440:20,440:20,440:20,440:20,440:20,440:20,440:20,440:20,"
               "440:20,440:20,440:20,440:20,440:20,440:20,440:20,440:20,440:20",
               notes, RB_SEQ_MAX_NOTES) == -1);

    std::printf("PASS rb_buzz_lite_test (cats=%u, tones=%u, duty@1%%=%u/512, duty@45%%=%u/512, duty@100%%=%u/512)\n",
                (unsigned)rb_buzz_cat_count(), (unsigned)rb_buzz_tone_count(),
                (unsigned)d1, (unsigned)d45, (unsigned)d100);
#else
    std::printf("PASS rb_buzz_lite_test (duty@1%%=%u/512, duty@45%%=%u/512, duty@100%%=%u/512)\n",
                (unsigned)d1, (unsigned)d45, (unsigned)d100);
#endif
    return 0;
}
