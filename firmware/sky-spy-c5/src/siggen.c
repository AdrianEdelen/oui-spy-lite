/**
 * siggen.c - SIGGEN, the scanner's test mode, the RF side: Espressif's RF test library
 * (esp_phy_cert_test.h; the archives in ../rftest, see its README) sending what
 * siggen_core.h allows. Every wish passes sg_check, and sg_api turns it into the library's
 * numbers, which stay inside the range the library handles (siggen_core.h says why).
 *
 * The library runs from a fresh start of this image, before Wi-Fi, Bluetooth or 802.15.4 have
 * been touched, as in ESP-IDF's examples/phy/cert_test: no driver shares the radio with it.
 * A steady carrier starts and stops at once; packets go out from a task of their own, inside the
 * library's own loop until the stop flag below says stop; a carrier's waveform (siggen_core.h:
 * pulse, square, sine, sawtooth, triangle, hop) is a task of its own too, keying the tone on and
 * off or retuning it to the shape's next frequency.
 */
#include "siggen.h"

#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps_init.h"
#include "esp_phy_cert_test.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "siggen_core.h"

/* ------------------------------------------------------------- the library's RAM */
/* The library keeps about 40 KB of static frame buffers (its mac_common.o: txbuffer,
 * RX_ampdu_buff0_buf) that only its test mode touches, filled in by its own start. Every other
 * start of this image is the scanner's, which lends them to its heap at once (heap_caps_add_region):
 * without them the scanner had 37 KB free instead of 83. The test mode, a start of its own, never
 * lends them. */
extern uint8_t txbuffer[0x5c00], RX_ampdu_buff0_buf[0x4000];

void siggen_lend_ram(void)
{
    heap_caps_add_region((intptr_t)txbuffer, (intptr_t)txbuffer + sizeof(txbuffer));
    heap_caps_add_region((intptr_t)RX_ampdu_buff0_buf, (intptr_t)RX_ampdu_buff0_buf + sizeof(RX_ampdu_buff0_buf));
}

/* ------------------------------------------------------------- the wish kept */
#define SG_KEEP_MAGIC 0x53474E31u            /* "SGN1" */

typedef struct {
    uint32_t magic;
    link_siggen_t w;
    uint16_t crc;
} sg_keep_t;

static RTC_NOINIT_ATTR sg_keep_t s_keep;     /* RTC memory: kept over a restart, not a power cut */

void siggen_keep(const link_siggen_t *w)
{
    s_keep.w = *w;
    s_keep.crc = link_crc16((const uint8_t *)w, (int)sizeof(*w));
    s_keep.magic = SG_KEEP_MAGIC;
}

bool siggen_take(link_siggen_t *w)
{
    bool ok = s_keep.magic == SG_KEEP_MAGIC && esp_reset_reason() == ESP_RST_SW &&
              s_keep.crc == link_crc16((const uint8_t *)&s_keep.w, (int)sizeof(s_keep.w)) && !sg_check(&s_keep.w);
    if (ok) *w = s_keep.w;
    s_keep.magic = 0;                        /* once: the next start is the scanner's */
    return ok;
}

/* ----------------------------------------------------------- the stop flag */
/* ESP-IDF's esp_phy/src/phy_callback.c, which an app gets with CONFIG_ESP_PHY_ENABLE_CERT_TEST
 * (the Arduino core's libraries are built without it): the library's packet loops ask
 * esp_phy_getstopcmd() between frames and end on OK (0). Its own weak stand-in reads "cmdstop"
 * lines from UART0, which on the Recon is the link to the S3: this one must win. */
static volatile uint8_t s_cmdstop = 3;

void esp_phy_test_start_stop(uint8_t value) { s_cmdstop = value; }

int esp_phy_cmdstop_callback(void) { return s_cmdstop; }

int esp_phy_getstopcmd(void)
{
    uint8_t v = s_cmdstop;
    return v == 0 ? 0 /* OK: stop */ : v == 1 ? 3 /* BUSY */ : 1 /* FAIL: carry on */;
}

/* ----------------------------------------------- the library's flash read */
/* esp_phy_rftest_init() reads 8 bytes at 0x30000 for PA trim values when the chip's eFuse holds
 * none (PA_TRIM_VERSION 0) and uses them if their first byte is 1. On the Recon's C5 that address
 * is inside C5VRX's slot (ota_0 from 0x20000): code, never trim values. While the library starts,
 * that read finds nothing and its flash attach is skipped (the app is running from that flash).
 * Linked in with -Wl,--wrap (platformio.ini); in IRAM, as anything a flash routine may call. */
static volatile bool s_rf_starting;

int __real_esp_rom_spiflash_read(uint32_t src, uint32_t *dest, int32_t len);
void __real_spi_flash_attach(uint32_t ishspi, bool legacy);

IRAM_ATTR int __wrap_esp_rom_spiflash_read(uint32_t src, uint32_t *dest, int32_t len)
{
    if (s_rf_starting && src == 0x30000u) {
        memset(dest, 0, (size_t)len);
        return 0;                            /* ESP_ROM_SPIFLASH_RESULT_OK */
    }
    return __real_esp_rom_spiflash_read(src, dest, len);
}

