/**
 * mic.cpp - the display board's PDM microphone (mic.h): I2S0's PDM receiver, read in its own task
 * on core 1 while the ROTOR MIC module (or `mic on`) wants it, turned into the waterfall's rows, the
 * scope's samples and the level (mic_dsp.c does the arithmetic).
 *
 * The receiver is set up as the Arduino core's I2S library sets up PDM mono, the way Seeed's own
 * microphone examples run: installed stereo, then the clock set to mono. 32 kHz is a 2.048 MHz
 * PDM clock (64 times the rate, the driver's default down-sampling; mic.h says why not 48 kHz).
 * The first 200 ms are dropped: a PDM microphone settles after its clock starts.
 */
#include "mic.h"
#include "link_proto.h"                      /* the phone's binary live view: LINK_T_MIC */
#include "mic_rotor.h"
#include "rb_ble.h"
#include "sdr_proto.h"                       /* sdr_base64 */

#include <Arduino.h>
#include <driver/gpio.h>
#include <driver/i2s.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <math.h>
#include <string.h>

#include "rb_out_redirect.h"   /* last: Serial is the console, so MIC and MICW reach the phone over Bluetooth */

#define PORT I2S_NUM_0

static TaskHandle_t s_task;
static volatile int s_who;                   /* MIC_BY_* bits */
static volatile mic_state_t s_state = MIC_OFF;
static char s_err[48];
static volatile uint32_t s_rateWant = MIC_RATE, s_rate = MIC_RATE;
static volatile int s_fmtWant = 0, s_fmt = 0;
static volatile bool s_hold;
static volatile mic_tap_t s_tap;             /* TALK's (mic_set_tap) */
static volatile mic_tap_t s_keyTap;          /* the sound key's receiver (mic_set_key_tap) */

/* in PSRAM */
static uint8_t *s_rows;                      /* MIC_RING_ROWS x MIC_BINS */
static uint8_t *s_floors;                    /* MIC_RING_ROWS */
static uint8_t *s_codes, *s_acc;             /* one FFT's codes, the row being built */
static mic_rotor_t *s_rot;                   /* the rotor mark's tracker (mic_rotor.h) */
static mic_rotor_mark_t s_mark;              /* what it marks now, under s_mux */
static int16_t *s_win;                       /* MIC_FFT_N: the FFT's window of samples */
static int16_t *s_hop;                       /* MIC_HOP: one read */
static int16_t *s_scope;                     /* MIC_SCOPE_N ring */
static mic_fft_t s_fft;
static mic_dc_t s_dc;

static volatile uint32_t s_head;             /* rows written this session */
static volatile uint32_t s_session;
static volatile uint32_t s_scopeW;           /* samples written to the scope ring */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static int s_fill, s_rowHops, s_rowHopsN = 2;     /* FFTs in this row; in a row at this rate */
static float s_floorE = -1.0f;
static volatile float s_level = -140.0f, s_peak = -140.0f;
/* the raw samples (before the DC blocker): to tell a silent receiver from a quiet room */
static volatile int16_t s_rawMin, s_rawMax;
static volatile uint32_t s_rawLiveMs, s_runMs, s_clipMs, s_clips;
static volatile uint32_t s_reads, s_short, s_errs;
static volatile uint32_t s_dspUs;            /* one read's work (take), averaged: the task's cost */

extern uint32_t g_mic_draw_us, g_mic_push_us, g_mic_gap_ms;   /* app_mic.cpp: the screen's redraw */

