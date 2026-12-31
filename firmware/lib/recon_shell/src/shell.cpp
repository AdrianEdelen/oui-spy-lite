/**
 * shell.cpp - master firmware shell: display, touch, buttons, buzzer, the
 * C5VRX video-link service, and the app launcher. See shell.h for the app
 * contract and apps.h for the registry.
 */
#include "rb_out.h"
#include "rb_ble.h"    /* a phone on its way in holds the first screen a moment (boot_over) */
#include "shell.h"
#include "rb_crash.h"
#include "loop_prof.h"
#include "lcd_rows.h"

#include <Preferences.h>

#include <math.h>
#include <string.h>

#include <Wire.h>

#include "feedback.h"
#include "feedback_core.h"
#include "rb_buzz.h"   /* the BUZZER switch's gate: every note (buzzer_tone) */
#include "rb_led.h"    /* the LED switch: the top button twice */
#include "haptic.h"
#include "piezo_voice.h"       /* a voice over TALK has the buzzer: the beeps with no end wait */
#include "boot_chime_core.h"   /* the boot chime: its notes and the motor's pulses, one table; the boot's timeline */
#include "imu.h"
#include "reboot_hold_core.h"
#include "neo_led.h"

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "soc/gpio_struct.h"
#include "soc/ledc_periph.h"
#include "driver/spi_master.h"
#include "soc/spi_struct.h"
#include "driver/uart.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "soc/soc_memory_layout.h"   /* esp_ptr_dma_capable (IDF 4.4) */
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "freertos/semphr.h"

#include "apps.h"
#include "launcher.h"
#include "map_tiles.h"         /* the card comes up while the panel is in its reset (lcd_init) */
#include "ui_pages.h"
#include "link_frame_core.h"
#include "link_ota.h"
#include "font3x5.h"
#include "font_aa_data.h"
#include "tracker_core.h"
#include "ui_bar.h"
#include "ui_kit.h"
#include "ui_zoom.h"
#include "ms_time.h"
#include "app_stick.h"
#include "sensors.h"
#include "c5_coscan.h"
#include "sdr_link.h"
#include <utility>
#if defined(RB_DOOM) && RB_DOOM
#include "app_doom.h"
#include "doom_ctl.h"
#endif

/* ------------------------------------------------------------ display */
#ifndef LCD_SPI_HZ                                 /* asked 50 MHz, the S3 runs 40 (80 MHz / 2); a build can try 80 */
#define LCD_SPI_HZ (50 * 1000 * 1000)
#endif

static esp_lcd_panel_handle_t s_panel;
static esp_lcd_panel_io_handle_t s_io;
static SemaphoreHandle_t s_lcd_done;
static SemaphoreHandle_t s_spi_lock;
static bool s_flipped;
static bool s_lcd_ready;
/* The shell's copy of the screen (PSRAM): what is under an overlay comes
 * back from it when the overlay goes, and a flip repaints from it. */
static uint16_t *s_shadow;
static bool s_glassDrawing;
static bool lcdDirty[2][LCD_H];
bool shell_glass_drawing(void) { return s_glassDrawing; }
/* The boot clip has the panel (boot_art.cpp, its own task), from shell_init to boot_show: all else is
 * drawn into the copy of the screen alone (lcd_send) and goes up whole after it. */
static volatile bool s_behind;

/* ------------------------------------------------------------- colours */
/* s_gray maps receiver luma to display colour with the auto levels applied. */
static uint16_t s_gray[256];
static uint16_t s_hist[256];
static uint32_t s_hist_n;
static float s_black = 0.0f, s_white = 255.0f;
static int s_lut_black = -1, s_lut_white = -1;

#define AUTO_LEVELS 1

static void gray_lut(int black, int white)
{
    for (int v = 0; v < 256; ++v) {
        int o = (v - black) * 255 / (white - black);
        o = o < 0 ? 0 : o > 255 ? 255 : o;
        uint8_t g = (uint8_t)o;
        uint16_t c = (uint16_t)(((g & 0xf8) << 8) | ((g & 0xfc) << 3) | (g >> 3));
        s_gray[v] = (uint16_t)((c >> 8) | (c << 8));
    }
    s_lut_black = black;
    s_lut_white = white;
}

/* At the end of a frame: move the levels towards this frame's, rebuild the
 * table when they moved by a grey level. */
static void levels_update(void)
{
#if AUTO_LEVELS
    if (s_hist_n < 2000) return;
    uint32_t lo = s_hist_n / 100, hi = s_hist_n - s_hist_n / 200, acc = 0;
    int black = 0, white = 255;
    for (int v = 0; v < 256; ++v) {
        acc += s_hist[v];
        if (acc <= lo) black = v;
        if (acc <= hi) white = v;
    }
    memset(s_hist, 0, sizeof(s_hist));
    s_hist_n = 0;
    if (black > 48) black = 48;                    /* never crush a dark scene */
    if (white < 160) white = 160;                  /* never blow up a flat, noisy one */
    s_black += 0.15f * ((float)black - s_black);
    s_white += 0.15f * ((float)white - s_white);
    int b = (int)(s_black + 0.5f), w = (int)(s_white + 0.5f);
    if (w - b < 160) b = w - 160;                  /* stretch at most 255/160 = 1.6x */
    if (b < 0) b = 0;
    if (b != s_lut_black || w != s_lut_white) gray_lut(b, w);
#endif
}

bool shell_flipped(void) { return s_flipped; }

void shell_set_flipped(bool flipped)
{
    s_flipped = flipped;
    if (s_behind) shell_boot_art_free(NULL, NULL);   /* (a command in the first seconds) the clip off the panel first */
    shell_spi_lock();
    esp_lcd_panel_swap_xy(s_panel, true);
    esp_lcd_panel_mirror(s_panel, s_flipped, s_flipped);
    esp_lcd_panel_set_gap(s_panel, 0, LCD_ROW_GAP);
    shell_spi_unlock();
    if (s_lcd_ready) {
        shell_lcd_repaint(0, 0, LCD_W, LCD_H);   /* the panel's RAM is now the wrong way round */
        Preferences p;                           /* kept: the screen comes up the same way */
        if (p.begin("shell", false)) {
            p.putBool("flip", s_flipped);
            p.end();
        }
    }
}

/* The backlight's brightness (SETTINGS > BRIGHT, `screen bright 0..4`), and BATTERY SAVE (SETTINGS >
 * SAVER, `screen save on|off`): the screen no brighter than 25 % and the front and back lights off
 * (neo_led.cpp), the scans and every notice as they were. The user, 2026-12-09: "we need overall
 * brightness controls, the ability for a batt save mode". The backlight on LEDC channel 5, which
 * shares timer 2 with the motor's channel 4 (haptic.cpp: 20 kHz, 8 bits): above hearing, no whine.
 * Both kept in NVS ("shell": "bl", "bsave"). */
#define BL_CH 5
static const uint8_t k_bl_duty[SHELL_BRIGHT_LEVELS] = { 255, 179, 115, 64, 31 };   /* 100 70 45 25 12 % */
#define BL_SAVE_MIN 3                              /* battery save: 25 % at most */
static uint8_t s_bl = 0, s_bsave;
static bool s_bl_ready;

static uint8_t bl_level_now(void) { return s_bsave && s_bl < BL_SAVE_MIN ? BL_SAVE_MIN : s_bl; }
static void bl_write(bool on)
{
    if (!s_bl_ready) {
        digitalWrite(PIN_LCD_BL, on ? HIGH : LOW);
        return;
    }
    ledcWrite(BL_CH, on ? k_bl_duty[bl_level_now()] : 0);
}
static void bl_save(void)
{
    Preferences p;
    if (p.begin("shell", false)) {
        p.putUChar("bl", s_bl);
        p.putUChar("bsave", s_bsave);
        p.end();
    }
}
static void bl_init(void)
{
    Preferences p;
    if (p.begin("shell", true)) {
        s_bl = p.getUChar("bl", 0);
        s_bsave = p.getUChar("bsave", 0) ? 1 : 0;
        p.end();
    }
    if (s_bl >= SHELL_BRIGHT_LEVELS) s_bl = 0;
    ledcSetup(BL_CH, 20000, 8);
    ledcAttachPin(PIN_LCD_BL, BL_CH);
    s_bl_ready = true;
}
int shell_bright(void) { return s_bl; }
int shell_bright_pct(void) { return (k_bl_duty[bl_level_now()] * 100 + 127) / 255; }
bool shell_batt_save(void) { return s_bsave; }
static bool s_dark;
void shell_set_bright(int level)
{
    if (level < 0 || level >= SHELL_BRIGHT_LEVELS) return;
    s_bl = (uint8_t)level;
    bl_save();
    if (!s_dark) bl_write(true);
}
void shell_set_batt_save(bool on)
{
    s_bsave = on ? 1 : 0;
    bl_save();
    if (!s_dark) bl_write(true);
    neo_led_saver(s_bsave);                         /* the lights off (or back) at once */
}

/* The screen off: the backlight and the panel's output (its RAM keeps what is drawn, the
 * shell keeps drawing), so on again it shows the screen as it is now. Not kept: a restart
 * comes up lit. */
bool shell_screen_on(void) { return !s_dark; }

void shell_screen_set(bool on)
{
    if (on != s_dark) return;                    /* already so */
    s_dark = !on;
    if (!on) bl_write(false);
    if (s_behind) shell_boot_art_free(NULL, NULL);   /* (a command in the first seconds) the clip off the panel first */
    shell_spi_lock();
    esp_lcd_panel_disp_on_off(s_panel, on);
    shell_spi_unlock();
    if (on) {
        shell_lcd_repaint(0, 0, LCD_W, LCD_H);   /* the panel as the shell has it */
        bl_write(true);
    }
}

/* The way the screen faces, from NVS: flipped 180 unless set otherwise. */
static bool flip_saved(void)
{
    Preferences p;
    bool f = true;
    if (p.begin("shell", true)) {
        f = p.getBool("flip", true);
        p.end();
    }
    return f;
}

static volatile int64_t s_lcdDoneUs;               /* when the last strip went out (`mapperf`) */
static bool IRAM_ATTR lcd_done_cb(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *edata, void *ctx)
{
    s_lcdDoneUs = esp_timer_get_time();
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_lcd_done, &woken);
    /* This IDF's panel driver does not look at what the callback returns, and the SPI interrupt
     * switches only for its own queue: the loop, waiting for the strip, went on at the next tick,
     * up to 1 ms late a strip (0.7 ms each of the 14 of a map's pan). Switch as it returns. */
    if (woken == pdTRUE) portYIELD_FROM_ISR();
    return woken == pdTRUE;
}

static void lcd_draw_dma(int x0, int y0, int w, int h, const uint16_t *pixels)
{
    shell_spi_lock();                                  /* the SD card shares the bus */
    esp_lcd_panel_draw_bitmap(s_panel, x0, y0, x0 + w, y0 + h, pixels);
    xSemaphoreTake(s_lcd_done, pdMS_TO_TICKS(100));   /* buffer must stay valid until sent */
    shell_spi_unlock();
}

/* shell.h: the clip's strips. The IDF's own lock of the bus keeps each of their transfers whole, and the
 * panel's write goes on where it was after a command of the card's (the ST7789's: raising its chip select
 * between two bytes only pauses it), so the card's users, who hold shell_spi_lock for as long as a mount,
 * do not stop the clip. */
static bool s_clipOut;
void shell_clip_strip(int y, int h, const uint16_t *pixels)
{
    shell_clip_strip_end();
    esp_lcd_panel_draw_bitmap(s_panel, 0, y, LCD_W, y + h, pixels);
    s_clipOut = true;
}
void shell_clip_strip_end(void)
{
    if (!s_clipOut) return;
    xSemaphoreTake(s_lcd_done, pdMS_TO_TICKS(100));
    s_clipOut = false;
}

/* Pixels in PSRAM (shell_px_alloc) go out through one small internal strip,
 * so the big buffers don't have to sit in internal RAM, which the radios of
 * a Unified Blue mode (WiFi + BLE + web server) need. The strip is also
 * where the overlays are composited and where the rectangle is clipped to
 * the screen. It is used in two halves: one is filled (its rows from PSRAM, the
 * shell's copy of the screen written from it, then the overlays put on it) while
 * the other goes out, so the copying no longer waits for the wire nor the wire
 * for it (the thermal camera's picture, 42 KB: 15 ms before). The bus stays the
 * panel's from the first half to the last: the SD card waits for the rectangle.
 * keep: the pixels go into the shell's copy of the screen as well (not when they
 * come from it). */
#define BOUNCE_PX (LCD_W * 16)
static void shadow_put(int x0, int y0, int w, int h, const uint16_t *pixels, int stride)
{
    if (!s_shadow) return;
    for (int r = 0; r < h; ++r)
        memcpy(s_shadow + (y0 + r) * LCD_W + x0, pixels + (ptrdiff_t)r * stride, (size_t)w * 2);
}

static shell_lcd_perf_t s_lcdPerf;
void shell_lcd_perf(shell_lcd_perf_t *out, bool reset)
{
    *out = s_lcdPerf;
    if (reset) memset(&s_lcdPerf, 0, sizeof s_lcdPerf);
}

static void lcd_send(int x0, int y0, int w, int h, const uint16_t *pixels, int stride, bool keep)
{
    if (x0 < 0) { pixels -= x0; w += x0; x0 = 0; }
    if (y0 < 0) { pixels -= (ptrdiff_t)y0 * stride; h += y0; y0 = 0; }
    if (x0 + w > LCD_W) w = LCD_W - x0;
    if (y0 + h > LCD_H) h = LCD_H - y0;
    if (w <= 0 || h <= 0) return;
    // Overlay repaints and pinned apps also pass through this clipped path.
    memset(lcdDirty[s_glassDrawing]+y0,1,h);
    if (!s_shadow) keep = false;
    if (s_glassDrawing || s_behind) {                            /* the boot clip is on the panel: this goes up after it */
        if (keep) shadow_put(x0, y0, w, h, pixels, stride);
        return;
    }
    bool ov = ui_overlay_hits(x0, y0, w, h);
    if (!ov && stride == w && esp_ptr_dma_capable(pixels)) {
        if (keep) shadow_put(x0, y0, w, h, pixels, stride);
        lcd_draw_dma(x0, y0, w, h, pixels);
        return;
    }
    static uint16_t *bounce = (uint16_t *)heap_caps_malloc(BOUNCE_PX * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!bounce) return;
    uint16_t *const half[2] = { bounce, bounce + BOUNCE_PX / 2 };
    const int rows = (BOUNCE_PX / 2) / w;      /* a half's rows: 8 at the full width, 15 of the thermal picture */
    shell_lcd_perf_t &pf = s_lcdPerf;
    auto fill = [&](uint16_t *d, int y, int n) {
        const uint32_t t = micros();
        for (int r = 0; r < n; ++r, d += w) {
            memcpy(d, pixels + (ptrdiff_t)(y + r) * stride, (size_t)w * 2);
            if (keep) memcpy(s_shadow + (y0 + y + r) * LCD_W + x0, d, (size_t)w * 2);   /* before the overlays */
            if (ov) ui_overlay_compose(x0, y0 + y + r, w, d);
        }
        pf.fillUs += micros() - t;
    };
    int64_t queued = 0;
    auto sent = [&]() {
        const uint32_t t = micros();
        xSemaphoreTake(s_lcd_done, pdMS_TO_TICKS(100));
        pf.waitUs += micros() - t;
        pf.strips++;
        pf.dmaUs += (uint32_t)(s_lcdDoneUs - queued);
    };
    const uint32_t t0 = micros();
    shell_spi_lock();                          /* the SD card shares the bus */
    pf.lockUs += micros() - t0;
    int y = 0, n = h < rows ? h : rows, k = 0;
    fill(half[0], 0, n);
    esp_lcd_panel_draw_bitmap(s_panel, x0, y0, x0 + w, y0 + n, half[0]);
    queued = esp_timer_get_time();
    while (y + n < h) {
        const int y2 = y + n, n2 = h - y2 < rows ? h - y2 : rows;
        k ^= 1;
        fill(half[k], y2, n2);                 /* while the half before it goes out */
        sent();                                /* that half sent: the panel takes the next */
        esp_lcd_panel_draw_bitmap(s_panel, x0, y0 + y2, x0 + w, y0 + y2 + n2, half[k]);
        queued = esp_timer_get_time();
        y = y2;
        n = n2;
    }
    sent();                                    /* the last one sent: the strip is free again */
    {
        const uint32_t c = GPSPI2.clock.val;   /* the bus clock the panel's writes ran at */
        const uint32_t pre = (c >> 18) & 0xf, cn = (c >> 12) & 0x3f;
        pf.spiHz = (c >> 31) ? 80000000u : 80000000u / ((pre + 1) * (cn + 1));
    }
    shell_spi_unlock();
    pf.calls++;
    pf.px += (uint32_t)w * h;
    pf.us += micros() - t0;
}

