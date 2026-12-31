/**
 * haptic.cpp - the vibration motor (haptic.h).
 */
#include "haptic.h"

#include <Preferences.h>
#include <driver/gpio.h>
#include <esp_timer.h>
#include <soc/gpio_periph.h>
#include <soc/io_mux_reg.h>
#include <string.h>

#include "boot_chime_core.h"
#include "feedback_core.h"
#include "hold_core.h"
#include "imu.h"
#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console: the phone sees every change */

#define VIB_CH   4             /* LEDC channel 4, timer 2: channel 0 (timer 0) is the buzzer's */
#define VIB_HZ   20000         /* above hearing: the motor whines at audio rates */
#define VIB_BITS 8

static constexpr uint8_t k_duty[HAPTIC_LEVELS] = { 0, 140, 174, 204 };   /* of 255: 55 / 68 / 80 % */
static const char *const k_name[HAPTIC_LEVELS] = { "OFF", "LOW", "MED", "HIGH" };
static_assert(VIB_BITS == 8, "duties of 255");
static_assert(FB_KICK_DUTY <= k_duty[HAPTIC_HIGH], "feedback_core.h: the kick under the cap");
static_assert(FB_ALERT_DUTY > k_duty[HAPTIC_HIGH] && FB_ALERT_DUTY * 33 <= 32 * 255 && FB_ALERT_DUTY >= FB_KICK_DUTY,
              "feedback_core.h: a notice's buzz over the cap, at most 3.2 V of 3.3, needing no kick");
static_assert(BOOT_CHIME_STEPS <= FB_BUZZ_MAX, "boot_chime_core.h: the chime fits a pattern");
static_assert(HOLD_CAP == k_duty[HAPTIC_HIGH] && HOLD_FLOOR < k_duty[HAPTIC_LOW],
              "hold_core.h: the same cap, its hum's floor under LOW");

static int s_level = HAPTIC_MED;
static bool s_ready;
static volatile bool s_quiet;              /* haptic_quiet: behind the boot clip */
static esp_timer_handle_t s_tmr;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static uint16_t s_steps[FB_STEPS_MAX];     /* the pattern as the motor plays it (fb_motor_steps): ms ... */
static uint8_t s_duties[FB_STEPS_MAX];     /* ... and the duty of each */
static int s_nsteps, s_step;               /* s_nsteps 0: none playing */

static int64_t s_firstOn;                  /* esp_timer_get_time() at the motor's first turn since power-up */
static int8_t s_pin0 = -1;                 /* GPIO41 as haptic_init found it, before driving it (-1: not read) */
static uint8_t s_pin0Pull;                 /* ... its pulls then: 1 up, 2 down */

static esp_timer_handle_t s_htmr;          /* the hold's tick, running only while it is held */
static hold_t s_hold;                      /* under s_mux */

static void motor(uint8_t duty)
{
    if (!s_ready) return;
    if (duty && !s_firstOn) s_firstOn = esp_timer_get_time();   /* the [BOOT] line: none before the chime */
    ledcWrite(VIB_CH, duty);
}

static uint32_t now_ms(void) { return (uint32_t)(esp_timer_get_time() / 1000); }

/* ------------------------------------------------------------ the hold */
/* Every HOLD_TICK_MS on the esp_timer task: the duty worked out and written under the lock. A pattern
 * playing has the motor (the hold writes nothing and starts from rest after it); the hold's own lease
 * over, the timer stops itself. */
static void hold_cb(void *)
{
    portENTER_CRITICAL(&s_mux);
    bool other = s_nsteps > 0;
    uint8_t duty = hold_tick(&s_hold, now_ms(), other);
    if (!other) motor(duty);
    if (!s_hold.on) esp_timer_stop(s_htmr);
    portEXIT_CRITICAL(&s_mux);
}

void haptic_quiet(bool on) { s_quiet = on; }

void haptic_hold(uint8_t strength, bool pulse, bool run)
{
    if (!s_ready || !s_htmr || s_quiet) return;
    portENTER_CRITICAL(&s_mux);
    bool was = s_hold.on;
    hold_set(&s_hold, now_ms(), strength, pulse, run && s_level != HAPTIC_OFF, k_duty[s_level]);
    if (!was && esp_timer_start_periodic(s_htmr, (uint64_t)HOLD_TICK_MS * 1000) != ESP_OK)
        hold_stop(&s_hold);                        /* no tick, no hold: never left on */
    portEXIT_CRITICAL(&s_mux);
}

