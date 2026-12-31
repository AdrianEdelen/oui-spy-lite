/**
 * app_sdr.cpp - SDR: the C5's radio, or a PlutoSDR on the display's USB-C (SOURCE in the options), as a
 * spectrum analyser, laid out like Gqrx (SDR.md). One
 * module: ESP-SDR in the C5's own third slot (C5VRX for FPV and the scanner stay beside it), over
 * what the C5 really receives, 2095 to 2715 and 4730 to 6000 MHz (sdr_bands.h, measured), the
 * scroll going straight across the gap between them; the S3 keeps the phone's Bluetooth. A strip (the radio, the centre
 * frequency, the span, the gain), the spectrum under it (the newest line filled in the theme's
 * accent, the peak hold in its title colour, a 10 dB grid, the edges' frequencies, the band's
 * channels, the drone channels, the marks) and the waterfall under that, newest on top.
 *
 * Marks (sdr_marks.h): a possible FPV transmitter in red with its channel, cell carriers with their
 * band, busy Wi-Fi channels, Bluetooth channels. Drone channels: the 5.8 GHz analog FPV bands'
 * channels as ticks; the cellular bands (and 4.9 GHz public safety) as bars with their names.
 *
 * Moving about: drag sideways to scroll up and down the spectrum (the C5 is retuned as the finger
 * goes, a flick carries on and eases out, the waterfall slides along); hold the top or bottom
 * button to scroll up or down, faster the longer it is held; a press is the next or previous
 * channel. Two fingers narrow or widen the span (80, 40, 20, 10, 8, 4 MHz; the Pluto's 56 to 3).
 * What a receiver covers, its spans and its bands are sdr_receiver()'s. Swipe down for the
 * shortcuts (BLUETOOTH, WI-FI, 5G WI-FI, FPV), up for the options; BAND and MENU in the header
 * too. A hold on the screen or the bottom button twice goes back one level (sdr_back), as
 * everywhere. Every setting goes through the console's `sdr` verbs or the SDR service, so the
 * phone follows.
 */
#include <Arduino.h>
#include <ctype.h>
#include <esp_heap_caps.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "apps.h"
#include "fox_hunt.h"
#include "launcher.h"
#include "rb_mesh.h"
#include "sdr_bands.h"
#include "sdr_link.h"
#include "sdr_proto.h"
#include "shell.h"
#include "ui_bar.h"
#include "ui_kit.h"
#include "ui_menu.h"
#include "ui_pages.h"

/* ------------------------------------------------------------ layout */
#define AREA_Y     (UI_HDR_H + 1)            /* 19 */
#define AREA_H     (UI_BODY_H - AREA_Y)      /* 128: the bottom bar under it */
#define PLOT_X     16
#define PLOT_W     SDR_COLS                  /* 288 */
#define STRIP_H    14                        /* a block of size-2 words */
#define SPEC_H     62                        /* the spectrum alone; the waterfall has what is left (44) */
#define LBL_Y      5                         /* the channels' names, under the ticks along the plot's top */
#define RANGE      140                       /* codes a spectrum shows: 70 dB */
#define PINCH_PX   40                        /* fingers' distance change for one span step (ui_zoom.h's) */
#define BAND_X     196                       /* the header's BAND button */
#define MENU_X     258                       /* ... and MENU */

enum { PANE_S3, PANE_C5, PANES };

typedef struct {
    int y, h;                                /* h 0: not shown */
    int spec_y, spec_h, wf_y, wf_h;
    bool solo;
} box_t;

static int s_solo = PANE_C5;                 /* the C5 alone, full screen (the S3 pane is another module's) */
static bool s_menu, s_direct, s_close;
static uint32_t s_seq, s_drawMs, s_chromeMs, s_shownCfg;
static int s_shownPhase = -1;
/* a drag tuning the C5: how far the finger is from where it began */
static bool s_dragging;
static int s_dragDx, s_dragPane, s_dragShown;
/* The scroll: the view as a drag, a flick or a held button moves it (MHz, fractional). The C5 is
 * retuned to it every RETUNE_MS and the picture drawn shifted by what is left over; the service
 * slides the waterfall and the peak hold along (sdr_link.cpp slide_spectrum). */
#define RETUNE_MS  40                         /* a retune costs the C5 about 20 ms of its stream */
#define FLING_MS   600                       /* a flick's speed falls to 5 % in this */
#define SDR_SWIPE_PX 30
static bool s_scroll;
static double s_view, s_vel;                 /* on the receiver's axis (sdr_recv_axis: MHz, the C5's gap taken out), MHz a second */
static int s_holdBtn = -1;                   /* a button held: 0 the top one (up), 1 the bottom one */
static uint32_t s_holdMs, s_stepMs, s_retuneMs, s_trackMs, s_scrollMs;
static long s_sentMhz;
static double s_dragMhz0, s_trackMhz;
static int s_shownShift;
static bool s_noWf;                          /* this redraw leaves the waterfall as it is (draw_scroll) */
/* An FPV mark's WATCH chip (over the waterfall), and the picture-in-picture while watching: the C5's
 * FPV receiver on that channel, its picture at half size (112 x 84) at the right, a line of words
 * over it and under it (size 2 needs the box wider than the picture). */
#define PIP_CAP 13
#define PIP_W   134
#define PIP_H   (PIP_CAP + IMG_H / 2 + PIP_CAP)   /* 110 */
#define PIP_X   (LCD_W - PIP_W - 4)
#define PIP_Y   (UI_BODY_H - PIP_H)
static int s_chipX = -1, s_chipY, s_chipW, s_chipH;
static char s_chipCh[4];
/* HUNT, beside WATCH: that FPV mark hunted (the hunt below) */
static int s_huntX = -1, s_huntY, s_huntW, s_huntH;
static uint16_t s_markMhz;
static uint8_t s_markW;
static char s_markName[24];
static uint32_t s_pipMs;
/* a swipe up or down (a drag mostly up or down) */
static bool s_vdrag;
static int s_vdy;
/* the shortcuts, a swipe down */
static bool s_short;
static void scroll_end(void);
/* a pinch: the fingers' distance at the last step */
static bool s_pinch;
static int s_pinchD;
static uint32_t s_pinchGen;
static int s_bottom = -1;                    /* the C5 spectrum's scale, eased */

/* In PSRAM (the S3's internal RAM is the radios'): the spectrum and peak hold folded to the plot's
 * columns. The waterfall's colours are the theme's heat scale (ui_heat). */
static uint8_t *s_spec, *s_peak;

/* A setting from the screen: the SDR's own verbs straight to the service, quietly (every console
 * line goes to the phone over Bluetooth too: the state goes out at its usual rate instead of an OK
 * and a state line for every tap); anything else through the console. */
static void cmd(const char *verb)
{
    if (!strncmp(verb, "sdr", 3) && (verb[3] == ' ' || !verb[3])) sdr_console_quiet(String(verb + 3));
    else rbmesh_console_line(verb);
}

static box_t pane_box(int pane)
{
    box_t b = {};
    if (s_solo >= 0 && s_solo != pane) return b;
    b.solo = s_solo == pane;
    int h = b.solo ? AREA_H : (AREA_H - 1) / 2;   /* 128 alone, 63 each */
    b.y = AREA_Y + (b.solo || pane == PANE_S3 ? 0 : h + 1);
    b.h = h;
    /* the strip a row down; under it the spectrum's and the waterfall's areas, each in its own
     * frame, 2 px apart, the waterfall's frame on the pane's last row */
    b.spec_y = b.y + 1 + STRIP_H + 2;
    b.spec_h = b.solo ? SPEC_H : 20;
    b.wf_y = b.spec_y + b.spec_h + 1 + 2 + 1;
    b.wf_h = b.y + b.h - 1 - b.wf_y;
    return b;
}

static int pane_at(int y)
{
    for (int p = 0; p < PANES; ++p) {
        box_t b = pane_box(p);
        if (b.h && y >= b.y && y < b.y + b.h) return p;
    }
    return -1;
}

static bool buffers(void)
{
    if (!s_spec) s_spec = (uint8_t *)heap_caps_calloc(2, PLOT_W, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_spec) s_peak = s_spec + PLOT_W;
    return s_spec != nullptr;
}

/* ------------------------------------------------------------ colours */
static uint16_t c565(uint8_t r, uint8_t g, uint8_t b) { return rgb565_swapped(r, g, b); }
static void unpack(uint16_t px, int *r, int *g, int *b)
{
    uint16_t v = (uint16_t)((px >> 8) | (px << 8));
    *r = (v >> 11) << 3;
    *g = ((v >> 5) & 63) << 2;
    *b = (v & 31) << 3;
}
static uint16_t mix(uint16_t a, uint16_t b, int t256)
{
    int ar, ag, ab, br, bg, bb;
    unpack(a, &ar, &ag, &ab);
    unpack(b, &br, &bg, &bb);
    return c565((uint8_t)(ar + (br - ar) * t256 / 256), (uint8_t)(ag + (bg - ag) * t256 / 256), (uint8_t)(ab + (bb - ab) * t256 / 256));
}

/* ------------------------------------------------------------ text */
static void band_text(char *o, size_t n)
{
    const sdr_band_t *b = sdr_band_at(sdr_band());
    if (sdr_band() == sdr_band_manual()) snprintf(o, n, "MANUAL");
    else if (!sdr_chan()) snprintf(o, n, "%s", b->name);
    else if (!strncmp(b->id, "fpv", 3)) snprintf(o, n, "FPV %s", sdr_band_ch_name(sdr_band(), sdr_chan()));
    else if (b->ch[0].name[0] >= '0' && b->ch[0].name[0] <= '9') snprintf(o, n, "%s CH %s", b->name, sdr_band_ch_name(sdr_band(), sdr_chan()));
    else snprintf(o, n, "%s %s", b->name, sdr_band_ch_name(sdr_band(), sdr_chan()));
}

static void mhz_text(char *o, size_t n, double hz)
{
    if (sdr_span_hz() <= 20000000u) snprintf(o, n, "%.1f", hz / 1e6);
    else snprintf(o, n, "%.0f", hz / 1e6);
}

static const char *gain_text(void)
{
    static char t[12];
    if (sdr_gain() < 0) return "AGC";
    snprintf(t, sizeof t, "G%d", sdr_gain());
    return t;
}

static const char *upper(const char *in)
{
    static char t[96];
    size_t i = 0;
    for (; in[i] && i + 1 < sizeof t; ++i) t[i] = (char)toupper((unsigned char)in[i]);
    t[i] = '\0';
    return t;
}

/* Where the drag would tune the C5 (MHz): the spectrum follows the finger, so a drag to the
 * right brings lower frequencies into view. */