IRAM_ATTR void __wrap_spi_flash_attach(uint32_t ishspi, bool legacy)
{
    if (s_rf_starting) return;
    __real_spi_flash_attach(ishspi, legacy);
}

/* ------------------------------------------------------- the carrier's index */
/* esp_phy_wifi_tx_tone sets the carrier's attenuation index to an offset + backoff + 32, kept in a
 * signed byte: past 127 it turns negative, and negative the library clamps to 0, the most power.
 * The offset is libphy's phy_set_chan_interp(phy_param + 0x100, chan), worked out after the tone
 * has tuned, by the band it tuned to: on the 2.4 GHz path one of the table's first three signed
 * bytes t0..t2 (by channel group), on the 5 GHz path t0 - 6 + n x 20..22 / 141 with n at most 255,
 * so at most t0 + 30. Whatever the frequency and whichever band the PHY was on before, the offset
 * lies in [min(t0, t1, t2, t0 - 6), max(t0, t1, t2, t0 + 30)]: the C5 keeps the index inside
 * 0 .. SG_CW_INDEX_MAX over all of that, giving at worst a little less or more attenuation than
 * asked, never the wrap. (Measured: offset -4 at 2437, -2 at 5180.) */
#define SG_CW_INDEX_MAX 120
extern uint8_t phy_param[];                  /* libphy: its parameters (no header); the tone's table at 0x100 */

static int s_cwOff;                          /* the last carrier's worst offset (siggen_rf_numbers) */

/* The backoff that keeps the index in range (0.25 dB), or -1 when none can. Nothing printed here:
 * stdout is UART0, the link to the S3 (main.cpp says it on the C5's USB). */
static int cw_backoff(uint32_t want)
{
    const int8_t *t = (const int8_t *)(phy_param + 0x100);
    int hi = t[0] + 30, lo = t[0] - 6;
    for (int i = 0; i < 3; ++i) {
        if (t[i] > hi) hi = t[i];
        if (t[i] < lo) lo = t[i];
    }
    int bo = (int)want;
    if (hi + bo + 32 > SG_CW_INDEX_MAX) bo = SG_CW_INDEX_MAX - 32 - hi;   /* less attenuation than asked */
    if (lo + bo + 32 < 0) bo = -32 - lo;                                   /* more */
    s_cwOff = hi;
    return bo < 0 || hi + bo + 32 > SG_CW_INDEX_MAX ? -1 : bo;
}

/* --------------------------------------------------------------- the test */
static bool s_up, s_on;
static link_siggen_t s_w;                    /* sending now */
static sg_api_t s_a;
static volatile bool s_taskRun;              /* the packet or waveform task is running */
static volatile bool s_waveStop;             /* the waveform task: stop at the next step */
static TaskHandle_t s_waveTask;

void siggen_rf_init(void)
{
    if (s_up) return;
    esp_wifi_power_domain_on();
    esp_phy_rftest_config(1);
    s_rf_starting = true;
    esp_phy_rftest_init();
    s_rf_starting = false;
    s_up = true;
}

/* Packets: the library sends until the stop flag is 0. The same priority as Arduino's loop task,
 * so the two take turns on the C5's one core and the link (stop, the keep-alive) is always heard. */
static void tx_task(void *arg)
{
    (void)arg;
    if (s_w.kind == SG_WIFI)
        esp_phy_wifi_tx(s_a.chan, (esp_phy_wifi_rate_t)s_a.rate, (int8_t)s_a.backoff, s_a.len, s_a.gap_us, 0);
    else
        esp_phy_ble_tx(s_a.level, s_a.chan, s_a.len, (esp_phy_ble_type_t)s_a.pattern, SG_BLE_SYNC, (esp_phy_ble_rate_t)s_a.rate, 0);
    s_taskRun = false;
    vTaskDelete(NULL);
}

/* The tone on at f (MHz, or a channel for a steady one), the longest it took kept: what a waveform's
 * shortest step leaves room for (siggen_rf_numbers). */
static volatile uint32_t s_rtMax;

static void tone_on(uint32_t f, uint32_t backoff)
{
    int64_t t0 = esp_timer_get_time();
    esp_phy_wifi_tx_tone(1, f, backoff);                      /* also retunes a running tone */
    uint32_t us = (uint32_t)(esp_timer_get_time() - t0);
    if (us > s_rtMax) s_rtMax = us;
}

/* A carrier's waveform (siggen_core.h): PULSE keyed on and off; SQUARE .. TRIANGLE the shape's
 * frequencies in turn, each until its end in the cycle (sg_wave_end_ms: the PERIOD shared out to
 * the millisecond, so a cycle takes the PERIOD exactly; a repeat is no retune); HOP a whole MHz of
 * the band at random every dwell_ms, never the same twice running; the tone off at the end. Each
 * wait runs to a deadline, so the retunes do not stretch the period, and is a notification's, so a
 * stop ends it at once. The band stays inside one of the SDR's ranges, so the carrier's index bound
 * (cw_backoff, worked out before the start for either band) holds on every frequency. */
