/*
 * buzz_test - the board's BUZZER switch and the one gate every sound of its piezo goes through
 * (lib/oui_mesh/src/rb_buzz.cpp), built here whole against a model of the S3's LEDC (8 low-speed channels,
 * 4 timers, a duty set then taken at its update), the GPIO matrix (which signal drives the buzzer's pin),
 * the esp_timer task (one-shot timers on a clock of the test's own) and NVS (test/host/buzz_stub), with
 * Arduino-ESP32 2.0.17's own LEDC calls written over it, quirks and all.
 *
 * The piezo is taken to sound when its pin is on a channel whose duty is strictly between nothing and the
 * whole period with its timer running, or when the pin is a plain output driven high (a mode clicking it).
 *
 *  - the switch: on until set; saved in NVS ouispy-bz/on and read at the next start; read once only, so a
 *    later read never undoes a set; a save that fails (NVS full) says so and the switch holds anyway;
 *  - each call the modes make (ledcWrite, ledcWriteTone, ledcSetup, ledcAttachPin, digitalWrite, IDF's
 *    ledc_set_duty, ledc_update_duty, ledc_channel_config, ledc_timer_config, ledc_set_freq): on, exactly
 *    what the core's own call does; muted, nothing sounds and the timer is still set up as the mode asks;
 *    any other channel or pin straight through, muted or not; a duty some ungated write left on the channel
 *    silenced by the next gated call;
 *  - a mute is silent at once (a mode's tone, a pin driven high, a held tone(), a shell note), and after it
 *    goes on again the next write of each kind sounds;
 *  - the shells' note writer: the timer set up afresh from silence, after a mode set the channel up its own
 *    way, or after something moved its pitch; else a new pitch only moves the divider; the pin taken back;
 *  - tone() and noTone() as the core plays them: one after another, a tone with a time holding the next
 *    (Sky Spy's start tune played in full under the starting mode's short delays, its detection beeps,
 *    Flock-You's blips); muted they keep their times silently and the next tone after the switch goes on
 *    sounds; a mode's stop drops what is queued and cuts what sounds; a full queue drops the rest;
 *  - every order of a write against a mute, an unmute, or a mute and an unmute: two tasks switched only
 *    at the model's calls, every order walked, for each kind of write (each mode call, the shells' notes,
 *    tone() played by its timer, a mode's stop against tone()), with the duty taken at its update and,
 *    again, taken at its set already: muted at the end means silent at the end, and on at the end means
 *    the next write sounds.
 *
 * Another peripheral's stream on the pin (rb_buzz_stream: TALK's voices on the Recon, a game's sounds), which
 * gives way to all of that: to a shell's note and a mute at once, to a mode's sound by its next ask, in every
 * order; and has the pin back when there is nothing more, which is then as it was before it once the stream is
 * done with it.
 *
 * And the board's LED switch (lib/oui_mesh/src/rb_led.cpp, built here whole too), the gate every write
 * to the board's LED goes through (GPIO21, lit while a plain output driven low):
 *  - the switch: on until set; saved in NVS ouispy-mesh/led (the mesh's LED switch's own key) and read
 *    at the next start, the LED dark and let go from the start when off; read once only; a save that
 *    fails says so and the switch holds anyway; the buzzer's switch and this one apart;
 *  - a mode's digitalWrite (rb_buzz_modes.h) and the mesh's and the sound key's writes: on, as asked;
 *    the switch off darkens a lit LED at once and lets the pin go; off, a write low is dark, an output
 *    made of the pin again is dark and let go at the next pass (rb_led_hold); on again, the pin an
 *    output again and the next blink lights it; any other pin straight on;
 *  - every order of a blink against the switch going off, on, or off and on, and of the pass's hold
 *    against the switch coming on: off at the end means dark at the end, on at the end means the next
 *    blink lights it.
 *
 *   test/host/run_tests.sh
 */
#include <condition_variable>
#include <cstdio>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

static void sched_point(void);   /* below: every call of the model is a point where the tasks may switch */

#include "rb_buzz.cpp"   /* whole: a made-up restart sets its file statics back as power-up does */
#include "rb_led.cpp"    /* (the same) */

/* --------------------------------------------------------------- checks */
static int g_pass, g_fail;
#define CHECK(cond, ...)                                          \
    do {                                                          \
        if (cond) {                                               \
            g_pass++;                                             \
        } else {                                                  \
            g_fail++;                                             \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);           \
            printf(__VA_ARGS__);                                  \
            printf("\n");                                         \
        }                                                         \
    } while (0)

/* ------------------------------------------------------------ the model */
#define SIG_GPIO_OUT 256u   /* the pin's own output register drives it */
#define SIG_LEDC0 73u       /* LEDC_LS_SIG_OUT0_IDX on the S3 */
#define PIN_MOTOR 41        /* the Recon's motor: LEDC channel 4, nothing to do with the gate */

gpio_dev_t GPIO;
const ledc_signal_conn_t ledc_periph_signal[1] = { { SIG_LEDC0 } };
BuzzNvs g_nvs;

struct Model {
    struct { uint32_t freq; uint8_t bits; int resets; } timer[4];
    struct { uint32_t pending, active; uint8_t timer; } ch[8];
    uint8_t level[49];
    bool out[49];
    uint32_t sel[49];   /* GPIO.func_out_sel_cfg, copied for a snapshot */
    uint8_t res[8];     /* Arduino's channels_resolution, copied for a snapshot */
};
static Model M;
static bool g_latchOnSet;              /* the variant where a duty set takes effect before its update */
static uint8_t channels_resolution[8];  /* Arduino's own (esp32-hal-ledc.c): 0 until it sets a channel up */
static int g_ops;

static void op(void)
{
    g_ops++;
    sched_point();
}

esp_err_t ledc_timer_config(const ledc_timer_config_t *c)
{
    op();
    if (!c || c->timer_num >= 4 || c->duty_resolution > 14 || !c->freq_hz) return ESP_ERR_INVALID_ARG;
    M.timer[c->timer_num].freq = c->freq_hz;
    M.timer[c->timer_num].bits = (uint8_t)c->duty_resolution;
    M.timer[c->timer_num].resets++;
    return ESP_OK;
}

esp_err_t ledc_channel_config(const ledc_channel_config_t *c)
{
    op();
    if (!c || c->channel >= 8 || c->gpio_num < 0 || c->gpio_num >= 49) return ESP_ERR_INVALID_ARG;
    M.ch[c->channel].timer = (uint8_t)c->timer_sel;
    M.ch[c->channel].pending = M.ch[c->channel].active = c->duty;
    GPIO.func_out_sel_cfg[c->gpio_num].func_sel = SIG_LEDC0 + c->channel;
    M.out[c->gpio_num] = true;
    return ESP_OK;
}

esp_err_t ledc_set_duty(ledc_mode_t, ledc_channel_t c, uint32_t duty)
{
    op();
    if (c >= 8) return ESP_ERR_INVALID_ARG;
    M.ch[c].pending = duty;
    if (g_latchOnSet) M.ch[c].active = duty;
    return ESP_OK;
}

esp_err_t ledc_update_duty(ledc_mode_t, ledc_channel_t c)
{
    op();
    if (c >= 8) return ESP_ERR_INVALID_ARG;
    M.ch[c].active = M.ch[c].pending;
    return ESP_OK;
}

uint32_t ledc_get_duty(ledc_mode_t, ledc_channel_t c)
{
    op();
    return c < 8 ? M.ch[c].active : 0;
}

esp_err_t ledc_set_freq(ledc_mode_t, ledc_timer_t t, uint32_t f)
{
    op();
    if (t >= 4 || !f) return ESP_ERR_INVALID_ARG;
    M.timer[t].freq = f;
    return ESP_OK;
}

uint32_t ledc_get_freq(ledc_mode_t, ledc_timer_t t)
{
    op();
    return t < 4 ? M.timer[t].freq : 0;
}

/* Arduino-ESP32 2.0.17, cores/esp32/esp32-hal-ledc.c, as it is (8 channels, 14 bits at most on the S3). */
uint32_t ledcSetup(uint8_t chan, uint32_t freq, uint8_t bit_num)
{
    if (chan >= 8 || bit_num > 14) return 0;
    ledc_timer_config_t t = {};
    t.speed_mode = LEDC_LOW_SPEED_MODE;
    t.timer_num = (ledc_timer_t)((chan / 2) % 4);
    t.duty_resolution = (ledc_timer_bit_t)bit_num;
    t.freq_hz = freq;
    if (ledc_timer_config(&t) != ESP_OK) return 0;
    channels_resolution[chan] = bit_num;
    return ledc_get_freq(LEDC_LOW_SPEED_MODE, t.timer_num);
}

void ledcWrite(uint8_t chan, uint32_t duty)
{
    if (chan >= 8) return;
    uint32_t max_duty = (1u << channels_resolution[chan]) - 1;
    if (duty == max_duty && max_duty != 1) duty = max_duty + 1;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)chan, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)chan);
}

uint32_t ledcWriteTone(uint8_t chan, uint32_t freq)
{
    if (chan >= 8) return 0;
    if (!freq) {
        ledcWrite(chan, 0);
        return 0;
    }
    ledc_timer_config_t t = {};
    t.speed_mode = LEDC_LOW_SPEED_MODE;
    t.timer_num = (ledc_timer_t)((chan / 2) % 4);
    t.duty_resolution = LEDC_TIMER_10_BIT;
    t.freq_hz = freq;
    if (ledc_timer_config(&t) != ESP_OK) return 0;
    channels_resolution[chan] = 10;
    uint32_t f = ledc_get_freq(LEDC_LOW_SPEED_MODE, t.timer_num);
    ledcWrite(chan, 0x1FF);
    return f;
}

void ledcAttachPin(uint8_t pin, uint8_t chan)
{
    if (chan >= 8) return;
    uint32_t duty = ledc_get_duty(LEDC_LOW_SPEED_MODE, (ledc_channel_t)chan);
    ledc_channel_config_t c = {};
    c.speed_mode = LEDC_LOW_SPEED_MODE;
    c.channel = (ledc_channel_t)chan;
    c.timer_sel = (ledc_timer_t)((chan / 2) % 4);
    c.gpio_num = pin;
    c.duty = duty;
    ledc_channel_config(&c);
}

void ledcDetachPin(uint8_t pin)
{
    op();
    GPIO.func_out_sel_cfg[pin].func_sel = SIG_GPIO_OUT;
}

void digitalWrite(uint8_t pin, uint8_t val)
{
    op();
    M.level[pin] = val ? 1 : 0;
}

void pinMode(uint8_t pin, uint8_t mode)
{
    op();
    GPIO.func_out_sel_cfg[pin].func_sel = SIG_GPIO_OUT;
    M.out[pin] = (mode & 0x02) != 0;   /* OUTPUT drives it; INPUT and INPUT_PULLUP let it go */
}