static long drag_target(void) { return lround(sdr_recv_from_axis(sdr_receiver(), s_view)); }

static double span_mhz(void) { return sdr_span_hz() / 1e6; }

/* How far the picture is drawn shifted: what the C5's retune has not caught up with yet. */
static int scroll_shift(void)
{
    if (!s_scroll) return 0;
    return (int)lround((sdr_recv_axis(sdr_receiver(), sdr_center_mhz()) - s_view) * PLOT_W / span_mhz());
}

static bool pluto(void) { return sdr_source() == SDR_SRC_PLUTO; }

static bool phoneFresh();
static bool sourceTabs;

/* ------------------------------------------------------------ the header */
static void draw_header(ui_canvas_t *c)
{
    uc_fill(c, 0, 0, LCD_W, UI_HDR_H, C_BLACK);
    sourceTabs = phoneFresh();
    if (sourceTabs) {
        uc_text(c, UI_SAFE_X, 4, "C5", 2, C_WHITE);
        uc_text(c, 62, 4, "PLUTO", 2, C_CYAN);
        uc_text(c, BAND_X, 4, "BAND", 2, C_CYAN);
        uc_text_r(c, LCD_W - UI_SAFE_X, 4, "MENU", 2, C_CYAN);
        return;
    }
    char page[32];
    band_text(page, sizeof page);
    const char *who = pluto() ? "PLUTO" : "SDR";
    if (UI_SAFE_X + shell_text_w(who, 2) + 8 + shell_text_w(page, 2) > MENU_X - 8) who = "SDR";   /* the band's name goes first */
    uc_text(c, UI_SAFE_X, 4, who, 2, C_CYAN);
    int px = UI_SAFE_X + shell_text_w(who, 2) + 8;
    /* the band's name whole: a long one takes BAND's place (a tap on the name opens the bands too) */
    bool band = px + shell_text_w(page, 2) <= BAND_X - 8;
    uc_text(c, px, 4, page, 2, C_TITLE);
    if (band) uc_text(c, BAND_X, 4, "BAND", 2, C_CYAN);
    uc_text_r(c, LCD_W - UI_SAFE_X, 4, "MENU", 2, C_CYAN);
}

/* ------------------------------------------------------------ a pane's parts */
/* The strip: a block of size-2 words. Where the line will not fit (a sweep's pass time at the
 * right) the double spaces close up, then the span goes: the plot's edges say it. */
static void draw_strip(ui_canvas_t *c, const box_t *b, int pane)
{
    const int y = b->y + 1, ty = y + 2, x0 = 10, x1 = LCD_W - 10;
    ui_block(c, 4, y, LCD_W - 8, STRIP_H, UI_NORMAL);
    if (pane == PANE_S3) {
        uc_text(c, x0, ty, "2.4 GHZ", 2, C_DIM);
        uc_text_r(c, x1, ty, b->solo ? "TAP: BOTH RADIOS" : "NOT CAPTURING", 2, C_YELLOW);
        return;
    }
    char t[48], r[20];
    r[0] = 0;
    uint16_t rcol = C_DIM;
    if (sdr_phase() == SDRP_RUN && sdr_sweeping()) {          /* a sweep: how long a pass takes */
        uint32_t ms = sdr_sweep_pass_ms();
        if (ms) snprintf(r, sizeof r, "SWEEP %u.%uS", (unsigned)(ms / 1000), (unsigned)(ms % 1000 / 100));
        else snprintf(r, sizeof r, "SWEEPING");
        rcol = C_CYAN;
    } else if (sdr_phase() == SDRP_RUN) {
        snprintf(r, sizeof r, "%u/S", sdr_fps());
        rcol = sdr_streaming() ? C_ACCENT : C_DIM;
    }
    if (r[0]) uc_text_r(c, x1, ty, r, 2, rcol);
    bool drag = s_scroll;
    unsigned mhz = drag ? (unsigned)drag_target() : sdr_center_mhz();
    snprintf(t, sizeof t, "%u", mhz);
    uc_text(c, x0, ty, t, 2, drag ? C_YELLOW : C_WHITE);
    int x = x0 + shell_text_w(t, 2) + 8;
    uc_text(c, x, ty, "MHZ", 2, C_DIM);
    x += shell_text_w("MHZ", 2) + 14;
    const int room = (r[0] ? x1 - shell_text_w(r, 2) - 14 : x1) - x;
    const unsigned long span = (unsigned long)(sdr_span_hz() / 1000000u);
    const char *det = sdr_det_max() ? "MAX" : "AVG";
    for (int k = 0; k < 4; ++k) {
        const char *sp = k & 1 ? " " : "  ";
        if (k < 2) snprintf(t, sizeof t, "SPAN %lu%s%s%s%s%s%s", span, sp, gain_text(), sp, det, sdr_hold() ? sp : "", sdr_hold() ? "HOLD" : "");
        else snprintf(t, sizeof t, "%s%s%s%s%s", gain_text(), sp, det, sdr_hold() ? sp : "", sdr_hold() ? "HOLD" : "");
        if (shell_text_w(t, 2) <= room) break;
    }
    uc_text(c, x, ty, t, 2, C_DIM);
}

/* The plot's bottom (power code): 8 dB under the floor, or higher when the strongest would not
 * fit under the top with 10 dB to spare; eased, so the scale does not jump. */
static int scale_bottom(bool have)
{
    int fl = sdr_floor(), mx = 0;
    if (have)
        for (int i = 0; i < PLOT_W; ++i)
            if (s_spec[i] > mx) mx = s_spec[i];
    int b1 = fl - 16, b2 = mx + 20 - RANGE;
    int want = b1 > b2 ? b1 : b2;
    if (want < 0) want = 0;
    if (s_bottom < 0 || want - s_bottom > 40 || s_bottom - want > 40) s_bottom = want;
    else s_bottom += (want - s_bottom) / 4;
    return s_bottom;
}

static int level_y(const box_t *b, int v, int bottom)
{
    int y = b->spec_y + b->spec_h - 1 - (v - bottom) * (b->spec_h - 1) / RANGE;
    return y < b->spec_y ? b->spec_y : y > b->spec_y + b->spec_h - 1 ? b->spec_y + b->spec_h - 1 : y;
}

/* The drone channels in view: the 5.8 GHz analog FPV bands' channels (R, F, A, B, E, L) as ticks
 * along the top of the spectrum, Raceband's longer and named first, the others named too once the
 * span is 120 MHz or narrower, where there is room. Unnamed under a band's own channel names. */
static void draw_drone_ticks(ui_canvas_t *c, const box_t *b, int shift, bool labels)
{
    double f0 = sdr_center_mhz() * 1e6, fs = sdr_span_hz();
    double lo = (f0 - fs / 2) / 1e6, hi = (f0 + fs / 2) / 1e6;
    if (hi < 5300 || lo > 5960) return;
    static const char *const k_ids[] = { "fpvr", "fpvf", "fpva", "fpvb", "fpve", "fpvl" };
    int taken[48][2], nt = 0;
    const bool all = fs <= 120e6;
    for (unsigned k = 0; k < sizeof k_ids / sizeof k_ids[0]; ++k) {
        const sdr_band_t *band = sdr_band_at(sdr_band_find(k_ids[k]));
        if (!band) continue;
        for (int i = 0; i < band->nch; ++i) {
            int col = sdr_hz_col(f0, fs, PLOT_W, band->ch[i].mhz * 1e6);
            if (col < 0) continue;
            int x = PLOT_X + col + shift;
            if (x < PLOT_X || x >= PLOT_X + PLOT_W) continue;
            uc_fill(c, x, b->spec_y, 1, k == 0 ? 4 : 2, k == 0 ? C_DIM : C_DARK);
            if (!labels || !(k == 0 || all) || b->spec_h <= 40 || nt >= 48) continue;
            const char *nm = band->ch[i].name;
            int w = shell_text_w(nm, 2), lx = x - w / 2;
            if (lx < PLOT_X + 2 || lx + w > PLOT_X + PLOT_W - 2) continue;
            bool clash = false;                       /* a space between names, as between words */
            for (int t = 0; t < nt; ++t)
                if (lx - 8 < taken[t][1] && lx + w + 8 > taken[t][0]) clash = true;
            if (clash) continue;
            uc_text(c, lx, b->spec_y + LBL_Y, nm, 2, k == 0 ? C_DIM : C_DARK);
            taken[nt][0] = lx;
            taken[nt][1] = lx + w;
            nt++;
        }
    }
}

/* The cellular bands in view (sdr_bands.h) and the 4.9 GHz public-safety band: a bar along the top of
 * the spectrum over each band's extent, a band inside another (B30 in B40) a row under it, the
 * name at the bar's start where it fits inside it and clears the last one. */
static void draw_cell_bands(ui_canvas_t *c, const box_t *b, int shift, bool labels)
{
    static const sdr_cell_t k_ps = { "PS4.9", 4940, 4990 };
    const sdr_cell_t *cb = nullptr;
    const int n = sdr_cell_bands(&cb);
    const double f0 = sdr_center_mhz(), span = span_mhz();
    const double lo = f0 - span / 2;
    int lastx = -100;
    for (int i = 0; i <= n; ++i) {
        const sdr_cell_t *k = i < n ? &cb[i] : &k_ps;
        if (k->hi < lo || k->lo > lo + span) continue;
        bool inner = false;                             /* inside a wider band: a row lower */
        for (int j = 0; j < n; ++j)
            if (&cb[j] != k && cb[j].lo <= k->lo && cb[j].hi >= k->hi && cb[j].hi - cb[j].lo > k->hi - k->lo) inner = true;
        int x0 = PLOT_X + (int)lround((k->lo - lo) / span * PLOT_W) + shift;
        int x1 = PLOT_X + (int)lround((k->hi - lo) / span * PLOT_W) + shift;
        const bool cut0 = x0 < PLOT_X, cut1 = x1 > PLOT_X + PLOT_W - 1;
        if (cut0) x0 = PLOT_X;
        if (cut1) x1 = PLOT_X + PLOT_W - 1;
        if (x1 <= x0) continue;
        const int y = b->spec_y + (inner ? 2 : 0);
        uc_fill(c, x0, y, x1 - x0 + 1, 1, C_DIM);
        if (!cut0) uc_fill(c, x0, y, 1, 3, C_DIM);
        if (!cut1) uc_fill(c, x1, y, 1, 3, C_DIM);
        if (!labels || b->spec_h <= 40) continue;
        const int w = shell_text_w(k->name, 2), lx = x0 + 2;
        if (lx < lastx + 8 || lx + w > x1 - 1) continue;
        uc_text(c, lx, b->spec_y + LBL_Y, k->name, 2, C_DIM);
        lastx = lx + w;
    }
}

