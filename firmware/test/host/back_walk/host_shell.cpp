// test/host/back_walk: shell.cpp's screen services on the host. The panel as the real shell sends to it
// (each write composed with the overlays: the bar, a toast, the pairing PIN), its copy of the screen
// (g_shadow: what the screens drew, no overlays), the text (logged where it went: texts.h), the clock
// (g_ms, moved by the walk), and the rest of what a screen asks of the shell, answered as on a board at
// rest. The app switch and the bottom button twice are shell.cpp's own, cut from it (nav_cut.sh).
#include "shell.h"
#include "apps.h"
#include "launcher.h"
#include "ui_kit.h"
#include "font3x5.h"
#include "font_aa_data.h"
#include "ui_bar.h"
#include <cstdlib>
#include <cstring>
#include "texts.h"

uint32_t g_ms = 100000;
uint32_t millis() { return g_ms; }
uint32_t micros() { return g_ms * 1000u; }
void delay(uint32_t ms) { g_ms += ms; }
void delayMicroseconds(uint32_t) {}
void pinMode(int, int) {}
void digitalWrite(int, int) {}
int digitalRead(int) { return 1; }
int analogRead(int) { return 0; }
long random(long n) { return n > 0 ? rand() % n : 0; }
long random(long a, long b) { return b > a ? a + rand() % (b - a) : a; }
void yield() {}
int digitalPinToInterrupt(int p) { return p; }
void attachInterrupt(int, void (*)(void), int) {}
HostSerial Serial;
bool HWCDC::isPlugged() { return false; }
bool HWCDC::isConnected() { return false; }

uint16_t g_shadow[LCD_W * LCD_H];   /* the shell's copy of the screen */
uint16_t g_panel[LCD_W * LCD_H];    /* what the panel shows: each write as sent, overlays on top */

static void lcd_send(int x0, int y0, int w, int h, const uint16_t *pixels, int stride)
{
    if (x0 < 0) { pixels -= x0; w += x0; x0 = 0; }
    if (y0 < 0) { pixels -= (ptrdiff_t)y0 * stride; h += y0; y0 = 0; }
    if (x0 + w > LCD_W) w = LCD_W - x0;
    if (y0 + h > LCD_H) h = LCD_H - y0;
    if (w <= 0 || h <= 0) return;
    bool ov = ui_overlay_hits(x0, y0, w, h);
    for (int r = 0; r < h; ++r) {
        uint16_t *d = g_panel + (y0 + r) * LCD_W + x0;
        memcpy(d, pixels + (ptrdiff_t)r * stride, (size_t)w * 2);
        if (ov) ui_overlay_compose(x0, y0 + r, w, d);
    }
}

void shell_lcd_blit(int x0, int y0, int w, int h, const uint16_t *pixels, int stride)
{
    if (w <= 0 || h <= 0) return;
    int xa = x0 < 0 ? 0 : x0, xb = x0 + w > LCD_W ? LCD_W : x0 + w;
    for (int r = 0; r < h && xa < xb; ++r) {
        int y = y0 + r;
        if (y < 0 || y >= LCD_H) continue;
        memcpy(g_shadow + y * LCD_W + xa, pixels + (ptrdiff_t)r * stride + (xa - x0), (size_t)(xb - xa) * 2);
    }
    lcd_send(x0, y0, w, h, pixels, stride);
}
void shell_lcd_draw(int x0, int y0, int w, int h, const uint16_t *pixels) { shell_lcd_blit(x0, y0, w, h, pixels, w); }
/* The real one sends only the rows that differ from the shell's copy: the same picture. */
void shell_lcd_blit_changed(int x0, int y0, int w, int h, const uint16_t *pixels, int stride) { shell_lcd_blit(x0, y0, w, h, pixels, stride); }
void shell_lcd_repaint(int x, int y, int w, int h)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > LCD_W) w = LCD_W - x;
    if (y + h > LCD_H) h = LCD_H - y;
    if (w <= 0 || h <= 0) return;
    lcd_send(x, y, w, h, g_shadow + y * LCD_W + x, LCD_W);
}
void shell_lcd_fill(int x0, int y0, int w, int h, uint16_t color)
{
    static uint16_t line[LCD_W * 8];
    for (int i = 0; i < w * 8 && i < LCD_W * 8; ++i) line[i] = color;
    for (int y = y0; y < y0 + h; y += 8) shell_lcd_draw(x0, y, w, (y0 + h - y) < 8 ? (y0 + h - y) : 8, line);
}
void shell_lcd_stream(int x0, int y0, int w, int h, const uint16_t *pixels)
{
    for (int r = 0; r < h; ++r) memcpy(g_panel + (y0 + r) * LCD_W + x0, pixels + r * w, (size_t)w * 2);
}
void shell_lcd_stream_end(void) {}

