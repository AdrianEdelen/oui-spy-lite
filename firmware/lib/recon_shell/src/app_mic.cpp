/**
 * app_mic.cpp - ROTOR MIC (its tile a drone's prop): the display board's microphone (mic.h), live.
 * A strip (the level, the strongest line and where it is), the waveform under it (triggered on a
 * rising zero crossing so a steady tone, a rotor's hum, stands still; scaled to what is there,
 * never below about -51 dBFS so a quiet room stays a quiet trace), a kHz scale, and the waterfall
 * under that, newest on top, in the SDR's colours: each row against the floor it came with, so once
 * down a row keeps them.
 *
 * A possible rotor (mic_rotor.h: a comb of harmonics over one blade-pass frequency that held for
 * about 1.5 s) is marked as the SDR marks FPV: a red dashed line down the waterfall at its
 * blade-pass frequency, a red tick on the kHz scale at every harmonic found, ROTOR? and its
 * frequency on the scale over the line and in the strip. It stays 3 s after the comb last held.
 *
 * Two fingers narrow or widen the span (1.5, 3, 6, 12 kHz and the whole band, 16 kHz at 32 kHz); the top
 * button narrows it, the bottom one widens it. A tap pauses and starts it again. A hold on the
 * screen or a swipe down is up a menu, as everywhere. The microphone runs only while this module
 * is open (or `mic on`).
 */
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "apps.h"
#include "mic.h"
#include "mic_dsp.h"
#include "shell.h"
#include "ui_bar.h"
#include "ui_kit.h"

/* ------------------------------------------------------------ layout */
#define AREA_Y   (UI_HDR_H + 1)              /* 19 */
#define STRIP_Y  (AREA_Y + 1)                /* 20 */
#define STRIP_H  14                          /* 20 .. 33: a block of size-2 words */
#define PLOT_X   16
#define PLOT_W   288
#define WAVE_Y   (STRIP_Y + STRIP_H + 2)     /* 36: its frame one row above */
#define WAVE_H   34                          /* 36 .. 69 */
#define AXIS_Y   (WAVE_Y + WAVE_H + 1)       /* 71: under the waveform's frame */
#define AXIS_H   13                          /* 71 .. 83: the kHz labels and their ticks */
#define WF_Y     (AXIS_Y + AXIS_H + 1)       /* 85: its frame one row above */
#define WF_H     (UI_BODY_H - 1 - WF_Y)      /* 61 rows, about 4 s: its frame's foot on the bottom bar's top */
#define SCOPE_N  1024                        /* samples across the waveform: 32 ms at 32 kHz */
#define SCOPE_MIN 96                         /* the waveform's least full height, about -51 dBFS: a quiet
                                                room (-72 dBFS here) a calm trace, a voice at a metre fills it */
#define PINCH_PX 40                          /* fingers' distance change for one span step (the SDR's) */

static const float k_spans[] = { 1500.0f, 3000.0f, 6000.0f, 12000.0f, 24000.0f };
#define N_SPANS ((int)(sizeof k_spans / sizeof k_spans[0]))
static int s_span = 2;                       /* 6 kHz: voices, rotors and their first harmonics */

static uint8_t *s_cols;
static int16_t *s_sc, *s_mn, *s_mx;
/* The waterfall as drawn: each row's pixels made once (folded to the span and coloured against
 * its own floor) and copied after that, so a redraw is 61 row copies, not 61 folds; s_wfRow says
 * which row a slot holds (+1, 0 none). Made again when the span or the session changes. */
static uint16_t *s_wfPx;
static uint32_t *s_wfRow;
static uint32_t s_wfKey;
static int16_t *s_k0, *s_k1;                 /* the span's fold map (mic_fold_map) */
static float s_scale = SCOPE_MIN;
static uint32_t s_shownRows, s_shownSession, s_drawMs, s_numMs;
static int s_shownState = -1;
static bool s_shownStuck, s_shownHeld;
static float s_levelMax = -140.0f, s_levelShown = -140.0f;
static bool s_pinch;
static int s_pinchD;
static uint32_t s_pinchGen;
/* What a redraw costs and how long the shell's loop goes between passes (the `mic` line's "ui"):
 * the loop also reads the buttons, drains the C5's link and runs the BLUE mode. */