/* The marks (sdr_marks.h, SDR.md "Marks"): a possible FPV transmitter in red, the alert colour,
 * a dashed line down through the plot and its channel and frequency; a cell carrier a bracket over
 * its measured width in the theme's accent, named by its band; a busy Wi-Fi channel a bracket over
 * its 20 MHz in the theme's title colour; a Bluetooth channel a tick in white. The
 * labels take two rows under the band's channel names and never overlap: FPV's go first. */
static void draw_marks(ui_canvas_t *c, const box_t *b, int shift)
{
    const sdr_mark_t *mk = nullptr;
    int n = sdr_marks_now(&mk);
    if (n <= 0 || !mk || b->spec_h < 30) return;
    double f0 = sdr_center_mhz() * 1e6, fs = sdr_span_hz();
    int used[2][SDR_MARKS_MAX][2], nused[2] = { 0, 0 };     /* each label row's taken spans */
    const int row_y[2] = { b->spec_y + LBL_Y + 12, b->spec_y + LBL_Y + 24 };
    for (int i = 0; i < n; ++i) {
        const sdr_mark_t *m = &mk[i];
        int col = sdr_hz_col(f0, fs, PLOT_W, m->mhz * 1e6);
        if (col < 0) continue;
        int x = PLOT_X + col + shift;
        if (x < PLOT_X || x >= PLOT_X + PLOT_W) continue;
        uint16_t colr = m->k == SDR_MARK_FPV ? C_RED : m->k == SDR_MARK_CELL ? C_CYAN : m->k == SDR_MARK_WIFI ? C_TITLE : C_WHITE;
        if (m->k == SDR_MARK_FPV) {
            for (int y = b->spec_y; y < b->spec_y + b->spec_h; y += 2) c->px[y * LCD_W + x] = colr;
        } else if (m->k == SDR_MARK_WIFI || m->k == SDR_MARK_CELL) {
            const double half = m->k == SDR_MARK_WIFI ? 10e6 : (m->w ? m->w : 10) * 0.5e6;   /* a carrier: its own width */
            const int hw = (int)(half / fs * PLOT_W + 0.5), y = b->spec_y + (m->k == SDR_MARK_CELL ? 4 : 1);
            int x0 = x - hw < PLOT_X ? PLOT_X : x - hw, x1 = x + hw >= PLOT_X + PLOT_W ? PLOT_X + PLOT_W - 1 : x + hw;
            uc_fill(c, x0, y, x1 - x0 + 1, 1, colr);
            uc_fill(c, x0, y, 1, 4, colr);
            uc_fill(c, x1, y, 1, 4, colr);
        } else {
            uc_fill(c, x, b->spec_y, 1, 5, colr);
        }
        char t[20];
        if (m->k == SDR_MARK_FPV && m->l[0]) snprintf(t, sizeof t, "FPV %s %u", m->l, (unsigned)m->mhz);
        else if (m->k == SDR_MARK_FPV) snprintf(t, sizeof t, "FPV %u", (unsigned)m->mhz);
        else snprintf(t, sizeof t, "%s %s", sdr_mark_kind_name(m->k), m->l);
        int tw = shell_text_w(t, 2), lx = x - tw / 2;
        if (lx < PLOT_X + 2) lx = PLOT_X + 2;
        if (lx + tw > PLOT_X + PLOT_W - 2) lx = PLOT_X + PLOT_W - 2 - tw;
        for (int r = 0; r < 2; ++r) {
            bool clash = false;
            for (int k = 0; k < nused[r]; ++k)
                if (lx - 4 < used[r][k][1] && lx + tw + 4 > used[r][k][0]) clash = true;
            if (clash) continue;
            uc_fill(c, lx - 2, row_y[r] - 1, tw + 4, 12, C_BLACK);
            uc_text(c, lx, row_y[r], t, 2, colr);
            used[r][nused[r]][0] = lx;
            used[r][nused[r]][1] = lx + tw;
            nused[r]++;
            break;
        }
    }
}

static void draw_spectrum(ui_canvas_t *c, const box_t *b, bool have, int shift)
{
    uc_fill(c, 0, b->spec_y, LCD_W, b->spec_h, C_BLACK);
    int bottom = scale_bottom(have);
    /* every 20 dB its level, inside the plot's left edge (size 2 has no room outside it), clear of
     * the names along the top and the edge's frequency at the foot; drawn over the trace */
    int lv[8], ly[8], nl = 0;
    for (int v = ((bottom + 19) / 20) * 20; v <= bottom + RANGE; v += 20) {   /* every 10 dB */
        int y = level_y(b, v, bottom);
        for (int x = PLOT_X; x < PLOT_X + PLOT_W; x += 3) c->px[y * LCD_W + x] = C_DARK;
        if (b->solo && (v / 20) % 2 == 0 && y - 5 > b->spec_y + LBL_Y + 10 && y + 6 < b->spec_y + b->spec_h - 12 && nl < 8) {
            lv[nl] = v / 2;
            ly[nl++] = y;
        }
    }
    int lo_x = PLOT_X + PLOT_W / 2 + shift;                       /* the LO, where it is */
    if (lo_x >= PLOT_X && lo_x < PLOT_X + PLOT_W)
        for (int y = b->spec_y; y < b->spec_y + b->spec_h; y += 3) c->px[y * LCD_W + lo_x] = C_DARK;

    double f0 = sdr_center_mhz() * 1e6, fs = sdr_span_hz();
    const sdr_band_t *band = sdr_band_at(sdr_band());
    bool names = band && band->nch && !sdr_chan() && !shift;
    draw_drone_ticks(c, b, shift, !names);
    draw_cell_bands(c, b, shift, !names);
    if (names) {                                               /* the band's channels on its view */
        int lastx = -100;
        for (int i = 0; i < band->nch; ++i) {
            int col = sdr_hz_col(f0, fs, PLOT_W, band->ch[i].mhz * 1e6);
            if (col < 0) continue;
            int x = PLOT_X + col;
            for (int y = b->spec_y; y < b->spec_y + 3; ++y) c->px[y * LCD_W + x] = C_DIM;
            int w = shell_text_w(band->ch[i].name, 2);
            if (b->spec_h > 40 && x - w / 2 > lastx + 8 && x - w / 2 >= PLOT_X + 2 && x + w / 2 < PLOT_X + PLOT_W - 2) {
                uc_text(c, x - w / 2, b->spec_y + LBL_Y, band->ch[i].name, 2, C_DIM);
                lastx = x + w / 2;
            }
        }
    }
    if (have) {
        uint16_t acc = C_CYAN, fill = mix(C_BLACK, C_CYAN, 70), peakc = C_TITLE;
        int prev = -1;
        for (int i = 0; i < PLOT_W; ++i) {
            int k = i - shift;                                  /* the drag slides the picture */
            if (k < 0 || k >= PLOT_W) {
                prev = -1;
                continue;
            }
            int x = PLOT_X + i, y = level_y(b, s_spec[k], bottom);
            for (int yy = y + 1; yy < b->spec_y + b->spec_h; ++yy) c->px[yy * LCD_W + x] = fill;
            int a = prev < 0 ? y : prev;
            int y0 = a < y ? a : y, y1 = a < y ? y : a;
            for (int yy = y0; yy <= y1; ++yy) c->px[yy * LCD_W + x] = acc;
            prev = y;
            if (sdr_hold() && s_peak[k] > s_spec[k] + 2) c->px[level_y(b, s_peak[k], bottom) * LCD_W + x] = peakc;
        }
    }
    for (int i = 0; i < nl; ++i) {
        char t[8];
        snprintf(t, sizeof t, "%d", lv[i]);
        uc_fill(c, PLOT_X, ly[i] - 5, shell_text_w(t, 2) + 4, 12, C_BLACK);
        uc_text(c, PLOT_X + 2, ly[i] - 4, t, 2, C_DARK);
    }
    draw_marks(c, b, shift);
    unsigned slo, shi;                                         /* a sweep: the step it is taking now */
    if (sdr_sweep_step(&slo, &shi)) {
        int c0 = sdr_hz_col(f0, fs, PLOT_W, slo * 1e6), c1 = sdr_hz_col(f0, fs, PLOT_W, shi * 1e6);
        if (c0 < 0) c0 = 0;
        if (c1 < 0 || c1 > PLOT_W - 1) c1 = PLOT_W - 1;
        if (c1 > c0) uc_fill(c, PLOT_X + c0 + shift, b->spec_y + b->spec_h - 2, c1 - c0, 2, C_CYAN);
        /* the scan line: top to bottom at the step's LO, over the trace, so the scan is seen going
         * through the range */
        int cl = sdr_hz_col(f0, fs, PLOT_W, (slo + shi) / 2.0 * 1e6), x = PLOT_X + cl + shift;
        if (cl >= 0 && x >= PLOT_X && x < PLOT_X + PLOT_W)
            for (int y = b->spec_y; y < b->spec_y + b->spec_h - 2; ++y) c->px[y * LCD_W + x] = C_TITLE;
    }
    /* the edges' frequencies, inside the plot's corners */
    char lo[16], hi[16];
    double dshift = shift * fs / PLOT_W;
    mhz_text(lo, sizeof lo, f0 - fs / 2 - dshift);
    mhz_text(hi, sizeof hi, f0 + fs / 2 - dshift);
    int ty = b->spec_h > 40 ? b->spec_y + b->spec_h - 11 : b->spec_y + 1;
    int lw = shell_text_w(lo, 2), hw = shell_text_w(hi, 2);
    uc_fill(c, PLOT_X, ty - 1, lw + 4, 12, C_BLACK);                    /* readable over the trace */
    uc_fill(c, PLOT_X + PLOT_W - 4 - hw, ty - 1, hw + 4, 12, C_BLACK);
    uc_text(c, PLOT_X + 2, ty, lo, 2, shift ? C_YELLOW : C_DIM);
    uc_text_r(c, PLOT_X + PLOT_W - 2, ty, hi, 2, shift ? C_YELLOW : C_DIM);
    ui_area_frame(c, PLOT_X - 1, b->spec_y - 1, PLOT_W + 2, b->spec_h + 2, 1, C_DARK);
}