void shell_lcd_blit(int x0, int y0, int w, int h, const uint16_t *pixels, int stride)
{
    if (w <= 0 || h <= 0) return;
    lcd_send(x0, y0, w, h, pixels, stride, true);   /* kept in the shell's copy of the screen on the way */
}

/* shell.h: the rows that differ from the shell's copy of the screen (lcd_rows.h). */
void shell_lcd_blit_changed(int x0, int y0, int w, int h, const uint16_t *pixels, int stride)
{
    if (x0 < 0) { pixels -= x0; w += x0; x0 = 0; }
    if (y0 < 0) { pixels -= (ptrdiff_t)y0 * stride; h += y0; y0 = 0; }
    if (x0 + w > LCD_W) w = LCD_W - x0;
    if (y0 + h > LCD_H) h = LCD_H - y0;
    if (w <= 0 || h <= 0) return;
    if (!s_shadow) {                           /* nothing to compare with: all of it */
        lcd_send(x0, y0, w, h, pixels, stride, true);
        return;
    }
    const uint16_t *const was = s_shadow + y0 * LCD_W + x0;
    lcd_rows_changed(pixels, stride, was, LCD_W, w, h, [&](int x, int y, int bw, int bh) {
        lcd_send(x0 + x, y0 + y, bw, bh, pixels + (ptrdiff_t)y * stride + x, stride, true);
    });
}

void shell_lcd_draw(int x0, int y0, int w, int h, const uint16_t *pixels)
{
    shell_lcd_blit(x0, y0, w, h, pixels, w);
}

void shell_lcd_repaint(int x, int y, int w, int h)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > LCD_W) w = LCD_W - x;
    if (y + h > LCD_H) h = LCD_H - y;
    if (w <= 0 || h <= 0) return;
    if (s_shadow) {
        lcd_send(x, y, w, h, s_shadow + y * LCD_W + x, LCD_W, false);
        return;
    }
    /* No copy of the screen (no PSRAM): an overlay goes up on black, and
     * when one goes the app draws itself again. */
    static const uint16_t k_black[LCD_W] = { 0 };
    if (ui_overlay_hits(x, y, w, h)) lcd_send(x, y, w, h, k_black, 0, false);
    else shell_redraw();
}

void shell_screenshot(void)
{
    if (!s_shadow) { Serial.println("ERR shot: no screen copy"); return; }
    static const char hx[] = "0123456789abcdef";
    static char line[LCD_W * 4 + 2];
    static uint16_t *row = shell_px_alloc(LCD_W);   /* PSRAM, out of the Bluetooth controller's RAM */
    if (!row) { Serial.println("ERR shot: no memory"); return; }
    Serial.printf("SHOT %d %d\n", LCD_W, LCD_H);
    for (int y = 0; y < LCD_H; ++y) {
        /* the row as the panel shows it: the overlays (the bar, a toast, the PIN box) on top */
        memcpy(row, s_shadow + y * LCD_W, LCD_W * sizeof *row);
        ui_overlay_compose(0, y, LCD_W, row);
        const uint8_t *p = (const uint8_t *)row;
        for (int i = 0; i < LCD_W * 2; ++i) { line[2 * i] = hx[p[i] >> 4]; line[2 * i + 1] = hx[p[i] & 15]; }
        line[LCD_W * 4] = '\n';
        if (rb_out_usb_wait((const uint8_t *)line, LCD_W * 4 + 1, 1000) < (size_t)(LCD_W * 4 + 1)) break;   /* the reader went */
    }
    Serial.println("SHOT END");
}

uint16_t *shell_px_alloc(size_t px)
{
    void *p = heap_caps_malloc(px * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) p = heap_caps_malloc(px * 2, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    return (uint16_t *)p;
}

void shell_lcd_fill(int x0, int y0, int w, int h, uint16_t color)
{
    static uint16_t line[LCD_W * 8];
    for (int i = 0; i < w * 8; ++i) line[i] = color;
    for (int y = y0; y < y0 + h; y += 8) shell_lcd_draw(x0, y, w, (y0 + h - y) < 8 ? (y0 + h - y) : 8, line);
}

/* Swapped RGB565 (the panel's byte order) mixed: fg over bg, a of 15. */
static inline uint16_t mix565(uint16_t bg, uint16_t fg, int a)
{
    uint16_t b = (uint16_t)((bg >> 8) | (bg << 8)), f = (uint16_t)((fg >> 8) | (fg << 8));
    int r = ((b >> 11) * (15 - a) + (f >> 11) * a) / 15;
    int g = (((b >> 5) & 63) * (15 - a) + ((f >> 5) & 63) * a) / 15;
    int l = ((b & 31) * (15 - a) + (f & 31) * a) / 15;
    uint16_t v = (uint16_t)((r << 11) | (g << 5) | l);
    return (uint16_t)((v >> 8) | (v << 8));
}

/* Size 2 and up: the smooth glyphs (font_aa_data.h, tools/make_font.py),
 * the same cell as the 3x5 font at that size, blended over what is there. */
static int aa_index(char ch)
{
    unsigned c = (unsigned char)ch;
    if (c >= 32 && c <= 126) return (int)c - 32;    /* lower case has its own glyphs */
    return '?' - 32;
}

void shell_text_to(uint16_t *buf, int stride, int bw, int bh, int x0, int y0, const char *text, int s, uint16_t fg)
{
    if (s >= FONT_AA_SMIN && s <= FONT_AA_SMAX) {
        int w = 4 * s, h = 5 * s + 1, gb = (w * h + 1) / 2;
        const uint8_t *base = font_aa_px + font_aa_off[s - FONT_AA_SMIN];
        for (int c = 0; text[c]; ++c) {
            if (text[c] == ' ') continue;
            const uint8_t *g = base + aa_index(text[c]) * gb;
            int gx = x0 + c * w;
            for (int i = 0; i < w * h; ++i) {
                int a = i & 1 ? g[i >> 1] & 15 : g[i >> 1] >> 4;
                if (!a) continue;
                int x = gx + i % w, y = y0 + i / w;
                if (x < 0 || x >= bw || y < 0 || y >= bh) continue;
                uint16_t *p = &buf[y * stride + x];
                *p = a == 15 ? fg : mix565(*p, fg, a);
            }
        }
        return;
    }
    for (int c = 0; text[c]; ++c) {
        uint16_t g = font3x5_glyph(text[c]);
        for (int row = 0; row < 5; ++row)
            for (int col = 0; col < 3; ++col)
                if (g & (1u << (14 - row * 3 - col)))
                    for (int dy = 0; dy < s; ++dy)
                        for (int dx = 0; dx < s; ++dx) {
                            int x = x0 + c * 4 * s + col * s + dx, y = y0 + row * s + dy;
                            if (x >= 0 && x < bw && y >= 0 && y < bh) buf[y * stride + x] = fg;
                        }
    }
}

int shell_text_w(const char *text, int s)
{
    int n = (int)strlen(text);
    return n > 0 ? n * 4 * s - s : 0;
}

void shell_lcd_text(int x0, int y0, const char *text, int s, uint16_t fg, uint16_t bg, int maxc)
{
    static uint16_t *buf = shell_px_alloc(LCD_W * 5 * 4);
    int w = maxc * 4 * s, h = 5 * s;
    if (w > LCD_W) w = LCD_W;
    for (int i = 0; i < w * h; ++i) buf[i] = bg;
    shell_text_to(buf, w, w, h, 0, 0, text, s, fg);
    shell_lcd_draw(x0, y0, w, h, buf);
}

void shell_spi_lock(void)
{
    if (s_spi_lock) xSemaphoreTakeRecursive(s_spi_lock, portMAX_DELAY);
}

void shell_spi_unlock(void)
{
    if (s_spi_lock) xSemaphoreGiveRecursive(s_spi_lock);
}

static void lcd_cmd(uint8_t cmd, const uint8_t *data, size_t n)
{
    shell_spi_lock();
    esp_lcd_panel_io_tx_param(s_io, cmd, data, n);
    shell_spi_unlock();
}

/* The registers Seeed_GFX2's ST7789-compatible sequence sets beyond
 * esp_lcd's own init (sleep out, MADCTL, 16-bit colour). */
static void lcd_vendor_init(void)
{
    static const uint8_t b6[] = { 0x0a, 0x82 };
    static const uint8_t ramctrl[] = { 0x00, 0xe0 };          /* big-endian RGB565 */
    static const uint8_t porch[] = { 0x0c, 0x0c, 0x00, 0x33, 0x33 };
    static const uint8_t gctrl[] = { 0x35 };
    static const uint8_t vcoms[] = { 0x28 };
    static const uint8_t lcm[] = { 0x0c };
    static const uint8_t vdvvrh[] = { 0x01, 0xff };
    static const uint8_t vrh[] = { 0x10 };
    static const uint8_t vdv[] = { 0x20 };
    static const uint8_t frctr2[] = { 0x0f };
    static const uint8_t pwctrl1[] = { 0xa4, 0xa1 };
    static const uint8_t pgamma[] = { 0xd0, 0x00, 0x02, 0x07, 0x0a, 0x28, 0x32, 0x44, 0x42, 0x06, 0x0e, 0x12, 0x14, 0x17 };
    static const uint8_t ngamma[] = { 0xd0, 0x00, 0x02, 0x07, 0x0a, 0x28, 0x31, 0x54, 0x47, 0x0e, 0x1c, 0x17, 0x1b, 0x1e };
    lcd_cmd(0x13, NULL, 0);                                   /* normal display mode */
    lcd_cmd(0xb6, b6, sizeof(b6));
    lcd_cmd(0xb0, ramctrl, sizeof(ramctrl));
    lcd_cmd(0xb2, porch, sizeof(porch));
    lcd_cmd(0xb7, gctrl, sizeof(gctrl));
    lcd_cmd(0xbb, vcoms, sizeof(vcoms));
    lcd_cmd(0xc0, lcm, sizeof(lcm));
    lcd_cmd(0xc2, vdvvrh, sizeof(vdvvrh));
    lcd_cmd(0xc3, vrh, sizeof(vrh));
    lcd_cmd(0xc4, vdv, sizeof(vdv));
    lcd_cmd(0xc6, frctr2, sizeof(frctr2));
    lcd_cmd(0xd0, pwctrl1, sizeof(pwctrl1));
    lcd_cmd(0xe0, pgamma, sizeof(pgamma));
    lcd_cmd(0xe1, ngamma, sizeof(ngamma));
}

static void lcd_init(void)
{
    /* One hardware reset for the panel and the touch controller (shared
     * line): the touch controller wants 200 ms low and 300 ms to start.
     * Meanwhile the bus is the microSD card's alone, which comes up on it
     * (map_sd_start), the panel deselected. */
    gpio_reset_pin((gpio_num_t)PIN_LCD_RST);
    gpio_set_direction((gpio_num_t)PIN_LCD_RST, GPIO_MODE_OUTPUT);
    gpio_set_level((gpio_num_t)PIN_LCD_RST, 0);
    const uint32_t low = millis();
    for (int pin : { PIN_LCD_CS, PIN_SD_CS }) {
        gpio_reset_pin((gpio_num_t)pin);
        gpio_set_level((gpio_num_t)pin, 1);
        gpio_set_direction((gpio_num_t)pin, GPIO_MODE_OUTPUT);
    }

    spi_bus_config_t bus = {};
    bus.mosi_io_num = PIN_SPI_MOSI;
    bus.miso_io_num = PIN_SD_MISO;                /* the microSD slot shares the bus */
    bus.sclk_io_num = PIN_SPI_SCLK;
    bus.quadwp_io_num = -1;
    bus.quadhd_io_num = -1;
    bus.max_transfer_sz = IMG_W * IMG_H * 2 + 64;
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));

    esp_lcd_panel_io_spi_config_t io_cfg = {};
    io_cfg.cs_gpio_num = PIN_LCD_CS;
    io_cfg.dc_gpio_num = PIN_LCD_DC;
    io_cfg.spi_mode = 0;
    io_cfg.pclk_hz = LCD_SPI_HZ;
    io_cfg.trans_queue_depth = 4;
    io_cfg.on_color_trans_done = lcd_done_cb;
    io_cfg.lcd_cmd_bits = 8;
    io_cfg.lcd_param_bits = 8;
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_cfg, &s_io));

    esp_lcd_panel_dev_config_t dev = {};
    dev.reset_gpio_num = -1;
    dev.color_space = ESP_LCD_COLOR_SPACE_BGR;
    dev.bits_per_pixel = 16;
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(s_io, &dev, &s_panel));

    /* After the panel's own place on the bus: its interrupt goes to the core the first of them is set up on, and is to
     * be on this one (map_sd_start). */
    gpio_set_pull_mode((gpio_num_t)PIN_SD_MISO, GPIO_PULLUP_ONLY);
    map_sd_start();

    const uint32_t lows = millis() - low;
    if (lows < 200) delay(200 - lows);
    gpio_set_level((gpio_num_t)PIN_LCD_RST, 1);
    delay(300);

    esp_lcd_panel_reset(s_panel);
    esp_lcd_panel_init(s_panel);
    lcd_vendor_init();
    esp_lcd_panel_invert_color(s_panel, false); /* this glass shows normal colours without inversion */
    shell_set_flipped(flip_saved());
    esp_lcd_panel_disp_on_off(s_panel, true);
    s_lcd_ready = true;
}

/* ---------------------------------------------------------------- input */
/* The two buttons, named as the screen faces: the top one is USR1 with the screen as it
 * boots (flipped), USR2 turned round (shell_set_flipped), so "top" is always the upper.
 *
 *   top, a press        the module's own (open, back to the top of a list, ...)
 *   bottom, a press     the module's own (the next row, the next page, ...)
 *                       each held back BTN_DOUBLE_MS, a second press may follow (button_core.h)
 *   top, twice          every light off, and on again (the board's LED switch: shell_lights_twice),
 *                       from anywhere: every screen and mode, the screen off and the pairing PIN's
 *                       box up too; nothing else changes
 *   bottom, twice       back one level (shell_back), on every screen: the pairing PIN's box
 *                       goes, and nothing else with it; the keyboard or a key card closes, as its
 *                       CANCEL; else the module goes back one level within itself (App.back:
 *                       a submenu to its menu, a detail to its list, a map to the list it came
 *                       from); from its top level, out to its page of tiles; a page of tiles
 *                       back to the main menu. A hold on the screen does the same.
 *   top held in a menu  Back at 500 ms, main menu at 1500 ms on the same press
 *   bottom held         list zoom cycle, map zoom out or app action
 *   on the main menu    the top one held BTN_SCREEN_MS turns the screen off, and on again;
 *                       the bottom one held steps through the themes
 *   both together       the main menu
 *   top held 5 s        the board restarts, from anywhere (reboot_watch: reboot_hold_core.h)
 * Read every BTN_LOOK_MS by a timer of their own (btn_sample), whatever the loop is doing: a press,
 * a double or a hold is what the finger did, however long a screen's or a mode's pass.
 * A press that does something else is never also a press: a double's first press is not
 * delivered, the presses of a chord are spent. */