void haptic_hold_stop(void)
{
    if (!s_htmr) return;
    portENTER_CRITICAL(&s_mux);
    if (s_hold.on) {
        hold_stop(&s_hold);
        esp_timer_stop(s_htmr);
        if (!s_nsteps) motor(0);                 /* a pattern playing keeps the motor */
    }
    portEXIT_CRITICAL(&s_mux);
}

bool haptic_holding(void)
{
    portENTER_CRITICAL(&s_mux);
    bool h = s_hold.on;
    portEXIT_CRITICAL(&s_mux);
    return h;
}

uint32_t haptic_hold_pulses(void)
{
    portENTER_CRITICAL(&s_mux);
    uint32_t n = s_hold.pulses;
    portEXIT_CRITICAL(&s_mux);
    return n;
}

#if defined(RB_DOOM) && RB_DOOM
/* ------------------------------------------------------------ a game's buzzes */
#define GAME_TICK_MS 5
static esp_timer_handle_t s_gtmr;          /* runs only while one of them does */
static bool s_gameOn;                      /* ... it does. Both under s_mux, as the mixer */
static doom_mix_t s_mix;

static void game_cb(void *)
{
    portENTER_CRITICAL(&s_mux);
    const int duty = doom_mix_duty(&s_mix, s_level, now_ms());
    if (!s_nsteps && !s_hold.on) motor((uint8_t)duty);
    if (!doom_mix_on(&s_mix)) {
        esp_timer_stop(s_gtmr);
        s_gameOn = false;
    }
    portEXIT_CRITICAL(&s_mux);
}

void haptic_game_buzz(const doom_buzz_t *b)
{
    if (!s_ready || s_level == HAPTIC_OFF) return;
    if (!s_gtmr) {                                 /* (one caller at a time: the game's task, or the console with none) */
        esp_timer_create_args_t a = {};
        a.callback = game_cb;
        a.name = "game";
        a.skip_unhandled_events = true;
        if (esp_timer_create(&a, &s_gtmr) != ESP_OK) { s_gtmr = nullptr; return; }
    }
    portENTER_CRITICAL(&s_mux);
    doom_mix_add(&s_mix, b, now_ms());
    if (!s_gameOn) s_gameOn = esp_timer_start_periodic(s_gtmr, GAME_TICK_MS * 1000) == ESP_OK;
    if (!s_gameOn) memset(&s_mix, 0, sizeof s_mix);
    portEXIT_CRITICAL(&s_mux);
}

void haptic_game_stop(void)
{
    portENTER_CRITICAL(&s_mux);
    if (s_gameOn) {
        esp_timer_stop(s_gtmr);
        s_gameOn = false;
        if (!s_nsteps && !s_hold.on) motor(0);
    }
    memset(&s_mix, 0, sizeof s_mix);
    portEXIT_CRITICAL(&s_mux);
}
#endif

/* The step that ran is over: the next one, or the motor off and the pattern done. */
static void step_cb(void *)
{
    uint8_t duty = 0;
    uint16_t ms = 0;
    portENTER_CRITICAL(&s_mux);
    if (++s_step < s_nsteps) {
        duty = s_duties[s_step];
        ms = s_steps[s_step];
    } else {
        s_nsteps = 0;
    }
    portEXIT_CRITICAL(&s_mux);
    motor(duty);
    if (ms) esp_timer_start_once(s_tmr, (uint64_t)ms * 1000);
}

/* A pattern (on, off, on ... ms) at a duty, at once: each on-step kicked from rest first
 * (fb_motor_steps). */
static void run(const uint16_t *ms, int n, uint8_t duty)
{
    if (!s_ready || !s_tmr || s_quiet || n <= 0 || !duty) return;
    uint16_t st[FB_STEPS_MAX];
    uint8_t du[FB_STEPS_MAX];
    int k = fb_motor_steps(ms, n, duty, st, du);
    if (k <= 0) return;
    esp_timer_stop(s_tmr);                         /* a pattern playing: this one takes over */
    portENTER_CRITICAL(&s_mux);
    for (int i = 0; i < k; ++i) {
        s_steps[i] = st[i] ? st[i] : 1;            /* a step of 0 ms would leave the motor as it is */
        s_duties[i] = du[i];
    }
    s_nsteps = k;
    s_step = 0;
    portEXIT_CRITICAL(&s_mux);
    motor(s_duties[0]);
    esp_timer_start_once(s_tmr, (uint64_t)s_steps[0] * 1000);
}