static void draw_waterfall(ui_canvas_t *c, const box_t *b, int shift)
{
    const uint16_t *pal = ui_heat();
    uc_fill(c, 0, b->wf_y, LCD_W, b->wf_h, C_BLACK);
    /* each row against the floor it came with, 4 dB under it (the noise a dark accent) to 50 dB
     * over: once down, a row keeps its colours */
    const int span = 100;
    int rows = sdr_wf_rows();
    for (int r = 0; r < b->wf_h; ++r) {
        uint16_t *dst = c->px + (b->wf_y + r) * LCD_W + PLOT_X;
        const uint8_t *row = r < rows ? sdr_wf_row(r) : nullptr;
        const int lo = (row ? sdr_wf_row_floor(r) : 0) - 8;
        for (int i = 0; i < PLOT_W; ++i) {
            int k = i - shift;
            if (!row || !pal || k < 0 || k >= PLOT_W) {
                dst[i] = C_BLACK;
                continue;
            }
            int v = (row[k] - lo) * 255 / span;
            dst[i] = pal[v < 0 ? 0 : v > 255 ? 255 : v];
        }
    }
    const sdr_mark_t *mk = nullptr;                    /* an FPV mark's line carries on down */
    int n = sdr_marks_now(&mk);
    double f0 = sdr_center_mhz() * 1e6, fs = sdr_span_hz();
    for (int i = 0; i < n && mk; ++i) {
        if (mk[i].k != SDR_MARK_FPV) continue;
        int col = sdr_hz_col(f0, fs, PLOT_W, mk[i].mhz * 1e6);
        int x = PLOT_X + col + shift;
        if (col < 0 || x < PLOT_X || x >= PLOT_X + PLOT_W) continue;
        for (int y = b->wf_y; y < b->wf_y + b->wf_h; y += 3) c->px[y * LCD_W + x] = C_RED;
    }
    ui_area_frame(c, PLOT_X - 1, b->wf_y - 1, PLOT_W + 2, b->wf_h + 2, 1, C_DARK);
}

/* The S3's pane: why it shows nothing yet. */
static void draw_s3(ui_canvas_t *c, const box_t *b)
{
    const int top = b->spec_y - 1, h = b->y + b->h - top;
    uc_fill(c, 0, top, LCD_W, h, C_BLACK);
    ui_area_frame(c, PLOT_X - 1, top, PLOT_W + 2, h, 1, C_DARK);
    int y = b->spec_y + (b->solo ? 5 : 3);
    uc_text_c(c, PLOT_X, PLOT_W, y, "THE S3'S RADIO IS NOT CAPTURING", 2, C_YELLOW);
    ui_text_box(c, PLOT_X + 6, y + 14, PLOT_W - 12, b->y + b->h - 4 - (y + 14),
                "ITS ONE RADIO CARRIES BLUETOOTH (THE PHONE'S LINK), THE MESH AND THE WI-FI SNIFFING. A CAPTURE WOULD TAKE "
                "IT, AND 64 KB OF THE RAM BLUETOOTH NEEDS. THE C5 IS THE SDR.",
                2, C_DIM);
}

/* The C5's pane when it is not receiving: its own area under the strip, a button at its foot. */
#define C5_BTN_W 160
#define C5_BTN_H 26
static int c5_button_y(const box_t *b) { return b->y + b->h - 5 - C5_BTN_H; }

/* On the way to the spectrum (asking the C5, its switch to ESP-SDR, finding it, a second or two;
 * handing the C5 back; setting the Pluto up) it is the spectrum's frame with nothing in it yet: no words
 * about the C5 or ESP-SDR. Only the states that need the user say what is going on and what to do. */
static void draw_c5_state(ui_canvas_t *c, const box_t *b)
{
    const int top = b->spec_y - 1, h = b->y + b->h - top;
    uc_fill(c, 0, top, LCD_W, h, C_BLACK);
    sdr_phase_t p = sdr_phase();
    int x = PLOT_X, w = PLOT_W, y = b->spec_y + (b->solo ? 5 : 3);
    uint16_t col = p == SDRP_FAIL ? C_RED : p == SDRP_NOIMAGE || p == SDRP_PLUG ? C_YELLOW : C_CYAN;
    ui_area_frame(c, x - 1, top, w + 2, h, 1, p == SDRP_FAIL ? C_RED : C_DARK);
    const bool yielded = p == SDRP_OFF && sdr_yielded();     /* FPV was switched on after the SDR */
    const bool says = p == SDRP_NOIMAGE || p == SDRP_INSTALL || p == SDRP_FAIL || p == SDRP_USB || p == SDRP_PLUG || yielded;
    if (!says) {
        // Keep the tuner and a visible phase on screen during the C5 image change.
        const char *state = p == SDRP_OFF ? "STARTING SDR" : sdr_phase_text();
        const int mid = top + h/2;
        uc_text_c(c, x, w, mid - 6, state, 2, C_CYAN);
        for (int k=0; k<3; ++k) {
            int step = p == SDRP_FIND ? 3 : p == SDRP_BOOT ? 2 : 1;
            uc_fill(c, LCD_W/2-55+k*38, mid+10, 34, 3, k < step ? C_CYAN : C_DARK);
        }
        return;
    }
    uc_text_c(c, x, w, y, yielded ? "FPV HAS THE C5" : sdr_phase_text(), 2, col);
    const int by = c5_button_y(b), bx = (LCD_W - C5_BTN_W) / 2;
    const int ty = y + 14, th = by - 4 - ty, th_all = b->y + b->h - 5 - ty;   /* the words: over the button, or all of it */
    char t[24];
    if (yielded) {
        ui_text_box(c, x + 6, ty, w - 12, th, "IT DOES ONE AT A TIME: FPV WAS SWITCHED ON AFTER THE SDR", 2, C_DIM);
        ui_button(c, bx, by, C5_BTN_W, C5_BTN_H, UI_NORMAL, "TAP: THE SDR", C_TITLE, NULL, 0);
        return;
    }
    switch (p) {
    case SDRP_NOIMAGE:
        if (sdr_card_has(true)) {
            ui_text_box(c, x + 6, ty, w - 12, th, "IT GOES INTO ITS OWN SLOT ON THE C5, BESIDE FPV AND THE SCANNER", 2, C_DIM);
            ui_button(c, bx, by, C5_BTN_W, C5_BTN_H, UI_NORMAL, "INSTALL FROM CARD", C_TITLE, NULL, 0);
        } else {
            ui_text_box(c, x + 6, ty, w - 12, th_all,
                        "PUT ESPSDR-C5.BIN ON THE CARD AS /C5/ESPSDR-C5.BIN, OR SEND IT FROM A COMPUTER (RECON_OTA.PY)", 2, C_DIM);
        }
        break;
    case SDRP_INSTALL: {
        int pct = sdr_install_pct();
        if (pct < 0) pct = 0;
        snprintf(t, sizeof t, "%d%%", pct);
        uc_text_c(c, x, w, ty + (by - ty) / 2 - 5, t, 2, C_WHITE);
        const int bw = w - 40, bh = 16, bby = by + (C5_BTN_H - bh) / 2;
        ui_block(c, x + 20, bby, bw, bh, UI_NORMAL);
        uc_fill(c, x + 23, bby + 3, (bw - 6) * pct / 100, bh - 6, C_CYAN);
        break;
    }
    case SDRP_FAIL:                                  /* (the Pluto is tried again all the time) */
        ui_text_box(c, x + 6, ty, w - 12, th, upper(sdr_error()), 2, C_WHITE);
        ui_button(c, bx, by, C5_BTN_W, C5_BTN_H, UI_NORMAL, pluto() ? "USE THE C5" : "TRY AGAIN", C_TITLE, NULL, 0);
        break;
    case SDRP_PLUG:
        ui_text_box(c, x + 6, ty, w - 12, th, sdr_phase_help(), 2, C_DIM);
        ui_button(c, bx, by, C5_BTN_W, C5_BTN_H, UI_NORMAL, "USE THE C5", C_TITLE, NULL, 0);
        break;
    case SDRP_USB:
        ui_text_box(c, x + 6, ty, w - 12, th,
                    "SWITCH THE BOARD'S USB TO THE C5: A COMPUTER TALKS TO ESP-SDR DIRECTLY (ESPARGOS.NET/ESPSDR/APP)", 2, C_WHITE);
        ui_button(c, bx, by, C5_BTN_W, C5_BTN_H, UI_NORMAL, "TAKE IT BACK", C_TITLE, NULL, 0);
        break;
    default:
        break;
    }
}

/* The strongest FPV mark on a channel: a button over the waterfall's top-right, "WATCH FPV R3" (its
 * frequency is on the mark's label over it); a tap starts watching it (sdr watch). Red, the FPV
 * mark's colour. An FPV signal on no channel has nothing to tune: no button. */
static void draw_watch_chip(ui_canvas_t *c, const box_t *b)
{
    s_chipX = -1;
    s_huntX = -1;
    const sdr_mark_t *mk = nullptr;
    int n = sdr_marks_now(&mk);
    const sdr_mark_t *m = nullptr;
    for (int i = 0; i < n && mk && !m; ++i)
        if (mk[i].k == SDR_MARK_FPV && mk[i].l[0]) m = &mk[i];
    const int h = 18;
    if (!m || b->wf_h < h + 6) return;
    char t[32];
    snprintf(t, sizeof t, "WATCH FPV %s", m->l);
    int w = shell_text_w(t, 2) + 16, x = PLOT_X + PLOT_W - w - 3, y = b->wf_y + 3;
    ui_button_block(c, x, y, w, h, UI_ALERT);
    uc_text(c, x + 8, y + 4, t, 2, C_RED);
    s_chipX = x;
    s_chipY = y;
    s_chipW = w;
    s_chipH = h;
    snprintf(s_chipCh, sizeof s_chipCh, "%s", m->l);
    /* HUNT, left of it: the same drone hunted by its signal here (fox_hunt.h) */
    s_huntW = shell_text_w("HUNT", 2) + 16;
    s_huntH = h;
    s_huntX = x - s_huntW - 4;
    s_huntY = y;
    ui_button_block(c, s_huntX, s_huntY, s_huntW, s_huntH, UI_ALERT);
    uc_text(c, s_huntX + 8, s_huntY + 4, "HUNT", 2, C_RED);
    s_markMhz = m->mhz;
    s_markW = m->w;
    snprintf(s_markName, sizeof s_markName, "FPV %s %u", m->l, (unsigned)m->mhz);
}

/* The picture-in-picture: the FPV receiver's latest picture at half size, or how far the switch
 * has got; its channel over it, what a tap does under it. Red, the FPV mark's colour. */