typedef struct {
    int pin;
    btn_state_t s;            /* its presses (button_core.h) */
    btn_log_t log;            /* its changes of level, as the sampler saw them (btn_sample) */
    /* uibtn: pressed as a finger would, edges at these times from t_inj (down, up, down, up) */
    uint32_t t_inj;
    uint16_t inj[4];
    uint8_t n_inj;
} button_t;

static bool button_injected(button_t *b, uint32_t now)
{
    if (!b->n_inj) return false;
    /* signed: the console sets it during the loop's pass, after the pass read its clock */
    int32_t t = (int32_t)(now - b->t_inj);
    if (t < 0) return false;
    int k = 0;
    while (k < b->n_inj && t >= (int32_t)b->inj[k]) ++k;
    if (k == b->n_inj && k % 2 == 0) { b->n_inj = 0; return false; }   /* done, released */
    return k % 2 == 1;                                                 /* after a down edge, before its up */
}

#define TP_NATIVE_W 172    /* the touch controller reports portrait coordinates */
#define TP_NATIVE_H 320

static bool s_touch_ok;

bool shell_touch_ok(void) { return s_touch_ok; }

/* AXS5106L (Seeed's Touch_AXS5106L in Seeed_GFX2 reads it the same way):
 * register 0x01 holds a 14-byte report, byte 1 the number of points (0 once
 * the finger is gone), then X and Y of the first point as 12-bit values
 * (high nibble, low byte), in portrait panel coordinates (0..171, 0..319).
 * Returns 1 touched, 0 not touched, -1 not readable; x, y in screen
 * (landscape) coordinates: Seeed's rotation 1, or 3 when flipped. */
static int s_tp_x2, s_tp_y2;       /* the second finger of the last report (touch_read returned 2) */

static void tp_map(int rx, int ry, int *x, int *y)
{
    if (rx >= TP_NATIVE_W) rx = TP_NATIVE_W - 1;
    if (ry >= TP_NATIVE_H) ry = TP_NATIVE_H - 1;
    if (!s_flipped) {
        *x = ry;
        *y = rx;
    } else {
        *x = TP_NATIVE_H - 1 - ry;
        *y = TP_NATIVE_W - 1 - rx;
    }
}

static int touch_read(int *x, int *y)
{
    uint8_t buf[14];
    Wire.beginTransmission(TP_ADDR);
    Wire.write(0x01);
    if (Wire.endTransmission() != 0) return -1;
    if (Wire.requestFrom((uint8_t)TP_ADDR, (uint8_t)sizeof(buf)) != sizeof(buf)) return -1;
    for (size_t i = 0; i < sizeof(buf); ++i) buf[i] = (uint8_t)Wire.read();
    if (buf[1] == 0) return 0;
    if (buf[1] > 2) return -1;
    int rx = ((buf[2] & 0x0f) << 8) | buf[3];
    int ry = ((buf[4] & 0x0f) << 8) | buf[5];
    if (buf[1] == 2)                              /* the second point: the next 6 bytes */
        tp_map(((buf[8] & 0x0f) << 8) | buf[9], ((buf[10] & 0x0f) << 8) | buf[11], &s_tp_x2, &s_tp_y2);
    if (rx >= TP_NATIVE_W) rx = TP_NATIVE_W - 1;
    if (ry >= TP_NATIVE_H) ry = TP_NATIVE_H - 1;
    /* Measured on the Recon: with the C5VRX's rows (y = rx when flipped) the
     * top row of tiles took the taps meant for the bottom one (FOXHUNT
     * opened SKY SPY, FLOCK opened FPV) while columns were right. */
    if (!s_flipped) {
        *x = ry;
        *y = rx;
    } else {
        *x = TP_NATIVE_H - 1 - ry;
        *y = TP_NATIVE_W - 1 - rx;
    }
    return buf[1] == 2 ? 2 : 1;
}

/* A pinch from USB (uipinch, shell_inject_pinch): read in place of the
 * controller's report, a frame a read (20 ms), so it goes through
 * touch_poll like fingers do. Frame 0 one finger; 1 .. PINCH_FRAMES both:
 * at d0 for two frames, moving to d1 over eight, at d1 for two more (a slow
 * pass of the shell loop still sees where they began and ended); then one
 * finger again; then nothing (lifted). */
#define PINCH_FRAMES 12
#define PINCH_NEAR   80                  /* two fingertips on the glass are about this far apart */
/* A drag from USB (uidrag, shell_inject_drag), the same way with one finger: at its start for two
 * frames, along to its end over DRAG_FRAMES, held there one more, then lifted. */
#define DRAG_FRAMES  10
static struct { volatile bool on; int cx, cy, d0, d1, k; bool drag; int x0, y0, x1, y1; } s_pinch;

static int pinch_read(int *x, int *y)
{
    int k = s_pinch.k++;
    if (s_pinch.drag) {
        if (k > DRAG_FRAMES + 2) {
            s_pinch.on = false;
            return 0;
        }
        int m = constrain(k - 1, 0, DRAG_FRAMES);
        *x = s_pinch.x0 + (s_pinch.x1 - s_pinch.x0) * m / DRAG_FRAMES;
        *y = s_pinch.y0 + (s_pinch.y1 - s_pinch.y0) * m / DRAG_FRAMES;
        return 1;
    }
    if (k > PINCH_FRAMES + 1) {
        s_pinch.on = false;
        return 0;
    }
    int m = constrain(k - 2, 0, PINCH_FRAMES - 4);  /* how far along: 0 to frame 2, all of it from frame 10 */
    int d = s_pinch.d0 + (s_pinch.d1 - s_pinch.d0) * m / (PINCH_FRAMES - 4);
    *x = s_pinch.cx - d / 2;
    *y = s_pinch.cy;
    if (k < 1 || k > PINCH_FRAMES) return 1;
    s_tp_x2 = s_pinch.cx + d - d / 2;
    s_tp_y2 = s_pinch.cy;
    return 2;
}

typedef struct {
    bool down, long_fired;
    uint32_t t_down, t_poll, t_seen;
    int x, y;
    int lx, ly;
    int sx, sy, n;      /* sum and count of the reports after the first (the tap point) */
    volatile int fingers;          /* 1 or 2 in the last report */
    volatile int x2, y2;           /* the second finger */
    volatile uint32_t gen;         /* bumps whenever the finger count changes (anchors move) */
    bool multi;                    /* two fingers at some point: never a tap or a swipe */
} touch_t;

/* The controller pulls INT low while it has fresh reports. Its registers
 * keep the last report after the finger is gone (the point count does not
 * drop to 0), so a report counts as a touch only while INT is low or pulsed
 * within the last 60 ms, and the touch ends 40 ms after the last such report
 * (one missed report tolerated). This is the C5VRX display's reading, which
 * worked on this board; reading the report whatever INT does (as Seeed's
 * Touch_AXS5106L) left every tap pressed until a timeout. */
static volatile uint32_t s_tp_int_ms;

static volatile uint32_t s_tp_edges;

static void IRAM_ATTR tp_int_isr(void)
{
    s_tp_edges++;
    s_tp_int_ms = millis();
}

/* The app's drag rectangle (shell_drag_area); a touch that starts in it is
 * a drag. */
static int s_drag_x, s_drag_y, s_drag_w, s_drag_h;
static bool s_dragging;

void shell_drag_area(int x, int y, int w, int h)
{
    s_drag_x = x;
    s_drag_y = y;
    s_drag_w = w;
    s_drag_h = h;
    if (w <= 0) s_dragging = false;
}

static bool s_tlog;               /* touchlog: reports and events on USB */
void shell_touch_log(bool on) { s_tlog = on; }

static const char *const k_tev[] = { "NONE", "TAP", "HOLD", "SWIPE_LEFT", "SWIPE_RIGHT", "SWIPE_DOWN", "SWIPE_UP" };

static touch_event_t touch_release_(touch_t *t, int *x, int *y);
static touch_event_t touch_release(touch_t *t, int *x, int *y)
{
    touch_event_t e = touch_release_(t, x, y);
    if (s_tlog)
        Serial.printf("TOUCH up %s at %d,%d (first %d,%d last %d,%d, %d reports) held %lums\n", k_tev[e], *x, *y,
                      t->x, t->y, t->lx, t->ly, t->n + 1, (unsigned long)(millis() - t->t_down));
    return e;
}

static touch_event_t touch_release_(touch_t *t, int *x, int *y)
{
    t->down = false;
    t->fingers = 0;
    t->gen++;
    if (t->long_fired || t->multi) { s_dragging = false; return TOUCH_NONE; }
    /* Where a tap lands: the mean of the reports after the first. The first
     * can be the controller's last report from the touch before (its
     * registers keep it) or the finger still landing, and alone it put taps
     * on the neighbouring tile. */
    if (t->n > 0) {
        *x = (t->sx + t->n / 2) / t->n;
        *y = (t->sy + t->n / 2) / t->n;
    } else {
        *x = t->x;
        *y = t->y;
    }
    int dx = t->lx - t->x, dy = t->ly - t->y;
    if (t->y >= UI_BAR_Y && dy < -55 && -dy > abs(dx)) {
        s_dragging = false;
        return TOUCH_SWIPE_UP;
    }
    if (s_dragging) {                          /* a drag: a tap, or a hold, only if it stayed put */
        s_dragging = false;
        if (abs(dx) >= SHELL_DRAG_TAP || abs(dy) >= SHELL_DRAG_TAP) return TOUCH_NONE;
        return millis() - t->t_down >= LONG_PRESS_MS ? TOUCH_HOLD : TOUCH_TAP;
    }
    /* Decided at the lift, from where it started and where it ended (logged
     * on the board: a finger resting before a slow swipe used to fire a hold
     * and lose the swipe; a long diagonal drag used to be a tap). */
    int ax = abs(dx), ay = abs(dy);
    if (ax < SWIPE_PX && ay < SWIPE_PX)
        return millis() - t->t_down >= LONG_PRESS_MS ? TOUCH_HOLD : TOUCH_TAP;
    if (ax >= ay) return dx > 0 ? TOUCH_SWIPE_RIGHT : TOUCH_SWIPE_LEFT;
    return dy > 0 ? TOUCH_SWIPE_DOWN : TOUCH_NONE;   /* moved far: never a tap */
}

/* Taps, 0.7 s holds and horizontal/vertical swipes. */
static touch_event_t touch_poll(touch_t *t, uint32_t now, int *x, int *y)
{
    if (!s_touch_ok) return TOUCH_NONE;
    bool fake = s_pinch.on;                    /* uipinch: its frames instead of the controller's */
    bool irq = fake || digitalRead(PIN_TP_INT) == LOW || (int32_t)(now - s_tp_int_ms) < 60;
    if (s_tlog) {                              /* once a second: is INT doing anything at all */
        static uint32_t at, edges0;
        if (now - at >= 1000) {
            Serial.printf("TOUCH int=%d edges=%lu\n", digitalRead(PIN_TP_INT), (unsigned long)(s_tp_edges - edges0));
            edges0 = s_tp_edges;
            at = now;
        }
    }
    if (!irq && !t->down) return TOUCH_NONE;
    if (now - t->t_poll < 15u) return TOUCH_NONE;
    t->t_poll = now;

    int tx = 0, ty = 0;
    int r = fake ? pinch_read(&tx, &ty) : irq ? touch_read(&tx, &ty) : 0;   /* no INT: the registers are stale */
    if (s_tlog && (r != 0 || t->down))
        Serial.printf("TOUCH r=%d %d,%d%s int=%d down=%d\n", r, r > 0 ? tx : -1, r > 0 ? ty : -1,
                      r == 2 ? (String(" second ") + s_tp_x2 + "," + s_tp_y2).c_str() : "", irq, t->down);
    if (r <= 0) {
        if (t->down && now - t->t_seen >= 40) return touch_release(t, x, y);
        return TOUCH_NONE;
    }

    if (!t->down) {
        t->down = true;
        t->long_fired = false;
        t->t_down = t->t_seen = now;
        t->x = t->lx = tx;
        t->y = t->ly = ty;
        t->sx = t->sy = t->n = 0;
        t->fingers = r;
        t->multi = r == 2;
        if (r == 2) { t->x2 = s_tp_x2; t->y2 = s_tp_y2; }
        t->gen++;
        s_dragging = s_drag_w > 0 && tx >= s_drag_x && tx < s_drag_x + s_drag_w && ty >= s_drag_y && ty < s_drag_y + s_drag_h;
        return TOUCH_NONE;
    }
    t->t_seen = now;
    if (r != t->fingers) {                        /* a finger landed or lifted: point 1 may be the other finger now */
        t->fingers = r;
        t->gen++;
        if (r == 2) t->multi = true;
    }
    if (r == 2) { t->x2 = s_tp_x2; t->y2 = s_tp_y2; }
    t->lx = tx;
    t->ly = ty;
    t->sx += tx;
    t->sy += ty;
    t->n++;
    /* A hold is decided at the lift, in a drag area (a list, the map) too: a hold goes up a
     * menu, and a finger resting on a list before it scrolls must not. */
    return TOUCH_NONE;
}

/* ---------------------------------------------------------------- toast */
void shell_toast(const char *text, uint16_t color, uint32_t ms)
{
#if defined(RB_DOOM) && RB_DOOM
    app_doom_toast(text, ms);                     /* (a tap on it, in DOOM) */
#endif
    ui_toast(text, color, ms);
}

/* ---------------------------------------------------------------- buzzer */
/* A 3 V passive piezo on PIN_BUZZER, driven by LEDC PWM (50 % duty for the
 * loudest tone). Two sounds: a rising chirp when a scan locks onto video,
 * and proximity beeps whose pitch and rate rise with the carrier level
 * (level_db = (62 - gain) x 1 dB + 10 log10(power / 2), 45 dB = top). */
#define BUZZER_CH       0
#define BUZZER_RANGE_DB 45.0f

typedef struct { uint16_t hz, ms; uint8_t vol; } beep_t;   /* vol: how loud, 1..255; 0 full */
/* A sequence playing (0 Hz = rest, {0,0} ends) moves on by a timer of its own (esp_timer), so each note
 * keeps its time however long the loop is held: a tracker frame (a whole-screen push) holds it about
 * 50 ms, which drew every 10 ms note out to the next pass. Only the timer's task writes the buzzer. */
static const beep_t *volatile s_notes;
static volatile int s_note;
static esp_timer_handle_t s_buzz_timer;
static portMUX_TYPE s_buzz_mux = portMUX_INITIALIZER_UNLOCKED;
static bool s_prox;
static uint32_t s_prox_next;
static void buzzer_step(void *);

/* The boot's timeline (boot_chime_core.h): the [BOOT] line and `boot` say it. The chime's first note
 * is stamped by the buzzer's timer as it writes it. */
static boot_times_t s_boot;
static const beep_t *volatile s_chimeFirst;
static int64_t s_chimeEnd;                  /* when the chime is over: the running mode's own sounds from then on */
static bool s_chimeOn;                      /* it plays: they wait (buzzer_update) */
static volatile bool s_booting;             /* shell.h: shell_booting */
bool shell_booting(void) { return s_booting; }

static void buzzer_init(void)
{
    ledcSetup(BUZZER_CH, 2000, 10);
    ledcAttachPin(PIN_BUZZER, BUZZER_CH);
    ledcWrite(BUZZER_CH, 0);
    rb_buzz_load();   /* the BUZZER switch as saved, before any sound */
    esp_timer_create_args_t a = {};
    a.callback = buzzer_step;
    a.name = "buzzer";
    esp_timer_create(&a, &s_buzz_timer);
}

/* A tone at hz, as loud as vol (0 full): quieter is a narrower pulse, its fundamental following
 * sin(pi x duty), so duty = asin(vol / 255) / pi of the period (half of it: full). The tracker's pulse
 * swells and its ping rings down this way, a note each 10 to 30 ms.
 *
 * Written by rb_buzz_note (lib/oui_mesh/src/rb_buzz.h), the gate every sound of the piezo goes through:
 * nothing while the BUZZER switch is muted. From silence, or after a mode set the channel up its own way
 * (mode_detector.cpp and the rest drive it too, their own resolution and pitch), the timer is set up
 * afresh; while a tone sounds, a new pitch only changes its divider (a fresh set-up resets the timer,
 * cutting the waveform short at every note, a rasp under a tone that changes every 10 ms). The pin is
 * put back on the channel if a mode let go of it (as it stops: mode_manager.cpp releaseRadios). */
