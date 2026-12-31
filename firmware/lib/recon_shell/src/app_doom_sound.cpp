/**
 * app_doom_sound.cpp - DOOM's sound on the Recon's beeper (app_doom_sound.h).
 *
 * The pin is on or off, 3.2 million bits a second: the I2S port's data line, no clock and no second pin used. Eight
 * buffers of 2.6 ms are on their way to it, so the task, on the loop's core and above it, may be 20 ms late before it is
 * heard. A flash write that holds both cores longer plays the last 20 ms again.
 */
#if defined(RB_DOOM) && RB_DOOM

#include "app_doom_sound.h"

#include <Arduino.h>
#include <driver/i2s.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <soc/i2s_periph.h>
#include <string.h>

#include "doom_tune.h"
#include "piezo_voice.h"
#include "rb_buzz.h"

#include "rb_out_redirect.h"

#define PORT   I2S_NUM_1             /* (the microphone's is I2S_NUM_0) */
#define N      (2 * DOOM_TUNE_N)     /* samples at a time: 2.6 ms */
#define BUFS   DOOM_TURN_WAY
#define STACK  4096
#define PRIO   5                     /* above the loop and the touch, below the radios */
#define N_US   (N * 1000000ll / DOOM_OPL_HZ)

struct doom_sound {
    doom_snd_t snd;                  /* under lock: the game's calls, and the samples made of it */
    doom_tune_t tune;
    doom_turn_t turn;
    SemaphoreHandle_t lock;
    volatile bool off, quit, gone;
    volatile uint8_t sets;           /* s_set has changed: up by one */
    uint32_t busy, late, blocks;     /* since the last `doom`: us at work, times too late, */
    uint32_t stack;                  /* ... and the least free stack */
    int32_t mix[N];
    uint32_t bits[2 * N];
};

static bool s_on = true;             /* `doom sound 0|1` */
static doom_tune_set_t s_set = DOOM_TUNE_SET;

/* (no room for its buffers: silent) */
static bool port_up(void)
{
    i2s_config_t c = {};
    c.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
    c.sample_rate = DOOM_OPL_HZ;
    c.bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT;
    c.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
    c.communication_format = I2S_COMM_FORMAT_STAND_MSB;
    c.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
    c.dma_buf_count = BUFS;
    c.dma_buf_len = N;
    return i2s_driver_install(PORT, &c, 0, nullptr) == ESP_OK;
}

static void port_down(uint32_t sig)
{
    rb_buzz_stream(sig, false);
    i2s_driver_uninstall(PORT);
}

static void task(void *arg)
{
    doom_sound_t *s = (doom_sound_t *)arg;
    const uint32_t sig = i2s_periph_signal[PORT].data_out_sig;
    bool out = port_up();
    bool lent = false;                               /* the port is a voice's: somebody talks (piezo_voice.h) */
    int64_t last = esp_timer_get_time();
    uint8_t sets = s->sets;
    bool pin = false;
    while (!s->quit || !doom_turn_over(&s->turn)) {
        const int64_t t0 = esp_timer_get_time();
        if (t0 - last > (BUFS - 1) * N_US) ++s->late;
        if (sets != s->sets) sets = s->sets, doom_tune_sets(&s->tune, &s_set);
        /* a voice over TALK: the game goes down to nothing, all that is on its way with it, and the port is the voice's
         * until it is over; the game is played on meanwhile, unheard */
        const bool voice = piezo_voice_busy();
        if (voice && out && doom_turn_over(&s->turn)) port_down(sig), out = pin = false, lent = true;
        else if (!voice && lent && !(s->blocks & 63)) lent = !(out = port_up());          /* (within 0.2 s) */
        const int who = out ? rb_buzz_stream(sig, pin) : RB_BUZZ_MUTED;
        const bool off = s->off || s->quit, mute = who == RB_BUZZ_MUTED || !s_on || voice;
        const int how = doom_turn(&s->turn, off || !s_on || voice, who == RB_BUZZ_MUTED, who == RB_BUZZ_OWN, doom_tune_still(&s->tune), millis(), &pin);
        memset(s->mix, 0, sizeof s->mix);
        if (!off) {                                  /* (else its time stands still) */
            xSemaphoreTake(s->lock, portMAX_DELAY);
            if (mute) doom_snd_skip(&s->snd, N);
            else doom_snd_run(&s->snd, s->mix, N);
            doom_tune_loud(&s->tune, doom_snd_loud(&s->snd));
            xSemaphoreGive(s->lock);
        }
        doom_tune_run(&s->tune, s->mix, s->bits, N, how);
        s->busy += (uint32_t)(esp_timer_get_time() - t0);
        if (!(++s->blocks & 255)) s->stack = uxTaskGetStackHighWaterMark(nullptr);
        size_t put;
        if (out) i2s_write(PORT, s->bits, sizeof s->bits, &put, portMAX_DELAY);
        else vTaskDelay(pdMS_TO_TICKS(N_US / 1000) ? pdMS_TO_TICKS(N_US / 1000) : 1);
        last = esp_timer_get_time();
    }
    if (out) port_down(sig);
    __atomic_store_n(&s->gone, true, __ATOMIC_RELEASE);
    vTaskDelete(nullptr);
}