static void draw_pip(ui_canvas_t *c)
{
    uc_fill(c, PIP_X, PIP_Y, PIP_W, PIP_H, C_BLACK);
    const int vw = IMG_W / 2, vh = IMG_H / 2, vx = PIP_X + (PIP_W - vw) / 2, vy = PIP_Y + PIP_CAP;
    uint32_t now = millis();
    bool live = shell_fb && now - shell_last_frame_ms < 1500 && sdr_watch_age_ms() > 500;
    if (live) {
        for (int y = 0; y < vh; ++y) {
            const uint16_t *src = shell_fb + (size_t)(2 * y) * IMG_W;
            uint16_t *dst = c->px + (size_t)(vy + y) * LCD_W + vx;
            for (int x = 0; x < vw; ++x) dst[x] = src[2 * x];
        }
    }
    char t[32];
    snprintf(t, sizeof t, "FPV %s", sdr_watch_name());
    uc_text_c(c, PIP_X, PIP_W, PIP_Y + 2, t, 2, C_RED);
    if (!live) uc_text_c(c, PIP_X, PIP_W, vy + vh / 2 - 5, sdr_watch_age_ms() > 12000 ? "NO PICTURE" : "SWITCHING", 2, C_WHITE);
    uc_text_c(c, PIP_X, PIP_W, PIP_Y + PIP_H - PIP_CAP + 1, live ? "TAP: FULL SCREEN" : "TAP OUTSIDE: SDR", 2, live ? C_WHITE : C_DIM);
    ui_area_frame(c, PIP_X, PIP_Y, PIP_W, PIP_H, 1, C_RED);
    s_pipMs = now;
}

static void draw_pane(ui_canvas_t *c, int pane, bool chrome)
{
    box_t b = pane_box(pane);
    if (!b.h) return;
    if (chrome) draw_strip(c, &b, pane);
    if (pane == PANE_S3) {
        if (chrome) draw_s3(c, &b);
        return;
    }
    if (sdr_watching() && buffers()) {              /* the spectrum as it was, the FPV picture small */
        bool have = sdr_columns(s_spec, s_peak, PLOT_W);
        draw_spectrum(c, &b, have, 0);
        draw_waterfall(c, &b, 0);
        draw_pip(c);
        return;
    }
    if (sdr_phase() != SDRP_RUN || !buffers()) {
        draw_c5_state(c, &b);
        return;
    }
    int shift = scroll_shift();
    bool have = sdr_columns(s_spec, s_peak, PLOT_W);
    draw_spectrum(c, &b, have, shift);
    if (!s_noWf) draw_waterfall(c, &b, shift);
    draw_watch_chip(c, &b);
}

static uint32_t cfg_sig(void)
{
    uint32_t h = 2166136261u;
    const uint32_t v[10] = { (uint32_t)sdr_band(), (uint32_t)sdr_chan(), sdr_mhz(), (uint32_t)(sdr_gain() + 1), (uint32_t)sdr_hold(),
                             (uint32_t)sdr_det_max(), sdr_rate(), sdr_bins(), (uint32_t)(s_solo + 1), (uint32_t)sdr_source() };
    for (uint32_t x : v) h = (h ^ x) * 16777619u;
    return h;
}

static void draw_all(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    draw_header(c);
    for (int p = 0; p < PANES; ++p) draw_pane(c, p, true);
    if (s_solo < 0) uc_fill(c, 0, pane_box(PANE_C5).y - 1, LCD_W, 1, C_DARK);
    ui_push_all();
    sdr_note_shown();
    s_seq = sdr_line_seq();
    s_shownPhase = sdr_phase();
    s_shownCfg = cfg_sig();
    s_drawMs = s_chromeMs = millis();
}

/* A new line, or the drag moved: the C5's pane only. */
static void draw_live(bool chrome)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    uint32_t t0 = micros(), t1;
    box_t b = pane_box(PANE_C5);
    if (!b.h) return;
    draw_pane(c, PANE_C5, chrome);
    t1 = micros();
    if (chrome) ui_push(0, b.y, LCD_W, b.h);
    else ui_push(0, b.spec_y - 1, LCD_W, b.y + b.h - b.spec_y + 1);
    sdr_note_draw_us(t1 - t0, micros() - t1);
    sdr_note_shown();
    s_seq = sdr_line_seq();
    s_drawMs = millis();
}

/* While scrolling: the strip and the spectrum every time, the waterfall every other time, and only
 * the plot's columns sent. Sending is most of a redraw (the panel's SPI), so this keeps the
 * picture with the finger. */
static void draw_scroll(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    box_t b = pane_box(PANE_C5);
    if (!b.h) return;
    static bool wf;
    wf = !wf;
    uint32_t t0 = micros(), t1;
    s_noWf = !wf;
    draw_pane(c, PANE_C5, true);
    s_noWf = false;
    t1 = micros();
    ui_push(0, b.y, LCD_W, 1 + STRIP_H);
    int bottom = wf ? b.y + b.h : b.wf_y;
    ui_push(PLOT_X - 1, b.spec_y - 1, PLOT_W + 2, bottom - (b.spec_y - 1));
    sdr_note_draw_us(t1 - t0, micros() - t1);
    sdr_note_shown();
    s_seq = sdr_line_seq();
    s_drawMs = millis();
}

/* ------------------------------------------------------------ the menu */
static void v_source(char *o, size_t n) { snprintf(o, n, "%s", pluto() ? "PLUTO" : "C5"); }
static void v_band(char *o, size_t n) { band_text(o, n); }
static void v_freq(char *o, size_t n) { snprintf(o, n, "%u MHZ", sdr_mhz()); }
static void v_span(char *o, size_t n) { snprintf(o, n, "%u MHZ", sdr_recv_span(sdr_receiver(), sdr_rate())); }
static void v_bins(char *o, size_t n) { snprintf(o, n, "%u", sdr_bins()); }
static void v_gain(char *o, size_t n) { snprintf(o, n, "%s", sdr_gain() < 0 ? "AGC" : gain_text() + 1); }
static void v_det(char *o, size_t n) { snprintf(o, n, "%s", sdr_det_max() ? "MAX" : "MEAN"); }
static void v_hold(char *o, size_t n) { snprintf(o, n, "%s", sdr_hold() ? "ON" : "OFF"); }
static void v_wf(char *o, size_t n) { snprintf(o, n, "%d ROWS/S", sdr_wf_speed()); }
static void v_usb(char *o, size_t n) { snprintf(o, n, "%s", sdr_usb() ? "ON THE C5'S USB" : "OFF"); }
static void v_img(char *o, size_t n)
{
    if (sdr_slot() >= 0) snprintf(o, n, "SLOT %d", sdr_slot());
    else if (sdr_card_has(true)) snprintf(o, n, "ON THE CARD");
    else snprintf(o, n, "NOT FOUND");
}
static void v_credit(char *o, size_t n) { snprintf(o, n, "GPL-3.0"); }

static void t_freq_done(const char *text, bool ok)
{
    if (ok && text && *text) {
        char c[32];
        snprintf(c, sizeof c, "sdr freq %ld", strtol(text, nullptr, 10));
        cmd(c);
    }
    if (s_menu) ui_menu_draw();
    else draw_all();
}
static void t_freq(void)
{
    char init[8];
    static char title[32];                           /* (the pad keeps it) */
    const sdr_recv_t *r = sdr_receiver();
    snprintf(init, sizeof init, "%u", sdr_mhz());
    if (pluto()) snprintf(title, sizeof title, "MHZ %u-%u", (unsigned)r->lo, (unsigned)r->hi);
    else snprintf(title, sizeof title, "MHZ 2095-2715, 4730-6000");
    ui_numpad_open(title, init, 4, t_freq_done);     /* digits only: the number pad */
}
static void set_span(int code)
{
    char c[24];
    snprintf(c, sizeof c, "sdr rate %u", sdr_recv_span(sdr_receiver(), (unsigned)code));
    cmd(c);
}
static void span_step(int narrower)
{
    int code = (int)sdr_rate() + narrower;
    if (code < (int)sdr_recv_code(sdr_receiver(), 0) || code >= SDR_CODES) return;
    set_span(code);
    shell_beep((uint16_t)(1500 + 100 * code), 12);
}
static void t_span(void) { set_span(sdr_rate() + 1 < SDR_CODES ? sdr_rate() + 1 : 0); }   /* (0: the widest it has) */
static void t_bins(void)
{
    char c[24];
    snprintf(c, sizeof c, "sdr bins %u", sdr_bins() >= 2048 ? 256 : sdr_bins() * 2);
    cmd(c);
}
static void t_gain(void)
{
    char c[24];
    int g = sdr_gain(), mx = sdr_gain_max();
    if (g < 0) snprintf(c, sizeof c, "sdr gain %d", mx / 4);
    else if (g + mx / 8 > mx) snprintf(c, sizeof c, "sdr gain auto");
    else snprintf(c, sizeof c, "sdr gain %d", g + mx / 8);
    cmd(c);
}
static void t_det(void) { cmd(sdr_det_max() ? "sdr det mean" : "sdr det max"); }
static void t_hold(void) { cmd(sdr_hold() ? "sdr hold off" : "sdr hold on"); }
static void t_clear(void) { cmd("sdr hold clear"); }
static void t_wf(void)
{
    int s = sdr_wf_speed();
    sdr_set_wf_speed(s >= 20 ? 5 : s >= 10 ? 20 : 10);
    cmd("sdr");
}
static void t_usb(void)
{
    if (!sdr_usb() && !ui_confirm("RECEIVER TO USB")) return;
    cmd(sdr_usb() ? "sdr usb off" : "sdr usb on");
}
static void t_img(void)
{
    if (sdr_slot() >= 0) return;
    if (!ui_confirm("INSTALL ESP-SDR")) return;
    cmd("sdr install");
}
/* The menu draws itself again after a row's action: the panes come back on the next pass. */
static void t_back(void) { s_close = true; }
/* The other receiver, and straight to its spectrum (or what keeps it from one). */
static void t_source(void)
{
    cmd(pluto() ? "sdr source c5" : "sdr source pluto");
    t_back();
}

/* bands and channels, made on the fly; ui_menu asks for a row and then its value, a row at a
 * time, so the value knows its row from the last one made */
static int s_dynRow;
static bool d_band(int i, ui_mrow_t *out);
static bool d_chan(int i, ui_mrow_t *out);
static const ui_menu_t k_mbands = { "BAND", nullptr, 0, nullptr, 0, d_band, nullptr, nullptr };
static const ui_menu_t k_mchans = { "CHANNEL", nullptr, 0, nullptr, 0, d_chan, nullptr, "THIS BAND HAS NO CHANNELS" };