static_assert(PIN_BUZZER == RB_BUZZ_PIN && BUZZER_CH == RB_BUZZ_CH, "the gate's pin and channel are the shell's");

static void buzzer_tone(uint16_t hz, uint8_t vol = 0)
{
    rb_buzz_note(hz, vol ? (uint16_t)(asinf((float)vol / 255.0f) / 3.14159265f * 1024.0f + 0.5f) : 512u);
}

/* The timer's next step at us from now (a little at least). */
static void buzzer_arm(uint64_t us)
{
    if (us < 50) us = 50;
    esp_timer_stop(s_buzz_timer);
    if (esp_timer_start_once(s_buzz_timer, us) != ESP_OK) {   /* armed meanwhile by the timer's own task */
        esp_timer_stop(s_buzz_timer);
        esp_timer_start_once(s_buzz_timer, us);
    }
}

/* A run of tones (shell_tones: the sound key's frames), each step at its own time from the run's
 * start. Set by the caller only while no run is on; the timer's task reads it. */
#define TONES_MAX 96
static struct {
    uint16_t hz[TONES_MAX];
    int n;
    int64_t t0;
    uint32_t step_us;
} s_run;
static volatile bool s_runOn, s_runCut;

/* A run holds the buzzer till its timer ends it, as its last step is due. One that outlived its own
 * length (its timer lost: never seen, but every beep after it would be dropped) is over. */
static bool run_holds(void)
{
    if (!__atomic_load_n(&s_runOn, __ATOMIC_ACQUIRE)) return false;   /* (s_run as shell_tones set it) */
    if (esp_timer_get_time() < s_run.t0 + (int64_t)s_run.n * s_run.step_us + 200000) return true;
    s_runOn = false;
    return false;
}

static void buzzer_play(const beep_t *notes)
{
    if (s_booting) return;     /* behind the boot clip: silent */
    if (run_holds()) return;   /* a run holds the buzzer: a beep meanwhile is dropped */
    portENTER_CRITICAL(&s_buzz_mux);
    s_notes = notes;
    s_note = -1;
    portEXIT_CRITICAL(&s_buzz_mux);
    buzzer_arm(0);   /* its first note from the timer's task, as every note */
}

/* The motion tracker's beat (tracker_core.h), on the same timer while a tracker is on view: a knock every
 * TRACKER_KNOCK_US from its start; while someone is there, the contact tone every TRACKER_TONE_US from the
 * knock after they came; when they go, the tone sounding plays out and no more start. A sequence (any
 * other beep) comes first; the beat carries on after it. */
static struct {
    bool on, contact, audible;
    uint16_t hz;               /* the tone's pitch now */
    uint32_t every_us;         /* how often the tone comes now (by how close they are) */
    int64_t k0;                /* its first knock (esp_timer us) */
    int64_t t_cur, t_next;     /* the tone sounding's start, the next's; < 0: none */
    uint16_t t_hz;             /* the tone sounding's pitch, held from its start */
    int64_t t_stop;            /* no tone starts from here (they went) */
    uint32_t gen;              /* moved on as they come or go: a step's round, older, is not kept */
    int64_t fed;               /* when the tracker last said who is there (shell_tracker_contact) */
} s_trk;
/* The tracker says who is there every frame; with nothing from it this long (its frames held up), they count
 * as gone: the tone sounding plays out and no more start until it says again (never a tone for someone gone
 * on its last word: the user's "i walked away and the alien one kept on beeping") */
#define TRACKER_FEED_US 500000
static uint16_t s_trk_hz;      /* what it plays now: the buzzer written only on a change */
static uint8_t s_trk_vol;
static uint32_t s_trk_ep;      /* the BUZZER switch's epoch it was written in (rb_buzz_epoch) */
static int64_t s_trk_kicked;   /* the knock the motor last kicked with (its count from k0) */

static void tracker_step(void)
{
    int64_t t0 = esp_timer_get_time();
    portENTER_CRITICAL(&s_buzz_mux);
    if (s_trk.on && s_trk.contact && t0 - s_trk.fed > (int64_t)TRACKER_FEED_US) {
        s_trk.contact = false;                       /* nothing said: gone, from when it last said */
        s_trk.t_stop = s_trk.fed + (int64_t)TRACKER_FEED_US;
        s_trk.gen++;
    }
    bool on = s_trk.on, audible = s_trk.audible;
    uint16_t thz = s_trk.hz;
    uint32_t every = s_trk.every_us, gen = s_trk.gen;
    int64_t k0 = s_trk.k0, t_cur = s_trk.t_cur, t_next = s_trk.t_next, t_stop = s_trk.t_stop;
    uint16_t t_hz = s_trk.t_hz;
    portEXIT_CRITICAL(&s_buzz_mux);
    if (!on) {
        if (s_trk_hz) buzzer_tone(0);
        s_trk_hz = 0;
        return;
    }
    int64_t now = esp_timer_get_time();
    if (now < k0) now = k0;
    uint16_t hz;
    uint8_t vol;
    uint32_t since_k;
    int64_t next;
    tracker_beat(now, k0, &t_cur, &t_next, &t_hz, every, t_stop, thz, &hz, &vol, &since_k, &next);
    portENTER_CRITICAL(&s_buzz_mux);
    if (s_trk.gen == gen) {   /* the round moved on, unless they came or went meanwhile */
        s_trk.t_cur = t_cur;
        s_trk.t_next = t_next;
        s_trk.t_hz = t_hz;
    }
    portEXIT_CRITICAL(&s_buzz_mux);
    /* the motor kicks with each knock as it starts (the user: yes), at SETTINGS > VIBRATE's level, none
     * while OFF; only the production board has the motor */
    int64_t kn = (now - k0) / TRACKER_KNOCK_US;
    if (since_k < 2000 && kn != s_trk_kicked) {
        static const uint16_t k_kick[] = { 45 };
        haptic_play(k_kick, 1);
        s_trk_kicked = kn;
    }
    if (!audible || !rb_buzz_on() || piezo_voice_busy()) hz = 0;   /* muted, or a voice over TALK: the beat keeps its time, silent */
    uint32_t ep = rb_buzz_epoch();           /* the switch moved: written again, whatever it plays */
    if (hz != s_trk_hz || (hz && vol != s_trk_vol) || ep != s_trk_ep) {
        buzzer_tone(hz, vol);
        s_trk_hz = hz;
        s_trk_vol = vol;
        s_trk_ep = ep;
    }
    esp_timer_start_once(s_buzz_timer, (uint64_t)(next - now) < 50 ? 50 : (uint64_t)(next - now));
}

/* The run's step due now, and the timer set for the next one's time; false once it is over. A mode
 * beeping meanwhile (its own pitch, its own resolution, the pin let go) is put right at the next step:
 * buzzer_tone starts afresh when the timer is not at the pitch it set, and takes the pin back. */
static bool run_step(void)
{
    int64_t now = esp_timer_get_time();
    int i = now < s_run.t0 ? 0 : (int)((now - s_run.t0) / s_run.step_us);
    if (i >= s_run.n || s_runCut) {
        buzzer_tone(0);
        s_runOn = false;
        return false;
    }
    buzzer_tone(s_run.hz[i]);
    int64_t next = s_run.t0 + (int64_t)(i + 1) * s_run.step_us - now;
    esp_timer_start_once(s_buzz_timer, next < 50 ? 50 : (uint64_t)next);
    return true;
}

bool shell_tones(const uint16_t *hz, int n, uint16_t step_ms)
{
    if (run_holds() || n <= 0 || n > TONES_MAX || !step_ms) return false;
    memcpy(s_run.hz, hz, (size_t)n * sizeof hz[0]);
    s_run.n = n;
    s_run.step_us = (uint32_t)step_ms * 1000u;
    portENTER_CRITICAL(&s_buzz_mux);
    s_notes = NULL;        /* a beep playing gives way */
    portEXIT_CRITICAL(&s_buzz_mux);
    s_run.t0 = esp_timer_get_time() + 1000;
    s_runCut = false;
    __atomic_store_n(&s_runOn, true, __ATOMIC_RELEASE);   /* after s_run: run_holds reads it from any task */
    buzzer_arm(1000);
    return true;
}

bool shell_tones_busy(void) { return run_holds(); }
bool shell_sounding(void) { return s_notes != NULL || s_runOn; }

void shell_tones_stop(void)
{
    if (!s_runOn) return;
    s_runCut = true;
    buzzer_arm(50);   /* the timer's task ends it (a higher priority, the other core): a moment's wait */
    for (int i = 0; i < 50 && s_runOn; ++i) delayMicroseconds(100);
}

/* The timer's task: a run's next step, else the sequence's next note, else the tracker's beat. */
static void buzzer_step(void *)
{
    if (s_runOn) {
        if (run_step()) return;
        s_trk_hz = 0;      /* (the run's last tone is off now: the beat starts afresh) */
    }
    const beep_t *n = NULL;
    bool ended = false;
    portENTER_CRITICAL(&s_buzz_mux);
    if (s_notes) {
        n = &s_notes[++s_note];
        if (n->ms == 0) {
            s_notes = NULL;
            ended = true;
        }
    }
    portEXIT_CRITICAL(&s_buzz_mux);
    if (n && !ended) {
        buzzer_tone(n->hz, n->vol);
        if (n == s_chimeFirst) {   /* the boot chime's first note: the [BOOT] line */
            s_boot.note = esp_timer_get_time();
            s_boot.note_on = rb_buzz_on();
            s_chimeFirst = NULL;
        }
        esp_timer_start_once(s_buzz_timer, (uint64_t)n->ms * 1000u);
        return;
    }
    if (ended) {
        buzzer_tone(0);
        s_trk_hz = 0;
    }
    tracker_step();
}

void shell_tracker_sound(bool on)
{
    bool kick;
    portENTER_CRITICAL(&s_buzz_mux);
    kick = on != s_trk.on && !s_notes;   /* a sequence playing: the beat starts or stops after it */
    if (on && !s_trk.on) {
        s_trk.k0 = esp_timer_get_time();
        s_trk_kicked = -1;
        s_trk.t_cur = s_trk.t_next = -1;
        s_trk.t_stop = INT64_MAX;
        s_trk.every_us = TRACKER_TONE_US;
        s_trk.contact = false;
        s_trk.fed = s_trk.k0;
        s_trk.gen++;
    }
    s_trk.on = on;
    portEXIT_CRITICAL(&s_buzz_mux);
    if (kick) buzzer_arm(0);
}

void shell_tracker_contact(bool contact, uint16_t tone_hz, uint32_t every_us, bool audible)
{
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_buzz_mux);
    if (s_trk.on) {
        s_trk.fed = now;
        s_trk.audible = audible;
        s_trk.hz = tone_hz;
        s_trk.every_us = every_us;
        if (contact && !s_trk.contact) {   /* they came: the tone's round from the next knock */
            int64_t n = (now - s_trk.k0) / TRACKER_KNOCK_US + 1;
            s_trk.t_next = s_trk.k0 + n * TRACKER_KNOCK_US;
            s_trk.t_cur = -1;
            s_trk.t_stop = INT64_MAX;
            s_trk.gen++;
        } else if (!contact && s_trk.contact) {
            s_trk.t_stop = now;            /* they went: the tone sounding plays out */
            s_trk.gen++;
        }
        s_trk.contact = contact;
    }
    portEXIT_CRITICAL(&s_buzz_mux);
}

uint32_t shell_tracker_since_knock_ms(void)
{
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_buzz_mux);
    bool on = s_trk.on;
    int64_t k0 = s_trk.k0;
    portEXIT_CRITICAL(&s_buzz_mux);
    if (!on || now < k0) return 0;
    return (uint32_t)(((now - k0) % TRACKER_KNOCK_US) / 1000);
}

void shell_font_aa(const uint8_t **px, const uint32_t **off, int *smin, int *smax)
{
    *px = font_aa_px;
    *off = font_aa_off;
    *smin = FONT_AA_SMIN;
    *smax = FONT_AA_SMAX;
}

/* The notices below sit by the piezo's 4 kHz resonance (rb_buzz.h RB_PIEZO_HZ), where the same drive
 * is loudest. The user, 2026-12-09: "notifications have to be louder". Each tune as it was, moved up. */

/* An alert: its notes, and the motor in step with them, on with each note and off with each rest
 * (the user, 2026-12-09: "vibration needs to be happening with alerts at same pace across the board").
 * Notes back to back (a swell) are one pulse; a rest under 30 ms is too short for the motor to stop
 * in, so it joins its neighbours; past haptic_alert's 8 steps the rest is left to the sound. The
 * motor plays with BUZZER muted (the point of it), and not with VIBRATE OFF (haptic_alert). */
static void alert_play(const beep_t *k)
{
    buzzer_play(k);
    uint16_t ms[8];
    int n = 0;
    for (const beep_t *b = k; b->ms; ++b) {
        bool on = b->hz != 0, cur = n % 2 == 0;         /* even steps are on, odd off */
        if (!n && !on) continue;                         /* a rest first: nothing to wait for */
        if (on == cur && n) {
            ms[n - 1] = (uint16_t)(ms[n - 1] + b->ms);
            continue;
        }
        if (!on && b->ms < 30 && b[1].ms && b[1].hz) {   /* a short rest: the pulse runs on through it */
            ms[n - 1] = (uint16_t)(ms[n - 1] + b->ms);
            continue;
        }
        if (n == 8) break;
        ms[n++] = b->ms;
    }
    if (n && n % 2 == 0) --n;                            /* never end on a rest */
    if (n) haptic_alert(ms, n);
}

/* A scan locked onto video: a fifth up, 2.8 then 4.2 kHz (an octave over the 1.4 and 2.1 it was). */
void shell_chirp_lock(void)
{
    static const beep_t k_lock[] = { { 2800, 70 }, { 0, 20 }, { 4200, 90 }, { 0, 0 } };
    alert_play(k_lock);
}

/* A fleet key given or taken by sound (skey_link.cpp): four rising notes, C7 F7 A7 and a held C8 on
 * the resonance (a fourth over the G6 C7 E7 G7 it was), a note every 160 ms, in step with the lights'
 * four green flashes and the motor, on with each note and off between (feedback_core.c fb_key_end). */
void shell_chime_key(void)
{
    static const beep_t k_key[] = {
        { 2093, 100 }, { 0, 60 }, { 2794, 100 }, { 0, 60 }, { 3520, 100 }, { 0, 60 }, { 4186, 260 }, { 0, 0 },
    };
    alert_play(k_key);
}

/* FREEDRIVER found a network whose internet works: three rising notes, E7 A7 and a held C8 on the
 * resonance, a note every 160 ms, in step with the lights' three green flashes and the motor, on with each
 * note and off between (feedback_core.c fb_net_find). */
void shell_chime_net(void)
{
    static const beep_t k_net[] = { { 2637, 100 }, { 0, 60 }, { 3520, 100 }, { 0, 60 }, { 4186, 220 }, { 0, 0 } };
    alert_play(k_net);
}

/* The detection sounds, as AXE-OFF has them (det_sound_core.h), moved up to the piezo's loud band.
 * Caught: a fast rising arpeggio, C7 E7 G7 C8, a threat (a police body cam, an ALPR camera, a drone)
 * on up to E8. Still there: a lub-dub, high and short then lower and longer (C8 then G7). Lost: a
 * falling octave, C8 then a longer C7. */
void shell_sound_arrive(bool threat)
{
    static const beep_t k_arrive[] = {
        { 2093, 55 }, { 0, 25 }, { 2637, 55 }, { 0, 25 }, { 3136, 55 }, { 0, 25 }, { 4186, 80 }, { 0, 0 },
    };
    static const beep_t k_threat[] = {
        { 2093, 55 }, { 0, 25 }, { 2637, 55 }, { 0, 25 }, { 3136, 55 }, { 0, 25 }, { 4186, 55 }, { 0, 25 },
        { 5274, 90 }, { 0, 0 },
    };
    alert_play(threat ? k_threat : k_arrive);
}