/* GPIO_ENABLE_REG (buzz_stub/soc/gpio_reg.h): the pins driven, 0-31 */
uint32_t buzz_gpio_enable(void)
{
    op();
    uint32_t v = 0;
    for (int i = 0; i < 32; ++i)
        if (M.out[i]) v |= 1u << i;
    return v;
}

/* The board's LED (low lit): lit while a plain output driven low. */
static bool led_lit(void)
{
    return GPIO.func_out_sel_cfg[RB_LED_PIN].func_sel == SIG_GPIO_OUT && M.out[RB_LED_PIN] && M.level[RB_LED_PIN] == 0;
}

/* What the piezo on pin does now: the pitch it sounds (1 for a level driven high), 0 silent. */
static uint32_t sound_hz(int pin = RB_BUZZ_PIN)
{
    uint32_t f = GPIO.func_out_sel_cfg[pin].func_sel;
    if (f >= SIG_LEDC0 && f < SIG_LEDC0 + 8) {
        const auto &c = M.ch[f - SIG_LEDC0];
        const auto &t = M.timer[c.timer];
        return t.freq && c.active > 0 && c.active < (1u << t.bits) ? t.freq : 0;
    }
    return M.out[pin] && M.level[pin] ? 1 : 0;
}
static bool sounding(int pin = RB_BUZZ_PIN) { return sound_hz(pin) != 0; }

/* -------------------------------------------------------------- esp_timer */
struct esp_timer {
    esp_timer_cb_t cb;
    void *arg;
    bool armed;
    int64_t at;
};
static int64_t g_now;
static std::vector<esp_timer *> g_timers;

esp_err_t esp_timer_create(const esp_timer_create_args_t *a, esp_timer_handle_t *out)
{
    esp_timer *t = new esp_timer{ a->callback, a->arg, false, 0 };
    g_timers.push_back(t);
    *out = t;
    return ESP_OK;
}

esp_err_t esp_timer_start_once(esp_timer_handle_t t, uint64_t us)
{
    op();
    if (t->armed) return ESP_ERR_INVALID_STATE;
    t->armed = true;
    t->at = g_now + (int64_t)us;
    return ESP_OK;
}

esp_err_t esp_timer_stop(esp_timer_handle_t t)
{
    op();
    if (!t->armed) return ESP_ERR_INVALID_STATE;
    t->armed = false;
    return ESP_OK;
}

esp_err_t esp_timer_delete(esp_timer_handle_t t)
{
    if (t->armed) return ESP_ERR_INVALID_STATE;
    for (auto &p : g_timers)
        if (p == t) p = nullptr;
    delete t;
    return ESP_OK;
}

int64_t esp_timer_get_time(void) { return g_now; }
uint32_t millis(void) { return (uint32_t)(g_now / 1000); }

/* The clock to `to`, each timer firing at its time in order (the esp_timer task). */
static void run_until(int64_t to)
{
    for (;;) {
        esp_timer *next = nullptr;
        for (auto *t : g_timers)
            if (t && t->armed && t->at <= to && (!next || t->at < next->at)) next = t;
        if (!next) break;
        if (next->at > g_now) g_now = next->at;
        next->armed = false;
        next->cb(next->arg);
    }
    if (to > g_now) g_now = to;
}
static void run_ms(double ms) { run_until(g_now + (int64_t)(ms * 1000.0)); }

/* ------------------------------------------------------ a restart, made up */
/* The LEDC, the pins, the timers and rb_buzz.cpp's own state as at power-up (its file statics); NVS kept. */
static void power_up(void)
{
    memset(&M, 0, sizeof M);
    for (auto &f : GPIO.func_out_sel_cfg) f.func_sel = SIG_GPIO_OUT;
    memset(channels_resolution, 0, sizeof channels_resolution);
    for (auto *t : g_timers) delete t;
    g_timers.clear();
    g_now = 0;
    s_on = true;
    s_loaded = false;
    s_epoch = 0;
    s_touched = false;
    s_noteHz = 0;
    s_tqHead = s_tqN = 0;
    s_tArmed = s_tHold = false;
    s_tGen = 0;
    s_tTimer = nullptr;
    s_kSet = s_kIdf = false;
    s_kT = ledc_timer_config_t();
    s_shellTimer = false;
    s_oct = 0;
#if RB_BUZZ_STREAM
    s_sig = s_was = 0;
    s_high = false;
#endif
    s_ledOn = true;
    s_ledLoaded = false;
    s_ledEpoch = 0;
}

/* What the shell does as it starts (shell.cpp buzzer_init): the channel set up silent on the pin, the
 * switch read; then the motor on channel 4 (haptic.cpp), a channel the gate leaves alone. */
static void shell_start(void)
{
    ledcSetup(RB_BUZZ_CH, 2000, 10);
    ledcAttachPin(RB_BUZZ_PIN, RB_BUZZ_CH);
    ledcWrite(RB_BUZZ_CH, 0);
    rb_buzz_load();
    ledcSetup(4, 200, 10);
    ledcAttachPin(PIN_MOTOR, 4);
    ledcWrite(4, 0);
    rb_led_load();                    /* the LED switch, before any light (neo_led_init; hl_shell's buzzer_init) */
    pinMode(RB_LED_PIN, OUTPUT);      /* then the mesh's start (rbmesh_begin): its LED an output, dark */
    rb_led_pin_write(HIGH);
    rb_led_hold();                    /* and the loop's first pass */
}

static void reboot(void)
{
    power_up();
    shell_start();
}

/* A board never set: NVS wiped, then started (on). */
static void boot(void)
{
    g_nvs = BuzzNvs();
    reboot();
}

/* A copy of everything a call could change, to run a call twice from one state. */
static Model snap(void)
{
    Model s = M;
    for (int i = 0; i < 49; ++i) s.sel[i] = GPIO.func_out_sel_cfg[i].func_sel;
    memcpy(s.res, channels_resolution, sizeof s.res);
    return s;
}
static void restore(const Model &s)
{
    M = s;
    for (int i = 0; i < 49; ++i) GPIO.func_out_sel_cfg[i].func_sel = s.sel[i];
    memcpy(channels_resolution, s.res, sizeof s.res);
}
static bool same(const Model &a, const Model &b)
{
    for (int t = 0; t < 4; ++t)
        if (a.timer[t].freq != b.timer[t].freq || a.timer[t].bits != b.timer[t].bits) return false;
    for (int c = 0; c < 8; ++c)
        if (a.ch[c].active != b.ch[c].active || a.ch[c].timer != b.ch[c].timer) return false;
    for (int p = 0; p < 49; ++p)
        if (a.level[p] != b.level[p] || a.out[p] != b.out[p] || a.sel[p] != b.sel[p]) return false;
    return memcmp(a.res, b.res, sizeof a.res) == 0;
}

/* ------------------------------------------------------------ the switch */
static void t_switch(void)
{
    g_nvs = BuzzNvs();
    reboot();
    CHECK(rb_buzz_on(), "a board never set is on");
    CHECK(rb_buzz_epoch() == 1, "the load moved the epoch on (%u)", (unsigned)rb_buzz_epoch());
    uint32_t e = rb_buzz_epoch();
    CHECK(rb_buzz_set(false), "a mute is saved");
    CHECK(!rb_buzz_on() && rb_buzz_epoch() == e + 1, "muted live, the epoch moved on");
    CHECK(g_nvs.ns["ouispy-bz"].count("on") && g_nvs.ns["ouispy-bz"]["on"] == 0, "saved in ouispy-bz / on as off");
    reboot();
    CHECK(!rb_buzz_on(), "muted after a restart");
    CHECK(rb_buzz_set(true) && rb_buzz_on(), "on again, and saved");
    reboot();
    CHECK(rb_buzz_on(), "on after a restart");

    /* read once: rb_mesh's load after the shell's changes nothing, nor a value read later */
    g_nvs.ns["ouispy-bz"]["on"] = 0;
    rb_buzz_load();
    CHECK(rb_buzz_on(), "a second load takes back nothing");
    power_up();
    CHECK(rb_buzz_set(false), "set before the first load");
    g_nvs.ns["ouispy-bz"]["on"] = 1;
    rb_buzz_load();
    CHECK(!rb_buzz_on(), "a load after a set keeps the set");

    /* NVS full: the switch holds live, and the save says it failed */
    g_nvs = BuzzNvs();
    g_nvs.ns["ouispy-bz"]["on"] = 1;
    reboot();
    g_nvs.full = true;
    CHECK(!rb_buzz_set(false), "NVS full: the mute is not saved");
    CHECK(!rb_buzz_on(), "and is live all the same");
    CHECK(rb_buzz_set(true), "back to what NVS holds: nothing to write, saved");
    g_nvs = BuzzNvs();
    g_nvs.full = true;
    reboot();
    CHECK(rb_buzz_on(), "never saved, NVS full: on");
    CHECK(!rb_buzz_set(false), "never saved, NVS full: a mute not saved");
    CHECK(!rb_buzz_on(), "and live");
    g_nvs = BuzzNvs();
    int w = g_nvs.writes;
    reboot();
    rb_buzz_set(true);
    CHECK(g_nvs.writes == w + 1, "a set writes once");
    rb_buzz_set(true);
    CHECK(g_nvs.writes == w + 1, "the same again writes nothing");
}