static void t_pick_band(void)
{
    char c[32];
    const sdr_band_t *b = sdr_band_at(sdr_recv_band_at(sdr_receiver(), ui_menu_index()));
    if (!b) return;
    snprintf(c, sizeof c, "sdr band %s", b->id);
    cmd(c);
    if (b->nch) ui_menu_push(&k_mchans);            /* its channels next, ALL first */
    else if (s_direct) t_back();
    else ui_menu_back();
}
static void v_band_row(char *o, size_t n)
{
    const sdr_band_t *b = sdr_band_at(s_dynRow);
    if (!b) { o[0] = 0; return; }
    if (b->nch) snprintf(o, n, "%s%u CH", s_dynRow == sdr_band() ? "ON  " : "", b->nch);
    else snprintf(o, n, "%s", s_dynRow == sdr_band() ? "ON" : "TUNE");
}
static bool d_band(int i, ui_mrow_t *out)            /* the receiver's i-th */
{
    const int at = sdr_recv_band_at(sdr_receiver(), i);
    const sdr_band_t *b = sdr_band_at(at);
    if (!b) return false;
    s_dynRow = at;
    *out = { b->name, v_band_row, t_pick_band, nullptr };
    return true;
}
static void t_pick_chan(void)
{
    char c[32];
    snprintf(c, sizeof c, "sdr ch %d", ui_menu_index());
    cmd(c);
    if (s_direct) t_back();
    else ui_menu_back();
}
static void v_chan_row(char *o, size_t n)
{
    int i = s_dynRow;
    const sdr_band_t *b = sdr_band_at(sdr_band());
    unsigned mhz = i == 0 ? b->mhz : b->ch[i - 1].mhz;
    snprintf(o, n, "%s%u MHZ", i == sdr_chan() ? "ON  " : "", mhz);
}
static bool d_chan(int i, ui_mrow_t *out)
{
    const sdr_band_t *b = sdr_band_at(sdr_band());
    if (!b || !b->nch || i > b->nch) return false;
    s_dynRow = i;
    *out = { i == 0 ? "ALL (THE BAND)" : b->ch[i - 1].name, v_chan_row, t_pick_chan, nullptr };
    return true;
}

static const ui_mrow_t k_root[] = {
#if !RB_PLUTO_DIRECT_ONLY
    { "SOURCE", v_source, t_source, nullptr },
#endif
    { "BAND", v_band, nullptr, &k_mbands },
    { "CHANNEL", nullptr, nullptr, &k_mchans },
    { "FREQUENCY", v_freq, t_freq, nullptr },
    { "SPAN", v_span, t_span, nullptr },
    { "GAIN", v_gain, t_gain, nullptr },
    { "PEAK HOLD", v_hold, t_hold, nullptr },
    { "CLEAR PEAK HOLD", nullptr, t_clear, nullptr },
    { "DETECTOR", v_det, t_det, nullptr },
    { "FFT SIZE", v_bins, t_bins, nullptr },
    { "WATERFALL", v_wf, t_wf, nullptr },
    { "RECEIVER TO USB", v_usb, t_usb, nullptr },
    { "ESP-SDR ON THE C5", v_img, t_img, nullptr },
    { "ESP-SDR BY ESPARGOS", v_credit, nullptr, nullptr },
    { "BACK TO THE SPECTRUM", nullptr, t_back, nullptr },
};
static const ui_menu_t k_mroot = { "SDR", k_root, sizeof k_root / sizeof k_root[0] };
/* The Pluto's: nothing of ESP-SDR's. */
static const ui_mrow_t k_rootPl[] = {
#if !RB_PLUTO_DIRECT_ONLY
    { "SOURCE", v_source, t_source, nullptr },
#endif
    { "BAND", v_band, nullptr, &k_mbands },
    { "CHANNEL", nullptr, nullptr, &k_mchans },
    { "FREQUENCY", v_freq, t_freq, nullptr },
    { "SPAN", v_span, t_span, nullptr },
    { "GAIN", v_gain, t_gain, nullptr },
    { "PEAK HOLD", v_hold, t_hold, nullptr },
    { "CLEAR PEAK HOLD", nullptr, t_clear, nullptr },
    { "DETECTOR", v_det, t_det, nullptr },
    { "FFT SIZE", v_bins, t_bins, nullptr },
    { "WATERFALL", v_wf, t_wf, nullptr },
    { "BACK TO THE SPECTRUM", nullptr, t_back, nullptr },
};
static const ui_menu_t k_mrootPl = { "PLUTO", k_rootPl, sizeof k_rootPl / sizeof k_rootPl[0] };

static void open_menu(const ui_menu_t *list)
{
    s_menu = true;
    s_direct = list != nullptr;
    ui_menu_open(list ? list : pluto() ? &k_mrootPl : &k_mroot);
    shell_beep(1600, 15);
    ui_menu_draw();
}

/* ------------------------------------------------------------ the shortcuts (a swipe down)
 * Places to jump to, not modes (the user: "they just tune to areas"): a tap tunes there in free
 * tuning at the 80 MHz span (`sdr goto`), whatever the SDR was doing, and a drag goes on from
 * there. Six a page in the menus' 3 x 2 grid (ui_menu.h), the pages' dots in the bottom bar; a
 * swipe left or right turns the page, up closes them. The same places as the phone's. The Pluto has
 * its own first, each at the span it is best seen at (the kinds below 1 GHz are narrow), then the C5's. */
typedef struct { int x, y, w, h; } rect_t;
typedef struct {
    const char *label;
    uint16_t mhz;
    uint8_t span;                                     /* MHz; 0: the widest */
} place_t;
static const place_t k_placesPl[] = {
    { "FM RADIO", 98, 20 },    { "AIRBAND", 127, 20 },    { "VHF", 155, 40 },
    { "KEYFOBS", 315, 3 },     { "ISM 433", 434, 5 },     { "UHF", 481, 0 },
    { "CELL 600", 635, 40 },   { "700 SAFETY", 772, 10 }, { "800 SAFETY", 860, 20 },
    { "ISM 868", 866, 10 },    { "ISM 915", 915, 40 },    { "CELL 900", 942, 40 },
    { "ADS-B", 1090, 5 },      { "FPV 1.2", 1240, 0 },    { "FPV 1.3", 1300, 0 },
    { "GPS L1", 1575, 10 },    { "CELL 1.8", 1842, 0 },   { "CELL 1.9", 1962, 0 },
    { "FPV 3.3", 3320, 0 },    { "CELL 3.5", 3500, 0 },   { "CELL 3.7", 3740, 0 },
};
static const place_t k_places[] = {
    { "BLE 37+38", 2414 }, { "BLE 39", 2470 },   { "BLUETOOTH", 2441 },
    { "WI-FI 1", 2412 },   { "WI-FI 6", 2437 },  { "WI-FI 11", 2462 },
    { "UNII-1", 5210 },    { "UNII-2A", 5290 },  { "UNII-2C", 5610 },
    { "UNII-3", 5775 },    { "UNII-4", 5865 },   { "WI-FI 6E", 5975 },
    { "B1 / B66", 2155 },  { "B40", 2350 },      { "N41 LOW", 2545 },
    { "N41 HIGH", 2640 },  { "N79", 4865 },      { "4.9 SAFETY", 4965 },
    { "FPV 5.8", 5800 },   { "FPV LOW", 5690 },  { "FPV HIGH", 5880 },
    { "FPV L", 5490 },     { "C-V2X", 5910 },    { "2.4 RANGE", 2405 },
    { "5 RANGE", 5365 },
};
#define N_PLACES   ((int)(sizeof k_places / sizeof k_places[0]))
#define N_PLACESPL ((int)(sizeof k_placesPl / sizeof k_placesPl[0]))
#define N_RANGES   2                                  /* the C5's last two: its ranges as a whole, not the Pluto's */
#define PER_PAGE 6
static int s_page;
static bool s_hdrag;                                  /* a swipe left or right on the shortcuts */
static int s_hdx;

/* The receiver's i-th place, or NULL past the end. */
static const place_t *place(int i)
{
    if (!pluto()) return i >= 0 && i < N_PLACES ? &k_places[i] : nullptr;
    for (int k = 0; i >= 0 && k < N_PLACESPL + N_PLACES - N_RANGES; ++k) {
        const place_t *p = k < N_PLACESPL ? &k_placesPl[k] : &k_places[k - N_PLACESPL];
        if (sdr_recv_hears(sdr_receiver(), p->mhz) && !i--) return p;
    }
    return nullptr;
}

static int pages(void)
{
    int n = 0;
    while (place(n)) ++n;
    return (n + PER_PAGE - 1) / PER_PAGE;
}

/* tile k of the page: where ui_menu puts its buttons, 100 x 61, ending where the bottom bar starts */
static rect_t short_rect(int k)
{
    rect_t r = { 6 + (k % 3) * (UI_TW + 4), UI_GY0 + (k / 3) * (UI_TH + 4), UI_TW, UI_TH };
    return r;
}

/* where the SDR is tuned now, when it is in free tuning: the place it is in is lit */
static bool place_here(const place_t *p)
{
    if (sdr_band() != sdr_band_manual()) return false;
    const long d = labs((long)sdr_center_mhz() - (long)p->mhz);
    if (!pluto()) return d <= 20;
    const unsigned w = p->span ? p->span : sdr_recv_span(sdr_receiver(), 0);
    return d <= (long)w / 4;                          /* a narrow place: near it, not a band away */
}

static void draw_shortcuts(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    if (s_page < 0 || s_page >= pages()) s_page = 0;
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    ui_header(c, pluto() ? "PLUTO" : "SDR", "SHORTCUTS", pluto() ? "UP: BACK" : "SWIPE UP: BACK", C_DIM);
    for (int k = 0; k < PER_PAGE; ++k) {
        const place_t *p = place(s_page * PER_PAGE + k);
        if (!p) break;
        rect_t r = short_rect(k);
        bool on = place_here(p);                      /* lit, as a menu's button that is on */
        char mhz[12];
        snprintf(mhz, sizeof mhz, "%u MHZ", (unsigned)p->mhz);
        ui_button(c, r.x, r.y, r.w, r.h, on ? UI_LIVE : UI_NORMAL, p->label, C_TITLE, mhz, on ? C_ACCENT : C_WHITE);
    }
    ui_bar_dots(pages(), s_page);                     /* the bottom bar's, before the write */
    ui_push_all();
}

static void open_shortcuts(void)
{
    s_short = true;
    s_hdrag = false;
    const place_t *p;
    for (int i = 0; (p = place(i)) != nullptr; ++i)   /* open on the page of the place it is in */
        if (place_here(p)) s_page = i / PER_PAGE;
    shell_beep(1600, 15);
    draw_shortcuts();
}

static void close_shortcuts(void)
{
    s_short = false;
    s_hdrag = false;
    draw_all();
}

/* ------------------------------------------------------------ the app */
static void set_drag_area(void) { shell_drag_area(0, AREA_Y, LCD_W, AREA_H); }