static void *ps_alloc(size_t n) { return heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

static bool buffers(void)
{
    static bool ok;
    if (ok) return true;
    s_rows = (uint8_t *)ps_alloc(MIC_RING_ROWS * MIC_BINS);
    s_floors = (uint8_t *)ps_alloc(MIC_RING_ROWS);
    s_codes = (uint8_t *)ps_alloc(MIC_BINS);
    s_acc = (uint8_t *)ps_alloc(MIC_BINS);
    s_win = (int16_t *)ps_alloc(MIC_FFT_N * sizeof(int16_t));
    s_hop = (int16_t *)ps_alloc(MIC_HOP * sizeof(int16_t));
    s_scope = (int16_t *)ps_alloc(MIC_SCOPE_N * sizeof(int16_t));
    s_rot = (mic_rotor_t *)ps_alloc(sizeof(mic_rotor_t));
    ok = s_rows && s_floors && s_codes && s_acc && s_win && s_hop && s_scope && s_rot && mic_fft_init(&s_fft, ps_alloc);
    return ok;
}

static void fail(const char *what, esp_err_t e)
{
    snprintf(s_err, sizeof s_err, "%s%s%s", what, e != ESP_OK ? ": " : "", e != ESP_OK ? esp_err_to_name(e) : "");
    s_state = MIC_FAIL;
}

static bool install(uint32_t rate, int fmt)
{
    i2s_config_t cfg = {};
    cfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX | I2S_MODE_PDM);
    cfg.sample_rate = rate;
    cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
    cfg.channel_format = fmt == 1 ? I2S_CHANNEL_FMT_ONLY_LEFT : fmt == 2 ? I2S_CHANNEL_FMT_ONLY_RIGHT : I2S_CHANNEL_FMT_RIGHT_LEFT;
    cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
    cfg.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
    cfg.dma_buf_count = 6;
    cfg.dma_buf_len = 512;
    cfg.use_apll = false;
    esp_err_t e = i2s_driver_install(PORT, &cfg, 0, NULL);
    if (e != ESP_OK) {
        fail("I2S INSTALL", e);
        return false;
    }
    i2s_pin_config_t pins = {};
    pins.mck_io_num = I2S_PIN_NO_CHANGE;
    pins.bck_io_num = I2S_PIN_NO_CHANGE;
    pins.ws_io_num = MIC_PIN_CLK;            /* PDM: the clock goes out on WS */
    pins.data_out_num = I2S_PIN_NO_CHANGE;
    pins.data_in_num = MIC_PIN_DATA;
    e = i2s_set_pin(PORT, &pins);
    if (e == ESP_OK && fmt == 0) e = i2s_set_clk(PORT, rate, I2S_BITS_PER_SAMPLE_16BIT, I2S_CHANNEL_MONO);
    if (e != ESP_OK) {
        i2s_driver_uninstall(PORT);
        fail(fmt == 0 ? "I2S PINS / CLOCK" : "I2S PINS", e);
        return false;
    }
    return true;
}

static void release(void)
{
    i2s_driver_uninstall(PORT);
    gpio_reset_pin((gpio_num_t)MIC_PIN_CLK);   /* no clock: the microphone sleeps */
    gpio_reset_pin((gpio_num_t)MIC_PIN_DATA);
}

/* One read's worth of samples: the scope, the level, the FFT's window and, every MIC_ROW_HOPS
 * FFTs, a waterfall row. */