/* ------------------------------------------------------- the LED switch */
static void t_led_switch(void)
{
    g_nvs = BuzzNvs();
    reboot();
    CHECK(rb_led_on(), "the LED switch: a board never set is on");
    CHECK(rb_led_epoch() == 1, "the LED switch: the load moved the epoch on (%u)", (unsigned)rb_led_epoch());
    uint32_t e = rb_led_epoch();
    CHECK(rb_led_set(false), "the lights off is saved");
    CHECK(!rb_led_on() && rb_led_epoch() == e + 1, "the lights off live, the epoch moved on");
    CHECK(g_nvs.ns["ouispy-mesh"].count("led") && g_nvs.ns["ouispy-mesh"]["led"] == 0, "saved in ouispy-mesh / led as off");
    reboot();
    CHECK(!rb_led_on(), "the lights off after a restart");
    CHECK(!led_lit() && !M.out[RB_LED_PIN], "off after a restart: the LED dark and let go, the mesh's start and the first pass done");
    pinMode(RB_LED_PIN, OUTPUT);
    rb_buzz_digital_write(RB_LED_PIN, LOW);
    CHECK(!led_lit(), "off after a restart: a mode's blink is dark");
    CHECK(rb_led_set(true) && rb_led_on(), "the lights on again, and saved");
    reboot();
    CHECK(rb_led_on(), "the lights on after a restart");
    pinMode(RB_LED_PIN, OUTPUT);
    rb_buzz_digital_write(RB_LED_PIN, LOW);
    CHECK(led_lit(), "on after a restart: a mode's blink lights it");

    /* the key the mesh's LED switch always had: a board that set it off has the lights off */
    g_nvs = BuzzNvs();
    g_nvs.ns["ouispy-mesh"]["led"] = 0;
    reboot();
    CHECK(!rb_led_on(), "the mesh's LED switch set off before: the lights off");

    /* read once: rb_mesh's load after the shell's changes nothing, nor a value read later */
    g_nvs.ns["ouispy-mesh"]["led"] = 1;
    rb_led_load();
    CHECK(!rb_led_on(), "the LED switch: a second load takes back nothing");
    power_up();
    CHECK(rb_led_set(false), "the LED switch set before the first load");
    g_nvs.ns["ouispy-mesh"]["led"] = 1;
    rb_led_load();
    CHECK(!rb_led_on(), "the LED switch: a load after a set keeps the set");

    /* NVS full: the switch holds live, and the save says it failed */
    g_nvs = BuzzNvs();
    g_nvs.ns["ouispy-mesh"]["led"] = 1;
    reboot();
    g_nvs.full = true;
    CHECK(!rb_led_set(false), "NVS full: the lights off is not saved");
    CHECK(!rb_led_on(), "and is live all the same");
    CHECK(rb_led_set(true), "back to what NVS holds: nothing to write, saved");
    g_nvs = BuzzNvs();
    reboot();
    int w = g_nvs.writes;
    rb_led_set(false);
    CHECK(g_nvs.writes == w + 1, "the LED switch: a set writes once");
    rb_led_set(false);
    CHECK(g_nvs.writes == w + 1, "the LED switch: the same again writes nothing");

    /* the two switches apart */
    g_nvs = BuzzNvs();
    reboot();
    rb_led_set(false);
    CHECK(rb_buzz_on(), "the lights off leaves the buzzer on");
    rb_buzz_set(false);
    CHECK(!rb_led_on(), "the buzzer muted leaves the lights off");
    rb_buzz_set(true);
    CHECK(!rb_led_on(), "the buzzer on leaves the lights off");
    rb_led_set(true);
    CHECK(rb_buzz_on(), "the lights on leaves the buzzer on");
}

/* Each write to the board's LED: a mode's (its digitalWrite, rb_buzz_modes.h), the mesh's and the sound
 * key's (rb_led_pin_write). */
static void t_led_gate(void)
{
    struct {
        const char *name;
        void (*w)(uint8_t);
    } writers[] = {
        { "a mode's digitalWrite", [](uint8_t v) { rb_buzz_digital_write(RB_LED_PIN, v); } },
        { "the mesh's and the sound key's write", [](uint8_t v) { rb_led_pin_write(v); } },
    };
    for (auto &wr : writers) {
        boot();
        wr.w(LOW);
        CHECK(led_lit(), "%s: on, low lights it", wr.name);
        wr.w(HIGH);
        CHECK(!led_lit(), "%s: on, high puts it out", wr.name);
        wr.w(LOW);
        rb_led_set(false);
        CHECK(!led_lit() && !M.out[RB_LED_PIN], "%s: lit, then the lights off: dark at once, and the pin let go", wr.name);
        wr.w(LOW);
        CHECK(!led_lit(), "%s: the lights off, low leaves it dark", wr.name);
        pinMode(RB_LED_PIN, OUTPUT);
        CHECK(!led_lit(), "%s: the lights off, an output made of the pin again is dark (high written last)", wr.name);
        wr.w(LOW);
        CHECK(!led_lit(), "%s: the lights off, low to that output: dark", wr.name);
        rb_led_hold();
        CHECK(!M.out[RB_LED_PIN], "%s: the lights off, the next pass lets the pin go again", wr.name);
        rb_led_set(true);
        CHECK(M.out[RB_LED_PIN] && !led_lit(), "%s: on again, an output again, dark until a blink", wr.name);
        rb_led_hold();
        CHECK(M.out[RB_LED_PIN], "%s: on, the pass leaves the pin alone", wr.name);
        wr.w(LOW);
        CHECK(led_lit(), "%s: on again, the next blink lights it", wr.name);
    }
    boot();
    rb_led_set(false);
    pinMode(20, OUTPUT);
    rb_buzz_digital_write(20, LOW);
    CHECK(M.out[20] && M.level[20] == 0, "the lights off: another pin written as asked (low)");
    rb_buzz_digital_write(20, HIGH);
    CHECK(M.level[20] == 1, "the lights off: another pin written as asked (high)");
    boot();
    rb_led_set(false);
    ledcDetachPin(RB_BUZZ_PIN);
    pinMode(RB_BUZZ_PIN, OUTPUT);
    rb_buzz_digital_write(RB_BUZZ_PIN, HIGH);
    CHECK(sounding(), "the lights off: the buzzer's pin still sounds");
    boot();
    rb_buzz_set(false);
    rb_buzz_digital_write(RB_LED_PIN, LOW);
    CHECK(led_lit(), "the buzzer muted: the LED still lights");
}

/* ---------------------------------------------------- each call of the modes */
/* From one state: the core's own call, then the gated one on and muted. On it does exactly what the core
 * does; muted nothing sounds, and the timers are as the core's call left them. */
static void gate_case(const char *name, const std::function<void()> &prep, const std::function<void()> &core,
                      const std::function<void()> &gated, bool sounds)
{
    boot();
    prep();
    Model s0 = snap();
    core();
    Model want = snap();
    CHECK(sounding() == sounds, "%s: the core's own call %s", name, sounds ? "sounds" : "is silent");

    restore(s0);
    gated();
    CHECK(same(snap(), want), "%s: on, the gated call does what the core's does", name);

    restore(s0);
    rb_buzz_set(false);
    gated();
    CHECK(!sounding(), "%s: muted, silent", name);
    Model got = snap();
    bool timers = true;
    for (int t = 0; t < 4; ++t)
        if (got.timer[t].freq != want.timer[t].freq || got.timer[t].bits != want.timer[t].bits) timers = false;
    CHECK(timers, "%s: muted, the timers set up as the mode asked", name);
    rb_buzz_set(true);
}

static void t_gate(void)
{
    auto none = [] {};
    gate_case("ledcWrite half on", [] { ledcSetup(0, 2000, 10); }, [] { ledcWrite(0, 512); }, [] { rb_buzz_ledc_write(0, 512); }, true);
    gate_case("ledcWrite 8 bits", [] { ledcSetup(0, 4000, 8); }, [] { ledcWrite(0, 128); }, [] { rb_buzz_ledc_write(0, 128); }, true);
    gate_case("ledcWrite all ones (full on: no tone)", [] { ledcSetup(0, 4000, 8); }, [] { ledcWrite(0, 255); },
              [] { rb_buzz_ledc_write(0, 255); }, false);
    gate_case("ledcWrite nothing", [] { ledcWriteTone(0, 1000); }, [] { ledcWrite(0, 0); }, [] { rb_buzz_ledc_write(0, 0); }, false);
    gate_case("ledcWriteTone", none, [] { ledcWriteTone(0, 1500); }, [] { rb_buzz_ledc_write_tone(0, 1500); }, true);
    gate_case("ledcWriteTone 0 Hz", [] { ledcWriteTone(0, 1500); }, [] { ledcWriteTone(0, 0); }, [] { rb_buzz_ledc_write_tone(0, 0); }, false);
    gate_case("ledcSetup then a duty", none, [] { ledcSetup(0, 1000, 8); ledcWrite(0, 100); },
              [] { rb_buzz_ledc_setup(0, 1000, 8); rb_buzz_ledc_write(0, 100); }, true);
    gate_case("ledcAttachPin (the pin let go, a duty left on)", [] { ledcWriteTone(0, 1500); ledcDetachPin(RB_BUZZ_PIN); },
              [] { ledcAttachPin(RB_BUZZ_PIN, 0); }, [] { rb_buzz_ledc_attach_pin(RB_BUZZ_PIN, 0); }, true);
    gate_case("digitalWrite high (a plain output)", [] { pinMode(RB_BUZZ_PIN, OUTPUT); }, [] { digitalWrite(RB_BUZZ_PIN, HIGH); },
              [] { rb_buzz_digital_write(RB_BUZZ_PIN, HIGH); }, true);
    gate_case("IDF set and update", [] { ledcSetup(0, 1500, 10); },
              [] { ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 512); ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0); },
              [] { rb_buzz_ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 512); rb_buzz_ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0); },
              true);
    gate_case("IDF timer, channel at half (PCAP's set-up and chirp)", none,
              [] {
                  ledc_timer_config_t t = {};
                  t.speed_mode = LEDC_LOW_SPEED_MODE;
                  t.duty_resolution = LEDC_TIMER_10_BIT;
                  t.timer_num = LEDC_TIMER_0;
                  t.freq_hz = 1500;
                  ledc_timer_config(&t);
                  ledc_channel_config_t c = {};
                  c.gpio_num = RB_BUZZ_PIN;
                  c.speed_mode = LEDC_LOW_SPEED_MODE;
                  c.channel = LEDC_CHANNEL_0;
                  c.timer_sel = LEDC_TIMER_0;
                  c.duty = 512;
                  ledc_channel_config(&c);
                  ledc_set_freq(LEDC_LOW_SPEED_MODE, LEDC_TIMER_0, 2500);
              },
              [] {
                  ledc_timer_config_t t = {};
                  t.speed_mode = LEDC_LOW_SPEED_MODE;
                  t.duty_resolution = LEDC_TIMER_10_BIT;
                  t.timer_num = LEDC_TIMER_0;
                  t.freq_hz = 1500;
                  rb_buzz_ledc_timer_config(&t);
                  ledc_channel_config_t c = {};
                  c.gpio_num = RB_BUZZ_PIN;
                  c.speed_mode = LEDC_LOW_SPEED_MODE;
                  c.channel = LEDC_CHANNEL_0;
                  c.timer_sel = LEDC_TIMER_0;
                  c.duty = 512;
                  rb_buzz_ledc_channel_config(&c);
                  rb_buzz_ledc_set_freq(LEDC_LOW_SPEED_MODE, LEDC_TIMER_0, 2500);
              },
              true);

    /* a duty an ungated write left on the channel while muted: the next gated call of any kind silences it */
    const std::function<void()> next[] = {
        [] { rb_buzz_ledc_setup(0, 3000, 10); },
        [] { rb_buzz_ledc_attach_pin(RB_BUZZ_PIN, 0); },
        [] { rb_buzz_ledc_write_tone(0, 900); },
        [] { rb_buzz_ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0); },
        [] { rb_buzz_ledc_set_freq(LEDC_LOW_SPEED_MODE, LEDC_TIMER_0, 700); },
        [] {
            ledc_timer_config_t t = {};
            t.speed_mode = LEDC_LOW_SPEED_MODE;
            t.duty_resolution = LEDC_TIMER_10_BIT;
            t.timer_num = LEDC_TIMER_0;
            t.freq_hz = 1100;
            rb_buzz_ledc_timer_config(&t);
        },
    };
    for (const auto &f : next) {
        boot();
        rb_buzz_set(false);
        ledcWrite(0, 512);   /* (ungated) */
        CHECK(sounding(), "an ungated write sounds");
        f();
        CHECK(!sounding(), "muted: the next gated call silences what an ungated write left");
    }
    boot();
    rb_buzz_set(false);
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 512);   /* (ungated, not yet taken) */
    rb_buzz_ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    CHECK(!sounding(), "muted: an update takes nothing of a duty set before");

    /* any other channel or pin goes straight through, muted or not */
    boot();
    rb_buzz_set(false);
    rb_buzz_ledc_write(4, 300);
    CHECK(sound_hz(PIN_MOTOR) == 200 && M.ch[4].active == 300, "muted: the motor's channel written as asked");
    rb_buzz_ledc_write_tone(4, 150);
    CHECK(sound_hz(PIN_MOTOR) == 150, "muted: the motor's tone as asked");
    rb_buzz_ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_4, 100);
    rb_buzz_ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_4);
    CHECK(M.ch[4].active == 100, "muted: IDF's calls on another channel as asked");
    pinMode(PIN_MOTOR, OUTPUT);
    rb_buzz_digital_write(PIN_MOTOR, HIGH);
    CHECK(M.level[PIN_MOTOR] == 1, "muted: another pin driven high as asked");
    pinMode(RB_BUZZ_PIN, OUTPUT);
    rb_buzz_digital_write(RB_BUZZ_PIN, HIGH);
    CHECK(M.level[RB_BUZZ_PIN] == 0 && !sounding(), "muted: the buzzer's pin stays low");
    rb_buzz_set(true);
    rb_buzz_digital_write(RB_BUZZ_PIN, HIGH);
    CHECK(sounding(), "on again: the buzzer's pin goes high");
}