void shell_sound_beat(void)
{
    static const beep_t k_beat[] = { { 4186, 50 }, { 0, 40 }, { 3136, 95 }, { 0, 0 } };
    alert_play(k_beat);
}

void shell_sound_lost(void)
{
    static const beep_t k_lost[] = { { 4186, 140 }, { 0, 70 }, { 2093, 260 }, { 0, 0 } };
    alert_play(k_lost);
}

/* On it (fox_hunt.cpp): two notes a fourth apart, G7 then C8 on the resonance (an octave over the G6
 * and C7 it was), each swelling in to full and ringing down (vol: buzzer_tone), a third of a second in
 * all. A chime, not a beep: no hard edge on either note. */
void shell_chime_on_it(void)
{
    static const beep_t k_on_it[] = {
        { 3136, 12, 100 }, { 3136, 60, 255 }, { 3136, 25, 150 }, { 3136, 25, 75 }, { 0, 25 },
        { 4186, 12, 100 }, { 4186, 80, 255 }, { 4186, 30, 170 }, { 4186, 30, 100 }, { 4186, 30, 50 },
        { 0, 0 },
    };
    alert_play(k_on_it);
}

/* The first screen on the panel (boot_show): three notes rising to the resonance, a major arpeggio, the
 * motor on with each note and off between (haptic_boot_chime plays the same table), both at once.
 * BUZZER mutes the notes as every note; VIBRATE OFF stops only the motor. A mode already running is held
 * silent until it is over (buzzer_update), so nothing cuts into it. */
static void shell_chime_boot(void)
{
    static beep_t k[BOOT_CHIME_STEPS + 1];
    uint16_t hz[BOOT_CHIME_NOTES];
    boot_chime_notes(RB_PIEZO_HZ, hz);
    for (int i = 0; i < BOOT_CHIME_STEPS; ++i) k[i] = { (uint16_t)(i % 2 ? 0 : hz[i / 2]), boot_chime_ms[i], 0 };
    k[BOOT_CHIME_STEPS] = { 0, 0, 0 };
    s_chimeFirst = &k[0];
    s_chimeEnd = esp_timer_get_time() + (int64_t)boot_chime_total_ms() * 1000;
    s_chimeOn = true;
    buzzer_play(k);                                /* its first note from the buzzer's timer, 50 us on */
    if (haptic_boot_chime()) s_boot.pulse = esp_timer_get_time();
}

/* The boot's timeline in one line (boot_chime_core.h): the clip, the menu's draw, the chime, and
 * anything from the piezo or the motor before it. */
static void boot_line(char *b, size_t n)
{
    boot_times_t t = s_boot;
    t.first_note = rb_buzz_first_note_us();
    t.first_motor = haptic_first_on_us();
    haptic_pin_first(&t.pin, &t.pin_pull);
    boot_report(b, n, &t);
}

/* `boot`: the boot's timeline again (said once as a [BOOT] line after the first screen), and each step that
 * held the loop in the first minute (loop_prof.h). Reads only. */
bool shell_boot_console(const String &verb, const String &rest)
{
    if (verb != "boot") return false;
    (void)rest;
    char b[480];
    boot_line(b, sizeof b);
    const loop_slow_t *sl = nullptr;
    const int n = loop_prof_slow(&sl);
    for (int i = 0; i < n; ++i)
        Serial.printf("[BOOT] the loop was held %lu ms at %.2f s: %s\n", (unsigned long)sl[i].ms, sl[i].at / 1000.0, sl[i].what);
    Serial.printf("OK boot %s\n", b);
    return true;
}

void shell_beep(uint16_t hz, uint16_t ms)
{
    static beep_t one[2];
    one[0].hz = hz;
    one[0].ms = ms;
    one[1].hz = 0;
    one[1].ms = 0;
    buzzer_play(one);
}

bool shell_proximity(void) { return s_prox; }

void shell_set_proximity(bool on)
{
    s_prox = on;
    s_prox_next = millis();
    shell_beep(on ? 1800 : 900, 50);
}

/* Carrier level of the locked channel, 0..1 (see above); <0 without video. */
static float proximity_strength(void)
{
    if (!shell_have_info || shell_info[LINK_INFO_ROWS] == 0 || (shell_info[LINK_INFO_FLAGS] & LINK_F_SCANNING))
        return -1.0f;
    float power = (float)shell_info[LINK_INFO_POWER];
    if (power < 3.0f) return -1.0f;
    float level = (62.0f - (float)shell_info[LINK_INFO_GAIN]) + 10.0f * log10f(power / 2.0f);
    float st = level / BUZZER_RANGE_DB;
    return st < 0.0f ? 0.0f : st > 1.0f ? 1.0f : st;
}

float shell_signal_level(void) { return proximity_strength(); }

static void buzzer_update(uint32_t now)
{
    if (s_chimeOn && esp_timer_get_time() >= s_chimeEnd) {   /* the boot chime has played out whole: the mode's sounds */
        s_chimeOn = false;
        rb_buzz_modes_hold(false);
    }
    if (s_notes) return;   /* a sequence playing: its own timer moves it on (buzzer_step) */
    if (!s_prox || (int32_t)(now - s_prox_next) < 0) return;
    if (piezo_voice_busy()) return;   /* a voice over TALK: these beeps have no end, so they wait for its */
    float st = proximity_strength();
    if (st < 0.0f) {
        s_prox_next = now + 200;
        return;
    }
    /* 2 kHz every 700 ms far off, up to the piezo's 4 kHz resonance every 80 ms touching: louder too
     * as it closes in (it was 600 Hz to 3 kHz) */
    static beep_t beep[] = { { 0, 35 }, { 0, 0 } };
    beep[0].hz = (uint16_t)(2000.0f + 2000.0f * st);
    alert_play(beep);                       /* the motor ticks with it */
    s_prox_next = now + (uint32_t)(700.0f - 620.0f * st);
}

/* ----------------------------------------------------------------- link */
#define LINK_UART UART_NUM_1
#define LINK_RING 65536                         /* the UART driver's receive buffer */

/* The picture: shell_fb is the newest whole frame (the FPV screen and SDR's WATCH show it); the
 * link's rows go into a second buffer that trades places with it when its frame is whole, and every
 * INFO waits its turn for the FPV screen (link_frame_core.h): a pass takes in all the link brought,
 * which can be several frames. */
uint16_t *shell_fb;
static lf_t s_lf;
uint8_t shell_info[LINK_INFO_LEN];
bool shell_have_info;
uint32_t shell_info_ms;
uint32_t shell_last_frame_ms;
uint32_t shell_last_good_ms;
uint32_t shell_link_heard_ms;
uint32_t shell_link_errors;

static link_parser_t s_parser;
static uint32_t s_crcBefore;                    /* bad packets counted before the parser last started afresh */

static void parser_restart(void)                /* the parser afresh (a new rate, a divert), its count kept */
{
    s_crcBefore += s_parser.crc_errors;
    link_parser_init(&s_parser);
}
static int s_baud_idx;
static const uint32_t k_bauds[2] = { 4000000u, 5000000u };
static uint32_t s_bytes, s_last_byte_ms, s_rows_total, s_bad_rows;
static uint32_t s_ringMax, s_ringFull;          /* the receive buffer's most at a pass's start, and the passes
                                                   that found it nearly full (shell_link_stats) */

static shell_link_sink_t s_sink;                /* the link handed over (shell_link_divert) */
static volatile bool s_selfRead;                /* ... and read by its owner's own task (shell_link_self_read) */

void shell_link_command(uint8_t cmd, uint8_t arg)
{
#if SERIAL_STATUS
    Serial.printf("[CMD] %u arg %u\n", (unsigned)cmd, (unsigned)arg);
#endif
    if (s_sink) return;
    uint8_t pkt[LINK_OVERHEAD];
    int n = link_packet(pkt, LINK_T_CMD, cmd, arg, NULL, 0);
    uart_write_bytes(LINK_UART, (const char *)pkt, (size_t)n);
}

void shell_link_send(uint8_t type, uint8_t a, uint8_t b, const uint8_t *payload, int len)
{
    uint8_t pkt[LINK_PKT_MAX];
    if (s_sink || len < 0 || len > LINK_PAYLOAD_MAX) return;
    int n = link_packet(pkt, type, a, b, payload, len);
    uart_write_bytes(LINK_UART, (const char *)pkt, (size_t)n);
}

void shell_link_divert(shell_link_sink_t sink, uint32_t baud)
{
    s_selfRead = false;
    uart_wait_tx_done(LINK_UART, pdMS_TO_TICKS(50));
    s_sink = sink;
    uart_set_baudrate(LINK_UART, sink ? baud : k_bauds[s_baud_idx]);
    uart_flush_input(LINK_UART);
    parser_restart();
    shell_last_good_ms = millis();              /* the baud follower judges the link afresh */
    shell_link_heard_ms = shell_last_good_ms;   /* and the C5's silence counts from now */
}

bool shell_link_diverted(void) { return s_sink != NULL; }

static uint32_t s_rateHoldUntil;               /* 0: no hold */

void shell_link_hold_rate(uint32_t ms)
{
    uint32_t until = (millis() + ms) | 1;
    if (!s_rateHoldUntil || (int32_t)(until - s_rateHoldUntil) > 0) s_rateHoldUntil = until;
}

void shell_link_raw(const uint8_t *data, int n)
{
    if (s_sink && n > 0) uart_write_bytes(LINK_UART, (const char *)data, (size_t)n);
}

void shell_link_self_read(bool on) { s_selfRead = on && s_sink; }

/* What the link has now, up to n bytes: at once when some wait, else the first to come within wait_ms.
 * Never waits for n: uart_read_bytes waits up to its timeout for each piece the driver hands it, so with
 * bytes coming more often than that (a thermal camera's 31 frames a second, the scanner's lines) a read
 * of 4 KB "within 5 ms" took as long as 4 KB took to come, about 135 ms. */
static int link_take(uint8_t *buf, int n, uint32_t wait_ms)
{
    if (!buf || n <= 0) return 0;
    size_t avail = 0;
    int k = 0;
    if (uart_get_buffered_data_len(LINK_UART, &avail) != ESP_OK || !avail) {
        k = uart_read_bytes(LINK_UART, buf, 1, pdMS_TO_TICKS(wait_ms));   /* the first byte, or the wait out */
        if (k <= 0) return 0;
        if (uart_get_buffered_data_len(LINK_UART, &avail) != ESP_OK) avail = 0;
    }
    if (avail && k < n) {                       /* the rest of what is there, without waiting for more */
        int m = uart_read_bytes(LINK_UART, buf + k, avail < (size_t)(n - k) ? avail : (size_t)(n - k), 0);
        if (m > 0) k += m;
    }
    return k;
}

int shell_link_read(uint8_t *buf, int n, uint32_t wait_ms)
{
    int k = link_take(buf, n, wait_ms);
    if (k <= 0) return 0;
    s_bytes += (uint32_t)k;
    s_last_byte_ms = millis();
    return k;
}

uint32_t shell_link_crc_errors(void) { return s_crcBefore + s_parser.crc_errors; }

static void (*s_linkHook)(void);               /* shell_link_hook */

void shell_link_hook(void (*fn)(void)) { s_linkHook = fn; }

bool shell_info_fresh(void) { return lf_info_next(&s_lf, millis(), shell_info); }

void shell_link_stats(shell_link_stats_t *o)
{
    o->bytes = s_bytes;
    o->crc_errors = shell_link_crc_errors();
    o->bad_rows = s_bad_rows;
    o->rows = s_rows_total;
    o->frames = s_lf.frames;
    o->ring_most = s_ringMax;
    o->ring_full = s_ringFull;
    s_ringMax = 0;
}

static bool s_readOne;                          /* `fpv linkread one`: as before, for a bench A/B */
void shell_link_read_one(bool on) { s_readOne = on; }
bool shell_link_reading_one(void) { return s_readOne; }

bool shell_frame_fresh(void) { return lf_frame_fresh(&s_lf); }

uint8_t shell_picture_mode(void)
{
    return shell_have_info ? (uint8_t)((shell_info[LINK_INFO_FLAGS] >> LINK_F_MODE_SHIFT) & 3u) : LINK_MODE_AUTO;
}

int shell_tuned_channel(void)
{
    return shell_have_info && shell_info[LINK_INFO_CHANNEL] < 48 ? shell_info[LINK_INFO_CHANNEL] : -1;
}

unsigned shell_info_mhz(void)
{
    return shell_have_info ? (unsigned)(shell_info[LINK_INFO_MHZ] | (shell_info[LINK_INFO_MHZ + 1] << 8)) : 0u;
}

void shell_channel_text(char *out, size_t n)
{
    char name[3];
    link_channel_name(shell_have_info ? shell_info[LINK_INFO_CHANNEL] : 0xffu, name);
    snprintf(out, n, "%s %u", name, shell_info_mhz());
}

/* Nominal frequency of a channel, for the map before the sweep reaches it.
 * The receiver's own table (rf.c) is the reference. */
unsigned shell_channel_nominal_mhz(int idx)
{
    static const uint16_t k_mhz[48] = {
        5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917,   /* R */
        5865, 5845, 5825, 5805, 5785, 5765, 5745, 5725,   /* A */
        5733, 5752, 5771, 5790, 5809, 5828, 5847, 5866,   /* B */
        5705, 5685, 5665, 5645, 5885, 5905, 5925, 5945,   /* E */
        5740, 5760, 5780, 5800, 5820, 5840, 5860, 5880,   /* F */
        5362, 5399, 5436, 5473, 5510, 5547, 5584, 5621,   /* L */
    };
    return idx >= 0 && idx < 48 ? k_mhz[idx] : 0u;
}

const char *shell_error_text(uint8_t e)
{
    switch (e) {
    case LINK_E_NONE: return "OK";
    case LINK_E_NO_HSYNC: return "NO SYNC";
    case LINK_E_NO_VSYNC: return "NO VSYNC";
    case LINK_E_LOST: return "LOST";
    case LINK_E_TIMEOUT: return "TIMEOUT";
    case LINK_E_LOST_VSYNC: return "V LOST";
    case LINK_E_OFF_CARRIER: return "OFF CH";
    default: return "ERROR";
    }
}