static void wave_task(void *arg)
{
    (void)arg;
    const sg_api_t a = s_a;
    TickType_t next = xTaskGetTickCount(), t0 = next;          /* the next deadline; the cycle's start */
    uint32_t k = 0, last = UINT32_MAX;
    bool on = false;
    while (!s_waveStop) {
        if (a.wave == SG_WAVE_PULSE) {
            on = !on;
            if (on) tone_on(a.centre, a.backoff);
            else esp_phy_wifi_tx_tone(0, a.centre, 0);
            TickType_t d = pdMS_TO_TICKS(on ? a.on_ms : a.off_ms);
            next += d ? d : 1;
        } else {
            uint32_t f;
            if (a.wave == SG_WAVE_HOP) {
                uint32_t n = a.hi - a.lo + 1u;
                do f = a.lo + esp_random() % n; while (n > 1u && f == last);
                TickType_t d = pdMS_TO_TICKS(a.dwell_ms);
                next += d ? d : 1;
            } else {
                f = sg_wave_mhz(&a, k);
                next = t0 + pdMS_TO_TICKS(sg_wave_end_ms(&a, k));
                if (++k >= a.n) {                              /* the cycle's last point: the next starts at its end */
                    k = 0;
                    t0 = next;
                }
            }
            if (f != last) tone_on(f, a.backoff);
            on = true;
            last = f;
        }
        TickType_t now = xTaskGetTickCount();
        if ((int32_t)(next - now) > 0) {
            ulTaskNotifyTake(pdTRUE, next - now);              /* to the deadline, or a stop */
        } else {                                               /* late (a slow retune): the rest moves along */
            t0 += now - next;
            next = now;
        }
    }
    if (on) esp_phy_wifi_tx_tone(0, last == UINT32_MAX ? a.centre : last, 0);
    s_waveTask = NULL;
    s_taskRun = false;
    vTaskDelete(NULL);
}

bool siggen_rf_stop(void)
{
    if (!s_on) return !s_taskRun;
    s_on = false;
    switch (s_w.kind) {
    case SG_CW:
        if (s_w.wave == SG_WAVE_STEADY) {
            esp_phy_wifi_tx_tone(0, s_a.chan, 0);
            break;
        }
        s_waveStop = true;
        if (s_waveTask) xTaskNotifyGive(s_waveTask);
        for (int i = 0; i < 100 && s_taskRun; ++i) vTaskDelay(pdMS_TO_TICKS(5));   /* half a second at most */
        break;
    case SG_BTCW: esp_phy_bt_tx_tone(0, s_a.chan, 0); break;
    default:
        esp_phy_test_start_stop(0);
        for (int i = 0; i < 100 && s_taskRun; ++i) vTaskDelay(pdMS_TO_TICKS(5));   /* half a second at most */
        if (s_w.kind == SG_WIFI) esp_phy_tx_contin_en(false);
        break;
    }
    return !s_taskRun;
}

const char *siggen_rf_start(const link_siggen_t *w)
{
    const char *why = sg_check(w);
    if (why) return why;
    if (!s_up) return "rf";
    siggen_rf_stop();
    if (s_taskRun) return "busy";
    sg_api_t a;
    if (!sg_api(w, &a)) return "check";
    if (w->kind == SG_CW) {
        int bo = cw_backoff(a.backoff);
        if (bo < 0) return "power";
        a.backoff = (uint32_t)bo;
    }
    s_w = *w;
    s_a = a;
    s_rtMax = 0;
    esp_phy_test_start_stop(3);
    switch (w->kind) {
    case SG_CW:
        if (w->wave == SG_WAVE_STEADY) {
            tone_on(a.chan, a.backoff);
            break;
        }
        s_waveStop = false;
        s_taskRun = true;
        if (xTaskCreate(wave_task, "sgwave", 4096, NULL, 1, &s_waveTask) != pdPASS) {
            s_waveTask = NULL;
            s_taskRun = false;
            return "task";
        }
        break;
    case SG_BTCW: esp_phy_bt_tx_tone(1, a.chan, a.backoff); break;
    default:
        if (w->kind == SG_WIFI) {
            esp_phy_cbw40m_en(false);        /* 20 MHz (siggen_core.h: why no 40) */
            esp_phy_tx_contin_en(a.contin);
        }
        s_taskRun = true;
        if (xTaskCreate(tx_task, "sgtx", 10240, NULL, 1, NULL) != pdPASS) {
            s_taskRun = false;
            return "task";
        }
        break;
    }
    s_on = true;
    return NULL;
}

bool siggen_rf_on(void) { return s_on; }

void siggen_rf_numbers(int *offset, int *power, int *retune_us)
{
    *offset = s_w.kind == SG_CW ? s_cwOff : 0;
    *power = s_w.kind == SG_BLE ? (int)s_a.level : (int)s_a.backoff;
    *retune_us = s_w.kind == SG_CW ? (int)s_rtMax : 0;
}