static inline uint16_t mix565(uint16_t bg, uint16_t fg, int a)
{
    uint16_t b = (uint16_t)((bg >> 8) | (bg << 8)), f = (uint16_t)((fg >> 8) | (fg << 8));
    int r = ((b >> 11) * (15 - a) + (f >> 11) * a) / 15;
    int g = (((b >> 5) & 63) * (15 - a) + ((f >> 5) & 63) * a) / 15;
    int l = ((b & 31) * (15 - a) + (f & 31) * a) / 15;
    uint16_t v = (uint16_t)((r << 11) | (g << 5) | l);
    return (uint16_t)((v >> 8) | (v << 8));
}
static int aa_index(char ch)
{
    unsigned c = (unsigned char)ch;
    if (c >= 32 && c <= 126) return (int)c - 32;
    return '?' - 32;
}

std::vector<WalkText> g_texts;
static void text_log(int x0, int y0, const char *text, int s)
{
    if (!text || !text[0]) return;
    g_texts.push_back({ text, x0, y0, shell_text_w(text, s), 5 * s + 1, s });
    if (g_texts.size() > 6000) g_texts.erase(g_texts.begin(), g_texts.begin() + 3000);
}
void shell_text_to(uint16_t *buf, int stride, int bw, int bh, int x0, int y0, const char *text, int s, uint16_t fg)
{
    if (bw == LCD_W && bh == LCD_H && stride == LCD_W) text_log(x0, y0, text, s);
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
    static uint16_t buf[LCD_W * 5 * 9];
    int w = maxc * 4 * s, h = 5 * s;
    if (w > LCD_W) w = LCD_W;
    for (int i = 0; i < w * h; ++i) buf[i] = bg;
    shell_text_to(buf, w, w, h, 0, 0, text, s, fg);
    text_log(x0, y0, text, s);
    shell_lcd_draw(x0, y0, w, h, buf);
}
void shell_font_aa(const uint8_t **px, const uint32_t **off, int *smin, int *smax)
{
    *px = font_aa_px;
    *off = font_aa_off;
    *smin = FONT_AA_SMIN;
    *smax = FONT_AA_SMAX;
}
uint16_t *shell_px_alloc(size_t px) { return (uint16_t *)calloc(px ? px : 1, 2); }

bool shell_flipped(void) { return false; }
bool shell_touch_ok(void) { return true; }
void shell_set_flipped(bool) {}
void shell_spi_lock(void) {}
void shell_spi_unlock(void) {}
/* The fingers, for a test that puts them there (midi_screen.cpp); the walk taps. As the shell has it, they are the
 * drag area's when the first landed in it. */
int g_fingers, g_fx[2], g_fy[2];
uint32_t g_fgen;
int g_drag[4];                        /* the drag area: x, y, w, h */
bool g_dragging;
void shell_drag_area(int x, int y, int w, int h)
{
    g_drag[0] = x, g_drag[1] = y, g_drag[2] = w, g_drag[3] = h;
    if (w <= 0) g_dragging = false;
}
bool shell_drag(int *, int *, int *, int *) { return false; }
int shell_touches(int *x1, int *y1, int *x2, int *y2, uint32_t *gen)
{
    if (!g_dragging || !g_fingers) return 0;
    *x1 = g_fx[0], *y1 = g_fy[0], *x2 = g_fx[1], *y2 = g_fy[1];
    *gen = g_fgen;
    return g_fingers;
}
int shell_fingers(int *, int *, int *, int *, uint32_t *, bool *multi)
{
    if (multi) *multi = false;
    return 0;
}
void shell_screenshot(void) {}
void shell_toast(const char *text, uint16_t color, uint32_t ms) { ui_toast(text, color, ms); }
void shell_chirp_lock(void) {}
void shell_chime_on_it(void) {}
void shell_chime_key(void) {}
void shell_chime_net(void) {}
void shell_beep(uint16_t, uint16_t) {}
bool shell_tones(const uint16_t *, int, uint16_t) { return true; }
bool shell_tones_busy(void) { return false; }
void shell_tones_stop(void) {}
void shell_tracker_sound(bool) {}
void shell_tracker_contact(bool, uint16_t, uint32_t, bool) {}
uint32_t shell_tracker_since_knock_ms(void) { return 500; }
bool shell_proximity(void) { return false; }
void shell_set_proximity(bool) {}
bool shell_button_held(int) { return false; }
void shell_screen_set(bool) {}
bool shell_screen_on(void) { return true; }

/* The FPV receiver as the link last said (fake_radio.cpp's c_fpv_info sets it for a world). */
uint8_t shell_info[LINK_INFO_LEN];
bool shell_have_info;
uint32_t shell_info_ms;
uint16_t *shell_fb = (uint16_t *)calloc(IMG_W * IMG_H, 2);
uint32_t shell_last_frame_ms;
uint32_t shell_last_good_ms;
uint32_t shell_link_heard_ms;
uint32_t shell_link_errors;
int g_walk_led_sent = -1;             /* the level LINK_CMD_LED last told the C5 (walk.cpp: the top button twice) */
void shell_link_command(uint8_t cmd, uint8_t arg)
{
    if (cmd == LINK_CMD_LED) g_walk_led_sent = arg;
}
void shell_link_send(uint8_t, uint8_t, uint8_t, const uint8_t *, int) {}
bool shell_info_fresh(void) { return false; }
bool shell_frame_fresh(void) { return false; }
bool shell_link_diverted(void) { return false; }
void shell_link_divert(shell_link_sink_t, uint32_t) {}
float shell_signal_level(void) { return -1; }