/* ----------------------------------------------------- muted at once, back at once */
static void t_at_once(void)
{
    boot();
    rb_buzz_ledc_write_tone(0, 1000);
    CHECK(sound_hz() == 1000, "a mode's tone sounds");
    rb_buzz_set(false);
    CHECK(!sounding(), "the mute silences it at once");
    rb_buzz_ledc_write(0, 512);
    CHECK(!sounding(), "and the mode's next write");
    rb_buzz_set(true);
    CHECK(!sounding(), "on again: nothing sounds by itself");
    rb_buzz_ledc_write(0, 512);
    CHECK(sound_hz() == 1000, "the mode's next write sounds");

    boot();
    pinMode(RB_BUZZ_PIN, OUTPUT);
    digitalWrite(RB_BUZZ_PIN, HIGH);   /* (a mode driving the pin itself) */
    CHECK(sounding(), "a pin driven high");
    rb_buzz_set(false);
    CHECK(M.level[RB_BUZZ_PIN] == 0 && !sounding(), "the mute drives it low");

    boot();
    rb_buzz_note(2000, 512);
    CHECK(sound_hz() == 2000, "a shell note sounds");
    rb_buzz_set(false);
    CHECK(!sounding(), "the mute silences the shell's note");
    rb_buzz_note(2100, 512);
    CHECK(!sounding(), "and its next");
    rb_buzz_set(true);
    rb_buzz_note(2200, 512);
    CHECK(sound_hz() == 2200, "on again: the next note sounds");

    boot();
    rb_buzz_tone(RB_BUZZ_PIN, 1800, 500);
    run_ms(1);
    CHECK(sound_hz() == 1800, "a held tone() sounds");
    rb_buzz_set(false);
    CHECK(!sounding(), "the mute silences it at once");
    run_ms(100);
    CHECK(!sounding(), "and it stays silent");
    rb_buzz_set(true);
    run_ms(100);
    CHECK(!sounding(), "on again mid-tone: that tone stays silent");
    run_ms(400);
    rb_buzz_tone(RB_BUZZ_PIN, 1900, 50);
    run_ms(1);
    CHECK(sound_hz() == 1900, "the next tone() sounds");
}

/* ----------------------------------------------------------- the shells' notes */
static void t_note(void)
{
    boot();
    int r0 = M.timer[0].resets;
    rb_buzz_note(2000, 512);
    CHECK(sound_hz() == 2000 && M.ch[0].active == 512 && M.timer[0].bits == 10, "from silence: 2 kHz at half");
    CHECK(M.timer[0].resets == r0 + 1, "from silence: the timer set up afresh");
    rb_buzz_note(2500, 300);
    CHECK(sound_hz() == 2500 && M.ch[0].active == 300, "a new pitch and loudness");
    CHECK(M.timer[0].resets == r0 + 1, "a new pitch while one sounds: the divider only, the wave not cut");
    rb_buzz_note(2500, 200);
    CHECK(M.timer[0].resets == r0 + 1 && M.ch[0].active == 200, "the same pitch quieter: the duty only");
    rb_buzz_note(0, 512);
    CHECK(!sounding(), "0 Hz: silent");
    rb_buzz_note(2600, 0);
    CHECK(!sounding(), "no duty: silent");
    rb_buzz_note(2600, 512);
    CHECK(sound_hz() == 2600 && M.timer[0].resets == r0 + 2, "from silence again: afresh");

    /* a mode set the channel up its own way (the Detector: 8 bits): afresh at 10 bits */
    rb_buzz_ledc_setup(0, 2600, 8);
    rb_buzz_ledc_write(0, 0);
    int r1 = M.timer[0].resets;
    rb_buzz_note(2600, 512);
    CHECK(sound_hz() == 2600 && M.timer[0].bits == 10 && M.timer[0].resets == r1 + 1,
          "after a mode's own set-up at the same pitch: afresh at 10 bits (512 at 8 bits would be no tone)");
    /* something moved the pitch outside the gate: afresh */
    ledc_set_freq(LEDC_LOW_SPEED_MODE, LEDC_TIMER_0, 900);
    int r2 = M.timer[0].resets;
    rb_buzz_note(2700, 512);
    CHECK(sound_hz() == 2700 && M.timer[0].resets == r2 + 1, "the timer not at the pitch left: afresh");

    /* the pin let go (a mode's stop: mode_manager.cpp releaseRadios) is taken back */
    ledcDetachPin(RB_BUZZ_PIN);
    pinMode(RB_BUZZ_PIN, OUTPUT);
    digitalWrite(RB_BUZZ_PIN, LOW);
    CHECK(!sounding(), "the pin let go: silent");
    rb_buzz_note(2800, 512);
    CHECK(sound_hz() == 2800, "the next note takes the pin back");

    /* muted: nothing, and afresh after */
    rb_buzz_set(false);
    int r3 = M.timer[0].resets;
    rb_buzz_note(2900, 512);
    CHECK(!sounding() && M.timer[0].resets == r3, "muted: nothing written but silence");
    rb_buzz_set(true);
    rb_buzz_note(2900, 512);
    CHECK(sound_hz() == 2900 && M.timer[0].resets == r3 + 1, "on again: afresh");
}

/* ------------------------------------------------------- the modes' timer, kept */
/* The part of the period the channel is on: 0.5 is a full tone. */
static double duty_frac(void)
{
    const auto &c = M.ch[0];
    const auto &t = M.timer[c.timer];
    return t.bits ? (double)c.active / (double)(1u << t.bits) : 0.0;
}
static bool half(void) { return duty_frac() > 0.49 && duty_frac() <= 0.5; }

/* The Detector as it starts (raw/detector.cpp initializeBuzzer): 2 kHz at 8 bits, the pin on, nothing. */
static void detector_start(void)
{
    rb_buzz_ledc_setup(0, 2000, 8);
    rb_buzz_ledc_attach_pin(RB_BUZZ_PIN, 0);
    rb_buzz_ledc_write(0, 0);
}

static void chan_cfg(uint32_t duty);   /* (below, with the orders) */

static void timer_cfg_bits(uint32_t hz, ledc_timer_bit_t bits)
{
    ledc_timer_config_t t = {};
    t.speed_mode = LEDC_LOW_SPEED_MODE;
    t.duty_resolution = bits;
    t.timer_num = LEDC_TIMER_0;
    t.freq_hz = hz;
    rb_buzz_ledc_timer_config(&t);
}