static void link_init(void)
{
    uart_config_t cfg = {};
    cfg.baud_rate = (int)k_bauds[s_baud_idx];
    cfg.data_bits = UART_DATA_8_BITS;
    cfg.parity = UART_PARITY_DISABLE;
    cfg.stop_bits = UART_STOP_BITS_1;
    cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    cfg.source_clk = UART_SCLK_APB;
    ESP_ERROR_CHECK(uart_driver_install(LINK_UART, LINK_RING, 2048, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(LINK_UART, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(LINK_UART, PIN_LINK_TX, PIN_LINK_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    uart_set_rx_timeout(LINK_UART, 2);
    /* The receive FIFO (128 bytes) handed to the driver at 64, not its 120: at 5 Mbaud a byte is 2 us, and 8
     * left over gave its interrupt 16 us before bytes were lost (a piece of a thermal frame, a row of video:
     * a bad CRC, the frame given up); 64 give it 128 us, for twice the interrupts, each half the bytes. */
    uart_set_rx_full_threshold(LINK_UART, 64);
    link_parser_init(&s_parser);
}

/* Rows land in the frame coming in, which becomes shell_fb when it is whole; the video app
 * draws it when it sees shell_frame_fresh(). INFO processing (sweep tracking, toasts, lock
 * chirp) is the video app's job: it takes each INFO in turn from shell_info_fresh(). */
void shell_link_line(uint8_t kind, const char *text, int len);
void shell_link_ota_ack(uint8_t a, uint8_t b, const uint8_t *p, int len);

static void on_packet(void *ctx, uint8_t type, uint8_t a, uint8_t b, const uint8_t *p, int len)
{
    (void)ctx;
    shell_last_good_ms = shell_link_heard_ms = millis();
    fpv_on_packet(type, a, b, p, len);           /* the phone app's passthrough */
    if (type == LINK_T_ROW) {
        if (b >= IMG_H) return;
        const uint32_t done = s_lf.frames;
        uint16_t *dst = lf_row_place(&s_lf, a, b, millis());   /* a new frame: the last one is whole (its INFO lost) */
        if (s_lf.frames != done) {
            shell_fb = s_lf.shown;
            shell_last_frame_ms = s_lf.frame_ms;
        }
        if (!dst) return;
        static uint8_t px[LINK_W];
        if (!link_row_decode(p, len, px)) {
            s_bad_rows++;
            return;
        }
        for (int x = 0; x < IMG_W; ++x) dst[x] = s_gray[px[x]];
        for (int x = 1; x < IMG_W; x += 4) s_hist[px[x]]++;
        s_hist_n += IMG_W / 4;
        lf_row_done(&s_lf, b);
        s_rows_total++;
        return;
    }
    if (type == LINK_T_LINE) {
        shell_link_line(a, (const char *)p, len);
        return;
    }
    if (type == LINK_T_TALK) {                   /* TALK's radio: what the C5 heard, its state (talk.cpp) */
        shell_link_talk(a, b, p, len);
        return;
    }
    if (type == LINK_T_OTA_ACK) {
        shell_link_ota_ack(a, b, p, len);
        return;
    }
    if (type != LINK_T_INFO || len < LINK_INFO_LEN) return;
    memcpy(shell_info, p, LINK_INFO_LEN);       /* the newest, for everyone at once */
    shell_have_info = true;
    shell_info_ms = millis();
    if (lf_info(&s_lf, p, shell_info_ms)) {     /* and in turn for the FPV screen; it closes the frame */
        shell_fb = s_lf.shown;
        shell_last_frame_ms = s_lf.frame_ms;
        levels_update();                        /* for the next frame's rows */
    }
    fpv_on_info();                              /* lock lines for the app */
}

#if defined(RB_DOOM) && RB_DOOM
static struct { uint8_t *buf; int n; } s_look;  /* the loop's own buffer for the link (shell_run) */
void shell_link_look(void)
{
    const int n = s_sink ? 0 : link_take(s_look.buf, s_look.n, 0);
    if (n <= 0) return;
    s_bytes += (uint32_t)n;
    s_last_byte_ms = millis();
    link_parser_feed(&s_parser, s_look.buf, n, on_packet, NULL);
}
#endif

/* -------------------------------------------------------------- launcher */
/* The home screen itself is launcher.cpp; the shell only switches between
 * it and the apps. */
static const App *s_active;              /* NULL = the launcher */
static bool s_keypad;                    /* shell_keypad: no double tap while a keypad is up */

bool shell_at_home(void) { return s_active == NULL; }

int shell_active_app(void)
{
    for (int i = 0; i < APP_COUNT; ++i)
        if (k_apps[i] == s_active) return i;
    return -1;
}
void shell_keypad(bool on) { if (!s_glassDrawing) s_keypad = on; }

static uint32_t s_screenSeq;
uint32_t shell_screen_seq(void) { return s_screenSeq; }

/* A screen opening: the bottom bar is up and has no page dots until the screen gives it its own
 * (ui_bar.h). */
static void bar_fresh(void)
{
    ui_bar_show(true);
    ui_bar_dots(0, 0);
}

extern void menu_glass_exchange(bool reset);
extern int dash_glass_view(int);
extern const char *blue_glass_view(const char *);
#define GLASS_ID(id, title, desc) #id,
static const char *const glassIds[] = { APP_LIST(GLASS_ID) };
#undef GLASS_ID
static void glass_id(const App *app, char *out, size_t size) {
    *out = 0;
    for (int i=0; i<APP_COUNT; ++i) if (app == k_apps[i]) {
        if (i == APP_IDX_dash) snprintf(out,size,"dash/%d",dash_glass_view(-1));
        else if (i == APP_IDX_blue) snprintf(out,size,"blue/%s",blue_glass_view(nullptr));
        else strlcpy(out,glassIds[i],size);
        return;
    }
}
static const App *glass_lookup(const char *id) {
    // Only reopen views. Never auto-enter a transmitter, key exchange or hardware action.
    if (!strcmp(id,"detections") && s_active != k_apps[APP_IDX_dash]) {
        dash_glass_view(DV_ALERTS);
        return k_apps[APP_IDX_dash];
    }
    if (!strncmp(id,"dash/",5) && s_active != k_apps[APP_IDX_dash]) {
        dash_glass_view(atoi(id+5)); return k_apps[APP_IDX_dash];
    }
    if (!strncmp(id,"blue/",5) && s_active != k_apps[APP_IDX_blue]) {
        blue_glass_view(id+5); return k_apps[APP_IDX_blue];
    }
    for (int i : {APP_IDX_live, APP_IDX_video, APP_IDX_mesh, APP_IDX_settings, APP_IDX_about,
                  APP_IDX_wardrive, APP_IDX_sensors, APP_IDX_sdr, APP_IDX_ai,
                  APP_IDX_presence, APP_IDX_capture})
        if (!strcmp(id,glassIds[i])) return k_apps[i];
    return nullptr;
}
static bool glass_radio_slot() {
    const int slot = coscan_c5_image();
    return slot == COSCAN_IMG_VRX || slot == COSCAN_IMG_SDR;
}
static bool glass_direct() {
    return sensors_sda()==9 && sensors_scl()==8 && !sensors_hub() &&
           strstr(sensors_list(),"ssd1315@3C");
}
extern bool sdr_glass_frame(const uint8_t *,uint8_t);
extern bool video_glass_frame(uint8_t *);
extern bool sdr_glass_plot(uint8_t *);
static bool glass_boot_room()
{
    size_t room=0;
    return uart_get_tx_buffer_free_size(LINK_UART,&room)==ESP_OK && room >= 8*(154+LINK_OVERHEAD)+128;
}
#include "glass_display.inc"

void shell_glass_boot_frame(int frame) { glass_boot_frame(frame); }

static void shell_go_home(void)
{
    if (s_glassDrawing) return;
    ++s_screenSeq;
    shell_drag_area(0, 0, 0, 0);
    s_keypad = false;
    if (s_active) {
        if (s_active->exit) s_active->exit();
        s_active = NULL;
    }
    bar_fresh();
    launcher_show();
}

/* Draw the screen again (after something drew over it, such as the PIN box). */
void shell_redraw(void)
{
    if (s_active) {
        if (s_active->enter) s_active->enter();
    } else {
        launcher_show();
    }
}

void shell_launch(int i, LaunchTone tone)
{
    if (s_glassDrawing || i < 0 || i >= APP_COUNT) return;
    if (glass.app && glass.app == k_apps[i]) { glass_switch(); return; }
    ++s_screenSeq;
    shell_drag_area(0, 0, 0, 0);
    s_keypad = false;
    /* from one app straight into another (WARDRIVE's MAP, uiopen): the one left closes as on
     * the way home; the same app again (BLUE onto another mode) only draws again */
    if (s_active && s_active != k_apps[i] && s_active->exit) s_active->exit();
    s_active = k_apps[i];
    bar_fresh();
    if (s_active->enter) s_active->enter();
    if (tone == LaunchTone::Normal) shell_beep(1600, 40);
    feedback_ui(FB_UI_OPEN);                     /* the lights swell into its look, a tick (feedback.cpp) */
}

/* The top button twice (the user, 2026-12-09: "if we double click usr 1, that will mute all leds across
 * the board, double click again, leds come back"): every light off, or on again (the board's LED switch,
 * lib/oui_mesh/src/rb_led.h): the NeoPixels, FLASHLIGHT and the board's LED, not the screen. Whatever is
 * up: every screen and mode, the screen off, the pairing PIN's box; nothing else changes, nothing pops
 * up. The C5 hears it at once (neo_led_switch), the phone too (rb_mesh.cpp), and it holds through a
 * restart; the shell's click and a press's tick on the motor say it was taken, and lights coming back
 * glint as for a press. test/host/back_walk presses it on every screen. */
static void shell_lights_twice(void)
{
    neo_led_switch(neo_led_level() == NEO_OFF);    /* by what shows: dark under BATTERY SAVE turns them on */
    shell_beep(900, 40);
    feedback_ui(FB_UI_PRESS);
}

/* Back one level (the bottom button twice, a hold on the screen: "Input" above). The pairing PIN's
 * box goes first, and alone: nothing under it is touched blind (its pairing goes on; ui_pin_box_away).
 * Then the keyboard or a key card, as its CANCEL; then the module goes back one level within itself
 * (App.back), and from its top level out to its page of tiles; a page of tiles goes back to the main
 * menu. A toast and a tile armed for its second tap are no level of their own: the toast keeps its
 * time, the arming goes with the step back. One beep for each step, whoever took it.
 * test/host/back_walk walks every screen with it. */
static void shell_back(void)
{
    if (ui_overlay_shown(UI_OV_PIN)) {
        ui_pin_box_away();
        shell_beep(900, 40);
        return;
    }
    if (ui_kb_active()) {
        ui_kb_cancel();
        shell_beep(900, 40);
        return;
    }
    ui_confirm_cancel();
    if (!s_active) {
        launcher_up();                           /* (it beeps) */
        return;
    }
    if (!s_active->back || !s_active->back()) shell_go_home();
    shell_beep(900, 40);
}

/* ------------------------------------------------------------- shell run */
void shell_link_line(uint8_t kind, const char *text, int len) __attribute__((weak));
void shell_link_line(uint8_t kind, const char *text, int len) { (void)kind; (void)text; (void)len; }
void shell_link_talk(uint8_t a, uint8_t b, const uint8_t *p, int len) __attribute__((weak));
void shell_link_talk(uint8_t, uint8_t, const uint8_t *, int) {}
void shell_link_ota_ack(uint8_t a, uint8_t b, const uint8_t *p, int len) __attribute__((weak));
void shell_link_ota_ack(uint8_t a, uint8_t b, const uint8_t *p, int len) { (void)a; (void)b; (void)p; (void)len; }
void shell_service_tick(void) __attribute__((weak));
void shell_service_tick(void) {}

static button_t s_btn_a = { PIN_BTN_A };
static button_t s_btn_b = { PIN_BTN_B };

/* Top and bottom as the screen faces: USR1 is the upper one with the screen as it boots
 * (flipped, as the factory test checks it), USR2 with the screen turned round. */
static button_t *btn_top(void) { return s_flipped ? &s_btn_a : &s_btn_b; }
static button_t *btn_bottom(void) { return s_flipped ? &s_btn_b : &s_btn_a; }

/* The buttons are read every BTN_LOOK_MS by an esp_timer of their own (btn_sample), whatever the loop
 * is doing, each change of level kept with its time; each pass then takes the looks due since the last,
 * at the levels they had (btn_looks, button_core.h). Read once a pass, a press shorter than a pass was
 * lost, and the bottom button twice with it: a running mode's delay(100) held every screen to ~7
 * passes a second. uibtn's presses are looked at at the same times. */
static esp_timer_handle_t s_btn_timer;
static bool s_btn_timed;                          /* the timer runs; else the loop reads them, once a pass */
static uint32_t s_btn_look;                       /* the last look (the loop's) */
static btn_queue_t s_btn_q[2];                    /* the looks' events, one a pass: the top one's, the bottom one's */

#if defined(RB_DOOM) && RB_DOOM
static void game_look(uint32_t now);
#endif

static void btn_sample(void *)
{
    uint32_t now = millis();
    btn_log_put(&s_btn_a.log, digitalRead(s_btn_a.pin) == LOW, now);
    btn_log_put(&s_btn_b.log, digitalRead(s_btn_b.pin) == LOW, now);
#if defined(RB_DOOM) && RB_DOOM
    game_look(now);
#endif
}

static bool btn_level(int i, uint32_t t, void *)
{
    button_t *b = i == 0 ? btn_top() : btn_bottom();
    return btn_log_at(&b->log, t) || button_injected(b, t);
}

/* The presses so far do nothing, as a tap that skipped the boot clip opens nothing: the looks
 * caught up to now and their events dropped, a press still held spent. */
static void btn_looks_fresh(void)
{
    button_t *top = btn_top(), *bot = btn_bottom();
    button_event_t et, eb;
    btn_looks(&top->s, &bot->s, btn_level, NULL, &s_btn_look, millis(), s_btn_q, &et, &eb);
    s_btn_q[0].n = s_btn_q[1].n = 0;
    btn_spend(&top->s);
    btn_spend(&bot->s);
}

bool shell_button_held(int i)
{
    button_t *b = i == 0 ? btn_top() : btn_bottom();
    return !s_glassDrawing && b->s.down && !b->s.spent;
}

/* What a hold does, decided as it starts (BTN_LONG) and kept while it is held: a step of a
 * list's or the map's zoom now and every BTN_REPEAT_MS; the screen off or on at
 * BTN_SCREEN_MS (the top one on the main menu, or anywhere while it is off); the next
 * theme now and every BTN_THEME_MS (the bottom one on the main menu); or the module's own,
 * once (own_holds). */
enum { HOLD_NONE, HOLD_ZOOM, HOLD_SCREEN, HOLD_THEME, HOLD_NAV };
static volatile bool s_navPress;  // a navigation hold must never become a reboot


/* The module's own holds now: always (own_holds), or while it says so (holds_now). */
static bool app_holds(const App *a) { return a && (a->own_holds || (a->holds_now && a->holds_now())); }
static struct { uint8_t role; uint32_t next; } s_hold[2];

static void hold_start(int i, uint32_t now)
{
    uint8_t r = HOLD_NONE;
    if (s_dark) r = i == 0 ? HOLD_SCREEN : HOLD_NONE;
    else if (i == 0 && (s_active || !launcher_at_main() || ui_kb_active())) {
        r = HOLD_NAV;
        s_navPress = true;
    }
    else if (s_active && (app_holds(s_active) || s_active->own_button_holds)) {
        if (s_active->button) s_active->button(i, true);
    } else if (s_active) r = HOLD_ZOOM;
    else if (launcher_at_main()) r = i == 0 ? HOLD_SCREEN : HOLD_THEME;
    s_hold[i].role = r;
    s_hold[i].next = now;
}

static void hold_run(int i, button_t *b, uint32_t now)
{
    if (!b->s.down || b->s.spent) {
        s_hold[i].role = HOLD_NONE;
        return;
    }
    switch (s_hold[i].role) {
    case HOLD_ZOOM:
        if ((int32_t)(now - s_hold[i].next) >= 0) {
            ui_zoom_request(i == 0 ? 1 : -1);     /* top in, bottom out: the list or the map takes it */
            s_hold[i].next = now + BTN_REPEAT_MS;
        }
        break;
    case HOLD_THEME:
        if ((int32_t)(now - s_hold[i].next) >= 0) {
            int t = ui_theme_next();              /* kept, and the screen drawn in it */
            char m[24];
            snprintf(m, sizeof m, "THEME %d %s", t + 1, ui_theme_name(t));
            shell_toast(m, C_CYAN, 1200);
            s_hold[i].next = now + BTN_THEME_MS;
        }
        break;
    case HOLD_SCREEN:
        if (now - b->s.t_down >= BTN_SCREEN_MS) {
            bool on = s_dark;
            shell_screen_set(on);
            shell_beep(on ? 1400 : 700, 40);
            btn_spend(&b->s);                     /* the press that did it does nothing more */
            s_hold[i].role = HOLD_NONE;
        }
        break;
    }
}

/* Testing from USB (uibtn): pressed as a finger would (button_injected). */
bool shell_inject_button(int which, int kind, int ms)
{
    button_t *b = which == 0 ? btn_top() : btn_bottom();
    if (b->n_inj) return false;
    uint16_t e[4] = { 0, 90, 0, 0 };
    uint8_t n = 2;
    if (kind == 1) { e[1] = 80; e[2] = 200; e[3] = 280; n = 4; }   /* two presses, 120 ms apart */
    else if (kind == 2) e[1] = (uint16_t)constrain(ms, BTN_HOLD_MS + 50, 20000);
    memcpy(b->inj, e, sizeof e);
    b->t_inj = millis();
    __sync_synchronize();
    b->n_inj = n;                                 /* last: the loop reads the edges once this is set */
    return true;
}
/* ---------------------------------------------------------- reboot hold */
/* USR1 (the top button as the screen faces) held 5 s restarts the board, from any screen
 * (reboot_hold_core.h: when it counts, the countdown, when it restarts). An esp_timer of its own
 * reads the pin every REBOOT_TICK_MS, so a loop stuck in a long pass still restarts; the loop only
 * shows the countdown (reboot_show). A press from USB (uibtn) counts as a finger's. */
#define REBOOT_TICK_MS 50

extern bool talk_button_keyed(void) __attribute__((weak));
static esp_timer_handle_t s_rb_timer;
static volatile int8_t s_rb_left = -1;       /* for the loop's toast: 3..1 seconds left, 0 restarting, -1 none */

/* uibtn's edges (button_injected) read only: the timer's task never clears them */
static bool injected_down(const button_t *b, uint32_t now)
{
    uint8_t n = b->n_inj;
    if (!n) return false;
    int32_t t = (int32_t)(now - b->t_inj);
    if (t < 0) return false;
    int k = 0;
    while (k < n && t >= (int32_t)b->inj[k]) ++k;
    return k % 2 == 1;
}

#if defined(RB_DOOM) && RB_DOOM
/* A game's buttons and its glass (shell.h shell_game_buttons), off the same timer's and the touch task's looks
 * as the shell's own. */
static doom_inputs_t s_game;
static bool s_gameOn;                         /* shell_game_buttons */
static volatile bool s_gameLive;              /* ... and they are its own now: the screen lit, no PIN box */
static volatile uint32_t s_gamePass;          /* the loop's last pass */

static bool game_level(const button_t *b, uint32_t now) { return digitalRead(b->pin) == LOW || injected_down(b, now); }

static void game_look(uint32_t now)
{
    if (s_gameLive) doom_in_look(&s_game, game_level(btn_top(), now), game_level(btn_bottom(), now), now);
}

doom_inputs_t *shell_game_buttons(bool on)
{
    s_gameOn = on;
    if (!on) {
        s_gameLive = false;
        btn_looks_fresh();                    /* none of the game's presses is one of the shell's */
    }
    return &s_game;
}

static bool finger_down(void);

/* The loop, each pass, after its own looks: true while the buttons and the glass are the game's, and then
 * nothing the pass found is the shell's. */
static bool game_pass(button_event_t *et, button_event_t *eb, uint32_t now)
{
    const bool live = s_gameOn && !s_dark && !ui_overlay_shown(UI_OV_PIN);
    if (live && !s_gameLive)                  /* from here on: a press or a touch under way is not the game's */
        doom_in_fresh(&s_game, game_level(btn_top(), now), game_level(btn_bottom(), now), finger_down(), now);
    s_gamePass = now;
    s_gameLive = live;
    if (live) *et = *eb = BTN_NONE;
    return live;
}

/* The top button is the game's: not a press that restarts the board, unless the loop has stopped. */
static bool top_is_kept(uint32_t now)
{
    return (talk_button_keyed && talk_button_keyed()) || (s_gameLive && now - s_gamePass < 2000);
}
#endif

static void reboot_watch(void *)
{
    static reboot_hold_t h;
    const button_t *b = btn_top();
    uint32_t now = millis();
    bool down = digitalRead(b->pin) == LOW || injected_down(b, now);
    int8_t left;
    if (!down) s_navPress = false;
#if defined(RB_DOOM) && RB_DOOM
    int r = reboot_hold_step(&h, now, down, s_navPress || top_is_kept(now), &left);
#else
    int r = reboot_hold_step(&h, now, down, s_navPress || (talk_button_keyed && talk_button_keyed()), &left);
#endif
    s_rb_left = left;
    if (r == RH_FIRE) haptic_pulse_at(HAPTIC_HIGH, 250);   /* felt with VIBRATE OFF too */
    else if (r == RH_RESTART) esp_restart();
}

/* The countdown on the screen, from the loop (reboot_watch keeps time, and restarts). */
static void reboot_show(void)
{
    static int8_t shown = -1;
    int8_t left = s_rb_left;
    if (left == shown) return;
    shown = left;
    if (left > 0) {
        char m[16];
        snprintf(m, sizeof m, "REBOOT IN %d", left);
        shell_toast(m, C_TITLE, 1200);
    } else if (left == 0) {
        if (s_dark) shell_screen_set(true);   /* put out by this same hold on the main menu */
        shell_toast("REBOOTING", C_TITLE, 4000);
        Serial.println("[BOOT] USR1 held 5 s: restarting as it is let go");
    }
}

static touch_t s_touch;
static uint32_t s_t_status;

/* Touch has its own task: read every 10 ms whatever the shell loop is doing
 * (drawing, the running mode's loop, the link), events queued for the loop.
 * Run from the loop, a slow pass delayed taps and stretched presses. */
typedef struct { uint8_t ev; int16_t x, y; } tev_t;
static QueueHandle_t s_tq;

#if defined(RB_DOOM) && RB_DOOM
static bool finger_down(void) { return s_touch.down; }

/* The glass while it is the game's: each look at the finger goes there, and what it did is none of the shell's,
 * nor is a touch that was the game's and goes on past it. True: this look's event is dropped. */
static bool game_glass(uint32_t now)
{
    static bool its;
    const touch_t *t = &s_touch;
    if (s_gameLive) {
        doom_in_finger(&s_game, t->down && !t->multi, t->n > 0, t->lx, t->ly, now);
        its = t->down;
        return true;
    }
    const bool was = its;
    if (!t->down) its = false;
    return was;
}
#endif

static void touch_task(void *)
{
    for (;;) {
        int x = 0, y = 0;
        touch_event_t e = s_touch_ok ? touch_poll(&s_touch, millis(), &x, &y) : TOUCH_NONE;
#if defined(RB_DOOM) && RB_DOOM
        if (game_glass(millis())) e = TOUCH_NONE;
#endif
        if (e != TOUCH_NONE) {
            tev_t t = { (uint8_t)e, (int16_t)x, (int16_t)y };
            xQueueSend(s_tq, &t, 0);
        }
        imu_poll();                             /* the same bus: one user at a time (imu.h) */
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

/* Testing from USB (uitap / uiswipe): an event as if the finger made it. */
void shell_inject_touch(int ev, int x, int y)
{
    tev_t t = { (uint8_t)ev, (int16_t)x, (int16_t)y };
    if (s_tq) xQueueSend(s_tq, &t, 0);
}

/* Testing from USB (uipinch): two fingers through touch_poll (pinch_read). */
bool shell_inject_pinch(int x, int y, bool in, int px)
{
    if (!s_touch_ok || s_pinch.on || s_touch.down) return false;
    int far = PINCH_NEAR + px;
    if (far > LCD_W - 8) far = LCD_W - 8;
    s_pinch.cx = constrain(x, far / 2 + 2, LCD_W - 3 - far / 2);   /* both fingers on the glass */
    s_pinch.cy = constrain(y, 0, LCD_H - 1);
    s_pinch.d0 = in ? PINCH_NEAR : far;
    s_pinch.d1 = in ? far : PINCH_NEAR;
    s_pinch.k = 0;
    s_pinch.drag = false;
    __sync_synchronize();                           /* the frame set up before the touch task sees it */
    s_pinch.on = true;
    return true;
}

bool shell_inject_drag(int x0, int y0, int x1, int y1)
{
    if (!s_touch_ok || s_pinch.on || s_touch.down) return false;
    s_pinch.x0 = constrain(x0, 0, LCD_W - 1);
    s_pinch.y0 = constrain(y0, 0, LCD_H - 1);
    s_pinch.x1 = constrain(x1, 0, LCD_W - 1);
    s_pinch.y1 = constrain(y1, 0, LCD_H - 1);
    s_pinch.k = 0;
    s_pinch.drag = true;
    __sync_synchronize();
    s_pinch.on = true;
    return true;
}

/* Testing from USB (uiopen home): back to the home screen. */
void shell_home(void) { launcher_main(); shell_go_home(); }

bool shell_drag(int *x0, int *y0, int *x, int *y)
{
    if (s_glassDrawing || !s_dragging || !s_touch.down) return false;
    *x0 = s_touch.x;
    *y0 = s_touch.y;
    *x = s_touch.lx;
    *y = s_touch.ly;
    return true;
}

int shell_touches(int *x1, int *y1, int *x2, int *y2, uint32_t *gen)
{
    if (s_glassDrawing || !s_dragging || !s_touch.down) return 0;
    *x1 = s_touch.lx;
    *y1 = s_touch.ly;
    *x2 = s_touch.x2;
    *y2 = s_touch.y2;
    *gen = s_touch.gen;
    return s_touch.fingers;
}

static uint32_t s_hurryMs;                     /* the last shell_hurry; 0 none */
void shell_hurry(void) { s_hurryMs = ms_stamp(millis()); }
bool shell_hurrying(void)
{
    if (s_hurryMs && millis() - s_hurryMs + 1 > 150) s_hurryMs = 0;
    return s_hurryMs != 0;
}

int shell_fingers(int *x1, int *y1, int *x2, int *y2, uint32_t *gen, bool *multi)
{
    *multi = s_touch.down && s_touch.multi;
    if (!s_touch.down) return 0;
    *x1 = s_touch.lx;
    *y1 = s_touch.ly;
    *x2 = s_touch.x2;
    *y2 = s_touch.y2;
    *gen = s_touch.gen;
    return s_touch.fingers;
}

/* ------------------------------------------------------------- the start */
/* Behind the boot clip the loop runs as it always does but for the keys and the glass, its drawing into the
 * shell's copy of the screen. The user, 2026-12-12: "while the thing does its booting screen, it should be
 * doing its setup, blutooth connecting, all the things so when the thing shows menu, its all good to go and
 * responsive". So the first screen goes up when
 *   the clip is over: its time, or a press once the rest is ready;
 *   the start's work is out of the loop: BOOT_QUICK_N passes in a row under BOOT_QUICK_MS each (the card's
 *   mount, its log's new files and a phone's first lists are passes of a tenth of a second and more), so
 *   the first touch is answered at once;
 *   and a phone on its way in is in, paired and encrypted: the bar shows it from the first.
 * None of them holds it for long: BOOT_LATE_MS after the clip it goes up, whatever is still under way. */
#define BOOT_QUICK_MS 40
#define BOOT_QUICK_N  6
#define BOOT_LATE_MS  2000

static bool boot_over(void)
{
    static int64_t passAt, overAt;
    static int quick;
    const int64_t now = esp_timer_get_time();
    if (passAt) quick = now - passAt < BOOT_QUICK_MS * 1000 ? quick + 1 : 0;
    passAt = now;
    const bool ready = quick >= BOOT_QUICK_N, phone = rb_ble_ready();
    if (ready && !s_boot.ready) s_boot.ready = now;
    if (phone && !s_boot.phone) s_boot.phone = now;
    shell_boot_art_ready(ready);                    /* a press may end the clip now */
    if (shell_boot_art_on()) return false;
    if (!overAt) overAt = now;
    if (now - overAt >= BOOT_LATE_MS * 1000) return true;
    return ready && (phone || rb_ble_links() == 0);
}

/* The first screen: as it was drawn behind the clip, the bar as things are now, all of it at once over the
 * clip's last frame; then the chime and its pulses, and the keys and the glass from here on. */
static void boot_show(void)
{
    s_boot.menu0 = esp_timer_get_time();
    shell_boot_art_free(&s_boot.clip0, &s_boot.clip1);
    ui_bar_redraw();
    s_behind = false;
    if (s_shadow) shell_lcd_repaint(0, 0, LCD_W, LCD_H);
    else shell_redraw();
    s_boot.menu1 = esp_timer_get_time();            /* (each strip waits out its DMA: it is on the panel) */
    Serial.printf("[BOOT] Glass: %u frames, last LCD index %d, orientation %u\n",
                  glassBootSent, glassBootLast, (unsigned)glassBootTurn);
    s_booting = false;
    haptic_quiet(false);
    shell_chime_boot();
    ui_toast_again();                               /* a notice from behind the clip: its time from now */
    /* a finger or a key still down was for the clip: it opens nothing as it lifts */
    if (s_touch.down) s_touch.long_fired = true;
    if (s_tq) xQueueReset(s_tq);
    btn_looks_fresh();
}

void shell_run(void)
{
    /* The link's read buffer: PSRAM, once (4 KB that sat in internal RAM, which Bluetooth
     * and Wi-Fi need); only this loop touches it, uart_read_bytes copies into it. */
    enum { LINK_RD = 4096 };
    uint8_t *buf = (uint8_t *)heap_caps_malloc(LINK_RD, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) buf = (uint8_t *)heap_caps_malloc(LINK_RD, MALLOC_CAP_8BIT);
#if defined(RB_DOOM) && RB_DOOM
    s_look = { buf, LINK_RD };
#endif
    /* the last session ended in a crash, a watchdog, a brownout or a USB host's reset: say so,
     * and the record goes to the card once it is mounted (rb_crash.cpp) */
    if (const char *why = rb_crash_last()) {
        char t[48];
        snprintf(t, sizeof t, "RESTARTED: %s", why);
        shell_toast(t, C_YELLOW, 6000);
        Serial.printf("[CRASH] this boot followed an unexpected reset: %s (crash: the details)\n", why);
    }
    extern const char *blue_running_id(void);
    uint32_t s_beat = 0;
    Serial.printf("[BOOT] the loop from %lu ms\n", (unsigned long)millis());
    loop_prof_task();                           /* this task's steps are the loop's (loop_prof.h, `grove thermal`) */
    bool told = false;
    for (;;) {
        loop_prof_pass();
        if (!told && s_boot.menu1 && esp_timer_get_time() - s_boot.menu1 > 100000) {   /* the chime's first note is written by now */
            told = true;
            char b[480];
            boot_line(b, sizeof b);             /* the clip, what was ready behind it, the first screen, the chime */
            Serial.printf("[BOOT] %s\n", b);
        }
        rb_crash_phase("loop: buzzer");
        buzzer_update(millis());

        rb_crash_phase("loop: C5 link");
        int n = 0;
        size_t waiting = 0;
        if (!(s_sink && s_selfRead) && uart_get_buffered_data_len(LINK_UART, &waiting) == ESP_OK) {
            if (waiting > s_ringMax) s_ringMax = (uint32_t)waiting;
            if (waiting >= LINK_RING - LINK_RING / 8) s_ringFull++;   /* nearly overflowing: bytes may be lost */
        }
        if (s_sink && s_selfRead) vTaskDelay(1);   /* the link's owner reads it from its own task (sdr_link.cpp) */
        else if (buf) n = link_take(buf, LINK_RD, shell_hurrying() ? 1 : 5);   /* what is there, or the first byte within 5 ms */
        else vTaskDelay(pdMS_TO_TICKS(5));      /* no memory at all: no link, same pace */
        /* All that waited, every pass, the C5's own packets as much as ESP-SDR's: FPV video comes
         * at up to 400 KB a second (ESP-SDR's spectra at about 200 KB), and a pass that drew a
         * frame or ran a slow service takes tens of ms. One 4 KB read a pass fell behind once
         * passes averaged over 10 ms: the buffer overflowed and rows and INFOs were lost (the
         * Recon's picture torn and stalling, the app's frames broken). Several frames in one pass
         * are fine: the picture is double-buffered and every INFO is queued (on_packet). A
         * buffer's worth a pass at most, so a link that never stops cannot hold the loop. */
        for (size_t took = 0; n > 0;) {
            s_bytes += (uint32_t)n;
            s_last_byte_ms = millis();
            if (s_sink) s_sink(buf, n);         /* ESP-SDR's lines and spectra (sdr_link.cpp) */
            else link_parser_feed(&s_parser, buf, n, on_packet, NULL);
            took += (size_t)n;
            size_t avail = 0;
            if ((s_sink && s_selfRead) || (!s_sink && s_readOne) || took >= LINK_RING ||
                uart_get_buffered_data_len(LINK_UART, &avail) != ESP_OK || !avail)
                break;
            n = uart_read_bytes(LINK_UART, buf, LINK_RD, 0);
        }
        /* What came in those bytes for the screen at once (SENSORS: a thermal picture to the glass now, not
         * after the rest of the pass), before the pass's other work */
        if (s_linkHook && s_active) {
            rb_crash_phase("loop: link frame");
            s_linkHook();
        }
        if (millis() - s_beat >= 1000) {             /* the crash record's heartbeat */
            s_beat = millis();
            rb_crash_beat(s_active ? s_active->name : "home", blue_running_id());
            rb_crash_phase("loop: crash log");
            rb_crash_service();
        }
        uint32_t now = millis();                /* packets may have set the fresh flags */

        /* Background service (Unified Blue's running mode): every pass, like
         * the link, whichever app is on screen. */
        shell_service_tick();

        /* Follow the receiver's baud rate: bytes keep coming, packets do not.
         * Also when nothing valid came for 6 s: a C5 restarting prints its
         * ROM banner at 115200 on these pins (garbage here, so we switch),
         * and a quiet C5 image then never sends enough to switch us back;
         * the S3 queries the C5 every few seconds, so the right rate gets
         * an answer. Not while a restart the S3 asked for is under way
         * (shell_link_hold_rate): the new image speaks the rate the old one
         * did, and switching away cost it seconds of its link. */
        static uint32_t t_baud;
        bool garbage = (int32_t)(now - s_last_byte_ms) < 300 && (int32_t)(now - shell_last_good_ms) > 1500 &&
                       (int32_t)(now - t_baud) > 1500;
        bool silent = (int32_t)(now - shell_last_good_ms) > 6000 && (int32_t)(now - t_baud) > 6000;
        if (s_rateHoldUntil && (int32_t)(now - s_rateHoldUntil) >= 0) s_rateHoldUntil = 0;   /* the hold is over */
        if ((garbage || silent) && !s_sink && !s_rateHoldUntil) {
            s_baud_idx ^= 1;
            uart_set_baudrate(LINK_UART, k_bauds[s_baud_idx]);
            parser_restart();
            shell_last_good_ms = now;
            t_baud = now;
#if SERIAL_STATUS
            Serial.printf("no valid packets: switching to %lu baud\n", (unsigned long)k_bauds[s_baud_idx]);
#endif
        }

        /* Link error rate for the status line, once a second. */
        static uint32_t s_crc_at, s_bad_at;
        if (now - s_t_status >= 1000) {
            shell_link_errors = (shell_link_crc_errors() - s_crc_at) + (s_bad_rows - s_bad_at);
            s_crc_at = shell_link_crc_errors();
            s_bad_at = s_bad_rows;
            s_t_status = now;
        }

        if (s_booting) {                          /* the boot clip is up: the first screen when all is ready */
            rb_crash_phase("loop: launcher");
            if (!s_active) launcher_tick(now);
            rb_crash_phase("loop: bar");
            ui_bar_tick(now);
            rb_crash_phase("loop: first screen");
            if (!boot_over()) {
                if (!s_sink && now-glassTick>=8 && glass_boot_room()) {
                    const char *unit=glass_unit();
                    if (unit && !strcmp(unit,"LCD") && lcd_starting(now)) {
                        glassTick=now;
                        lcd_send(nullptr,false,true,0);
                    }
                }
                continue;
            }
            boot_show();
        }

        /* Input (the controls: "Input" above). A press and a touch go to the active app, else
         * the launcher; the doubles, the holds and the chord are the shell's. */
        rb_crash_phase("loop: input");
#if defined(BOARD_OUISPY_RECON) && !defined(BOARD_OUISPY_XIAO) && defined(ARDUINO)
        extern void cpzUiTick();
        cpzUiTick();
#endif
        button_t *top = btn_top(), *bot = btn_bottom();
        button_event_t et, eb;                    /* the looks since the last pass, a press as the finger made it */
        if (!s_btn_timed) btn_sample(NULL);       /* no timer: read once a pass, as before it */
        btn_looks(&top->s, &bot->s, btn_level, NULL, &s_btn_look, now, s_btn_q, &et, &eb);
#if defined(RB_DOOM) && RB_DOOM
        const bool game = game_pass(&et, &eb, now);
#else
        const bool game = false;
#endif
        int tx = 0, ty = 0;
        touch_event_t te = TOUCH_NONE;
        tev_t tev;
        if (s_tq && xQueueReceive(s_tq, &tev, 0) == pdTRUE) {
            te = (touch_event_t)tev.ev;
            tx = tev.x;
            ty = tev.y;
        }
        if (s_dark || game) te = TOUCH_NONE;      /* the screen off: the glass does nothing; a game's: not the shell's */
        /* The pairing PIN covers the whole screen (ui_pin_box), and nothing under it is to be
         * touched blind: SETTINGS > PHONE, where pairing starts, has BLUETOOTH, DROP PHONES and
         * FORGET PHONES under it. While it is up no touch, press, hold or chord goes anywhere; it
         * goes by itself (paired, a wrong PIN, its minute up), or with the bottom button twice,
         * which takes the box away and does nothing else (shell_back). The top button twice still
         * turns the lights off and on: nothing under the box is touched. */
        bool pin_up = !s_dark && ui_overlay_shown(UI_OV_PIN);
        if (pin_up) {
            te = TOUCH_NONE;
            if (et != BTN_DOUBLE) et = BTN_NONE;
            if (eb != BTN_DOUBLE) eb = BTN_NONE;
        }

        /* Both buttons pressed together: the main menu, from anywhere. The presses that made
         * the chord do nothing else, up to both released. */
        static bool chord;
        bool to_main = false, up = false;
        if (top->s.down && bot->s.down && !chord && !game) {
            chord = true;
            to_main = true;
            btn_spend(&top->s);
            btn_spend(&bot->s);
        }
        if (chord) {
            et = eb = BTN_NONE;
            if (!top->s.down && !bot->s.down) chord = false;
        }

        /* Held: what the hold does is decided as it starts, then it goes on while held. */
        if (et == BTN_LONG) {
            hold_start(0, now);
            if (s_hold[0].role == HOLD_NAV) up = true;
        }
        if (s_hold[0].role == HOLD_NAV && top->s.down && !top->s.spent &&
            now - top->s.t_down >= 1500 && !pin_up) {
            up = false;
            to_main = true;
            btn_spend(&top->s);
        }
        if (up || to_main) te = TOUCH_NONE;
        if (eb == BTN_LONG) hold_start(1, now);
        hold_run(0, top, now);
        hold_run(1, bot, now);
        reboot_show();                            /* USR1 held 5 s: the restart's countdown */
        if (et == BTN_LONG) et = BTN_NONE;
        if (eb == BTN_LONG) eb = BTN_NONE;

        /* Twice: the top button every light off or on (shell_lights_twice), the bottom one back one
         * level (shell_back). */
        bool lights = false;
        if (et == BTN_DOUBLE) { lights = true; et = BTN_NONE; }
        if (eb == BTN_DOUBLE) { up = true; eb = BTN_NONE; }

        /* Two taps within 300 ms, near each other: the main menu, from
         * anywhere (not while the keyboard or a keypad is up). The first tap
         * has already gone through as a tap; only the second is taken. */
        static uint32_t s_tap_ms;
        static int s_tap_x, s_tap_y;
        if (te == TOUCH_TAP && !ui_kb_active() && !s_keypad) {
            if (s_tap_ms && now - s_tap_ms < 300 && abs(tx - s_tap_x) < 60 && abs(ty - s_tap_y) < 60) {
                s_tap_ms = 0;
                te = TOUCH_NONE;
                to_main = true;
            } else {
                s_tap_ms = now;
                s_tap_x = tx;
                s_tap_y = ty;
            }
        }
        /* A hold on the screen: back one level, as the bottom button twice (a module with its own
         * use for it keeps it: FPV; the keyboard keeps its own) */
        if (te == TOUCH_HOLD && s_active && !app_holds(s_active) && !ui_kb_active()) {
            te = TOUCH_NONE;
            up = true;
        }
        if (s_dark) {                             /* off: only the top button held wakes it (hold_run) */
            et = eb = BTN_NONE;
            to_main = up = false;
        }
        if (pin_up) to_main = false;              /* up: only the bottom button twice, the box's way out */
        if (lights) shell_lights_twice();         /* whatever is up, the screen off too */

        /* The lights and the motor answer each touch and press (feedback.cpp), the pass's as one at
         * its end: a tap glints, a press glints both sides, a swipe sweeps, back or home dips (a
         * module opening swells: shell_launch). */
        if (et == BTN_SHORT || eb == BTN_SHORT) feedback_ui(FB_UI_PRESS);
        if (te == TOUCH_TAP) feedback_ui(FB_UI_TAP);
        else if (te == TOUCH_SWIPE_LEFT) feedback_ui(FB_UI_SWIPE_L);
        else if (te == TOUCH_SWIPE_RIGHT) feedback_ui(FB_UI_SWIPE_R);
        if (to_main || up || (s_active && te == TOUCH_SWIPE_DOWN)) feedback_ui(FB_UI_CLOSE);

        if (te == TOUCH_TAP && !glass.app && !pin_up && glassMode == 1) { focusX = tx; focusY = ty; }
        if (te == TOUCH_SWIPE_UP) {
            glass_switch();
        } else if (to_main) {                            /* the main menu */
            bool there = !s_active && launcher_at_main();
            launcher_main();
            if (s_active) shell_go_home();
            else if (!there) launcher_show();
            shell_beep(900, 40);
        } else if (up) {
            shell_back();                         /* one level: within the module, else out of it */
        } else if (s_active) {
            if (te == TOUCH_SWIPE_DOWN) {
                shell_beep(900, 40);
                shell_go_home();
            } else {
                if ((et == BTN_SHORT && s_active->button && s_active->button(0, false)) ||
                    (eb == BTN_SHORT && s_active->button && s_active->button(1, false))) {
                    /* consumed */
                } else if (te != TOUCH_NONE && s_active->touch && s_active->touch(te, tx, ty)) {
                    /* consumed */
                }
                rb_crash_phase("loop: app");
                if (s_active && s_active->tick) s_active->tick();
            }
        } else {
            rb_crash_phase("loop: launcher");
            launcher_input(te, tx, ty, et, eb);
            if (!s_active) launcher_tick(now);
        }
        if (!pin_up) glass_service(now);
        ui_zoom_clear();                          /* a hold's step no list or map took */
        rb_crash_phase("loop: feedback");
        feedback_pass();                          /* this pass's touch: one light, one tick */

#if defined(RB_DOOM) && RB_DOOM
        rb_crash_phase("loop: doom");
        if (app_doom_pass()) {                    /* its own QUIT GAME: out to the tiles */
            shell_go_home();
            shell_beep(900, 40);
        }
#endif
        rb_crash_phase("loop: toast");
        ui_toast_tick(now);
        rb_crash_phase("loop: bar");
        ui_bar_tick(now);                         /* the bottom bar, on every screen: only what changed */
    }
}

#if RB_APP_STICK
void shell_screen_only(void (*first)(void))
{
    haptic_init();                                  /* the vibration motor's pin low */
    pinMode(PIN_BUZZER, OUTPUT);                    /* and the piezo's: a note goes on through a restart */
    digitalWrite(PIN_BUZZER, LOW);
    s_lcd_done = xSemaphoreCreateBinary();
    s_spi_lock = xSemaphoreCreateRecursiveMutex();
    ui_theme_load();
    lcd_init();                                     /* with it the card (map_sd_start) */
    first();
    bl_init();
    bl_write(true);
}
#endif

void shell_init(void)
{
    shell_clock_load();
    glass_load();
    haptic_init();                                  /* first: the vibration motor's pin low, its level (haptic.cpp) */
    s_lcd_done = xSemaphoreCreateBinary();
    s_spi_lock = xSemaphoreCreateRecursiveMutex();
    shell_fb = shell_px_alloc(IMG_W * IMG_H);       /* PSRAM: drawn through the bounce strip */
    /* the frame coming in: PSRAM only, never the internal RAM the radios need (none: one buffer, as before) */
    lf_init(&s_lf, shell_fb,
            shell_fb ? (uint16_t *)heap_caps_calloc(IMG_W * IMG_H, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) : NULL);
    s_shadow = (uint16_t *)heap_caps_calloc(LCD_W * LCD_H, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    gray_lut(0, 255);

    pinMode(PIN_TP_INT, INPUT_PULLUP);
    attachInterrupt(digitalPinToInterrupt(PIN_TP_INT), tp_int_isr, FALLING);

    ui_theme_load();                                /* the saved colours, before anything is drawn */
    lcd_init();                                     /* also resets the touch controller */
    bl_init();                                      /* the backlight at its saved brightness */
    bl_write(true);

    Wire.begin(PIN_TP_SDA, PIN_TP_SCL, 400000);
    Wire.beginTransmission(TP_ADDR);
    Wire.write(0x01);
    s_touch_ok = Wire.endTransmission() == 0;
    imu_init();                                     /* LSM6DS3 on the same bus (fox sweep heading) */
    if (s_touch_ok) s_tq = xQueueCreate(8, sizeof(tev_t));
    if (s_touch_ok || imu_ok())
        xTaskCreatePinnedToCore(touch_task, "touch", 3072, NULL, 3, NULL, 1);

    buzzer_init();
    {
        esp_timer_create_args_t ra = {};
        ra.callback = reboot_watch;
        ra.name = "reboot";
        if (esp_timer_create(&ra, &s_rb_timer) == ESP_OK)
            esp_timer_start_periodic(s_rb_timer, (uint64_t)REBOOT_TICK_MS * 1000);   /* USR1 held 5 s: a restart */
        esp_timer_create_args_t ba = {};
        ba.callback = btn_sample;
        ba.name = "buttons";
        s_btn_look = millis();
        s_btn_timed = esp_timer_create(&ba, &s_btn_timer) == ESP_OK
                      && esp_timer_start_periodic(s_btn_timer, (uint64_t)BTN_LOOK_MS * 1000) == ESP_OK;   /* every 5 ms */
    }
    neo_led_init();                                 /* the lights' level, sent once the C5 talks (neo_led.cpp) */
    link_init();
    /* AUTO is the 25 fps mode; a mode left over from before (RAW is link
     * limited to about 10 fps) would make good video look choppy. */
    shell_link_command(LINK_CMD_MODE, LINK_MODE_AUTO);
    Serial.printf("OUI-SPY-RECON display shell (link protocol %u): UART%d RX GPIO%d TX GPIO%d at %lu baud, "
                  "image %dx%d, touch %s, apps %d\n",
                  (unsigned)LINK_VERSION, (int)LINK_UART, PIN_LINK_RX, PIN_LINK_TX,
                  (unsigned long)k_bauds[s_baud_idx], IMG_W, IMG_H,
                  s_touch_ok ? "ok" : "not found", APP_COUNT);

    /* The clip from here, on a task of its own (boot_art.cpp), silent, the motor still. Behind it, on this
     * one, the rest of the start: the first screen into the shell's copy of it (lcd_send), then setup's
     * blue_begin (the phone's link, the mode, the mesh) and the loop's first passes (the C5, the card and its
     * log). The screen goes up once all of that is done, whole, with the chime (boot_over, boot_show). */
    s_booting = true;
    haptic_quiet(true);
    rb_buzz_modes_hold(true);
    feedback_boot();                                /* the lights' breath, and again as the loop goes on */
    s_behind = true;
    glassBootTurn = glassFlip;
    shell_boot_art_start();
    /* SHELL_BOOT_APP < 0: start on the home screen (the paged tiles); else on a mode's own, which may not
     * cover all of it */
    if (SHELL_BOOT_APP >= 0) shell_lcd_fill(0, 0, LCD_W, LCD_H, C_BLACK);
    ui_bar_init();                                  /* the bottom bar, on every screen from the first on */
    if (SHELL_BOOT_APP < 0) shell_go_home();
    else shell_launch(SHELL_BOOT_APP);
}