static void take(int n)
{
    int16_t lo = s_hop[0], hi = s_hop[0];
    for (int i = 1; i < n; ++i) {
        if (s_hop[i] < lo) lo = s_hop[i];
        if (s_hop[i] > hi) hi = s_hop[i];
    }
    uint32_t now = millis();
    if (lo != hi || s_rawMin != lo || s_rawMax != hi) s_rawLiveMs = now;
    if (lo <= -32767 || hi >= 32767) {       /* cut off at full scale */
        s_clipMs = now;
        s_clips++;
    }
    s_rawMin = lo;
    s_rawMax = hi;

    mic_dc_run(&s_dc, s_hop, s_hop, n);
    s_level = mic_rms_db(s_hop, n);
    s_peak = mic_peak_db(s_hop, n);
    mic_tap_t tap = s_tap;
    if (tap) tap(s_hop, n, s_rate);          /* TALK's voice */
    tap = s_keyTap;
    if (tap) tap(s_hop, n, s_rate);          /* the sound key's tones */
    if (!(s_who & ~(MIC_BY_TALK | MIC_BY_KEY))) return;   /* only taps listen: no scope, no FFT, no waterfall */
    if (s_hold) {                            /* after a hold the FFT waits for a whole new window */
        s_fill = s_rowHops = 0;
        return;
    }

    portENTER_CRITICAL(&s_mux);
    uint32_t w = s_scopeW;
    for (int i = 0; i < n; ++i) s_scope[(w + i) % MIC_SCOPE_N] = s_hop[i];
    s_scopeW = w + n;
    portEXIT_CRITICAL(&s_mux);

    memmove(s_win, s_win + n, (MIC_FFT_N - n) * sizeof(int16_t));
    memcpy(s_win + MIC_FFT_N - n, s_hop, n * sizeof(int16_t));
    s_fill += n;
    if (s_fill < MIC_FFT_N) return;          /* the first window is not full yet */
    mic_fft_codes(&s_fft, s_win, s_codes);
    if (!s_rowHops) memcpy(s_acc, s_codes, MIC_BINS);
    else
        for (int k = 0; k < MIC_BINS; ++k)
            if (s_codes[k] > s_acc[k]) s_acc[k] = s_codes[k];
    if (++s_rowHops < s_rowHopsN) return;
    s_rowHops = 0;

    /* the floor this row comes with: the 20th percentile from about 94 Hz to three quarters of
     * the way up (the decimation filter's roll-off left out), eased so it does not jump */
    int f = mic_floor(s_acc, 4, MIC_BINS * 3 / 4, 20);
    if (s_floorE < 0.0f || f - s_floorE > 40.0f || s_floorE - f > 40.0f) s_floorE = (float)f;
    else s_floorE += (f - s_floorE) * 0.25f;
    uint32_t r = s_head;
    memcpy(s_rows + (r % MIC_RING_ROWS) * MIC_BINS, s_acc, MIC_BINS);
    s_floors[r % MIC_RING_ROWS] = (uint8_t)(s_floorE + 0.5f);
    __sync_synchronize();                    /* the row is down before the head says so */
    s_head = r + 1;

    /* a possible rotor in it: the screen's red line (nothing learned from a clipped row) */
    mic_rotor_row(s_rot, s_acc, MIC_BINS, (float)s_rate / MIC_FFT_N, now, mic_clipping());
    mic_rotor_mark_t m;
    mic_rotor_mark(s_rot, now, &m);
    portENTER_CRITICAL(&s_mux);
    s_mark = m;
    portEXIT_CRITICAL(&s_mux);
}

static void task(void *)
{
    for (;;) {
        if (!s_who) {
            s_state = MIC_OFF;
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
            continue;
        }
        uint32_t rate = s_rateWant;
        int fmt = s_fmtWant;
        s_state = MIC_STARTING;
        if (!buffers()) fail("NO MEMORY FOR THE BUFFERS", ESP_OK);
        else if (install(rate, fmt)) {
            s_rate = rate;
            s_fmt = fmt;
            s_head = 0;
            s_scopeW = 0;
            s_fill = s_rowHops = 0;
            s_floorE = -1.0f;
            s_rowHopsN = (int)((MIC_ROW_MS * rate / 1000 + MIC_HOP / 2) / MIC_HOP);   /* 2 at 32 kHz, 3 at 48 */
            if (s_rowHopsN < 1) s_rowHopsN = 1;
            s_reads = s_short = s_errs = s_clips = 0;
            s_clipMs = 0;
            mic_rotor_init(s_rot);
            portENTER_CRITICAL(&s_mux);
            memset(&s_mark, 0, sizeof s_mark);
            portEXIT_CRITICAL(&s_mux);
            s_err[0] = 0;
            mic_dc_init(&s_dc, 0.998f);
            s_session++;
            s_runMs = s_rawLiveMs = millis();
            int skip = (int)(rate / 5);
            s_state = MIC_RUN;
            while (s_who && s_rateWant == rate && s_fmtWant == fmt) {
                size_t got = 0;
                /* TALK alone (or with the sound key, which takes any read): reads of 16 ms, so its
                 * 40 ms frames go out sooner (nothing here needs a whole FFT hop then) */
                int hop = (s_who & MIC_BY_TALK) && !(s_who & ~(MIC_BY_TALK | MIC_BY_KEY)) ? MIC_HOP / 2 : MIC_HOP;
                esp_err_t e = i2s_read(PORT, s_hop, hop * sizeof(int16_t), &got, pdMS_TO_TICKS(250));
                int n = (int)(got / sizeof(int16_t));
                if (e != ESP_OK || n <= 0) {
                    s_errs++;
                    continue;
                }
                s_reads++;
                if (n < hop) s_short++;
                if (skip > 0) {
                    skip -= n;
                    continue;
                }
                uint32_t t0 = micros();
                take(n);
                s_dspUs = (s_dspUs * 7 + (micros() - t0)) / 8;
            }
            release();
            s_state = MIC_OFF;
            continue;
        }
        /* failed: stays so until it is let go or set up another way */
        while (s_who && s_rateWant == rate && s_fmtWant == fmt) ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(500));
    }
}