static void t_kept(void)
{
    /* the Detector's beep, a duty of 127 on its 8 bits: half */
    boot();
    detector_start();
    rb_buzz_ledc_write(0, 127);
    CHECK(sound_hz() == 2000 && half(), "the Detector's beep: 2 kHz, half on");
    rb_buzz_ledc_write(0, 0);
    /* a mesh notice on the home (shell_beep 2000 Hz, 60 ms): the shell's note at its 10 bits */
    rb_buzz_note(2000, 512);
    CHECK(sound_hz() == 2000 && M.timer[0].bits == 10 && half(), "a shell note: 10 bits, half on");
    rb_buzz_note(0, 0);
    rb_buzz_ledc_write(0, 127);
    CHECK(sound_hz() == 2000 && M.timer[0].bits == 8 && half(),
          "after a shell note, the Detector's beep half on again (%.3f: an eighth was the bug)", duty_frac());
    rb_buzz_ledc_write(0, 0);
    rb_buzz_note(2000, 512);
    CHECK(M.timer[0].bits == 10 && half(), "and the shell's next note at the same pitch: 10 bits, half (512 on 8 bits is no tone)");
    rb_buzz_note(0, 0);
    /* the shell's note at another pitch, then several beeps of the mode: put back once, then as it is */
    rb_buzz_note(1500, 512);
    rb_buzz_note(0, 0);
    int r = M.timer[0].resets;
    rb_buzz_ledc_write(0, 127);
    CHECK(sound_hz() == 2000 && half() && M.timer[0].resets == r + 1, "a shell note at 1.5 kHz: the mode's 2 kHz back, once");
    rb_buzz_ledc_write(0, 0);
    rb_buzz_ledc_write(0, 127);
    CHECK(sound_hz() == 2000 && half() && M.timer[0].resets == r + 1, "no shell note since: nothing set up again");

    /* the Detector's own patterns set each note up themselves; then a plain beep is at the last set-up */
    rb_buzz_ledc_setup(0, 3000, 8);
    rb_buzz_ledc_write(0, 127);
    CHECK(sound_hz() == 3000 && half(), "a mode's own set-up: as it says");
    rb_buzz_ledc_write(0, 0);

    /* muted: nothing set up or sounded; on again, the next beep as the mode set it up */
    rb_buzz_note(2500, 512);
    rb_buzz_note(0, 0);
    rb_buzz_set(false);
    rb_buzz_ledc_write(0, 127);
    CHECK(!sounding(), "muted: silent");
    rb_buzz_set(true);
    rb_buzz_ledc_write(0, 127);
    CHECK(sound_hz() == 3000 && half(), "on again: the mode's beep as it set it up");
    rb_buzz_ledc_write(0, 0);

    /* Foxhunter: a tone (10 bits), then its duty alone (127 of 1024, as it always was) */
    boot();
    rb_buzz_ledc_write_tone(0, 1900);
    rb_buzz_ledc_write(0, 127);
    double fox = duty_frac();
    rb_buzz_ledc_write(0, 0);
    rb_buzz_note(2400, 512);
    rb_buzz_note(0, 0);
    rb_buzz_ledc_write(0, 127);
    CHECK(sound_hz() == 1900 && duty_frac() == fox, "Foxhunter's beep after a shell note: its own tone, as before the note");
    rb_buzz_ledc_write(0, 0);

    /* a mode set up through IDF (here 13 bits), its duty after a shell note: its timer back */
    boot();
    timer_cfg_bits(1500, LEDC_TIMER_13_BIT);
    chan_cfg(0);
    rb_buzz_note(2500, 512);
    rb_buzz_note(0, 0);
    rb_buzz_ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 4096);
    rb_buzz_ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    CHECK(sound_hz() == 1500 && M.timer[0].bits == 13 && half(), "an IDF mode's duty after a shell note: its 13 bits back");
    rb_buzz_ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);
    rb_buzz_ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    /* its frequency moved (PCAP's and BLE Sniff's chirps), a shell note, its duty: the new pitch, its bits */
    rb_buzz_ledc_set_freq(LEDC_LOW_SPEED_MODE, LEDC_TIMER_0, 1800);
    rb_buzz_note(2500, 512);
    rb_buzz_note(0, 0);
    rb_buzz_ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 4096);
    rb_buzz_ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    CHECK(sound_hz() == 1800 && M.timer[0].bits == 13 && half(), "after its own frequency and a shell note: 1.8 kHz on its 13 bits");

    /* tone(): its pitch kept for a duty after it */
    boot();
    rb_buzz_tone(RB_BUZZ_PIN, 1234, 20);
    run_ms(30);
    rb_buzz_note(2000, 512);
    rb_buzz_note(0, 0);
    rb_buzz_ledc_write(0, 300);
    CHECK(sound_hz() == 1234 && M.timer[0].bits == 10, "a duty after tone() and a shell note: tone()'s pitch");
    rb_buzz_ledc_write(0, 0);

    /* no mode has set it up: a duty is written as it comes, on the shell's timer */
    boot();
    rb_buzz_note(2000, 512);
    rb_buzz_note(0, 0);
    rb_buzz_ledc_write(0, 256);
    CHECK(sound_hz() == 2000 && M.timer[0].bits == 10 && M.ch[0].active == 256, "no mode's set-up kept: the duty on the timer as it is");
}

/* ------------------------------------------------- held, behind the boot clip */
/* The start: the mode that comes up behind the boot clip is silent and leaves the channel alone, the boot
 * chime's note whole whatever the mode does meanwhile; after it the mode's first sound is as it set it up. */
static void t_hold(void)
{
    boot();
    rb_buzz_modes_hold(true);
    Model before = snap();
    /* the Detector's start: its set-up, its jingle, a beep; Foxhunter's tone; PCAP's through IDF; tone() */
    detector_start();
    rb_buzz_ledc_write(0, 127);
    CHECK(!sounding() && same(before, snap()), "held: the Detector's start-up writes nothing");
    rb_buzz_ledc_write(0, 0);
    CHECK(rb_buzz_ledc_write_tone(0, 1900) == rb_buzz_mode_hz(1900), "held: a tone says the pitch it would have");
    CHECK(rb_buzz_ledc_setup(0, 2400, 8) == rb_buzz_mode_hz(2400), "held: so does a set-up (0 would be a failure to a mode)");
    rb_buzz_digital_write(RB_BUZZ_PIN, HIGH);
    rb_buzz_digital_write(RB_BUZZ_PIN, LOW);
    timer_cfg_bits(1500, LEDC_TIMER_13_BIT);
    chan_cfg(4096);
    rb_buzz_ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 4096);
    rb_buzz_ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    rb_buzz_ledc_set_freq(LEDC_LOW_SPEED_MODE, LEDC_TIMER_0, 1800);
    rb_buzz_ledc_attach_pin(RB_BUZZ_PIN, 0);
    CHECK(!sounding() && same(before, snap()), "held: nor does anything else of a mode's");
    /* the chime over it: each note as the shell plays it, the mode at work between */
    for (uint16_t hz : { 2667, 3333, 4000 }) {
        rb_buzz_note(hz, 512);
        Model note = snap();
        CHECK(sound_hz() == hz && half(), "the chime's %u Hz", (unsigned)hz);
        detector_start();
        rb_buzz_ledc_write(0, 127);
        rb_buzz_ledc_write(0, 0);
        rb_buzz_ledc_write_tone(0, 1900);
        rb_buzz_ledc_write_tone(0, 0);
        rb_buzz_digital_write(RB_BUZZ_PIN, HIGH);
        rb_buzz_digital_write(RB_BUZZ_PIN, LOW);
        CHECK(same(note, snap()), "the mode at work: the chime's %u Hz as it was", (unsigned)hz);
        rb_buzz_note(0, 0);
    }
    /* tone() with a time: its queue runs on, silent, and is empty by the end of the hold */
    rb_buzz_tone(RB_BUZZ_PIN, 1234, 20);
    run_ms(30);
    CHECK(!sounding(), "held: tone() silent");
    /* over: the first sound of the mode, as it set it up last, though the chime set the timer its own way */
    detector_start();
    const uint32_t ep = rb_buzz_epoch();
    rb_buzz_modes_hold(false);
    CHECK(rb_buzz_epoch() != ep, "over: a player that writes only on a change writes again");
    CHECK(!sounding(), "over: nothing sounds by itself");
    rb_buzz_ledc_write(0, 127);
    CHECK(sound_hz() == 2000 && M.timer[0].bits == 8 && half(), "over: the Detector's beep at its 2 kHz, half on");
    rb_buzz_ledc_write(0, 0);
    /* a tone, an IDF set-up and a frequency made while held, the first duty after */
    rb_buzz_modes_hold(true);
    rb_buzz_ledc_write_tone(0, 1900);
    rb_buzz_modes_hold(false);
    rb_buzz_ledc_write(0, 127);
    CHECK(sound_hz() == 1900 && M.timer[0].bits == 10, "over: Foxhunter's duty at the tone it set while held");
    rb_buzz_ledc_write(0, 0);
    rb_buzz_modes_hold(true);
    timer_cfg_bits(1500, LEDC_TIMER_13_BIT);
    rb_buzz_ledc_set_freq(LEDC_LOW_SPEED_MODE, LEDC_TIMER_0, 1800);
    rb_buzz_modes_hold(false);
    rb_buzz_ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 4096);
    rb_buzz_ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    CHECK(sound_hz() == 1800 && M.timer[0].bits == 13 && half(), "over: an IDF mode's duty at the pitch and bits it set while held");
    rb_buzz_ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0);
    rb_buzz_ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
    /* held while a mode's beep sounds (a voice over TALK begins in the middle of one of Foxhunter's): it ends there, its
     * own end would not come through; a note of the shell's goes on */
    rb_buzz_ledc_write_tone(0, 1900);
    CHECK(sounding(), "a mode's beep");
    rb_buzz_modes_hold(true);
    CHECK(!sounding(), "held in the middle of it: it ends");
    rb_buzz_ledc_write_tone(0, 0);
    rb_buzz_modes_hold(false);
    rb_buzz_note(2000, 512);
    rb_buzz_modes_hold(true);
    CHECK(sound_hz() == 2000, "a shell's note: not touched");
    rb_buzz_note(0, 0);
    rb_buzz_modes_hold(false);
    /* muted: the hold does not lift the switch */
    rb_buzz_set(false);
    rb_buzz_modes_hold(true);
    rb_buzz_modes_hold(false);
    rb_buzz_ledc_write(0, 127);
    CHECK(!sounding(), "muted: silent after a hold too");
    rb_buzz_set(true);
}

/* ------------------------------------------------------- tone() and noTone() */
/* The piezo's pitch at each ms (taken in the middle of it) for n ms from now. */
static std::vector<uint32_t> listen(int n)
{
    std::vector<uint32_t> v;
    for (int i = 0; i < n; ++i) {
        run_ms(0.5);
        v.push_back(sound_hz());
        run_ms(0.5);
    }
    return v;
}

/* What was heard in [a, b) ms was hz (0 silence) throughout. */
static bool heard(const std::vector<uint32_t> &v, int a, int b, uint32_t hz)
{
    for (int i = a; i < b && i < (int)v.size(); ++i)
        if (v[i] != hz) {
            printf("  at %d ms: %u Hz, wanted %u\n", i, (unsigned)v[i], (unsigned)hz);
            return false;
        }
    return true;
}