bool haptic_busy(void)
{
    portENTER_CRITICAL(&s_mux);
    bool b = s_nsteps > 0;
    portEXIT_CRITICAL(&s_mux);
    return b;
}

void haptic_init(void)
{
    /* the pin as the S3 left it from reset (the [BOOT] line): floating, input only (its datasheet,
     * Table 2-1, MTDI), R6 holding Q1's gate low */
    uint32_t mux = REG_READ(GPIO_PIN_MUX_REG[PIN_VIB]);
    s_pin0 = (mux & FUN_IE) ? (int8_t)gpio_get_level((gpio_num_t)PIN_VIB) : -1;
    s_pin0Pull = (uint8_t)(((mux & FUN_PU) ? 1 : 0) | ((mux & FUN_PD) ? 2 : 0));
    /* then low, first thing in shell_init, before the screen, the IMU or the clip: R6 holds Q1 off
     * while the S3 boots, this keeps it so */
    pinMode(PIN_VIB, OUTPUT);
    digitalWrite(PIN_VIB, LOW);
    ledcSetup(VIB_CH, VIB_HZ, VIB_BITS);
    ledcAttachPin(PIN_VIB, VIB_CH);
    ledcWrite(VIB_CH, 0);
    esp_timer_create_args_t a = {};
    a.callback = step_cb;
    a.name = "haptic";
    s_ready = esp_timer_create(&a, &s_tmr) == ESP_OK;
    esp_timer_create_args_t h = {};
    h.callback = hold_cb;
    h.name = "hold";
    h.skip_unhandled_events = true;                /* a late tick is one tick, not a burst */
    if (esp_timer_create(&h, &s_htmr) != ESP_OK) s_htmr = nullptr;
    Preferences p;
    if (p.begin("recon-ui", true)) {
        int l = p.getUChar("vib", HAPTIC_MED);
        s_level = l < HAPTIC_LEVELS ? l : HAPTIC_MED;
        p.end();
    }
}

int haptic_level(void) { return s_level; }
const char *haptic_level_name(int level) { return level >= 0 && level < HAPTIC_LEVELS ? k_name[level] : "?"; }

void haptic_set_level(int level)
{
    if (level < 0 || level >= HAPTIC_LEVELS) return;
    s_level = level;
    Preferences p;
    if (p.begin("recon-ui", false)) {
        p.putUChar("vib", (uint8_t)level);
        p.end();
    }
    haptic_pulse_at(level, 220);                   /* what it feels like now */
}

void haptic_play(const uint16_t *ms, int n) { run(ms, n, k_duty[s_level]); }

void haptic_alert(const uint16_t *ms, int n)
{
    if (s_level != HAPTIC_OFF) run(ms, n, FB_ALERT_DUTY);
}

void haptic_pulse_at(int level, uint16_t ms)
{
    if (level <= HAPTIC_OFF || level >= HAPTIC_LEVELS) return;
    run(&ms, 1, k_duty[level]);
}

bool haptic_boot_chime(void)
{
    if (s_level == HAPTIC_OFF) return false;
    run(boot_chime_ms, BOOT_CHIME_STEPS, FB_ALERT_DUTY);
    return haptic_busy();
}

int64_t haptic_first_on_us(void) { return s_firstOn; }

void haptic_pin_first(int8_t *level, uint8_t *pull)
{
    *level = s_pin0;
    *pull = s_pin0Pull;
}

/* ------------------------------------------------------------ console */
static int parse_level(String r)
{
    r.trim();
    r.toLowerCase();
    if (r == "off" || r == "0") return HAPTIC_OFF;
    if (r == "low" || r == "1") return HAPTIC_LOW;
    if (r == "med" || r == "medium" || r == "on" || r == "2") return HAPTIC_MED;
    if (r == "high" || r == "3") return HAPTIC_HIGH;
    return -1;
}