void mic_want(int who, bool on)
{
    if (on) s_who |= who;
    else s_who &= ~who;
    /* 5 KB: TALK's tap (its TX chain and an ADPCM frame) runs on this stack too */
    if (!s_task && on) xTaskCreatePinnedToCore(task, "mic", 5120, nullptr, 2, &s_task, 1);
    if (s_task) xTaskNotifyGive(s_task);
}

mic_state_t mic_state(void) { return s_state; }
void mic_set_tap(mic_tap_t fn) { s_tap = fn; }
void mic_set_key_tap(mic_tap_t fn) { s_keyTap = fn; }
const char *mic_error(void) { return s_err; }
uint32_t mic_rate(void) { return s_rate; }
float mic_bin_hz(void) { return (float)s_rate / MIC_FFT_N; }
uint32_t mic_rows(void) { return s_head; }
uint32_t mic_session(void) { return s_session; }
void mic_hold(bool on) { s_hold = on; }
bool mic_held(void) { return s_hold; }
float mic_level_db(void) { return s_level; }
float mic_peak_level_db(void) { return s_peak; }

const uint8_t *mic_row(uint32_t r, uint8_t *floor)
{
    uint32_t head = s_head;
    __sync_synchronize();
    /* two rows of margin: the one being written goes where the oldest was */
    if (!s_rows || r >= head || head - r > MIC_RING_ROWS - 2) return nullptr;
    if (floor) *floor = s_floors[r % MIC_RING_ROWS];
    return s_rows + (r % MIC_RING_ROWS) * MIC_BINS;
}

int mic_scope(int16_t *out, int n)
{
    if (!s_scope || n <= 0) return 0;
    if (n > MIC_SCOPE_N) n = MIC_SCOPE_N;
    portENTER_CRITICAL(&s_mux);
    uint32_t w = s_scopeW;
    if ((uint32_t)n > w) n = (int)w;
    uint32_t from = w - n;
    for (int i = 0; i < n; ++i) out[i] = s_scope[(from + i) % MIC_SCOPE_N];
    portEXIT_CRITICAL(&s_mux);
    return n;
}

static const char *state_name(mic_state_t s)
{
    return s == MIC_RUN ? "run" : s == MIC_STARTING ? "starting" : s == MIC_FAIL ? "fail" : "off";
}