static void t_tones(void)
{
    /* Flock-You's blip: a tone with no time, the caller's delay, noTone */
    boot();
    rb_buzz_tone(RB_BUZZ_PIN, 3000);
    run_ms(1);
    CHECK(sound_hz() == 3000, "a blip sounds at once");
    run_ms(24);
    CHECK(sound_hz() == 3000, "and holds (no time)");
    rb_buzz_no_tone(RB_BUZZ_PIN);
    run_ms(1);
    CHECK(!sounding(), "a blip ended by noTone");

    /* Sky Spy's start tune as it plays under the starting mode's short delays (rb_delay: 50 ms at most):
     * five tones with their times, a noTone after each; the core played them in full one after another */
    boot();
    struct { unsigned hz, dur, gap; } enc[] = { { 587, 120, 30 }, { 659, 120, 30 }, { 523, 120, 30 }, { 262, 120, 30 }, { 392, 200, 0 } };
    int64_t t0 = g_now;
    std::vector<uint32_t> tl;
    for (auto &n : enc) {
        rb_buzz_tone(RB_BUZZ_PIN, n.hz, n.dur);
        int64_t until = g_now + (int64_t)(n.dur < 50 ? n.dur : 50) * 1000;
        while (g_now < until) {
            run_ms(0.5);
            tl.push_back(sound_hz());
            run_ms(0.5);
        }
        rb_buzz_no_tone(RB_BUZZ_PIN);
        int64_t g = g_now + (int64_t)(n.gap < 50 ? n.gap : 50) * 1000;
        while (g_now < g) {
            run_ms(0.5);
            tl.push_back(sound_hz());
            run_ms(0.5);
        }
    }
    while (g_now < t0 + 800 * 1000) {
        run_ms(0.5);
        tl.push_back(sound_hz());
        run_ms(0.5);
    }
    CHECK(heard(tl, 0, 120, 587) && heard(tl, 120, 240, 659) && heard(tl, 240, 360, 523) && heard(tl, 360, 480, 262) &&
              heard(tl, 480, 680, 392) && heard(tl, 680, 800, 0),
          "Sky Spy's start tune: each note in full, one after another");

    /* Sky Spy's detection: three 150 ms tones, the caller's own 200 ms between */
    boot();
    tl.clear();
    for (int i = 0; i < 3; ++i) {
        rb_buzz_tone(RB_BUZZ_PIN, 1000, 150);
        for (int k = 0; k < 200; ++k) {
            run_ms(0.5);
            tl.push_back(sound_hz());
            run_ms(0.5);
        }
    }
    CHECK(heard(tl, 0, 150, 1000) && heard(tl, 150, 200, 0) && heard(tl, 200, 350, 1000) && heard(tl, 350, 400, 0) &&
              heard(tl, 400, 550, 1000) && heard(tl, 550, 600, 0),
          "Sky Spy's detection beeps");

    /* muted mid-tune: silent at once, the tones keep their times; on again mid-note, the next note sounds */
    boot();
    for (auto &n : enc) {
        rb_buzz_tone(RB_BUZZ_PIN, n.hz, n.dur);
        rb_buzz_no_tone(RB_BUZZ_PIN);
    }
    tl = listen(130);
    rb_buzz_set(false);
    auto mid = listen(170);
    CHECK(M.timer[0].freq == 523, "muted, a tone starting still sets the timer to its pitch");
    rb_buzz_set(true);
    auto rest = listen(500);
    tl.insert(tl.end(), mid.begin(), mid.end());
    tl.insert(tl.end(), rest.begin(), rest.end());
    CHECK(heard(tl, 0, 120, 587) && heard(tl, 120, 130, 659), "before the mute: as played");
    CHECK(heard(tl, 130, 360, 0), "muted at 130 ms and on again at 300 ms: silent until the next note");
    CHECK(heard(tl, 360, 480, 262) && heard(tl, 480, 680, 392) && heard(tl, 680, 800, 0), "the next note and the rest sound");

    /* a mode's stop: what is queued dropped, what sounds cut, the next tone at once */
    boot();
    rb_buzz_tone(RB_BUZZ_PIN, 1000, 300);
    rb_buzz_tone(RB_BUZZ_PIN, 1200, 300);
    run_ms(100);
    CHECK(sound_hz() == 1000, "a long tone sounds");
    rb_buzz_tones_stop();
    CHECK(!sounding() && s_tqN == 0, "a stop: cut, nothing queued");
    rb_buzz_tone(RB_BUZZ_PIN, 2000);
    run_ms(0.2);
    CHECK(sound_hz() == 2000, "the next tone at once, not at the cut tone's end");
    run_ms(600);
    CHECK(sound_hz() == 2000, "and it holds (no time) after the cut tone's time");
    rb_buzz_no_tone(RB_BUZZ_PIN);
    run_ms(0.2);
    CHECK(!sounding(), "noTone");

    /* a full queue drops the rest */
    boot();
    for (int i = 0; i < 70; ++i) rb_buzz_tone(RB_BUZZ_PIN, 1000 + i, 10);
    CHECK(s_tqN == TQ_LEN, "a full queue holds %d", TQ_LEN);
    tl = listen(700);
    CHECK(heard(tl, 0, 10, 1000) && heard(tl, 630, 640, 1000 + TQ_LEN - 1) && heard(tl, 640, 700, 0), "the queued ones play, the rest dropped");
    rb_buzz_tone(RB_BUZZ_PIN, 1500, 10);
    run_ms(1);
    CHECK(sound_hz() == 1500, "and the queue takes more after");

    /* muted as a tone starts: the timer still at its pitch, silent */
    boot();
    rb_buzz_set(false);
    rb_buzz_tone(RB_BUZZ_PIN, 1234, 20);
    run_ms(1);
    CHECK(!sounding() && M.timer[0].freq == 1234, "muted: a tone() sets the timer, silent");
}

/* ------------------------------------------------------------- every order */
/* Two tasks, switched only at the model's calls, in the order a list of choices gives where both could go. */
static std::mutex s_m;
static std::condition_variable s_cv;
static int s_turn = -1;   /* the task that may run; -1 the scheduler */
static bool s_fin[2];
static thread_local int t_me = -1;

static void sched_point(void)
{
    if (t_me < 0) return;
    std::unique_lock<std::mutex> l(s_m);
    s_turn = -1;
    s_cv.notify_all();
    s_cv.wait(l, [] { return s_turn == t_me; });
}

static void task_body(int me, const std::function<void()> *fn)
{
    t_me = me;
    {
        std::unique_lock<std::mutex> l(s_m);
        s_cv.wait(l, [me] { return s_turn == me; });
    }
    (*fn)();
    std::unique_lock<std::mutex> l(s_m);
    s_fin[me] = true;
    s_turn = -1;
    s_cv.notify_all();
}

struct Choice {
    int took;
};

static std::vector<Choice> run2(const std::function<void()> &a, const std::function<void()> &b, const std::vector<int> &prefix)
{
    s_fin[0] = s_fin[1] = false;
    s_turn = -1;
    std::thread ta(task_body, 0, &a), tb(task_body, 1, &b);
    std::vector<Choice> made;
    for (;;) {
        std::unique_lock<std::mutex> l(s_m);
        if (s_fin[0] && s_fin[1]) break;
        int c;
        if (!s_fin[0] && !s_fin[1]) {
            size_t k = made.size();
            c = k < prefix.size() ? prefix[k] : 0;
            made.push_back({ c });
        } else {
            c = s_fin[0] ? 1 : 0;
        }
        s_turn = c;
        s_cv.notify_all();
        s_cv.wait(l, [] { return s_turn == -1; });
    }
    ta.join();
    tb.join();
    return made;
}

/* Every order of a against b (depth first over the choices); setup and check on this thread, around each. */
static int every_order(const std::function<void()> &setup, const std::function<void()> &a, const std::function<void()> &b,
                       const std::function<void()> &check)
{
    std::vector<int> prefix;
    int runs = 0;
    for (;;) {
        setup();
        auto made = run2(a, b, prefix);
        check();
        runs++;
        int k = (int)made.size() - 1;
        while (k >= 0 && made[k].took == 1) k--;
        if (k < 0) break;
        prefix.assign(k + 1, 0);
        for (int i = 0; i < k; ++i) prefix[i] = made[i].took;
        prefix[k] = 1;
    }
    return runs;
}

struct Writer {
    const char *name;
    std::function<void()> prep;   /* after the restart, before the two tasks */
    std::function<void()> act;    /* the write, as a task */
    bool sounds;                  /* on, act sounds */
};

static void timer_cfg(uint32_t hz)
{
    ledc_timer_config_t t = {};
    t.speed_mode = LEDC_LOW_SPEED_MODE;
    t.duty_resolution = LEDC_TIMER_10_BIT;
    t.timer_num = LEDC_TIMER_0;
    t.freq_hz = hz;
    rb_buzz_ledc_timer_config(&t);
}

static void chan_cfg(uint32_t duty)
{
    ledc_channel_config_t c = {};
    c.gpio_num = RB_BUZZ_PIN;
    c.speed_mode = LEDC_LOW_SPEED_MODE;
    c.channel = LEDC_CHANNEL_0;
    c.timer_sel = LEDC_TIMER_0;
    c.duty = duty;
    rb_buzz_ledc_channel_config(&c);
}

static std::vector<Writer> writers(void)
{
    auto none = [] {};
    return {
        { "ledcWrite", [] { rb_buzz_ledc_setup(0, 2000, 10); }, [] { rb_buzz_ledc_write(0, 512); }, true },
        { "ledcWriteTone", none, [] { rb_buzz_ledc_write_tone(0, 1500); }, true },
        { "ledcSetup, a duty on", [] { ledcWriteTone(0, 1500); }, [] { rb_buzz_ledc_setup(0, 1000, 8); }, false },
        { "ledcAttachPin, a duty on", [] { ledcWriteTone(0, 1500); ledcDetachPin(RB_BUZZ_PIN); },
          [] { rb_buzz_ledc_attach_pin(RB_BUZZ_PIN, 0); }, false },
        { "digitalWrite high", [] { pinMode(RB_BUZZ_PIN, OUTPUT); }, [] { rb_buzz_digital_write(RB_BUZZ_PIN, HIGH); }, true },
        { "IDF set and update", [] { timer_cfg(1500); chan_cfg(0); },
          [] {
              rb_buzz_ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 512);
              rb_buzz_ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
          },
          true },
        { "IDF channel config at half", [] { timer_cfg(1500); }, [] { chan_cfg(512); }, true },
        { "IDF timer, a duty on", [] { ledcWriteTone(0, 1500); }, [] { timer_cfg(1700); }, false },
        { "IDF frequency, a duty on", [] { ledcWriteTone(0, 1500); },
          [] { rb_buzz_ledc_set_freq(LEDC_LOW_SPEED_MODE, LEDC_TIMER_0, 1700); }, false },
        { "a shell note from silence", none, [] { rb_buzz_note(2000, 512); }, true },
        { "a shell note over one", [] { rb_buzz_note(2000, 512); }, [] { rb_buzz_note(2400, 300); }, true },
        { "a shell note, the pin let go", [] { ledcDetachPin(RB_BUZZ_PIN); pinMode(RB_BUZZ_PIN, OUTPUT); },
          [] { rb_buzz_note(2000, 512); }, true },
        { "tone() played by its timer", none, [] { rb_buzz_tone(RB_BUZZ_PIN, 1800); run_ms(1); }, true },
        { "tone() with a time", none, [] { rb_buzz_tone(RB_BUZZ_PIN, 1800, 30); run_ms(1); }, true },
    };
}

#if RB_BUZZ_STREAM
/* ------------------------------------------- another peripheral's stream */
#define SIG_STREAM 30u   /* I2S1O_SD_OUT_IDX on the S3 */
void esp_rom_gpio_connect_out_signal(uint32_t gpio, uint32_t sig, bool, bool)
{
    op();
    GPIO.func_out_sel_cfg[gpio].func_sel = sig;
    M.out[gpio] = true;
}
static bool streams(void) { return GPIO.func_out_sel_cfg[RB_BUZZ_PIN].func_sel == SIG_STREAM; }
static int ask(bool take = true) { return rb_buzz_stream(SIG_STREAM, take); }