/* `vib probe`: does the display's GPIO41 reach the motor's circuit? Q1's gate hangs on it through
 * R5 (100 R), with R6 (100k) to ground. Seeed's board also wires the IMU's INT1 to it (imu.cpp):
 * until the IMU is set open drain, INT1 holds the pin low and wins. The pin is driven high (the gate charges; the motor gets a
 * few hundred microseconds), then let go with no pulls: through R6 the gate's charge (AO3400A,
 * about 0.6-1 nF) drains in tens of microseconds, while a pin joined to nothing keeps its level far
 * longer, only leakage moving it. Up to 3 ms with this core's interrupts off, once, on request. */
static long probe_fall_us(bool &stuck_low)
{
    const gpio_num_t pin = (gpio_num_t)PIN_VIB;
    ledcWrite(VIB_CH, 0);
    ledcDetachPin(PIN_VIB);
    gpio_set_pull_mode(pin, GPIO_FLOATING);
    gpio_set_direction(pin, GPIO_MODE_INPUT_OUTPUT);
    gpio_set_level(pin, 1);
    delayMicroseconds(300);
    stuck_low = gpio_get_level(pin) == 0;        /* driven high and reading low: held to ground */
    long fell = -1;
    /* no task switch while it is timed, but interrupts run: the C5 link's UART fills its FIFO in
     * about 0.3 ms at its rate, and a fault can keep this loop the full 3 ms (an ISR's few us
     * are nothing against the 600 us it is judged by) */
    vTaskSuspendAll();
    gpio_set_direction(pin, GPIO_MODE_INPUT);
    int64_t t0 = esp_timer_get_time();
    for (;;) {
        int64_t dt = esp_timer_get_time() - t0;
        if (!gpio_get_level(pin)) {
            fell = (long)dt;
            break;
        }
        if (dt > 3000) break;
    }
    xTaskResumeAll();
    gpio_set_direction(pin, GPIO_MODE_OUTPUT);
    gpio_set_level(pin, 0);
    ledcAttachPin(PIN_VIB, VIB_CH);
    ledcWrite(VIB_CH, 0);
    return fell;
}

bool haptic_console(const String &verb, const String &rest)
{
    if (verb != "vib") return false;
    String r = rest;
    r.trim();
    if (r == "probe") {
        if (haptic_busy() || haptic_holding()) {
            Serial.println("ERR vib probe: the motor is playing; again in a moment");
            return true;
        }
        bool low = false;
        long us = probe_fall_us(low);
        if (low && !imu_int_free())
            Serial.printf("OK vib probe: GPIO41 reads low while driven high: the IMU's INT1 holds it (Seeed's IMU_INT is GPIO41), not set open drain; IMU %s\n",
                          imu_ok() ? "found, its CTRL3_C not taken" : "not found");
        else if (low)
            Serial.println("OK vib probe: GPIO41 reads low while driven high with the IMU's INT1 let go: something else holds it to ground (TP3, J4's first pin at P1.10, or R5's first pad)");
        else if (us >= 0 && us < 600)
            Serial.printf("OK vib probe: GPIO41 reaches the motor's gate (let go, it fell in %ld us through R6), the IMU's INT1 let go. If `vib test` still does not buzz: Q1, the motor M1, D3, or the motor's 3V3 from the display (J5 at TP14)\n", us);
        else if (us >= 0)
            Serial.printf("OK vib probe: GPIO41 fell slowly (%ld us): something weak on it, not the motor's gate as drawn (R6 missing?)\n", us);
        else
            Serial.println("OK vib probe: GPIO41 held high over 3 ms after letting go: it reaches nothing. The display's TP3 is not joined to the carrier (J4's first pin, P1.10), or R5 / R6 / Q1 are not fitted");
        return true;
    }
    if (r == "test") {
        haptic_pulse_at(s_level ? s_level : HAPTIC_MED, 300);
        Serial.printf("OK vib test %s\n", haptic_level_name(s_level ? s_level : HAPTIC_MED));
        return true;
    }
    if (r.length()) {
        int l = parse_level(r);
        if (l < 0) {
            Serial.println("ERR usage: vib [off|low|med|high|test|probe]");
            return true;
        }
        haptic_set_level(l);
    }
    Serial.printf("OK vib %s\n", haptic_level_name(s_level));
    return true;
}