/* -------------------------------------------------------------- the hunt */
/* HUNT (beside an FPV mark's WATCH): the drone hunted in FOXHUNTER's views (fox_hunt.h), turn for
 * the bearing and tilt for the height, by its signal over the noise floor here: the SDR free-tuned
 * onto it (80 MHz, it in the middle), the strongest column within its width on each display line
 * (about 15 a second). Over the floor, not the level, so the gain control moving leaves it be.
 * STOP or back: the SDR as it was. */
static bool s_hunt;
static uint16_t s_huntMhz;
static uint8_t s_huntWid;
static char s_huntName[24];
static uint32_t s_huntSeq;
static int s_wasBand = -1, s_wasChan;
static unsigned s_wasMhz;
static uint8_t s_wasRate;
static uint16_t s_wasBins;

static void hunt_what(char *o, size_t n) { snprintf(o, n, "%s", s_huntName); }

static bool hunt_sample(int *dbm)
{
    uint32_t q = sdr_line_seq();
    if (q == s_huntSeq) return false;
    s_huntSeq = q;
    static uint8_t *spec;
    if (!spec) spec = (uint8_t *)heap_caps_malloc(2 * SDR_COLS, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!spec || !sdr_columns(spec, spec + SDR_COLS, SDR_COLS)) return false;
    double span = sdr_span_hz() / 1e6, lo = (double)sdr_center_mhz() - span / 2;
    if (span <= 0) return false;
    double half = s_huntWid / 2.0 + 1.0;
    int a = (int)floor((s_huntMhz - half - lo) / span * SDR_COLS), b = (int)ceil((s_huntMhz + half - lo) / span * SDR_COLS);
    if (b < 0 || a >= SDR_COLS) return false;
    if (a < 0) a = 0;
    if (b > SDR_COLS - 1) b = SDR_COLS - 1;
    int best = 0;
    for (int i = a; i <= b; ++i) if (spec[i] > best) best = spec[i];
    int over = (best - (int)sdr_floor()) / 2;   /* dB over the floor: power codes are half dB */
    int v = over - 100;
    *dbm = v >= 0 ? -1 : v < -127 ? -127 : v;
    return true;
}

static const fox_src_t k_hunt_src = { "SDR", hunt_what, hunt_sample };

static void hunt_back(void)
{
    s_hunt = false;
    if (s_wasBand >= 0) {                            /* the SDR as it was before the hunt */
        sdr_set_band(s_wasBand);
        if (s_wasBand == sdr_band_manual()) {
            sdr_tune(s_wasMhz);
            sdr_set_rate(s_wasRate);
            sdr_set_bins(s_wasBins);
        } else {
            sdr_set_chan(s_wasChan);
        }
        s_wasBand = -1;
    }
    set_drag_area();
    draw_all();
}

static void hunt_open(void)
{
    s_wasBand = sdr_band();
    s_wasChan = sdr_chan();
    s_wasMhz = sdr_mhz();
    s_wasRate = sdr_rate();
    s_wasBins = sdr_bins();
    s_huntMhz = s_markMhz;
    s_huntWid = s_markW ? s_markW : 20;
    snprintf(s_huntName, sizeof s_huntName, "%s", s_markName);
    char c[32];
    snprintf(c, sizeof c, "sdr goto %u", (unsigned)s_huntMhz);   /* free tuning on it, 80 MHz wide */
    cmd(c);
    s_huntSeq = sdr_line_seq();
    s_hunt = true;
    fox_hunt_open_src(&k_hunt_src, hunt_back);
}

#include "phone_spectrum.inc"

bool sdr_glass_plot(uint8_t *fb) {
    if (s_menu || phoneView) return false;
    uint8_t power[128];
    mono_t panel={fb,128,64};
    memset(fb,0,1024);
    if (!sdr_columns(power,nullptr,128)) {
        mono_render(&panel,sdr_phase_text());
        return true;
    }
    mono_t head={fb,128,16},foot={fb+768,128,16};
    char text[28];
    snprintf(text,sizeof text,"%u MHZ",sdr_center_mhz());
    mono_render(&head,text);
    snprintf(text,sizeof text,"SPAN %u KHZ",unsigned(sdr_span_hz()/1000));
    mono_render(&foot,text);
    int lo=int(sdr_floor())-12;
    for (int x=0;x<128;++x) {
        int h=constrain((int(power[x])-lo)*31/RANGE,1,32);
        mono_fill(&panel,x,48-h,1,h);
    }
    return true;
}

static void sdr_enter(void)
{
    if (phoneView) {
        shell_drag_area(0, 0, 0, 0);
        phoneDraw();
        return;
    }
    if (ui_theme_redrawing() && s_menu) {
        ui_menu_draw();
        return;
    }
    s_menu = s_close = s_dragging = s_pinch = s_vdrag = s_short = false;
    s_dragDx = 0;
    scroll_end();
    sdr_want(SDR_BY_SCREEN, true);
    set_drag_area();
    draw_all();
}

static void sdr_exit(void)
{
    phoneView = false;
    if (s_hunt) {                                    /* the hunt is this app's: it ends as the app closes */
        s_hunt = false;
        fox_hunt_close();
        s_wasBand = -1;
    }
    ui_kb_abort();
    s_menu = s_dragging = s_vdrag = s_short = false;
    s_dragDx = 0;
    scroll_end();
    shell_drag_area(0, 0, 0, 0);
    sdr_want(SDR_BY_SCREEN, false);
}

/* Two fingers: a step of span for every PINCH_PX their distance changes (narrower as they
 * spread). True while a touch has had two fingers: no drag, no tap. */
static bool pinch_tick(void)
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
    if (multi || f >= 2) {
        if (s_dragging || s_scroll) {                /* a pinch is no scroll: the picture goes back */
            scroll_end();
            s_dragDx = 0;
            draw_live(true);
        }
        return true;
    }
    return false;
}

/* ------------------------------------------------------------ the scroll */
static void scroll_begin(uint32_t now)
{
    if (!s_scroll) {
        s_scroll = true;
        s_view = sdr_recv_axis(sdr_receiver(), sdr_center_mhz());
        s_sentMhz = (long)sdr_center_mhz();
        s_shownShift = 0;
    }
    s_stepMs = s_scrollMs = now;
}

/* The C5 stays where it receives: from the bottom of the 2.4 GHz range to the top of the 5 GHz one,
 * the gap between them skipped (sdr_rx_axis); the Pluto from one end of its range to the other. */
static void scroll_clamp(void)
{
    const double lo = sdr_recv_axis_lo(sdr_receiver()), hi = sdr_recv_axis_hi(sdr_receiver());
    if (s_view < lo) s_view = lo, s_vel = 0;
    if (s_view > hi) s_view = hi, s_vel = 0;
}

static void scroll_end(void)
{
    s_scroll = s_dragging = false;
    s_vel = 0;
    s_holdBtn = -1;
}

/* Every pass while a scroll is on: a held button drives it, a flick eases out, the C5 follows,
 * and the picture is drawn when it moved a pixel or a line came in. Ends once the C5 is where
 * the view is. */
static void scroll_tick(uint32_t now)
{
    uint32_t dt = now - s_stepMs;
    s_stepMs = now;
    if (dt > 100) dt = 100;
    if (s_holdBtn >= 0) {
        if (!shell_button_held(s_holdBtn)) {
            s_holdBtn = -1;
            s_vel = 0;                               /* let go: it stops where it is */
        } else {
            double held = (now - s_holdMs) / 1500.0;
            double v = span_mhz() * (0.5 + 1.5 * (held > 1 ? 1 : held));   /* half a span a second, up to two */
            s_vel = s_holdBtn == 0 ? v : -v;
        }
    } else if (!s_dragging && s_vel != 0) {
        s_vel *= pow(0.05, dt / (double)FLING_MS);
        if (fabs(s_vel) < span_mhz() * 0.05) s_vel = 0;
    }
    if (!s_dragging && s_vel != 0) {
        s_view += s_vel * dt / 1000.0;
        scroll_clamp();
        s_scrollMs = now;
    }
    bool moving = s_dragging || s_vel != 0 || s_holdBtn >= 0;
    long want = drag_target();
    if (!moving && pluto()) {                        /* let go: it eases onto the MHz it is tuned to (3 MHz wide, half of one is */
        const double rest = sdr_recv_axis(sdr_receiver(), want);          /* a sixth of the plot: no jump at the end) */
        s_view += (rest - s_view) * dt / 100.0;
    }
    if (want != s_sentMhz && (!moving || now - s_retuneMs >= RETUNE_MS) && sdr_phase() == SDRP_RUN) {
        sdr_tune((unsigned)want);                    /* straight to the service: no console line each step */
        s_sentMhz = want;
        s_retuneMs = now;
    }
    int sh = scroll_shift();
    if (!moving && ((want == (long)sdr_center_mhz() && abs(sh) <= 1) || now - s_scrollMs > 2500 || sdr_phase() != SDRP_RUN)) {
        scroll_end();                                /* landed (or the C5 is not following) */
        draw_live(true);
        return;
    }
    sdr_fast();
    if ((sh != s_shownShift || sdr_line_seq() != s_seq) && now - s_drawMs >= 20) {
        s_shownShift = sh;
        draw_scroll();
    }
}