static int t_stream(void)
{
    int runs = 0;
    /* alone: the pin when it asks for it, and as it was when it is done */
    for (int plain = 0; plain < 2; ++plain) {
        boot();
        if (plain) ledcDetachPin(RB_BUZZ_PIN);
        const uint32_t was = GPIO.func_out_sel_cfg[RB_BUZZ_PIN].func_sel;
        CHECK(ask(false) == RB_BUZZ_FREE && !streams(), "not asked for: not taken");
        CHECK(ask() == RB_BUZZ_FREE && streams() && M.out[RB_BUZZ_PIN], "nothing sounds: the stream's");
        CHECK(ask() == RB_BUZZ_FREE && streams(), "and it keeps it");
        CHECK(ask(false) == RB_BUZZ_FREE && GPIO.func_out_sel_cfg[RB_BUZZ_PIN].func_sel == was && !sounding(), "done: as it was (%s)", plain ? "let go" : "on the channel");
    }
    /* a mute: at once, no asking; and none while it is */
    boot();
    ask();
    rb_buzz_set(false);
    CHECK(!streams() && !sounding(), "a mute cuts the stream");
    CHECK(ask() == RB_BUZZ_MUTED && !streams(), "muted: not taken");
    rb_buzz_set(true);
    CHECK(ask() == RB_BUZZ_FREE && streams(), "on again: the stream's");
    /* a shell's note: at once, and after it the stream again */
    rb_buzz_note(4186, 512);
    CHECK(sound_hz() == 4186, "a note has the pin at once: %u", (unsigned)sound_hz());
    CHECK(ask() == RB_BUZZ_OWN && sound_hz() == 4186, "and keeps it");
    rb_buzz_note(3136, 95);
    CHECK(ask(false) == RB_BUZZ_OWN && sound_hz() == 3136, "... a quiet one too");
    rb_buzz_note(0, 0);
    CHECK(!sounding() && ask(false) == RB_BUZZ_FREE && !streams(), "over; not asked for yet");
    CHECK(ask() == RB_BUZZ_FREE && streams(), "the stream's again");
    /* one that came and went between two asks is seen still: the pin is no longer the stream's */
    CHECK(rb_buzz_streaming(SIG_STREAM), "the stream has the pin, and knows");
    rb_buzz_note(2000, 512);
    rb_buzz_note(0, 0);
    CHECK(!rb_buzz_streaming(SIG_STREAM) && !sounding(), "a note came and went: it has not");
    CHECK(ask() == RB_BUZZ_FREE && rb_buzz_streaming(SIG_STREAM), "asked for again: it has");
    for (int latch = 0; latch < 2; ++latch) {
        g_latchOnSet = latch != 0;
        for (const auto &w : writers()) {
            /* (a duty on as it starts is something sounding: the stream has not got the pin then) */
            boot();
            w.prep();
            const int was = ask();
            CHECK(streams() == (was == RB_BUZZ_FREE), "%s: taken over what sounds", w.name);
            w.act();
            if (w.sounds) {
                CHECK(ask() == RB_BUZZ_OWN && sounding() && !streams(), "%s: heard over the stream by its next ask", w.name);
                run_ms(100);
                zero();
                rb_buzz_digital_write(RB_BUZZ_PIN, LOW);
                rb_buzz_tones_stop();
                CHECK(ask() == RB_BUZZ_FREE && streams(), "%s: over, the stream's again", w.name);
            }
            /* the stream's ask against it, in every order: by the next ask it is heard */
            runs += every_order(
                [&] { boot(); w.prep(); },
                w.act,
                [] { ask(); },
                [&] {
                    const int now = ask();
                    if (w.sounds) CHECK(now == RB_BUZZ_OWN && sounding(), "%s against an ask: heard by the next", w.name);
                    CHECK(streams() == (now == RB_BUZZ_FREE), "%s against an ask: whose the pin is", w.name);
                });
        }
        /* a mute, and a mute and an unmute, against an ask, from silence, over the stream and over a note */
        for (int from = 0; from < 3; ++from) {
            auto prep = [from] { boot(); if (from) ask(); if (from == 2) rb_buzz_note(2000, 512); };
            runs += every_order(prep, [] { ask(); }, [] { rb_buzz_set(false); }, [from] {
                CHECK(!streams() && !sounding(), "an ask against a mute (%d): silent at the end", from);
                ask();
                CHECK(!streams() && !sounding(), "... and after");
            });
            runs += every_order(prep, [] { ask(); }, [] { rb_buzz_set(false); rb_buzz_set(true); }, [] {
                rb_buzz_note(0, 0);
                CHECK(ask() == RB_BUZZ_FREE && streams(), "an ask against a mute and an unmute: the stream's by the next");
            });
        }
        /* the stream done with the pin, against a note */
        runs += every_order([] { boot(); ask(); }, [] { ask(false); }, [] { rb_buzz_note(2000, 512); }, [] {
            CHECK(sound_hz() == 2000, "a note against the stream's end: heard");
        });
        /* a mode letting go of the pin as it stops */
        runs += every_order([] { boot(); ask(); }, [] { ask(); }, [] { ledcDetachPin(RB_BUZZ_PIN); pinMode(RB_BUZZ_PIN, OUTPUT); digitalWrite(RB_BUZZ_PIN, LOW); }, [] {
            CHECK(ask() == RB_BUZZ_FREE && streams(), "a mode stopping against an ask: the stream's by the next");
            ask(false);
            CHECK(!streams() && !sounding(), "... and silent after it");
            rb_buzz_note(2000, 512);
            CHECK(sound_hz() == 2000, "... and a note sounds");
        });
    }
    g_latchOnSet = false;
    return runs;
}
#endif

static int t_orders(void)
{
    const std::vector<Writer> ws = writers();
    int runs = 0;
    for (int latch = 0; latch < 2; ++latch) {
        g_latchOnSet = latch != 0;
        for (const auto &w : ws) {
            /* a write against a mute: muted at the end, silent at the end (and after a tone's time) */
            runs += every_order(
                [&] { boot(); w.prep(); },
                w.act,
                [] { rb_buzz_set(false); },
                [&] {
                    CHECK(!rb_buzz_on(), "%s against a mute: muted", w.name);
                    CHECK(!sounding(), "%s against a mute%s: silent at the end", w.name, latch ? " (duty taken at set)" : "");
                    run_ms(100);
                    CHECK(!sounding(), "%s against a mute: silent after", w.name);
                });
            /* against an unmute: on at the end, and the same write again sounds */
            runs += every_order(
                [&] { boot(); rb_buzz_set(false); w.prep(); },
                w.act,
                [] { rb_buzz_set(true); },
                [&] {
                    CHECK(rb_buzz_on(), "%s against an unmute: on", w.name);
                    run_ms(100);
                    if (w.sounds) {
                        w.act();
                        CHECK(sounding(), "%s against an unmute: the same write again sounds", w.name);
                    }
                });
            /* against a mute and an unmute: on at the end, nothing stuck */
            runs += every_order(
                [&] { boot(); w.prep(); },
                w.act,
                [] { rb_buzz_set(false); rb_buzz_set(true); },
                [&] {
                    CHECK(rb_buzz_on(), "%s against a mute and an unmute: on", w.name);
                    run_ms(100);
                    if (w.sounds) {
                        w.act();
                        CHECK(sounding(), "%s against a mute and an unmute: the same write again sounds", w.name);
                    }
                });
        }
        /* a mode's stop against tone() starting on its timer: silent after, the queue not stuck */
        runs += every_order(
            [] { boot(); },
            [] { rb_buzz_tone(RB_BUZZ_PIN, 1500, 20); run_ms(1); },
            [] { rb_buzz_tones_stop(); },
            [] {
                run_ms(50);
                CHECK(!sounding() && s_tqN == 0, "a stop against tone(): silent after, nothing queued");
                rb_buzz_tone(RB_BUZZ_PIN, 3000);
                run_ms(0.5);
                CHECK(sound_hz() == 3000, "a stop against tone(): the next tone plays");
                rb_buzz_no_tone(RB_BUZZ_PIN);
                run_ms(0.5);
                CHECK(!sounding(), "a stop against tone(): and its noTone");
            });
        /* a stop against a tone queued before it, starting on its timer: whatever the order, silent after the
         * stop (a tone popped as the stop came is cut as it starts) */
        for (unsigned ms : { 0u, 20u }) {
            runs += every_order(
                [ms] { boot(); rb_buzz_tone(RB_BUZZ_PIN, 1500, ms); },
                [] { run_ms(1); },
                [] { rb_buzz_tones_stop(); },
                [ms] {
                    CHECK(!sounding() && s_tqN == 0, "a stop against a queued tone (%u ms) starting: silent, nothing queued", ms);
                    rb_buzz_tone(RB_BUZZ_PIN, 3000);
                    run_ms(0.5);
                    CHECK(sound_hz() == 3000, "a stop against a queued tone (%u ms) starting: the next tone at once", ms);
                    rb_buzz_no_tone(RB_BUZZ_PIN);
                    run_ms(50);
                    CHECK(!sounding(), "a stop against a queued tone (%u ms) starting: silent after", ms);
                });
        }
        /* the Detector's beep (a duty alone) against a shell note: after both, each one's next as it sets it
         * up, whichever comes first, the shell's at the same pitch included (512 on the Detector's 8 bits
         * would be no tone) */
        for (int modeFirst = 0; modeFirst < 2; ++modeFirst) {
            static int s_modeFirst;
            s_modeFirst = modeFirst;
            runs += every_order(
                [] { boot(); detector_start(); rb_buzz_note(2000, 512); rb_buzz_note(0, 0); },
                [] { rb_buzz_ledc_write(0, 127); },
                [] { rb_buzz_note(2000, 512); },
                [] {
                    /* straight on from the two (a silencing call first would set either one's next up afresh) */
                    for (int k = 0; k < 2; ++k) {
                        if ((k == 0) == (s_modeFirst != 0)) {
                            rb_buzz_ledc_write(0, 127);
                            CHECK(sound_hz() == 2000 && M.timer[0].bits == 8 && half(),
                                  "a mode's beep against a shell note: the mode's next beep as it set it up (%s first)", s_modeFirst ? "mode" : "shell");
                            rb_buzz_ledc_write(0, 0);
                        } else {
                            rb_buzz_note(2000, 512);   /* the shell's note again, as its beat goes on */
                            CHECK(sound_hz() == 2000 && M.timer[0].bits == 10 && half(),
                                  "a mode's beep against a shell note: the shell's next note sounds (%s first)", s_modeFirst ? "mode" : "shell");
                            rb_buzz_note(0, 0);
                        }
                    }
                });
        }
        /* a stop against a tone already held: cut, and the next tone at once */
        runs += every_order(
            [] { boot(); rb_buzz_tone(RB_BUZZ_PIN, 1500, 500); run_ms(1); },
            [] { rb_buzz_tone(RB_BUZZ_PIN, 1600, 0); run_ms(2); },
            [] { rb_buzz_tones_stop(); },
            [] {
                run_ms(1);
                bool q = s_tqN == 0;
                CHECK(q, "a stop against a held tone: nothing queued");
                rb_buzz_tone(RB_BUZZ_PIN, 3000);
                run_ms(0.5);
                CHECK(sound_hz() == 3000, "a stop against a held tone: the next tone at once");
                rb_buzz_tones_stop();
            });
    }
    g_latchOnSet = false;
    return runs;
}