uint32_t g_mic_draw_us, g_mic_push_us, g_mic_gap_ms;
static uint32_t s_tickMs, s_gapMax, s_gapMs;
static bool s_wfDue;                         /* the waterfall drawn, its push left for the next pass */
static mic_rotor_mark_t s_rm;                /* the rotor mark this redraw draws */
static uint32_t s_axisKey;                   /* what the scale showed when last sent (the mark, the span) */
static bool s_axisDue;                       /* the scale changed: it goes with the waterfall */

static bool buffers(void)
{
    if (s_cols) return true;
    s_cols = (uint8_t *)heap_caps_calloc(1, PLOT_W, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_sc = (int16_t *)heap_caps_calloc(2 * SCOPE_N, sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_mn = (int16_t *)heap_caps_calloc(4 * PLOT_W, sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_wfPx = (uint16_t *)heap_caps_malloc(MIC_RING_ROWS * PLOT_W * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_wfRow = (uint32_t *)heap_caps_calloc(MIC_RING_ROWS, sizeof(uint32_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_cols || !s_sc || !s_mn || !s_wfPx || !s_wfRow) return false;
    s_mx = s_mn + PLOT_W;
    s_k0 = s_mn + 2 * PLOT_W;
    s_k1 = s_mn + 3 * PLOT_W;
    return true;
}

/* The span, never past half the rate. */
static float span_hz(void)
{
    float top = mic_rate() / 2.0f, s = k_spans[s_span];
    return s > top ? top : s;
}

/* 250 -> "250", 1000 -> "1K", 1500 -> "1.5K", 1250 -> "1.25K" */
static void hz_label(char *o, size_t n, int hz)
{
    if (hz < 1000) {
        snprintf(o, n, "%d", hz);
        return;
    }
    if (hz % 1000 == 0) snprintf(o, n, "%dK", hz / 1000);
    else if (hz % 100 == 0) snprintf(o, n, "%d.%dK", hz / 1000, hz % 1000 / 100);
    else snprintf(o, n, "%d.%02dK", hz / 1000, hz % 1000 / 10);
}

static void span_text(char *o, size_t n)
{
    char t[12];
    hz_label(t, sizeof t, (int)span_hz());
    size_t l = strlen(t);
    if (l && t[l - 1] == 'K') t[l - 1] = 0;
    snprintf(o, n, "0 - %s %s", t, span_hz() >= 1000 ? "KHZ" : "HZ");
}

/* ------------------------------------------------------------ parts */
static void draw_header(ui_canvas_t *c)
{
    uc_fill(c, 0, 0, LCD_W, UI_HDR_H, C_BLACK);
    uc_text(c, UI_SAFE_X, 4, "ROTOR MIC", 2, C_ACCENT);
    char t[24];
    span_text(t, sizeof t);
    uc_text(c, UI_SAFE_X + shell_text_w("ROTOR MIC", 2) + 8, 4, t, 2, C_TITLE);
}

/* The strip: a block of size-2 words, the level at the left; at the right what is wrong, else the
 * strongest line (a rotor's mark is on the kHz scale, over its line). */
static void draw_strip(ui_canvas_t *c)
{
    const int y = STRIP_Y, ty = y + 2, x0 = 10, x1 = LCD_W - 10;
    ui_block(c, 4, y, LCD_W - 8, STRIP_H, UI_NORMAL);
    char t[24];
    int x = x0;
    mic_state_t st = mic_state();
    if (st == MIC_FAIL || st == MIC_OFF || (st == MIC_STARTING)) {
        uc_text(c, x, ty, st == MIC_FAIL ? "THE MICROPHONE DID NOT START" : "STARTING THE MICROPHONE", 2,
                st == MIC_FAIL ? C_RED : C_DIM);
        return;
    }
    uc_text(c, x, ty, "LEVEL", 2, C_DIM);
    x += shell_text_w("LEVEL", 2) + 8;
    snprintf(t, sizeof t, "%d", (int)lroundf(s_levelShown));
    uc_text(c, x, ty, t, 2, C_WHITE);
    x += shell_text_w(t, 2) + 8;
    uc_text(c, x, ty, "DBFS", 2, C_DIM);
    if (mic_held()) uc_text_r(c, x1, ty, "PAUSED", 2, C_YELLOW);
    else if (mic_stuck()) uc_text_r(c, x1, ty, "NO SOUND FROM THE MIC", 2, C_RED);
    else if (mic_clipping()) uc_text_r(c, x1, ty, "TOO LOUD: CLIPPING", 2, C_RED);
    if (mic_held() || mic_stuck() || mic_clipping()) return;
    /* the strongest line in view, 60 Hz up, when it stands 10 dB over the floor (no peak in noise) */
    uint32_t n = mic_rows();
    uint8_t fl = 0;
    const uint8_t *row = n ? mic_row(n - 1, &fl) : nullptr;
    if (!row) return;
    float bh = mic_bin_hz(), bin = 0;
    int lo = (int)(60.0f / bh) + 1, hi = (int)(span_hz() / bh);
    if (hi > MIC_BINS - 1) hi = MIC_BINS - 1;
    int pk = mic_peak(row, lo, hi, &bin);
    if (pk < 0 || pk - fl < 20) return;
    char f[12];
    snprintf(f, sizeof f, "%d", (int)lroundf(bin * bh));
    snprintf(t, sizeof t, "HZ %d DB", (int)lroundf(mic_code_db(pk)));
    int px = x1 - shell_text_w(t, 2);
    uc_text(c, px, ty, t, 2, C_DIM);
    px -= 8 + shell_text_w(f, 2);
    uc_text(c, px, ty, f, 2, C_WHITE);
    uc_text_r(c, px - 8, ty, "PEAK", 2, C_DIM);
}

static int scope_y(int v)
{
    int mid = WAVE_Y + WAVE_H / 2;
    int y = mid - (int)lroundf(v * (WAVE_H / 2 - 1) / s_scale);
    return y < WAVE_Y ? WAVE_Y : y > WAVE_Y + WAVE_H - 1 ? WAVE_Y + WAVE_H - 1 : y;
}

/* The waveform and its mid line, inside its frame. */
static void draw_trace(ui_canvas_t *c)
{
    int mid = WAVE_Y + WAVE_H / 2;
    for (int x = PLOT_X; x < PLOT_X + PLOT_W; x += 3) c->px[mid * LCD_W + x] = C_DARK;
    if (mic_state() != MIC_RUN) return;
    int n = mic_scope(s_sc, 2 * SCOPE_N);
    if (n < SCOPE_N) return;
    int pk = 0;
    for (int i = 0; i < n; ++i) {
        int a = s_sc[i] < 0 ? -s_sc[i] : s_sc[i];
        if (a > pk) pk = a;
    }
    int t = mic_trigger(s_sc, n, SCOPE_N, pk / 4 > 8 ? pk / 4 : 8);
    const int16_t *w = s_sc + t;
    int wp = 0;
    for (int i = 0; i < SCOPE_N; ++i) {
        int a = w[i] < 0 ? -w[i] : w[i];
        if (a > wp) wp = a;
    }
    /* up at once, down slowly (about a second), never under SCOPE_MIN */
    float want = 1.1f * (wp > SCOPE_MIN ? wp : SCOPE_MIN);
    if (want > s_scale) s_scale = want;
    else s_scale += (want - s_scale) * 0.08f;
    mic_scope_cols(w, SCOPE_N, PLOT_W, s_mn, s_mx);
    for (int i = 0; i < PLOT_W; ++i) {
        int y0 = scope_y(s_mx[i]), y1 = scope_y(s_mn[i]);
        for (int y = y0; y <= y1; ++y) c->px[y * LCD_W + PLOT_X + i] = C_ACCENT;
    }
}

static void draw_scope(ui_canvas_t *c)
{
    uc_fill(c, PLOT_X, WAVE_Y, PLOT_W, WAVE_H, C_BLACK);
    draw_trace(c);
    ui_area_frame(c, PLOT_X - 1, WAVE_Y - 1, PLOT_W + 2, WAVE_H + 2, 1, C_DARK);
}

/* The kHz scale over the waterfall: a tick and its label every step, the edges' inside; a label
 * that would touch the last one is left out, the top edge's kept. */
static void axis_label(int f, int *lx, int *w)
{
    float span = span_hz();
    int col = mic_hz_col((float)f, span, PLOT_W), x = PLOT_X + col;
    if (f == (int)span) x = PLOT_X + PLOT_W - 1;
    char t[12];
    hz_label(t, sizeof t, f);
    *w = shell_text_w(t, 2);
    *lx = x - *w / 2;
    if (*lx < PLOT_X) *lx = PLOT_X;
    if (*lx + *w > PLOT_X + PLOT_W) *lx = PLOT_X + PLOT_W - *w;
}

static void draw_axis(ui_canvas_t *c)
{
    uc_fill(c, 0, AXIS_Y, LCD_W, AXIS_H, C_BLACK);
    float span = span_hz();
    int step = span > 12000 ? 4000 : span > 6000 ? 2000 : span > 3000 ? 1000 : span > 1500 ? 500 : 250;
    int top = ((int)span / step) * step, ex, ew;     /* the last label, at the top edge */
    axis_label(top, &ex, &ew);
    int lastx = -100;
    for (int f = 0; f <= (int)span; f += step) {
        int col = mic_hz_col((float)f, span, PLOT_W), x = PLOT_X + col;
        if (f == (int)span) x = PLOT_X + PLOT_W - 1;
        uc_fill(c, x, AXIS_Y + AXIS_H - 2, 1, 2, C_DIM);
        char t[12];
        hz_label(t, sizeof t, f);
        int lx, w;
        axis_label(f, &lx, &w);
        if (f != top && (lx < lastx + 6 || lx + w + 6 > ex)) continue;
        uc_text(c, lx, AXIS_Y + 1, t, 2, C_DIM);
        lastx = lx + w;
    }
}

static void draw_waterfall(ui_canvas_t *c)
{
    uc_fill(c, 0, WF_Y, LCD_W, WF_H, C_BLACK);
    const uint16_t *pal = ui_heat();         /* the SDR's colours: the theme's heat scale */
    if (!pal) return;
    uint32_t n = mic_rows();
    uint32_t key = (mic_session() * 131u + (uint32_t)s_span * 7u + mic_rate()) * 16u + (uint32_t)ui_theme();
    if (key != s_wfKey) {                    /* a new span, session or theme: every row made again */
        s_wfKey = key;
        memset(s_wfRow, 0, MIC_RING_ROWS * sizeof(uint32_t));
        mic_fold_map(MIC_BINS, mic_bin_hz(), span_hz(), PLOT_W, s_k0, s_k1);
    }
    for (int r = 0; r < WF_H && (uint32_t)r < n; ++r) {
        uint32_t idx = n - 1 - (uint32_t)r;
        uint16_t *px = s_wfPx + (idx % MIC_RING_ROWS) * PLOT_W;
        if (s_wfRow[idx % MIC_RING_ROWS] != idx + 1) {
            uint8_t fl = 0;
            const uint8_t *row = mic_row(idx, &fl);
            if (!row) break;
            mic_fold_mapped(row, s_k0, s_k1, s_cols, PLOT_W);
            const int lo = fl - 8;               /* 4 dB under the floor to 50 dB over */
            for (int i = 0; i < PLOT_W; ++i) {
                int v = (s_cols[i] - lo) * 255 / 100;
                px[i] = pal[v < 0 ? 0 : v > 255 ? 255 : v];
            }
            s_wfRow[idx % MIC_RING_ROWS] = idx + 1;
        }
        memcpy(c->px + (WF_Y + r) * LCD_W + PLOT_X, px, PLOT_W * sizeof(uint16_t));
    }
    s_shownRows = n;
    ui_area_frame(c, PLOT_X - 1, WF_Y - 1, PLOT_W + 2, WF_H + 2, 1, C_DARK);
}

/* A possible rotor, as the SDR marks FPV: a red dashed line down the waterfall at its blade-pass
 * frequency, a red tick on the scale at every harmonic found, and its name on the scale over the
 * line (on black, inside the plot, whole). */
static void draw_rotor(ui_canvas_t *c, const mic_rotor_mark_t *m)
{
    if (!m->on) return;
    float span = span_hz();
    int col = mic_hz_col(m->hz, span, PLOT_W);
    if (col < 0) return;
    int x = PLOT_X + col;
    for (int y = WF_Y; y < WF_Y + WF_H; y += 2) c->px[y * LCD_W + x] = C_RED;   /* every other pixel: clear over the low end's rumble */
    for (int h = 1; h <= MIC_ROTOR_HARM; ++h) {
        if (!(m->hmask & (1u << (h - 1)))) continue;
        int hc = mic_hz_col(h * m->hz, span, PLOT_W);
        if (hc >= 0) uc_fill(c, PLOT_X + hc, AXIS_Y + AXIS_H - 3, 1, 3, C_RED);
    }
    char t[24];
    snprintf(t, sizeof t, "ROTOR? %d HZ", (int)lroundf(m->hz));
    int tw = shell_text_w(t, 2), lx = x - tw / 2;
    if (lx < PLOT_X + 2) lx = PLOT_X + 2;
    if (lx + tw > PLOT_X + PLOT_W - 2) lx = PLOT_X + PLOT_W - 2 - tw;
    uc_fill(c, lx - 4, AXIS_Y, tw + 8, AXIS_H - 2, C_BLACK);
    uc_text(c, lx, AXIS_Y + 1, t, 2, C_RED);
}

static void draw_fail(ui_canvas_t *c)
{
    uc_fill(c, 0, WAVE_Y - 1, LCD_W, UI_BODY_H - WAVE_Y + 1, C_BLACK);
    const int y = WAVE_Y, h = UI_BODY_H - y;            /* 36 .. 146 */
    ui_block(c, 4, y, LCD_W - 8, h, UI_ALERT);
    uc_text_c(c, 4, LCD_W - 8, y + 10, "NO MICROPHONE", 3, C_WHITE);
    ui_text_box(c, 12, y + 32, LCD_W - 24, 38, mic_error()[0] ? mic_error() : "THE PDM RECEIVER DID NOT START", 2, C_DIM);
    uc_text_c(c, 4, LCD_W - 8, y + 74, "PDM MIC: CLOCK D0 (GPIO1)", 2, C_DIM);
    uc_text_c(c, 4, LCD_W - 8, y + 88, "DATA D1 (GPIO2)", 2, C_DIM);
}

static void note_shown(void)
{
    s_shownState = mic_state();
    s_shownStuck = mic_stuck();
    s_shownHeld = mic_held();
    s_shownSession = mic_session();
    s_drawMs = millis();
}

static void draw_all(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px || !buffers()) return;
    s_wfDue = false;                         /* all of it goes now */
    mic_rotor_now(&s_rm);
    s_axisKey = (s_rm.on ? ((uint32_t)lroundf(s_rm.hz) * 2654435761u) ^ s_rm.hmask ^ 1u : 0u) ^ ((uint32_t)s_span << 28);
    s_axisDue = false;
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    draw_header(c);
    draw_strip(c);
    if (mic_state() == MIC_FAIL) draw_fail(c);
    else {
        draw_scope(c);
        draw_axis(c);
        draw_waterfall(c);
        draw_rotor(c, &s_rm);
    }
    ui_push_all();
    note_shown();
}

/* New rows: the strip, the waveform, the scale and the waterfall drawn, the strip and the waveform
 * sent; the scale and the waterfall go in the loop's next pass (mic_tick), so no pass holds the
 * loop long: it also
 * reads the buttons (a quick press lasts about 90 ms), drains the C5's link and runs the BLUE mode. */
static void draw_live(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px || !buffers()) return;
    uint32_t t0 = micros();
    mic_rotor_now(&s_rm);
    draw_strip(c);
    draw_scope(c);
    draw_axis(c);
    draw_waterfall(c);
    draw_rotor(c, &s_rm);
    uint32_t key = s_rm.on ? ((uint32_t)lroundf(s_rm.hz) * 2654435761u) ^ s_rm.hmask ^ 1u : 0u;
    key ^= (uint32_t)s_span << 28;
    if (key != s_axisKey) {                  /* the mark came, went or moved: the scale goes too */
        s_axisKey = key;
        s_axisDue = true;
    }
    uint32_t t1 = micros();
    ui_push(0, STRIP_Y, LCD_W, STRIP_H);
    ui_push(PLOT_X - 1, WAVE_Y - 1, PLOT_W + 2, WAVE_H + 2);
    s_wfDue = true;
    uint32_t t2 = micros();
    g_mic_draw_us = (g_mic_draw_us * 7 + (t1 - t0)) / 8;
    g_mic_push_us = (g_mic_push_us * 7 + (t2 - t1)) / 8;
    note_shown();
}

static void push_waterfall(void)                /* and the scale over it when the mark changed */
{
    s_wfDue = false;
    if (s_axisDue) ui_push(PLOT_X, AXIS_Y, PLOT_W, WF_Y + WF_H - AXIS_Y);
    else ui_push(PLOT_X, WF_Y, PLOT_W, WF_H);
    s_axisDue = false;
}

/* narrower 1: the next span down; -1: the next up, until the whole band is in view */
static void span_step(int narrower)
{
    int s = s_span - narrower;
    if (s < 0 || s >= N_SPANS) return;
    if (narrower < 0 && k_spans[s_span] >= mic_rate() / 2.0f) return;
    s_span = s;
    draw_all();
}

/* Two fingers: a span step for every PINCH_PX their distance changes (narrower as they spread). */
static void pinch_tick(void)
{
    int x1, y1, x2, y2;
    uint32_t gen;
    bool multi;
    int f = shell_fingers(&x1, &y1, &x2, &y2, &gen, &multi);
    if (f >= 2) {
        int d = (int)lroundf(hypotf((float)(x2 - x1), (float)(y2 - y1)));
        if (!s_pinch || gen != s_pinchGen) {
            s_pinch = true;
            s_pinchGen = gen;
            s_pinchD = d;
        } else if (d - s_pinchD >= PINCH_PX) {
            span_step(1);
            s_pinchD = d;
        } else if (s_pinchD - d >= PINCH_PX) {
            span_step(-1);
            s_pinchD = d;
        }
    } else if (!f) {
        s_pinch = false;
    }
}

/* ------------------------------------------------------------ the app */
static void mic_enter(void)
{
    if (ui_theme_redrawing()) {              /* the theme changed: the same view in its colours */
        draw_all();
        return;
    }
    s_pinch = false;
    s_scale = SCOPE_MIN;
    s_levelMax = s_levelShown = -140.0f;
    s_numMs = millis();
    mic_hold(false);
    mic_want(MIC_BY_SCREEN, true);
    draw_all();
}

static void mic_exit(void)
{
    mic_hold(false);
    mic_want(MIC_BY_SCREEN, false);
}

static void mic_tick(void)
{
    uint32_t now = millis();
    if (s_tickMs && now - s_tickMs > s_gapMax) s_gapMax = now - s_tickMs;   /* the longest pass this second */
    s_tickMs = now;
    if (now - s_gapMs >= 1000) {
        g_mic_gap_ms = s_gapMax;
        s_gapMax = 0;
        s_gapMs = now;
    }
    pinch_tick();
    float lv = mic_level_db();               /* the level shown: the loudest of the last 250 ms */
    if (lv > s_levelMax) s_levelMax = lv;
    if (now - s_numMs >= 250) {
        s_levelShown = s_levelMax;
        s_levelMax = -140.0f;
        s_numMs = now;
    }
    if ((int)mic_state() != s_shownState || mic_session() != s_shownSession || mic_stuck() != s_shownStuck ||
        mic_held() != s_shownHeld) {
        draw_all();
        return;
    }
    if (s_wfDue) {                           /* the last redraw's waterfall, this pass */
        push_waterfall();
        return;
    }
    if (mic_state() == MIC_FAIL) return;     /* the failure card stays: no live view over it */
    if (mic_held()) return;                  /* paused: the picture stays */
    if ((mic_rows() != s_shownRows && now - s_drawMs >= 40) || now - s_drawMs >= 500) draw_live();
}

static bool mic_touch(touch_event_t ev, int x, int y)
{
    (void)x;
    (void)y;
    if (ev == TOUCH_TAP) {                   /* pause, or on again */
        if (mic_state() == MIC_RUN) mic_hold(!mic_held());
        return true;
    }
    if (ev == TOUCH_SWIPE_LEFT || ev == TOUCH_SWIPE_RIGHT) return true;
    return false;                            /* a hold or a swipe down: up a menu */
}

static bool mic_button(int btn, bool long_press)
{
    if (long_press) return false;
    span_step(btn == 0 ? 1 : -1);            /* the top one narrower, the bottom one wider */
    return true;
}

const App k_app_mic = { "ROTOR MIC", mic_enter, mic_exit, mic_tick, mic_touch, mic_button, false, false };