/* ------------------------------------------------------------ the phone's live view */
/* `mic live <s> [<span Hz>] [bin]`: for the next s seconds (at most 30: the phone asks again every
 * few while its ROTOR MIC view is open) the microphone runs, as for the screen, and its waterfall
 * and waveform go to the phone. With bin (the app from 0.2.255) every row goes, about 16 a second,
 * as binary packets (link_proto.h LINK_T_MIC): the row folded to MICW_COLS columns over 0 to the
 * span (the screen's fold, the highest bin of each column) with its floor, the level and the rotor
 * mark, then the waveform as the screen draws it (triggered on a rising zero crossing, MICB_WAVE
 * columns of the lowest and the highest sample, scaled the screen's way: up at once, down over
 * about a second, never under about -51 dBFS); about 6 KB a second, and a row is dropped, never
 * queued, while Bluetooth is behind. Without bin (older apps) every second row as a MICW text line,
 * base64, the waveform on every other one. None while a firmware image comes in over the console
 * (as the SDR's spectra). `mic live 0` stops it. */
bool otaStaging();                           /* mesh_ota.cpp: a firmware upload on the console now */
#define MICW_COLS 160
#define MICW_WAVE 128
#define MICB_WAVE 96                         /* the binary waveform: 192 bytes, one packet */
#define MICW_SCOPE 1024                      /* samples across the waveform: 32 ms, as the screen */
#define MICW_SCOPE_MIN 96
#define MICB_BACKLOG 3072                    /* Bluetooth bytes waiting: over this a row is dropped */
#define MICB_ROOM 1024                       /* and this much is left for text lines */
static uint32_t s_liveUntil;                 /* millis; 0: off */
static float s_liveSpan = 6000.0f;
static bool s_liveBin;
static uint32_t s_liveRow, s_liveSess, s_liveSeq;
static float s_liveScale = MICW_SCOPE_MIN;
static int16_t *s_liveBuf;                   /* PSRAM: the fold map, the scope and its columns */

static void live_set(uint32_t secs, float span, bool bin)
{
    if (span >= 500.0f) s_liveSpan = span;
    if (!secs) {
        s_liveUntil = 0;
        mic_want(MIC_BY_PHONE, false);
        return;
    }
    if (secs > 30) secs = 30;
    s_liveBin = bin;
    s_liveUntil = millis() + secs * 1000u;
    if (!s_liveUntil) s_liveUntil = 1;
    mic_want(MIC_BY_PHONE, true);
}

/* The waveform as the screen draws it, cols columns of the lowest and the highest sample as i8
 * pairs into out (2 * cols bytes); scaled per `rate` waveforms a second. False: too few samples. */
static bool live_wave(int cols, uint8_t *out, float decay)
{
    int16_t *sc = s_liveBuf + 2 * MICW_COLS, *mn = sc + 2 * MICW_SCOPE, *mx = mn + MICW_WAVE;
    int got = mic_scope(sc, 2 * MICW_SCOPE);
    if (got < MICW_SCOPE) return false;
    int pk = 0;
    for (int i = 0; i < got; ++i) {
        int a = sc[i] < 0 ? -sc[i] : sc[i];
        if (a > pk) pk = a;
    }
    int t = mic_trigger(sc, got, MICW_SCOPE, pk / 4 > 8 ? pk / 4 : 8);
    const int16_t *w = sc + t;
    int wp = 0;
    for (int i = 0; i < MICW_SCOPE; ++i) {
        int a = w[i] < 0 ? -w[i] : w[i];
        if (a > wp) wp = a;
    }
    float want = 1.1f * (wp > MICW_SCOPE_MIN ? wp : MICW_SCOPE_MIN);
    if (want > s_liveScale) s_liveScale = want;
    else s_liveScale += (want - s_liveScale) * decay;   /* down over about a second */
    mic_scope_cols(w, MICW_SCOPE, cols, mn, mx);
    for (int i = 0; i < cols; ++i) {
        int lo = (int)lroundf(mn[i] * 127.0f / s_liveScale), hi = (int)lroundf(mx[i] * 127.0f / s_liveScale);
        out[2 * i] = (uint8_t)(int8_t)(lo < -127 ? -127 : lo > 127 ? 127 : lo);
        out[2 * i + 1] = (uint8_t)(int8_t)(hi < -127 ? -127 : hi > 127 ? 127 : hi);
    }
    return true;
}