/* ------------------------------------------------------- the modes' pitch, moved */
/* rb_buzz_mode_octaves (the Recon's piezo, loudest at 4 kHz): each pitch a mode sets goes up its n
 * octaves, or as many of them as keep it at or under RB_PIEZO_TOP (6 kHz), never fewer than that, and
 * one already past it stays; through every call that sets a pitch on the buzzer's channel and timer
 * (ledcSetup, ledcWriteTone, tone(), IDF's timer config and frequency), muted too; kept so through a
 * shell note; the shells' own notes and every other channel and timer as written; 0, as written. */
static void t_octaves(void)
{
    CHECK(RB_PIEZO_HZ == 4000 && RB_PIEZO_TOP == 6000, "the Recon's piezo: %d Hz, its top %d", RB_PIEZO_HZ, RB_PIEZO_TOP);
    boot();
    struct { uint8_t n; uint32_t in, out; } k[] = {
        { 0, 1000, 1000 }, { 0, 7000, 7000 },
        { 1, 2000, 4000 }, { 1, 1900, 3800 }, { 1, 2800, 5600 }, { 1, 3000, 6000 }, { 1, 3100, 3100 }, { 1, 1500, 3000 },
        { 2, 1000, 4000 }, { 2, 1047, 4188 }, { 2, 415, 1660 }, { 2, 1319, 5276 }, { 2, 1900, 3800 }, { 2, 2200, 4400 },
        { 2, 600, 2400 }, { 2, 6500, 6500 },
        { 3, 600, 4800 }, { 3, 1000, 4000 }, { 3, 262, 2096 },
        { 9, 262, 2096 },   /* 3 at most */
    };
    for (auto &e : k) {
        rb_buzz_mode_octaves(e.n);
        CHECK(rb_buzz_mode_hz(e.in) == e.out, "%u octaves: %u Hz went to %u, want %u", e.n, e.in, rb_buzz_mode_hz(e.in), e.out);
    }
    for (uint8_t n = 0; n <= 3; ++n) {   /* every pitch to 7 kHz */
        rb_buzz_mode_octaves(n);
        uint32_t bad = 0;
        for (uint32_t hz = 1; hz <= 7000 && !bad; ++hz) {
            uint32_t o = rb_buzz_mode_hz(hz);
            int up = 0;
            while (up < 4 && (hz << up) < o) ++up;
            bool whole = (hz << up) == o && up <= n;
            bool top = o <= (uint32_t)RB_PIEZO_TOP || up == 0;
            bool most = up == n || (hz << (up + 1)) > (uint32_t)RB_PIEZO_TOP;
            if (!whole || !top || !most) bad = hz;
        }
        CHECK(!bad, "%u octaves: %u Hz went to %u", n, bad, rb_buzz_mode_hz(bad));
    }

    /* through each call: Foxhunter's 1 kHz (2 octaves) */
    boot();
    rb_buzz_mode_octaves(2);
    rb_buzz_ledc_setup(0, 1000, 10);
    rb_buzz_ledc_attach_pin(RB_BUZZ_PIN, 0);
    rb_buzz_ledc_write(0, 512);
    CHECK(sound_hz() == 4000 && half(), "ledcSetup: %u Hz", sound_hz());
    rb_buzz_ledc_write_tone(0, 1000);
    CHECK(sound_hz() == 4000 && half(), "ledcWriteTone: %u Hz", sound_hz());
    rb_buzz_ledc_write_tone(0, 1900);
    CHECK(sound_hz() == 3800, "the ready pair's first, one octave: %u Hz", sound_hz());
    rb_buzz_ledc_write(0, 0);
    /* a shell note between: its own pitch, then the mode's duty finds its moved timer */
    rb_buzz_ledc_write_tone(0, 1000);
    rb_buzz_ledc_write(0, 0);
    rb_buzz_note(2000, 512);
    CHECK(sound_hz() == 2000, "a shell note never moved: %u Hz", sound_hz());
    rb_buzz_note(0, 0);
    rb_buzz_ledc_write(0, 512);
    CHECK(sound_hz() == 4000 && half(), "after a shell note, the mode's 4 kHz kept: %u Hz", sound_hz());
    rb_buzz_ledc_write(0, 0);
    /* tone() (Sky Spy's, 2 octaves), played by its timer */
    rb_buzz_tone(RB_BUZZ_PIN, 1000, 150);
    run_ms(1);
    CHECK(sound_hz() == 4000, "tone(): %u Hz", sound_hz());
    run_ms(160);
    CHECK(!sounding(), "tone() over");
    /* IDF's timer config and frequency (PCAP's 1.5 kHz, 1 octave) */
    rb_buzz_mode_octaves(1);
    timer_cfg(1500);
    chan_cfg(512);
    CHECK(sound_hz() == 3000 && half(), "IDF timer config: %u Hz", sound_hz());
    rb_buzz_ledc_set_freq(LEDC_LOW_SPEED_MODE, LEDC_TIMER_0, 2000);
    CHECK(sound_hz() == 4000, "IDF set_freq: %u Hz", sound_hz());
    rb_buzz_note(3000, 512);
    rb_buzz_note(0, 0);
    chan_cfg(512);
    CHECK(sound_hz() == 4000 && M.timer[0].bits == 10, "after a shell note, IDF's kept: %u Hz", sound_hz());
    chan_cfg(0);
    /* muted: the timer still set up as the mode asks, moved, and nothing sounds */
    rb_buzz_set(false);
    rb_buzz_ledc_write_tone(0, 2000);
    CHECK(!sounding() && M.timer[0].freq == 4000, "muted: silent, the timer at %u Hz", M.timer[0].freq);
    rb_buzz_set(true);
    /* every other channel and timer as written: the motor's channel 4 (timer 2), timer 1 */
    rb_buzz_ledc_setup(4, 200, 10);
    CHECK(M.timer[2].freq == 200, "channel 4's timer: %u Hz", M.timer[2].freq);
    ledc_timer_config_t t1 = {};
    t1.speed_mode = LEDC_LOW_SPEED_MODE;
    t1.duty_resolution = LEDC_TIMER_10_BIT;
    t1.timer_num = LEDC_TIMER_1;
    t1.freq_hz = 1000;
    rb_buzz_ledc_timer_config(&t1);
    rb_buzz_ledc_set_freq(LEDC_LOW_SPEED_MODE, LEDC_TIMER_2, 300);
    CHECK(M.timer[1].freq == 1000 && M.timer[2].freq == 300, "timers 1 and 2: %u, %u Hz", M.timer[1].freq, M.timer[2].freq);
    /* a stop: 0, every pitch as written */
    rb_buzz_mode_octaves(0);
    rb_buzz_ledc_write_tone(0, 1000);
    CHECK(sound_hz() == 1000, "0 octaves: %u Hz", sound_hz());
    rb_buzz_ledc_write(0, 0);
}

/* The board's LED: a blink against the switch, and the pass's hold against the switch coming on. */
static int t_led_orders(void)
{
    int runs = 0;
    std::vector<Writer> ws = {
        { "a mode's blink", [] {}, [] { rb_buzz_digital_write(RB_LED_PIN, LOW); }, true },
        { "the mesh's blink", [] {}, [] { rb_led_pin_write(LOW); }, true },
        { "a mode making the pin an output and blinking", [] {},
          [] { pinMode(RB_LED_PIN, OUTPUT); rb_buzz_digital_write(RB_LED_PIN, LOW); }, true },
    };
    for (const auto &w : ws) {
        runs += every_order(
            [&] { boot(); w.prep(); },
            w.act,
            [] { rb_led_set(false); },
            [&] {
                CHECK(!rb_led_on(), "%s against the lights off: off", w.name);
                CHECK(!led_lit(), "%s against the lights off: dark at the end", w.name);
                pinMode(RB_LED_PIN, OUTPUT);   /* a mode starting: the pin an output again, the high written last */
                CHECK(!led_lit(), "%s against the lights off: an output made of the pin after it is dark", w.name);
                rb_led_hold();
                w.act();
                CHECK(!led_lit(), "%s against the lights off: the next blink dark too", w.name);
            });
        runs += every_order(
            [&] { boot(); rb_led_set(false); w.prep(); },
            w.act,
            [] { rb_led_set(true); },
            [&] {
                CHECK(rb_led_on(), "%s against the lights on: on", w.name);
                rb_led_hold();
                w.act();
                CHECK(led_lit(), "%s against the lights on: the next blink lights it", w.name);
            });
        runs += every_order(
            [&] { boot(); w.prep(); },
            w.act,
            [] { rb_led_set(false); rb_led_set(true); },
            [&] {
                CHECK(rb_led_on(), "%s against the lights off and on: on", w.name);
                rb_led_hold();
                w.act();
                CHECK(led_lit(), "%s against the lights off and on: the next blink lights it", w.name);
            });
    }
    /* the pass letting the pin go (a mode made it an output) against the lights coming on: on at the end,
     * the pin given back, the next blink lit */
    runs += every_order(
        [] { boot(); rb_led_set(false); pinMode(RB_LED_PIN, OUTPUT); },
        [] { rb_led_hold(); },
        [] { rb_led_set(true); },
        [] {
            CHECK(rb_led_on() && M.out[RB_LED_PIN], "the pass's hold against the lights on: on, the pin an output");
            rb_led_pin_write(LOW);
            CHECK(led_lit(), "the pass's hold against the lights on: the next blink lights it");
        });
    /* and against the lights going off, with the LED lit: off and dark at the end */
    runs += every_order(
        [] { boot(); rb_led_pin_write(LOW); },
        [] { rb_led_hold(); },
        [] { rb_led_set(false); },
        [] {
            CHECK(!rb_led_on() && !led_lit(), "the pass's hold against the lights off: dark");
            rb_led_hold();
            CHECK(!M.out[RB_LED_PIN], "the pass's hold against the lights off: let go by the next pass");
        });
    return runs;
}

int main()
{
    t_switch();
    t_gate();
    t_led_switch();
    t_led_gate();
    t_at_once();
    t_note();
    t_kept();
    t_hold();
    t_tones();
    t_octaves();
    int orders = t_orders();
    int ledOrders = t_led_orders();
#if RB_BUZZ_STREAM
    const int own = g_pass + g_fail, orders2 = t_stream();
    printf("%d checks of another peripheral's stream, %d orders\n", g_pass + g_fail - own, orders2);
#endif
    for (auto *t : g_timers) delete t;
    g_timers.clear();
    printf("%d checks, %d failed (the switch, 11 calls of the modes, notes, the modes' timer, tones, their pitch moved, "
           "the LED switch and its pin; %d orders of a write against the switch, %d of the LED's)\n",
           g_pass + g_fail, g_fail, orders, ledOrders);
    return g_fail ? 1 : 0;
}