doom_sound_t *doom_sound_start(void)
{
    doom_sound_t *s = (doom_sound_t *)heap_caps_calloc(1, sizeof *s, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!s) return nullptr;
    s->off = true;
    doom_snd_init(&s->snd, nullptr, 0);              /* (its instruments come from the game file) */
    doom_tune_init(&s->tune, &s_set);
    s->lock = xSemaphoreCreateMutex();
    if (s->lock && xTaskCreatePinnedToCore(task, "doomsound", STACK, s, PRIO, nullptr, 1) == pdPASS) return s;
    s->gone = true;
    doom_sound_free(s);
    return nullptr;
}

doom_snd_t *doom_sound_snd(doom_sound_t *s) { return &s->snd; }

void doom_sound_hold(doom_sound_t *s, bool on)
{
    if (on) xSemaphoreTake(s->lock, portMAX_DELAY);
    else xSemaphoreGive(s->lock);
}

void doom_sound_off(doom_sound_t *s, bool off) { s->off = off; }

void doom_sound_stop(doom_sound_t *s)
{
    s->quit = true;
    while (!__atomic_load_n(&s->gone, __ATOMIC_ACQUIRE)) vTaskDelay(1);
}

void doom_sound_free(doom_sound_t *s)
{
    if (!s) return;
    if (s->lock) vSemaphoreDelete(s->lock);
    heap_caps_free(s);
}

int doom_sound_line(doom_sound_t *s, char *to, size_t n)
{
    const uint32_t blocks = s->blocks, busy = s->busy, late = s->late;
    s->blocks = s->busy = s->late = 0;               /* (a count lost in between does not matter) */
    return snprintf(to, n, "\"sound\":%d,\"sound_pct\":%.1f,\"sound_late\":%lu,\"sound_stack\":%lu,", s_on ? 1 : 0,
                    blocks ? busy * 100.0f / ((float)blocks * N_US) : 0.0f, (unsigned long)late, (unsigned long)s->stack);
}

bool doom_sound_console(doom_sound_t *s, const char *t)
{
    static const struct { const char *name; float doom_tune_set_t::*at; float lo, hi, by; } k[] = {
        { "low", &doom_tune_set_t::low, 50, 3000, 1 }, { "note", &doom_tune_set_t::note, 0, 24, 1 },
        { "gain", &doom_tune_set_t::gain, 0, 48, 1 }, { "push", &doom_tune_set_t::push, 0, 24, 1 },
        { "duck", &doom_tune_set_t::duck, 0, 100, 0.01f },
    };
    char name[8] = "";
    float v = 0;
    const int n = sscanf(t, "%7s %f", name, &v);
    bool known = !name[0];
    if (n == 1 && (!strcmp(name, "0") || !strcmp(name, "1"))) s_on = name[0] == '1', known = true;
    for (const auto &e : k)
        if (n == 2 && !strcmp(name, e.name) && v >= e.lo && v <= e.hi) {
            s_set.*e.at = v * e.by;
            if (s) s->sets = (uint8_t)(s->sets + 1);
            known = true;
        }
    if (!known) return false;
    Serial.printf("DOOM SOUND {\"on\":%d,\"buzzer\":%d", s_on ? 1 : 0, rb_buzz_on() ? 1 : 0);
    for (const auto &e : k) Serial.printf(",\"%s\":%.0f", e.name, s_set.*e.at / e.by);
    Serial.println("}");
    return true;
}

#endif /* RB_DOOM */