/* A packet to the phone: over Bluetooth unless it is behind (the row is dropped, never queued),
 * and over USB when a host reads it. */
static void live_send(const uint8_t *pkt, int n)
{
    if (rb_ble_ready()) {
        rb_ble_stats_t st;
        rb_ble_stats(&st);
        if (st.queued <= MICB_BACKLOG && rb_ble_room() >= (size_t)n + MICB_ROOM) rb_ble_packet(pkt, (size_t)n);
    }
    if (rb_out_usb_room() >= (size_t)n + 256) rb_out_usb_packet(pkt, (size_t)n);
}

static void live_bin_row(uint32_t r, const uint8_t *row, uint8_t fl, float span, const int16_t *k0, const int16_t *k1)
{
    uint8_t pkt[LINK_OVERHEAD + 10 + MICW_COLS];
    uint8_t *p = pkt + LINK_HEADER;
    unsigned sp = (unsigned)lroundf(span);
    mic_rotor_mark_t m;
    bool rot = mic_rotor_now(&m);
    unsigned rz = rot ? (unsigned)lroundf(m.hz * 10.0f) : 0u;
    int lv = (int)lroundf(s_level);
    lv = lv < -127 ? -127 : lv > 0 ? 0 : lv;
    p[0] = 1;
    p[1] = (uint8_t)(sp & 0xffu);
    p[2] = (uint8_t)(sp >> 8);
    p[3] = fl;
    p[4] = (uint8_t)(int8_t)lv;
    p[5] = (uint8_t)(rz & 0xffu);
    p[6] = (uint8_t)((rz >> 8) & 0xffu);
    p[7] = (uint8_t)(rot ? m.hmask & 0xffu : 0u);
    p[8] = (uint8_t)(rot ? (m.hmask >> 8) & 0xffu : 0u);
    p[9] = mic_clipping() ? 1 : 0;
    mic_fold_mapped(row, k0, k1, p + 10, MICW_COLS);
    live_send(pkt, link_packet_seal(pkt, LINK_T_MIC, LINK_MIC_ROW, (uint8_t)r, 10 + MICW_COLS));
}