static void sdr_tick_app(void)
{
    if (phoneView) {
        if (!phoneFresh()) {
            phoneView = false;
            sdr_enter();
        } else if (phoneDrawn != phonePlot.at) phoneDraw();
        return;
    }
    if (s_hunt) {                                    /* the hunt's views; the stream goes on under them */
        if (fox_hunt_active()) {
            fox_hunt_service();
            fox_hunt_tick();
            return;
        }
        hunt_back();
    }
    if (ui_kb_active()) return;
    if (s_close) {
        s_close = false;
        s_menu = false;
        set_drag_area();
        draw_all();
        return;
    }
    if (s_menu) {
        ui_menu_tick();
        return;
    }
    uint32_t now = millis();
    if (sdr_watching()) {
        if ((int)sdr_phase() != s_shownPhase) {
            draw_all();
            return;
        }
        if ((shell_frame_fresh() && now - s_pipMs >= 40) || now - s_pipMs >= 500) {
            ui_canvas_t *c = ui_screen();
            if (c->px) {
                draw_pip(c);
                ui_push(PIP_X, PIP_Y, PIP_W, PIP_H);
            }
        }
        return;
    }
    // Arrival of an app spectrum offers a choice without taking over C5.
    if (!s_short && sourceTabs != phoneFresh()) draw_all();
    if (pinch_tick()) return;
    int x0, y0, x, y;
    if (shell_drag(&x0, &y0, &x, &y)) {
        int dx = x - x0, dy = y - y0;
        if (!s_dragging && !s_vdrag && !s_hdrag) {
            if (s_short && abs(dx) >= SHELL_DRAG_TAP && abs(dx) > abs(dy)) {
                s_hdrag = true;                      /* the shortcuts: left or right turns the page */
            } else if (abs(dy) >= SHELL_DRAG_TAP && abs(dy) > abs(dx)) {
                s_vdrag = true;                      /* up or down: a swipe, not a scroll */
            } else if (!s_short && pane_at(y0) == PANE_C5 && sdr_phase() == SDRP_RUN && abs(dx) >= SHELL_DRAG_TAP) {
                scroll_begin(now);
                s_dragging = true;
                s_holdBtn = -1;
                s_vel = 0;
                s_dragMhz0 = s_view + dx * span_mhz() / PLOT_W;   /* the finger's start is where the view was */
                s_trackMhz = s_view;
                s_trackMs = now;
            }
        }
        if (s_vdrag) {
            s_vdy = dy;
            return;
        }
        if (s_hdrag) {
            s_hdx = dx;
            return;
        }
        if (s_dragging) {                            /* the picture follows the finger, the C5 too */
            s_view = s_dragMhz0 - dx * span_mhz() / PLOT_W;
            scroll_clamp();
            if (now - s_trackMs >= 40) {
                s_vel = (s_view - s_trackMhz) * 1000.0 / (now - s_trackMs);
                s_trackMhz = s_view;
                s_trackMs = now;
            }
            s_scrollMs = now;
            scroll_tick(now);
        }
        return;
    }
    if (s_hdrag) {                                   /* the shortcuts' page */
        s_hdrag = false;
        if (s_hdx <= -SDR_SWIPE_PX) s_page = (s_page + 1) % pages();
        else if (s_hdx >= SDR_SWIPE_PX) s_page = (s_page + pages() - 1) % pages();
        else return;
        shell_beep(1600, 10);
        draw_shortcuts();
        return;
    }
    if (s_vdrag) {                                   /* a swipe: up the options, down the shortcuts */
        s_vdrag = false;
        if (s_short) {
            if (s_vdy <= -SDR_SWIPE_PX) close_shortcuts();
        } else if (s_vdy <= -SDR_SWIPE_PX) {
            scroll_end();
            shell_drag_area(0, 0, 0, 0);
            open_menu(nullptr);
        } else if (s_vdy >= SDR_SWIPE_PX) {
            scroll_end();
            open_shortcuts();
        }
        return;
    }
    if (s_short) return;
    if (s_dragging) {                                /* the finger lifted: a flick carries on */
        s_dragging = false;
        if (now - s_trackMs > 90) s_vel = 0;         /* it had stopped before it lifted */
        double vmax = span_mhz() * 4;
        if (fabs(s_vel) < span_mhz() * 0.4) s_vel = 0;
        if (s_vel > vmax) s_vel = vmax;
        if (s_vel < -vmax) s_vel = -vmax;
        s_stepMs = now;
    }
    if (s_scroll) {
        scroll_tick(now);
        return;
    }
    if ((int)sdr_phase() != s_shownPhase || cfg_sig() != s_shownCfg) {
        draw_all();
        return;
    }
    if (sdr_phase() == SDRP_RUN) {
        if (sdr_line_seq() != s_seq && now - s_drawMs >= 60) {
            bool chrome = now - s_chromeMs > 1000;   /* the strip (its rate) once a second */
            if (chrome) s_chromeMs = now;
            draw_live(chrome);
        }
        return;
    }
    if (now - s_drawMs > 400) draw_all();          /* progress, the dots */
}

static bool sdr_touch(touch_event_t ev, int x, int y)
{
    if (phoneView) {
        if (ev == TOUCH_TAP && y < UI_HDR_H + 6 && x < 52) {
            phoneView = false;
            sdr_enter();
        }
        return true;
    }
    if (s_hunt) return fox_hunt_touch(ev, x, y);
    if (ui_kb_active()) return ui_kb_touch(ev, x, y);
    if (s_menu) {
        if (ui_menu_depth() == 0 && ((ev == TOUCH_TAP && y < UI_HDR_H + 2) || (ev == TOUCH_SWIPE_RIGHT && ui_menu_page() == 0))) {
            s_menu = false;
            shell_beep(900, 20);
            set_drag_area();
            draw_all();
            return true;
        }
        return ui_menu_touch(ev, x, y);
    }
    if (sdr_watching()) {                            /* the picture: FPV full screen; elsewhere: the SDR again */
        if (ev != TOUCH_TAP) return true;
        if (x >= PIP_X && x < PIP_X + PIP_W && y >= PIP_Y && y < PIP_Y + PIP_H) {
            sdr_watch_stop();
            shell_beep(1600, 15);
            shell_launch(APP_IDX_video);
            return true;
        }
        cmd("sdr watch off");
        shell_beep(900, 15);
        draw_all();
        return true;
    }
    if (s_short) {                                   /* a place, or anywhere else: back (the chips are under it) */
        if (ev == TOUCH_SWIPE_LEFT || ev == TOUCH_SWIPE_RIGHT) {   /* a swipe from outside the drag area, or uiswipe */
            s_page = (s_page + (ev == TOUCH_SWIPE_LEFT ? 1 : pages() - 1)) % pages();
            draw_shortcuts();
            return true;
        }
        if (ev != TOUCH_TAP) return ev == TOUCH_HOLD ? false : true;
        if (y >= UI_BODY_H) return true;              /* the bottom bar's rows: nothing of ours there */
        for (int k = 0; k < PER_PAGE; ++k) {
            const place_t *p = place(s_page * PER_PAGE + k);
            if (!p) break;
            rect_t r = short_rect(k);
            if (x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) {
                char c[32];
                if (p->span) snprintf(c, sizeof c, "sdr goto %u %u", (unsigned)p->mhz, (unsigned)p->span);
                else snprintf(c, sizeof c, "sdr goto %u", (unsigned)p->mhz);
                cmd(c);
                shell_beep(1600, 15);
                break;
            }
        }
        close_shortcuts();
        return true;
    }
    if (ev == TOUCH_TAP && s_huntX >= 0 && x >= s_huntX - 2 && x < s_huntX + s_huntW + 2 && y >= s_huntY - 4 &&
        y < s_huntY + s_huntH + 4) {                 /* HUNT: that drone, in FOXHUNTER's views */
        shell_beep(1800, 20);
        hunt_open();
        return true;
    }
    if (ev == TOUCH_TAP && s_chipX >= 0 && x >= s_chipX && x < s_chipX + s_chipW && y >= s_chipY - 4 &&
        y < s_chipY + s_chipH + 4) {                 /* WATCH: the FPV picture on that channel */
        char t[24];
        snprintf(t, sizeof t, "sdr watch %s", s_chipCh);
        cmd(t);
        shell_beep(1800, 20);
        draw_all();
        return true;
    }
    if (ev == TOUCH_SWIPE_DOWN && !s_menu) {         /* a swipe down from outside the drag area (or uiswipe d) */
        scroll_end();
        open_shortcuts();
        return true;
    }
    if (ev == TOUCH_TAP && y < UI_HDR_H + 2) {       /* BAND (or the band's name), MENU */
        shell_drag_area(0, 0, 0, 0);
        if (sourceTabs && x < 154) {
            if (x >= 52 && phoneFresh()) {
                scroll_end();
                // Only the display changes. Keep C5 ready for a tap or a lost feed.
                s_close = s_dragging = s_pinch = s_vdrag = s_short = false;
                phoneView = true;
                phoneDraw();
            } else set_drag_area();
            return true;
        }
        open_menu(x >= MENU_X ? nullptr : &k_mbands);
        return true;
    }
    if (ev != TOUCH_TAP) return ev == TOUCH_HOLD;
    /* the state's button, the row it is on and under it (the bottom bar's rows too) */
    int p = y >= UI_BODY_H ? PANE_C5 : pane_at(y);
    if (p < 0) return true;
    box_t b = pane_box(p);
    if (p == PANE_C5 && sdr_phase() != SDRP_RUN && y >= c5_button_y(&b) - 6) {
        sdr_phase_t ph = sdr_phase();
        if (ph == SDRP_OFF && sdr_yielded()) {               /* the C5 back from FPV: the SDR again, FPV off */
            sdr_want(SDR_BY_SCREEN, true);
            shell_beep(1600, 15);
            draw_all();
            return true;
        }
        if (ph == SDRP_NOIMAGE && sdr_card_has(true)) {
            if (ui_confirm("INSTALL ESP-SDR")) cmd("sdr install");
            else shell_toast("TAP AGAIN TO INSTALL IT", C_YELLOW, 2800);
            return true;
        }
        if (pluto() && (ph == SDRP_PLUG || ph == SDRP_FAIL)) {   /* USE THE C5 */
            cmd("sdr source c5");
            shell_beep(1600, 15);
            draw_all();
            return true;
        }
        if (ph == SDRP_FAIL) {
            sdr_retry();
            draw_all();
            return true;
        }
        if (ph == SDRP_USB) {
            cmd("sdr usb off");
            return true;
        }
    }
    (void)p;                                         /* the C5 stays full screen */
    return true;
}

static bool sdr_button(int btn, bool long_press)
{
    if (phoneView) return true;
    if (s_hunt) return long_press ? true : fox_hunt_button(btn);
    if (ui_kb_active()) return true;
    if (s_menu) return long_press ? true : ui_menu_button(btn);
    if (sdr_watching()) {
        if (!long_press) cmd("sdr watch off");
        return true;
    }
    if (s_short) {
        if (!long_press) close_shortcuts();
        return true;
    }
    if (long_press) {                                /* held: scroll up (top) or down (bottom) */
        if (sdr_phase() != SDRP_RUN) return true;
        uint32_t now = millis();
        scroll_begin(now);
        s_dragging = false;
        s_holdBtn = btn;
        s_holdMs = now;
        return true;
    }
    if (s_scroll) scroll_end();
    cmd(btn == 0 ? "sdr ch +" : "sdr ch -");
    return true;
}

/* Back one level: the hunt as it goes back (fox_hunt.h); a submenu to its menu, the menu to the SDR;
 * the FPV picture on a channel off; the places off. The SDR's own screen is its top. */
static bool sdr_back(void)
{
    if (phoneView) return false;
    if (s_hunt) return fox_hunt_back();
    if (s_menu) {
        if (ui_menu_depth() > 0) ui_menu_back();
        else {
            s_menu = false;
            set_drag_area();
            draw_all();
        }
        return true;
    }
    if (sdr_watching()) {
        cmd("sdr watch off");
        draw_all();
        return true;
    }
    if (s_short) {
        close_shortcuts();
        return true;
    }
    return false;
}

const App k_app_sdr = { "SDR", sdr_enter, sdr_exit, sdr_tick_app, sdr_touch, sdr_button, false, true, NULL, sdr_back };
