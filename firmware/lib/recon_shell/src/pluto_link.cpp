/* pluto_link.cpp - the SDR's PlutoSDR: see pluto_link.h.
 *
 * The task lives while a Pluto is plugged in and wanted, no longer: its stack is internal RAM, which the radios
 * need. Its tables and buffers are PSRAM, kept once made. It runs under everything else on core 0: it mostly waits
 * for the USB, and a spectrum's sums (a millisecond or two) give way to the radios. It holds nothing while it waits,
 * so the loop is never held up by a Pluto that does not answer.
 *
 * Receive only: plt_start switches the Pluto's transmitter off before anything else is set, and nothing here or in
 * pluto_core.h can send a sample.
 */
#if !defined(BOARD_OUISPY_XIAO)

#include "pluto_link.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <string.h>

#include "usb_host_link.h"

#define PL_STACK     6144
#define PL_LATE_MS   1500u          /* no spectrum this long: no longer "running" */
#define PL_FAIL_MS   8000u          /* and this long after plugging in, or the last one: what is wrong is said */
#define PL_AGAIN_MS  1000u          /* a task that could not be made is tried again this often */

static const pluto_use_t *volatile s_use;
static volatile bool s_running;
static bool s_asked;                        /* the port asked for (usblink_pluto_want) */
static uint32_t s_againAt;

/* in PSRAM, made at the first use */
static plt_run_t *s_run;
static int16_t *s_iq;
static uint8_t *s_rf;
static plt_fft_t s_fft;

/* what the task says, read by the loop */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static pluto_info_t s_info;
static pluto_stats_t s_stats;
static volatile uint32_t s_okAt, s_since;   /* the last spectrum; since when there is none */
static volatile bool s_good;
static volatile int s_err;
static const char *volatile s_at = "";
static bool s_noRam;

static void *ps(size_t n) { return heap_caps_calloc(1, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

static bool buffers(void)
{
    if (!s_run) s_run = (plt_run_t *)ps(sizeof *s_run);
    if (!s_iq) s_iq = (int16_t *)ps(PLT_N_MAX * 4 + 512);        /* a burst, and a packet more */
    if (!s_rf) s_rf = (uint8_t *)ps(PLT_N_MAX);
    if (!s_fft.max && !plt_fft_init(&s_fft, PLT_N_MAX, ps)) {
        heap_caps_free(s_fft.win);
        heap_caps_free(s_fft.cs);
        heap_caps_free(s_fft.sn);
        heap_caps_free(s_fft.z);
        heap_caps_free(s_fft.rev);
        memset(&s_fft, 0, sizeof s_fft);
    }
    return s_run && s_iq && s_rf && s_fft.max;
}

static void learn(const plt_t *p)
{
    pluto_info_t i;
    memset(&i, 0, sizeof i);
    i.known = true;
    i.txoff = p->txoff;
    snprintf(i.iiod, sizeof i.iiod, "%s", p->version);
    i.lo = (unsigned)((p->lo_min + 999999) / 1000000);
    i.hi = (unsigned)(p->lo_max / 1000000);
    i.fs_max = (uint32_t)p->fs_max;
    i.bw_max = (uint32_t)p->bw_max;
    i.g_min = p->g_min;
    i.g_max = p->g_max;
    portENTER_CRITICAL(&s_mux);
    s_info = i;
    portEXIT_CRITICAL(&s_mux);
}

static void plTask(void *)
{
    plt_io_t io;
    if (usblink_pluto(&io)) {
        plt_run_t *r = s_run;
        memset(r, 0, sizeof *r);
        plt_init(&r->p, &io, s_iq);
        bool told = false;
        for (uint32_t k = 0;; ++k) {
            const pluto_use_t *u = s_use;
            if (!u) break;
            plt_cfg_t c;
            uint32_t wait = 0;
            u->cfg(&c);
            const uint32_t t0 = micros();
            const int16_t gm = r->p.g_max;
            const int e = plt_turn(r, &c, &wait);
            const uint32_t t1 = micros();
            if (e) {
                told = told && r->up;
                s_at = r->p.at;
                s_err = e;
                s_stats.errors++;
                if (e == PLT_GONE) break;           /* another one plugged in is the next task's */
                uint32_t waited = 0;
                do {
                    vTaskDelay(pdMS_TO_TICKS(20));
                    waited += 20;
                } while (s_use && waited < wait);
                continue;
            }
            plt_fft_size(&s_fft, r->p.n);
            const int top = plt_spectrum(&s_fft, s_iq, s_rf);
            if (!told || gm != r->p.g_max) learn(&r->p);
            told = true;
            s_stats.burst_us = t1 - t0;
            s_stats.fft_us = micros() - t1;
            s_stats.spectra++;
            if (!(k & 63)) s_stats.stack = uxTaskGetStackHighWaterMark(nullptr);
            s_okAt = s_since = millis();
            s_good = true;
            s_err = 0;
            u->frame(s_rf, r->p.n, r->p.lo, r->p.fs, top);
        }
        if (r->up) plt_stop(&r->p);
    }
    s_running = false;
    vTaskDelete(nullptr);
}

void pluto_want(const pluto_use_t *use)
{
    s_use = use;
    if (!use) return;                               /* the task ends by itself, then the port is let go (pluto_tick) */
    s_asked = true;
    s_noRam = false;
    usblink_pluto_want(true);
}

void pluto_tick(void)
{
    if (s_running) return;
    if (!s_use) {
        if (s_asked) usblink_pluto_want(false);     /* its last transfer is over */
        s_asked = false;
        return;
    }
    if (usblink_port() != UHP_PLUTO) {
        s_good = false;                             /* the next one starts afresh */
        s_err = 0;
        return;
    }
    const uint32_t now = millis();
    if (s_noRam && now - s_againAt < PL_AGAIN_MS) return;
    s_good = false;
    s_err = 0;
    s_since = s_againAt = now;
    s_stats.plugs++;
    s_running = true;
    s_noRam = !buffers() || xTaskCreatePinnedToCore(plTask, "pluto", PL_STACK, nullptr, 2, nullptr, 0) != pdPASS;
    if (s_noRam) s_running = false;
}

pluto_state_t pluto_state(void)
{
    if (!s_use) return PLS_OFF;
    if (usblink_port() != UHP_PLUTO) return PLS_PORT;
    const uint32_t now = millis();
    if (s_good && now - s_okAt < PL_LATE_MS) return PLS_RUN;
    if (s_noRam || s_err == PLT_NORADIO || (s_err && now - s_since > PL_FAIL_MS)) return PLS_FAIL;
    return PLS_START;
}

const char *pluto_error(void)
{
    static char t[64];
    const int e = s_err;
    if (s_noRam) return "no memory for it";
    if (!e) return "";
    char w[40];
    const char *at = s_at;
    plt_why(e, w, sizeof w);
    if (e == PLT_NORADIO || !at || !*at) snprintf(t, sizeof t, "%s", w);
    else snprintf(t, sizeof t, "%s (%s)", w, at);
    return t;
}

void pluto_info(pluto_info_t *o)
{
    portENTER_CRITICAL(&s_mux);
    *o = s_info;
    portEXIT_CRITICAL(&s_mux);
}

void pluto_stats(pluto_stats_t *o) { *o = s_stats; }

#endif  // !BOARD_OUISPY_XIAO