void mic_live_service(void)
{
    if (!s_liveUntil) return;
    uint32_t now = millis();
    if ((int32_t)(now - s_liveUntil) >= 0) {
        live_set(0, 0, false);
        return;
    }
    if (s_state != MIC_RUN || otaStaging()) return;
    uint32_t n = mic_rows();
    if (s_liveSess != s_session) {
        s_liveSess = s_session;
        s_liveRow = 0;
    }
    if (n < 2 || n - s_liveRow < (s_liveBin ? 1u : 2u)) return;
    /* in PSRAM, as the screen's: internal RAM is the Bluetooth stack's */
    if (!s_liveBuf)
        s_liveBuf = (int16_t *)ps_alloc((2 * MICW_COLS + 2 * MICW_SCOPE + 2 * MICW_WAVE) * sizeof(int16_t));
    if (!s_liveBuf) return;
    int16_t *k0 = s_liveBuf, *k1 = k0 + MICW_COLS;
    static float mapSpan = -1.0f;
    static uint32_t mapRate;
    float top = s_rate / 2.0f, span = s_liveSpan > top ? top : s_liveSpan;
    if (span != mapSpan || s_rate != mapRate) {
        mic_fold_map(MIC_BINS, mic_bin_hz(), span, MICW_COLS, k0, k1);
        mapSpan = span;
        mapRate = s_rate;
    }
    uint8_t fl = 0;
    if (s_liveBin) {
        /* every row since the last (the newest three at most, after a hold-up) */
        uint32_t from = s_liveRow && n - s_liveRow <= 3 ? s_liveRow : n - 1;
        for (uint32_t r = from; r < n; ++r) {
            const uint8_t *row = mic_row(r, &fl);
            if (row) live_bin_row(r, row, fl, span, k0, k1);
        }
        s_liveRow = n;
        uint8_t pkt[LINK_OVERHEAD + 1 + 2 * MICB_WAVE];
        pkt[LINK_HEADER] = 1;
        if (live_wave(MICB_WAVE, pkt + LINK_HEADER + 1, 0.06f))
            live_send(pkt, link_packet_seal(pkt, LINK_T_MIC, LINK_MIC_WAVE, (uint8_t)(n - 1), 1 + 2 * MICB_WAVE));
        return;
    }
    s_liveRow = n;
    const uint8_t *row = mic_row(n - 1, &fl);
    if (!row) return;
    uint8_t cols[MICW_COLS];
    mic_fold_mapped(row, k0, k1, cols, MICW_COLS);
    char d[4 * ((MICW_COLS + 2) / 3) + 1];
    sdr_base64(cols, MICW_COLS, d);
    /* the waveform, on every other line */
    char wv[4 * ((2 * MICW_WAVE + 2) / 3) + 16] = "";
    uint8_t b[2 * MICW_WAVE];
    if ((s_liveSeq & 1) && live_wave(MICW_WAVE, b, 0.25f)) {   /* about a second at 4 a second */
        size_t k = (size_t)snprintf(wv, sizeof wv, ",\"w\":\"");
        k += sdr_base64(b, sizeof b, wv + k);
        snprintf(wv + k, sizeof wv - k, "\"");
    }
    mic_rotor_mark_t m;
    char rot[64] = "";
    if (mic_rotor_now(&m)) snprintf(rot, sizeof rot, ",\"rot\":%.1f,\"hm\":%lu", m.hz, (unsigned long)m.hmask);
    Serial.printf("MICW {\"seq\":%lu,\"span\":%u,\"n\":%d,\"fl\":%u,\"lv\":%.1f,\"d\":\"%s\"%s%s%s}\n",
                  (unsigned long)++s_liveSeq, (unsigned)lroundf(span), MICW_COLS, (unsigned)fl, s_level, d, wv, rot,
                  mic_clipping() ? ",\"clip\":1" : "");
}

bool mic_console(const String &verb, const String &rest)
{
    if (verb != "mic") return false;
    if (rest.startsWith("live")) {           /* mic live <s> [<span Hz>] [bin]: the phone's view */
        String a = rest.substring(4);
        a.trim();
        bool bin = a.endsWith(" bin");
        if (bin) a = a.substring(0, a.length() - 4);
        int sp = a.indexOf(' ');
        long secs = (sp > 0 ? a.substring(0, sp) : a).toInt();
        float span = sp > 0 ? a.substring(sp + 1).toFloat() : 0.0f;
        if (!a.length() || secs < 0 || !isDigit(a[0])) {
            Serial.println("ERR usage: mic live <seconds, 0 stops> [<span Hz>] [bin]");
            return true;
        }
        live_set((uint32_t)secs, span, bin);
        Serial.printf("OK mic live %ld %u%s\n", secs, (unsigned)lroundf(s_liveSpan), bin ? " bin" : "");
        return true;
    }
    if (rest == "on" || rest == "off") {
        mic_want(MIC_BY_CONSOLE, rest == "on");
        Serial.printf("OK mic %s\n", rest.c_str());
        return true;
    }
    if (rest.startsWith("fmt ")) {
        int f = rest.substring(4).toInt();
        if (f < 0 || f > 2 || !isDigit(rest[4])) {
            Serial.println("ERR usage: mic fmt 0|1|2 (0 the Arduino library's PDM mono, 1 left, 2 right)");
            return true;
        }
        s_fmtWant = f;
        if (s_task) xTaskNotifyGive(s_task);
        Serial.printf("OK mic fmt %d\n", f);
        return true;
    }
    if (rest.startsWith("rate ")) {
        long r = rest.substring(5).toInt();
        if (r != 16000 && r != 24000 && r != 32000 && r != 44100 && r != 48000) {
            Serial.println("ERR usage: mic rate 16000|24000|32000|44100|48000");
            return true;
        }
        s_rateWant = (uint32_t)r;
        if (s_task) xTaskNotifyGive(s_task);
        Serial.printf("OK mic rate %ld\n", r);
        return true;
    }
    if (rest.length()) {
        Serial.println("ERR usage: mic [on|off|live <s> [<span Hz>] [bin]|fmt 0|1|2|rate <hz>]");
        return true;
    }
    /* the strongest line in the newest row, 60 Hz up to three quarters of the band; and the noise
     * density over 1-6 kHz (the row's 20th percentile there per Hz of bin: the same at any rate) */
    float hz = 0, hzdb = -140, nd = -200;
    uint8_t fl = 0;
    uint32_t n = mic_rows();
    const uint8_t *row = n ? mic_row(n - 1, &fl) : nullptr;
    if (row) {
        float bin = 0, bh = mic_bin_hz();
        int lo = (int)(60.0f / bh) + 1, pk = mic_peak(row, lo, MIC_BINS * 3 / 4, &bin);
        if (pk >= 0) {
            hz = bin * bh;
            hzdb = mic_code_db(pk);
        }
        int b0 = (int)(1000.0f / bh), b1 = (int)(6000.0f / bh);
        if (b1 > MIC_BINS) b1 = MIC_BINS;
        nd = mic_code_db(mic_floor(row, b0, b1, 20)) - 10.0f * log10f(bh);
    }
    bool stuck = mic_stuck();
    mic_rotor_mark_t rm;
    char rot[96] = "null";
    if (mic_rotor_now(&rm))
        snprintf(rot, sizeof rot, "{\"hz\":%.1f,\"harm\":%d,\"rise\":%.1f,\"for\":%u}", rm.hz, __builtin_popcount(rm.hmask), rm.rise,
                 (unsigned)(rm.last_ms - rm.since_ms));
    Serial.printf("MIC {\"state\":\"%s\",\"who\":%d,\"rate\":%u,\"fmt\":%d,\"held\":%s,\"level\":%.1f,\"peak\":%.1f,"
                  "\"floor\":%.1f,\"nd\":%.1f,\"hz\":%.1f,\"hzdb\":%.1f,\"rows\":%u,\"reads\":%u,\"short\":%u,"
                  "\"errs\":%u,\"raw\":[%d,%d],\"clip\":%s,\"clips\":%u,\"stuck\":%s,\"dsp\":%u,\"ui\":[%u,%u,%u],\"stack\":%u,\"rotor\":%s,\"err\":\"%s\"}\n",
                  state_name(s_state), s_who, (unsigned)s_rate, s_fmt, s_hold ? "true" : "false", s_level, s_peak,
                  row ? mic_code_db(fl) : -140.0f, nd, hz, hzdb, (unsigned)n, (unsigned)s_reads, (unsigned)s_short,
                  (unsigned)s_errs, s_rawMin, s_rawMax, mic_clipping() ? "true" : "false", (unsigned)s_clips,
                  stuck ? "true" : "false", (unsigned)s_dspUs, (unsigned)g_mic_draw_us, (unsigned)g_mic_push_us, (unsigned)g_mic_gap_ms,
                  s_task ? (unsigned)uxTaskGetStackHighWaterMark(s_task) : 0u, rot, s_err);
    return true;
}

bool mic_stuck(void) { return s_state == MIC_RUN && millis() - s_rawLiveMs > 1000; }

bool mic_rotor_now(mic_rotor_mark_t *out)
{
    portENTER_CRITICAL(&s_mux);
    *out = s_mark;
    portEXIT_CRITICAL(&s_mux);
    if (s_state != MIC_RUN) out->on = false;
    return out->on;
}
bool mic_clipping(void) { return s_state == MIC_RUN && s_clipMs && millis() - s_clipMs < 500; }
uint32_t mic_clips(void) { return s_clips; }
