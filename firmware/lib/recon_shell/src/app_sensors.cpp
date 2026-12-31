/**
 * app_sensors.cpp - SENSORS: the units on the Grove port and their readings, live, each unit on a
 * screen made for it.
 *
 * The C5 finds each unit by itself (any M5Stack or Seeed unit it knows, either wiring, and each unit
 * behind M5Stack's PaHub on its own channel) and reads it (sensors.h). Here, by unit:
 *   THERMAL, THERMAL2 (M5Stack's thermal cameras): the picture, smoothed (or blocky) to 168 x 126, each
 *     frame as it comes (32 a second from Thermal2) and only the picture's area sent to the panel, its
 *     colours by a span that follows the frames steadily (thermal_img.h); the hottest and the coldest
 *     spot ringed in the theme's two colours and read out, and the centre's temperature, or a spot's
 *     tapped on the picture (a tap on SPOT: the centre again); the colour strip's button (F or C beside
 *     it) opens its options, three pages of tiles kept in NVS (thermal_opts.h: palettes, M5Stack's four
 *     among them; the lights; marks, pixels, mirror, flip, area, units, freeze, maximize; Thermal2's rate
 *     and noise filter; a high and a low alarm, beeping under the Buzzer switch); MAX, the picture as
 *     large as the panel's height above the bar (a tap, or back: the controls again), with M5Stack's histogram
 *     beside it; the top button freezes the picture (FROZEN on it: a tap, live again). While the screen
 *     is up the NeoPixels glow in the colour of the hottest pixel (feedback_colour);
 *   TOF, TOF4M, SONIC: the distance, large, on a bar across the unit's range, the nearest and the
 *     farthest, and its trace;
 *   WEIGHT: the weight, large, steady or settling, its peak and trace; TARE (the top button too)
 *     zeroes it;
 *   NCIR, NCIR2, KMETER: the temperature, large, the surroundings', the peak, the trace;
 *   CO2, TVOC: the level, large, as good, fair or poor, and its trace; the TVOC unit's first 15 s
 *     (it reads nothing yet), WARMING UP and the seconds until a reading;
 *   TMOS PIR: presence and motion, lit while there, how long since each, a timeline of both;
 *   IMU: a spirit level, pitch and roll; COMPASS: a dial and the heading; COLOR: the colour itself and
 *     its red, green and blue; JOYSTICK: the stick on its pad and the button; RTC: its clock;
 *   DLIGHT, VMETER, AMETER, ADC: the value, large, its lowest and highest, its trace;
 *   any other unit (ENV ...): its readings in tiles, each with its trace, six to a page (swipe left and
 *     right); a unit with nothing the C5 reads: a tile for each chip;
 *   PAHUB: its six channels as buttons, each with its unit and that unit's first reading; a tap, or a
 *     swipe, to a channel's own screen as above (back, the bottom button twice or a hold: to the channels);
 *   a serial unit (M5Stack's Unit C6L running Meshtastic's serial module in TEXTMSG mode, above all):
 *     the messages it passed on and the ones sent from here, newest at the bottom, each one whole
 *     (a tap, or a swipe right, steps back to older ones; a swipe left forward again), and SEND: the
 *     keyboard, then the text to the unit, which sends it to its mesh. The top button opens it too.
 *     Nothing is picked by hand: a UnitV2 gets its own screen (below) once the C5 finds it;
 *   UNITV2 (M5Stack's AI camera): what its function finds, as boxes over its 4:3 frame (people and
 *     faces in hot pink), how many, a code's content, the best match; FUNCTION (the top button too):
 *     its functions, eight to a page (back: to the camera's screen);
 *   SYNTH, MIDI (M5Stack's MIDI units): KEYS, an octave of a piano to play with one or two fingers, a key
 *     lit while it is held here or on the keyboard plugged into the MIDI unit, OCTAVE - and +; PADS, eight
 *     drums; SOUND, the instrument (by its family and name, or its number), the volume, the reverb, every
 *     sound stopped;
 *     and for the MIDI unit first PLAYED, what comes in on its MIDI IN (the last message, its channel, the
 *     tempo, the keys held on a keyboard of all 128 notes), and on SOUND its THRU. The top button steps
 *     through the pages, as a swipe does (over the keys and the pads a finger plays);
 *   nothing plugged in: what the port takes, and PORT MODE, the units that are not found by themselves (from
 *     a serial unit that has not said what it is, and from SOUND, too).
 *
 * With the radar kit on the port (the Seeed MR60BHA2 kit, sensors_radar), SENSORS is the motion tracker,
 * straight in, with its sound (tracker_view.h, drawn to the user's picture): a wave goes out from the
 * tracker, quicker as the nearest person closes, each person a blob lit as it reaches them, the metres to
 * the nearest in the notch, heart rate and breathing in the bar; a pulse on the buzzer as each wave goes
 * out and a ping as it reaches someone, while the Buzzer switch and the tracker's own are on. The top
 * button turns the tracker's sound off or on again (kept). A swipe left or right: the kit's readings as
 * tiles, and back.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "apps.h"
#include "feedback.h"
#include "midi_core.h"
#include "midi_keys_core.h"
#include "sensors.h"
#include "shell.h"
#include "rb_piezo.h"  /* RB_PIEZO_HZ: the alarms by the piezo's resonance */
#include "temp_unit.h"
#include "thermal_img.h"
#include "thermal_m5_maps.h"
#include "thermal_opts.h"
#include "thermal_pic.h"
#include "tracker_view.h"
#include "ui_kit.h"
#include "ui_pages.h"
#include "unitv2_core.h"
#include "ui_bar.h"
#include "ms_time.h"

static uint32_t s_drawn = 0xFFFFFFFFu;
static uint32_t s_drawnAt;
static bool s_drawnF;        /* drawn in Fahrenheit (temp_unit.h): another unit picked, drawn again */

#define TILES       6        /* readings to a page, three to a row */
#define READING_MS  15000    /* a new unit's first readings (a CO2 unit's take 5 s and more) */
#define AGE_MS      30000    /* drawn again this often: the "heard" state and the messages' ages */
#define LIVE_MS     1000     /* a unit's own screen: its trace and its "since", this often */
#define MIN_MS      150      /* a new reading drawn no sooner than this after the last (the C5 reads a hand's
                                units four times a second, the camera's findings come five) */
#define TOP         (UI_HDR_H + 3)   /* 21: the first row under the header */
#define FONT_MAX    9                /* the smooth font's largest size (font_aa_data.h) */
#define BOT         UI_BODY_H        /* 147: under the last, where the bottom bar starts */

static_assert(MK_PADS_Y == TOP && MK_KEYS_Y + MK_KEYS_H == BOT, "the MIDI units' keys and pads end where the bar starts");

static bool s_live;          /* the screen up has a trace or a "since" on it */
static bool s_reading;       /* its chips' tiles say READING (a new unit), not ON THE PORT */
static int s_ch = -1;        /* the unit screen's: -1 the unit on the port, 0-5 the one on that PaHub channel */
static char s_unitSeen[24];  /* the unit last drawn: another one starts its screen afresh */

/* ---------------------------------------------------------------- what a tap hits */
enum { H_NONE, H_SEND, H_BOX, H_TARE, H_PAL, H_FREEZE, H_SPOT, H_IMAGE, H_FUNC, H_MAX, H_MAXOFF, H_MODES, H_CH = 16, H_FN = 32,
       H_OPT = 64, H_SET = 128 };
#define HITS 20
static struct { int16_t x, y, w, h; uint8_t id; } s_hit[HITS];
static int s_nhit;

static void hit_add(int id, int x, int y, int w, int h)
{
    if (s_nhit >= HITS) return;
    s_hit[s_nhit].x = (int16_t)x;
    s_hit[s_nhit].y = (int16_t)y;
    s_hit[s_nhit].w = (int16_t)w;
    s_hit[s_nhit].h = (int16_t)h;
    s_hit[s_nhit].id = (uint8_t)id;
    s_nhit++;
}

static int hit_at(int x, int y)
{
    for (int i = s_nhit - 1; i >= 0; --i)
        if (x >= s_hit[i].x && x < s_hit[i].x + s_hit[i].w && y >= s_hit[i].y && y < s_hit[i].y + s_hit[i].h)
            return s_hit[i].id;
    return H_NONE;
}

/* ---------------------------------------------------------------- wrapping, nothing cut */
#define LN 80
/* t at per characters a line, broken at spaces; a word longer than a line goes on over the next ones,
 * whole. The line count; -1: more than max lines. */
static int wrap_all(const char *t, int per, char lines[][LN], int max)
{
    if (per > LN - 1) per = LN - 1;
    if (per < 1 || max < 1) return -1;
    int n = 0, len = 0;
    lines[0][0] = 0;
    const char *p = t;
    while (*p) {
        while (*p == ' ') ++p;
        if (!*p) break;
        int wl = 0;
        while (p[wl] && p[wl] != ' ') ++wl;
        if (len && len + 1 + wl > per) {         /* not on this line: the next */
            if (++n >= max) return -1;
            len = 0;
        }
        if (len) lines[n][len++] = ' ';
        while (wl > 0) {
            if (len >= per) {                    /* the rest of a long word: the next line */
                lines[n][len] = 0;
                if (++n >= max) return -1;
                len = 0;
            }
            int k = per - len < wl ? per - len : wl;
            memcpy(&lines[n][len], p, (size_t)k);
            len += k;
            p += k;
            wl -= k;
        }
        lines[n][len] = 0;
    }
    return len || n ? n + 1 : 0;
}

/* Characters per line at size s in w px (the font: 4 s px a character, the last one's gap not needed). */
static int per_line(int w, int s) { return (w + s) / (4 * s); }

/* A rounded fill that leaves what is around it as it is (a chip over a picture, whose corners show
 * the picture, not a colour of their own). */
static void fill_round(ui_canvas_t *c, int x, int y, int w, int h, int r, uint16_t col)
{
    for (int i = 0; i < h; i++) {
        int in = 0;                             /* how far in the arc is on this row (as uc_round cuts it) */
        int d = i < r ? r - 1 - i : i >= h - r ? i - (h - r) : -1;
        if (d >= 0)
            while (in < r && (r - 1 - in) * (r - 1 - in) + d * d > r * r) in++;
        uc_fill(c, x + in, y + i, w - 2 * in, 1, col);
    }
}

/* Text at size 2 in lines of w px centred in x..x+w from y: one line, or wrapped into at most max; the
 * lines drawn (0: it does not go in max). */
static int lines2(ui_canvas_t *c, int x, int w, int y, const char *t, int max, uint16_t col)
{
    char l[6][UI_WRAP_LEN];
    if (max > 6) max = 6;
    int n = ui_wrap(t, 2, w, l, max);
    for (int i = 0; i < n; i++) uc_text_c(c, x, w, y + i * 14, l[i], 2, col);
    return n;
}

static void upper(char *s)
{
    for (; *s; ++s)
        if (*s >= 'a' && *s <= 'z') *s = (char)(*s - 'a' + 'A');
}

/* "12 S", "3 MIN", "2 H" */
static void since_text(uint32_t ms, char *out, size_t n)
{
    uint32_t s = ms / 1000;
    if (s < 60) snprintf(out, n, "%lu S", (unsigned long)s);
    else if (s < 3600) snprintf(out, n, "%lu MIN", (unsigned long)(s / 60));
    else snprintf(out, n, "%lu H", (unsigned long)(s / 3600));
}

/* ---------------------------------------------------------------- pieces every unit's screen is made of */
static const sensor_val_t *val(const char *key) { return sensors_val(key, s_ch); }

static bool num(const char *key, float *out)
{
    const sensor_val_t *v = val(key);
    if (!v || isnan(v->num)) return false;
    *out = v->num;
    return true;
}

/* In a block: its label (size 2) over its value, as large as fits (size 3 at most, 2 at least); a value
 * too long for a line in two, under the label where they go, else in the whole block (the label left
 * out). At least 29 px high. */
static void stat_in(ui_canvas_t *c, int x, int y, int w, int h, const char *label, const char *value, uint16_t vcol)
{
    int top = y + 17, room = y + h - 2 - top;
    int s = ui_fit(value, w - 12, 3);
    while (s > 2 && 5 * s > room) --s;
    if (s >= 2) {
        uc_text(c, x + 6, y + 4, label, ui_fit(label, w - 12, 2), C_DIM);
        uc_text(c, x + 6, top + (room - 5 * s) / 2, value, s, vcol);
        return;
    }
    char l[2][UI_WRAP_LEN];
    int n = ui_wrap(value, 2, w - 12, l, 2);
    if (!n) {                                   /* nowhere to break it: one line, as it is */
        strlcpy(l[0], value, sizeof l[0]);
        n = 1;
    }
    int ly = y + (h - (14 * n - 4)) / 2;
    if (room >= 14 * n - 4) {
        uc_text(c, x + 6, y + 4, label, ui_fit(label, w - 12, 2), C_DIM);
        ly = top + (room - (14 * n - 4)) / 2;
    }
    for (int i = 0; i < n; i++) uc_text(c, x + 6, ly + 14 * i, l[i], 2, vcol);
}

/* A read-out: a block with its label over its value (stat_in). */
static void stat(ui_canvas_t *c, int x, int y, int w, int h, int state, const char *label, const char *value,
                 uint16_t vcol)
{
    ui_block(c, x, y, w, h, state);
    stat_in(c, x, y, w, h, label, value, vcol);
}

/* A reading, large: its label over it, the number as large as fits with its unit after it, smaller,
 * and a line under it (sub, in scol) when there is one. */
static void hero(ui_canvas_t *c, int x, int y, int w, int h, const char *label, const char *n, const char *unit,
                 uint16_t col, const char *sub, uint16_t scol)
{
    ui_block(c, x, y, w, h, UI_NORMAL);
    uc_text(c, x + 8, y + 5, label, ui_fit(label, w - 16, 2), C_DIM);
    bool hasSub = sub && sub[0];
    int top = y + 19, bot = y + h - (hasSub ? 19 : 5);
    int us = 3, uw = unit && unit[0] ? shell_text_w(unit, 3) + 6 : 0;
    int s = FONT_MAX;
    while (s > 2 && (shell_text_w(n, s) + uw > w - 16 || 5 * s > bot - top)) --s;
    if (uw && s <= 3) {                         /* a small number: its unit no larger than it */
        us = 2;
        uw = shell_text_w(unit, 2) + 4;
    }
    int nw = shell_text_w(n, s);
    int x0 = x + (w - nw - uw) / 2, ny = top + (bot - top - 5 * s) / 2;
    uc_text(c, x0, ny, n, s, col);
    if (uw) uc_text(c, x0 + nw + (us == 3 ? 6 : 4), ny + 5 * s - 5 * us, unit, us, C_DIM);
    if (hasSub) uc_text_c(c, x, w, y + h - 16, sub, ui_fit(sub, w - 16, 2), scol);
}

/* A reading's last values as a line, newest at the right, scaled to their own range (at least span
 * wide, so a steady reading stays flat), its highest and lowest at the right end (fmt). */
static void trace_kb(ui_canvas_t *c, int x, int y, int w, int h, const sensor_val_t *v, float span, const char *fmt,
                     uint16_t col, float k, float b)
{
    ui_block(c, x, y, w, h, UI_NORMAL);
    float p[SENSORS_HIST];
    int n = v ? sensors_hist(v, p, SENSORS_HIST) : 0;
    for (int i = 0; i < n; i++) p[i] = p[i] * k + b;   /* in the unit shown (a temperature's: temp_unit.h) */
    float lo = NAN, hi = NAN;
    for (int i = 0; i < n; i++) {
        if (isnan(p[i])) continue;
        if (isnan(lo) || p[i] < lo) lo = p[i];
        if (isnan(hi) || p[i] > hi) hi = p[i];
    }
    int lw = 58;                                /* the column for the two ends: as wide as they are */
    char th[16] = "", tl[16] = "";
    if (!isnan(lo)) {
        if (hi - lo < span) {
            float m = (hi + lo) / 2;
            lo = m - span / 2;
            hi = m + span / 2;
        }
        snprintf(th, sizeof th, fmt, hi);
        snprintf(tl, sizeof tl, fmt, lo);
        int ew = shell_text_w(th, 2) > shell_text_w(tl, 2) ? shell_text_w(th, 2) : shell_text_w(tl, 2);
        if (ew + 4 > lw) lw = ew + 4;
    }
    int gx = x + 6, gw = w - 12 - lw, gy = y + 6, gh = h - 12;
    uc_fill(c, gx, gy + gh - 1, gw, 1, C_DARK);
    if (isnan(lo)) return;
    uc_text_r(c, x + w - 6, gy, th, 2, C_DIM);
    uc_text_r(c, x + w - 6, gy + gh - 11, tl, 2, C_DIM);
    int px = 0, py = 0;
    bool on = false;
    for (int i = 0; i < n; i++) {
        if (isnan(p[i])) {                      /* nothing read (out of range): a gap */
            on = false;
            continue;
        }
        int X = gx + gw - 2 - (n - 1 - i) * (gw - 3) / (SENSORS_HIST - 1);
        int Y = gy + gh - 3 - (int)lrintf((p[i] - lo) / (hi - lo) * (float)(gh - 4));
        if (on) uc_line(c, px, py, X, Y, 2, col);
        else uc_fill(c, X, Y, 2, 2, col);
        px = X;
        py = Y;
        on = true;
    }
}

static void trace(ui_canvas_t *c, int x, int y, int w, int h, const sensor_val_t *v, float span, const char *fmt,
                  uint16_t col)
{
    trace_kb(c, x, y, w, h, v, span, fmt, col, 1.0f, 0.0f);
}

/* A temperature's trace, in the unit picked, steady across at least a degree C. */
static void trace_temp(ui_canvas_t *c, int x, int y, int w, int h, const sensor_val_t *v, uint16_t col)
{
    bool f = temp_f();
    trace_kb(c, x, y, w, h, v, temp_diff(1.0f, f), f ? "%.1f F" : "%.1f C", col, f ? 1.8f : 1.0f, f ? 32.0f : 0.0f);
}

/* "sht30@44,qmp6988@70" as "SHT30@44, QMP6988@70". */
static void chips_text(const char *list, char *out, size_t n)
{
    size_t o = 0;
    for (const char *p = list; *p && o + 3 < n; ++p) {
        if (*p == ',') {
            out[o++] = ',';
            out[o++] = ' ';
        } else out[o++] = (*p >= 'a' && *p <= 'z') ? (char)(*p - 'a' + 'A') : *p;
    }
    out[o] = 0;
}

/* The i-th chip of the list, its name alone ("SHT30"); false past the last. */
static bool chip_name(const char *list, int i, char *out, size_t n)
{
    const char *p = list;
    for (int k = 0; k < i && p; k++) {
        p = strchr(p, ',');
        if (p) ++p;
    }
    if (!p || !*p) return false;
    size_t o = 0;
    for (; *p && *p != ',' && *p != '@' && o + 1 < n; ++p) out[o++] = (*p >= 'a' && *p <= 'z') ? (char)(*p - 'a' + 'A') : *p;
    out[o] = 0;
    return o > 0;
}

static const char *unit_list(void) { return s_ch < 0 ? sensors_list() : sensors_hub_list(s_ch); }

/* The header of a unit's own screen: SENSORS, the unit, and at the right the PaHub channel it is on and
 * extra, or (with room, and nothing else to say) its chips; whole, or left out. True: its chips are in it. */
static bool unit_header(ui_canvas_t *c, const char *unit, const char *extra)
{
    int room = LCD_W - UI_SAFE_X - (UI_SAFE_X + shell_text_w("SENSORS", 2) + 10 + (unit[0] ? shell_text_w(unit, 2) + 10 : 0)) - 6;
    char r[64] = "", tag[8] = "";
    if (s_ch >= 0) snprintf(tag, sizeof tag, "CH %d", s_ch);
    bool chips = false;
    if (extra && extra[0]) snprintf(r, sizeof r, "%s%s%s", tag, tag[0] ? "  " : "", extra);
    if (!r[0] || shell_text_w(r, 2) > room) snprintf(r, sizeof r, "%s", tag);
    if (!r[0]) {
        chips_text(unit_list(), r, sizeof r);
        chips = r[0] != 0;
    }
    if (shell_text_w(r, 2) > room) {
        r[0] = 0;
        chips = false;
    }
    ui_header(c, "SENSORS", unit, r, C_DIM);
    return chips;
}

/* ---------------------------------------------------------------- the motion tracker */
static bool s_tracking;
static bool s_radarVals;     /* the kit's readings in tiles, not the tracker */
static uint32_t s_radarAt;   /* the reading they show */

/* The kit's newest reading for the tracker (tracker_view.h); stale after 3 s: nobody. */
static void tracker_now(uint32_t now)
{
    const sensors_radar_t *r = sensors_radar();
    tracker_in_t in;
    memset(&in, 0, sizeof in);
    in.there = r->at && now - r->at < 3000 && r->pres == 1;
    in.dist = r->dist;
    in.hr = r->hr;
    in.br = r->br;
    in.ntg = r->ntg < TRACKER_VIEW_TG ? r->ntg : TRACKER_VIEW_TG;
    for (int i = 0; i < in.ntg; i++) {
        in.tg[i][0] = r->tg[i][0];
        in.tg[i][1] = r->tg[i][1];
    }
    in.range = r->rng;
    in.at = r->at;
    tracker_view_frame(&in, true, now);   /* the kit turns with the Recon: the gyro helps */
}

/* The kit's readings, six tiles: "--" for what its newest reading (3 s at most) does not say. */
static void radar_vals_draw(uint32_t now)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    const sensors_radar_t *r = sensors_radar();
    s_radarAt = r->at;
    s_drawnAt = now;
    bool fresh = r->at && now - r->at < 3000;
    bool there = fresh && r->pres == 1;
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    ui_header(c, "SENSORS", "RADAR", sensors_unit(), C_ACCENT);

    char v[6][16];
    snprintf(v[0], sizeof v[0], "%s", !fresh ? "--" : there ? "SOMEONE" : "NOBODY");
    if (there && !isnan(r->dist)) snprintf(v[1], sizeof v[1], "%.2f M", r->dist);
    else snprintf(v[1], sizeof v[1], "--");
    if (there && !isnan(r->hr) && r->hr > 0) snprintf(v[2], sizeof v[2], "%.0f BPM", r->hr);
    else snprintf(v[2], sizeof v[2], "--");
    if (there && !isnan(r->br) && r->br > 0) snprintf(v[3], sizeof v[3], "%.0f /MIN", r->br);
    else snprintf(v[3], sizeof v[3], "--");
    if (fresh && r->n >= 0) snprintf(v[4], sizeof v[4], "%d", r->n);
    else snprintf(v[4], sizeof v[4], "--");
    if (fresh && r->lux >= 0) snprintf(v[5], sizeof v[5], "%ld LUX", r->lux);
    else snprintf(v[5], sizeof v[5], "--");
    static const char *const k_lbl[6] = { "PRESENCE", "DISTANCE", "HEART RATE", "BREATHING", "PEOPLE", "LIGHT" };

    const int tw = (LCD_W - 8 - 8) / 3, y0 = TOP, bottom = BOT;   /* the main menu's two rows */
    const int th = (bottom - y0 - 4) / 2;
    for (int i = 0; i < 6; i++) {
        int x = 4 + (i % 3) * (tw + 4), y = y0 + (i / 3) * (th + 4);
        int w = (i % 3) == 2 ? LCD_W - 4 - x : tw;
        uint16_t vc = i == 0 && there ? C_ACCENT : C_WHITE;
        ui_tile(c, x, y, w, th, UI_NORMAL, k_lbl[i], C_DIM, v[i], vc);
    }
    ui_bar_dots(2, 1);
    ui_push_all();
}

/* ---------------------------------------------------------------- a serial unit's messages */
#define SEND_H  26
#define SEND_Y  (BOT - SEND_H)               /* 121: SEND ends where the bottom bar starts */
#define BOX_Y   (UI_HDR_H + 4)
#define BOX_H   (SEND_Y - 4 - BOX_Y)         /* 95 */
#define MSG_X   10
#define MSG_W   (LCD_W - 2 * MSG_X)
#define MSG_GAP 5
#define MSG_LBL 14           /* a message's line over it: who, and when */
#define MSG_MAX 12           /* lines of a message (252 characters at 37 a line take 7 to 9) */

static int s_back;           /* messages back from the newest, the one at the bottom */
static int s_part;           /* the part of it shown, one too long for the box being shown in parts */
static int s_parts = 1;      /* its parts, as last drawn */
static uint32_t s_newest;    /* when the newest came: another one brings the view back to it */

/* A message as the font shows it: past ASCII '?', controls a space. */
static void msg_text(const sensors_msg_t *m, char *out, size_t n)
{
    sensors_ascii(m->text, out, n);
    for (char *p = out; *p; ++p)
        if ((unsigned char)*p < 32 || *p == 127) *p = ' ';
}

static void age_text(uint32_t ms, char *out, size_t n)
{
    uint32_t s = ms / 1000;
    if (s < 60) snprintf(out, n, "JUST NOW");
    else if (s < 3600) snprintf(out, n, "%lu MIN", (unsigned long)(s / 60));
    else snprintf(out, n, "%lu H", (unsigned long)(s / 3600));
}

static void serial_draw(ui_canvas_t *c, uint32_t now)
{
    bool mesh = sensors_mesh();
    const sensors_msg_t *m;
    int n = sensors_msgs(&m);
    if (n && m[n - 1].at != s_newest) {          /* a new one: back to the newest */
        s_newest = m[n - 1].at;
        s_back = 0;
        s_part = 0;
    }
    if (s_back >= n) {
        s_back = 0;
        s_part = 0;
    }
    s_parts = 1;

    ui_block(c, 4, BOX_Y, LCD_W - 8, BOX_H, UI_NORMAL);
    hit_add(H_BOX, 4, BOX_Y, LCD_W - 8, BOX_H);
    const bool unknown = !n && !mesh;            /* nothing from it yet: what it is may have to be said (PORT MODE) */
    if (!n) {
        uc_text_c(c, 4, LCD_W - 8, BOX_Y + 8, "NO MESSAGES YET", 2, C_WHITE);
        char l[64];
        snprintf(l, sizeof l, "RX GPIO %d, TX GPIO %d, %lu BAUD", sensors_rx(), sensors_tx(), (unsigned long)sensors_baud());
        const char *notes[4] = { l, mesh ? "ITS MESH'S TEXT MESSAGES SHOW HERE" : "WHAT IT SENDS SHOWS HERE",
                                 "MESHTASTIC: SERIAL MODULE ON, TEXTMSG", mesh ? NULL : "A MIDI UNIT: PLAY IT, OR PORT MODE" };
        int y = BOX_Y + 26;
        for (int i = 0; i < 4 && notes[i]; i++) y += 14 * lines2(c, 4 + 6, LCD_W - 8 - 12, y, notes[i], 2, C_DIM);
    } else {
        int top = BOX_Y + 5, y = BOX_Y + BOX_H - 5;
        if (s_back) {                            /* stepped back: how many newer, at the top */
            char l[24];
            snprintf(l, sizeof l, "%d NEWER", s_back);
            uc_text_r(c, LCD_W - MSG_X, top, l, 2, C_DIM);
            top += MSG_LBL;
        }
        const int per = per_line(MSG_W, 2), most = (y - top - MSG_LBL + 4) / 14;   /* lines a message has room for */
        char text[SENSORS_TEXT_MAX + 1];
        char lines[MSG_MAX][LN];
        for (int i = n - 1 - s_back; i >= 0; --i) {
            msg_text(&m[i], text, sizeof text);
            int nl = wrap_all(text, per, lines, MSG_MAX), first = 0;
            if (nl < 0) nl = 0;
            char part[16] = "";
            if (i == n - 1 - s_back && nl > most) {   /* the one at the bottom too long for the box: in parts */
                s_parts = (nl + most - 1) / most;
                if (s_part >= s_parts) s_part = 0;
                first = s_part * most;
                nl = nl - first < most ? nl - first : most;
                snprintf(part, sizeof part, "  %d OF %d", s_part + 1, s_parts);
            }
            int h = MSG_LBL + nl * 14 - 4;
            if (y - h < top) break;              /* whole, or not at all */
            y -= h;
            /* who, and when (and which part); 17 characters of a sender and 19 of these fit the line */
            char who[24], when[40];
            uint16_t wc, ac = C_DIM, tc = C_WHITE;
            if (m[i].mine) {
                snprintf(who, sizeof who, "ME");
                wc = C_TITLE;
                if (m[i].state == SENSORS_MSG_GOING) {
                    snprintf(when, sizeof when, "SENDING");
                    tc = C_DIM;
                } else if (m[i].state == SENSORS_MSG_NOT_SENT) {
                    snprintf(when, sizeof when, "NOT SENT");
                    ac = C_RED;
                    tc = C_DIM;
                } else {
                    char a[16];
                    age_text(now - m[i].at, a, sizeof a);
                    snprintf(when, sizeof when, "SENT %s", a);
                }
            } else {
                if (m[i].from[0]) sensors_ascii(m[i].from, who, sizeof who);
                else snprintf(who, sizeof who, "%s", mesh ? "MESH" : "THE UNIT");
                wc = C_ACCENT;
                age_text(now - m[i].at, when, sizeof when);
            }
            strlcat(when, part, sizeof when);
            uc_text(c, MSG_X, y, who, 2, wc);
            uc_text_r(c, LCD_W - MSG_X, y, when, 2, ac);
            for (int k = 0; k < nl; k++) uc_text(c, MSG_X, y + MSG_LBL + k * 14, lines[first + k], 2, tc);
            y -= MSG_GAP;
        }
    }
    const int sw = unknown ? (LCD_W - 12) / 2 : LCD_W - 8;
    ui_button(c, 4, SEND_Y, sw, SEND_H, UI_NORMAL, mesh ? "SEND TO THE MESH" : "SEND TO THE UNIT", C_WHITE, NULL, C_WHITE);
    hit_add(H_SEND, 4, SEND_Y, sw, SEND_H);
    if (unknown) {
        ui_button(c, 8 + sw, SEND_Y, sw, SEND_H, UI_NORMAL, "PORT MODE", C_WHITE, NULL, C_WHITE);
        hit_add(H_MODES, 8 + sw, SEND_Y, sw, SEND_H);
    }
}

static void sensors_draw(void);
static bool s_modes;         /* PORT MODE is up over a unit's screen */

static void send_done(const char *text, bool ok)
{
    if (ok && text[0]) {
        const char *why = sensors_send(text, (int)strlen(text));
        if (why) {
            char t[40];
            snprintf(t, sizeof t, "NOT SENT: %s", why);
            upper(t);
            shell_toast(t, C_RED, 2000);
        }
        s_back = 0;
        s_part = 0;
    }
    s_drawn = 0xFFFFFFFFu;
    sensors_draw();
}

static void send_open(void)
{
    ui_kb_open(sensors_mesh() ? "MESSAGE TO THE MESH" : "TEXT TO THE UNIT", "", SENSORS_SEND_MAX, send_done);
}

/* ---------------------------------------------------------------- the UnitV2 camera */
#define CAM_X   4
#define CAM_W   168                  /* its 640 x 480 at 0.2625: down to the bottom bar */
#define CAM_H   126
#define CAM_STALE_MS 3000
#define PK_PER  8                    /* functions to a page, four to a row: the main menu's 8-a-page grid */
#define PK_W    ((LCD_W - 8 - 3 * 4) / 4)
#define PK_H    UI_TH

static bool s_pick;                  /* its functions are up */
static int s_pickPage;

static int cx_of(int x) { return CAM_X + x * CAM_W / UV2_W; }
static int cy_of(int y) { return TOP + y * CAM_H / UV2_H; }

static bool person_like(const char *t)
{
    return !strcasecmp(t, "person") || !strcasecmp(t, "face") || !strcasecmp(t, "unidentified");
}

/* The functions, eight to a page: the one running lit, the one asked for armed. */
static void pick_draw(ui_canvas_t *c)
{
    const sensors_cam_t *k = sensors_cam();
    int pages = (UV2_NFNS + PK_PER - 1) / PK_PER;
    if (s_pickPage >= pages) s_pickPage = pages - 1;
    if (s_pickPage < 0) s_pickPage = 0;
    ui_header(c, "SENSORS", "UNITV2", "FUNCTION", C_DIM);
    for (int s = 0; s < PK_PER; s++) {
        int i = s_pickPage * PK_PER + s;
        if (i >= UV2_NFNS) break;
        int x = 4 + (s % 4) * (PK_W + 4), y = TOP + (s / 4) * (PK_H + UI_GY);
        bool running = sensors_cam_on() && !strcmp(k->fn, k_uv2_fns[i].fn);
        bool wanted = k->want[0] && !strcmp(k->want, k_uv2_fns[i].fn);
        ui_button(c, x, y, PK_W, PK_H, wanted ? UI_ARMED : running ? UI_LIVE : UI_NORMAL, k_uv2_fns[i].label, C_WHITE, NULL,
                  C_WHITE);
        hit_add(H_FN + i, x, y, PK_W, PK_H);
    }
    ui_bar_dots(pages, s_pickPage);
}

static void pick_run(int i)
{
    if (i < 0 || i >= UV2_NFNS) return;
    const char *why = sensors_cam_run(k_uv2_fns[i].fn);
    if (why) {
        char t[40];
        snprintf(t, sizeof t, "NOT STARTED: %s", why);
        upper(t);
        shell_toast(t, C_RED, 2000);
        return;
    }
    shell_beep(1800, 30);
    s_pick = false;
}

/* Text over the camera frame's foot, whole: size 2 in up to 8 lines, at words and a link's own breaks
 * (after / . : - _), else at words and anywhere in a long one, else anywhere (127 characters at 19 a
 * line: 7). */
static void foot_text(ui_canvas_t *c, const char *t)
{
    char lines[8][LN], wl[8][UI_WRAP_LEN];
    int per = per_line(CAM_W - 12, 2), nl = ui_wrap(t, 2, CAM_W - 12, wl, 8);
    for (int i = 0; i < nl; i++) strlcpy(lines[i], wl[i], sizeof lines[i]);
    if (!nl) nl = wrap_all(t, per, lines, 8);
    if (nl < 0) {
        int len = (int)strlen(t);
        nl = 0;
        for (int o = 0; o < len && nl < 8; o += per, nl++) {
            int k2 = len - o < per ? len - o : per;
            memcpy(lines[nl], t + o, (size_t)k2);
            lines[nl][k2] = 0;
        }
    }
    if (nl <= 0) return;
    int bh = 6 + nl * 14 - 4, by = TOP + CAM_H - 2 - bh;
    fill_round(c, CAM_X + 2, by, CAM_W - 4, bh, UI_RADIUS, C_BLACK);
    for (int i = 0; i < nl; i++) uc_text(c, CAM_X + 6, by + 3 + i * 14, lines[i], 2, C_WHITE);
}

/* s in lines of size 2, w px: one, or at words and a link's own breaks, else at words and anywhere in a
 * long one. The line count; 0: not in max. */
static int says_wrap(const char *s, int w, char out[][LN], int max)
{
    if (shell_text_w(s, 2) <= w) {
        strlcpy(out[0], s, LN);
        return 1;
    }
    char wl[4][UI_WRAP_LEN];
    if (max > 4) max = 4;
    int n = ui_wrap(s, 2, w, wl, max);
    for (int i = 0; i < n; i++) strlcpy(out[i], wl[i], LN);
    if (!n) n = wrap_all(s, per_line(w, 2), out, max);
    return n > 0 ? n : 0;
}

/* What the camera's function found: its boxes over its frame, the count, and what it says of them. */
static void cam_draw(ui_canvas_t *c, uint32_t now)
{
    const sensors_cam_t *k = sensors_cam();
    s_live = true;
    const char *label = k->fn[0] ? uv2_label(k->fn) : "";
    char run[24];
    snprintf(run, sizeof run, "%s", label[0] ? label : "--");
    upper(run);
    ui_header(c, "SENSORS", sensors_cam_fixed() ? "UNITV" : "UNITV2", "", C_DIM);
    bool stale = !k->at || now - k->at > CAM_STALE_MS;
    bool video = !strcmp(k->fn, "Camera Stream"), audio = !strcmp(k->fn, "Audio FFT");
    const int px = CAM_X + CAM_W + 4, pw = LCD_W - 4 - px;

    /* a code's content goes over the frame's foot, whole; so does a best match's name too long for
     * two lines beside it */
    bool code = !strcmp(k->fn, "Code Detector"), foot = false;
    char text[sizeof k->txt + 8] = "";
    if (k->txt[0]) {
        sensors_ascii(k->txt, text, sizeof text);
        if (code) {
            if (k->more) strlcat(text, " ...", sizeof text);
            foot = true;
        } else {
            char tl[2][LN];
            upper(text);
            foot = !says_wrap(text, pw - 12, tl, 2);
        }
    }

    /* the frame: thirds (dotted, faint; not behind the words of a function shown elsewhere), then the boxes */
    ui_block(c, CAM_X, TOP, CAM_W, CAM_H, UI_NORMAL);
    for (int i = 1; i < 3 && !video && !audio; i++) {
        for (int d = TOP + 6; d < TOP + CAM_H - 6; d += 4) uc_fill(c, CAM_X + i * CAM_W / 3, d, 1, 1, C_DARK);
        for (int d = CAM_X + 6; d < CAM_X + CAM_W - 6; d += 4) uc_fill(c, d, TOP + i * CAM_H / 3, 1, 1, C_DARK);
    }
    if (video || audio) {
        uc_text_c(c, CAM_X, CAM_W, TOP + 10, video ? "VIDEO ONLY" : "AUDIO FFT", 3, C_WHITE);
        ui_text_box(c, CAM_X + 4, TOP + 30, CAM_W - 8, CAM_H - 34,
                    video ? "THE PICTURE IS ON THE CAMERA'S OWN WI-FI: JOIN M5UV2_..., THEN 10.254.239.1 IN A BROWSER"
                          : "ITS SOUND, AS A SPECTRUM, IS ON THE CAMERA'S WEB PAGE (ITS WI-FI M5UV2_..., 10.254.239.1)",
                    2, C_DIM);
    } else {
        for (int i = 0; i < k->nobj; i++) {
            const sensors_box_t &b = k->obj[i];
            int x0 = cx_of(b.x), y0 = cy_of(b.y), x1 = cx_of(b.x + b.w), y1 = cy_of(b.y + b.h);
            if (x0 < CAM_X + 1) x0 = CAM_X + 1;
            if (y0 < TOP + 1) y0 = TOP + 1;
            if (x1 > CAM_X + CAM_W - 1) x1 = CAM_X + CAM_W - 1;
            if (y1 > TOP + CAM_H - 1) y1 = TOP + CAM_H - 1;
            if (x1 - x0 < 4 || y1 - y0 < 4) continue;
            uint16_t col = stale ? C_DARK : person_like(b.type) ? C_MAGENTA : C_ACCENT;
            uc_frame(c, x0, y0, x1 - x0, y1 - y0, 2, col);
            char t[24];
            if (b.p >= 0) snprintf(t, sizeof t, "%s %d", b.type, b.p);
            else snprintf(t, sizeof t, "%s", b.type);
            upper(t);
            /* its name over the box, or in it at the top; moved in from the frame's right edge to be whole
             * (a type and a score: 19 characters at most, 150 px) */
            int s = ui_fit(t, CAM_W - 8, 2), tw = shell_text_w(t, s) + 4, th = 5 * s + 4;
            int tx = x0 + tw > CAM_X + CAM_W - 2 ? CAM_X + CAM_W - 2 - tw : x0;
            int ty = y0 - th >= TOP + 1 ? y0 - th : y0 + 2;
            fill_round(c, tx, ty, tw, th, UI_RADIUS, col);
            uc_text(c, tx + 2, ty + 2, t, s, C_BLACK);
        }
        if (k->lane && !stale) {                 /* a lane line: through its point, at its slope */
            float x0 = k->lx - k->lk * k->ly, x1 = k->lx + k->lk * (UV2_H - k->ly);
            uc_line(c, cx_of((int)x0), TOP + 2, cx_of((int)x1), TOP + CAM_H - 3, 3, C_ACCENT);
            uc_ring(c, cx_of((int)k->lx), cy_of((int)k->ly), 5, -1, C_MAGENTA);
        }
        if (foot) foot_text(c, text);
        if (!k->at) uc_text_c(c, CAM_X, CAM_W, TOP + CAM_H / 2 - 5, "NOTHING FROM IT YET", 2, C_DIM);
        else if (!k->nobj && !k->lane && !k->txt[0] && !stale)
            uc_text_c(c, CAM_X, CAM_W, TOP + CAM_H / 2 - 5, "NOTHING IN VIEW", 2, C_DIM);
    }
    ui_area_frame(c, CAM_X, TOP, CAM_W, CAM_H, 1, C_DARK);   /* its edge and corners again, over what reached them */

    /* beside it: FUNCTION (what runs, a tap to pick another), how many found, what it says of them */
    const int fh = 40, nh = 35, dy = TOP + fh + 4 + nh + 4, dh = BOT - dy;   /* 21..60, 65..99, 104..146 */
    ui_button_block(c, px, TOP, pw, fh, UI_NORMAL);
    stat_in(c, px, TOP, pw, fh, "FUNCTION", run, C_WHITE);
    hit_add(H_FUNC, px, TOP, pw, fh);
    char found[12];
    if (video || audio || k->n < 0) snprintf(found, sizeof found, "--");
    else snprintf(found, sizeof found, "%d", k->n);
    stat(c, px, TOP + fh + 4, pw, nh, UI_NORMAL, "FOUND", found, stale ? C_DIM : k->n > 0 ? C_MAGENTA : C_WHITE);
    /* what it says of them, or a switch under way (s1: the first thing said, l1 or a best match's name) */
    char l1[40] = "", l2[40] = "";
    const char *s1 = l1;
    uint16_t c1 = C_WHITE, c2 = C_DIM;
    if (k->want[0] && now - k->wantAt < 20000) {
        snprintf(l1, sizeof l1, "STARTING");
        snprintf(l2, sizeof l2, "%s", uv2_label(k->want));
        c1 = C_YELLOW;
        c2 = C_WHITE;
    } else if (k->replyErr && k->replyAt && now - k->replyAt < 10000) {
        snprintf(l1, sizeof l1, "NOT STARTED");
        snprintf(l2, sizeof l2, "TRY ANOTHER");
        c1 = C_RED;
    } else if (stale && k->at) {
        snprintf(l1, sizeof l1, "QUIET");
        since_text(now - k->at, l2, sizeof l2);
        c1 = C_DIM;
    } else if (video || audio) {
        snprintf(l1, sizeof l1, "ON ITS WI-FI");
    } else if (k->lane) {
        snprintf(l1, sizeof l1, "LANE LINE");
        snprintf(l2, sizeof l2, "SLOPE %.2f", k->lk);
    } else if (k->txt[0] && !code) {           /* the best match: its name whole, here or over the frame's foot */
        if (foot) snprintf(l1, sizeof l1, "BEST MATCH");
        else s1 = text;
        if (k->sc >= 0) snprintf(l2, sizeof l2, "SCORE %d", k->sc);
    } else if (k->txt[0]) {
        snprintf(l1, sizeof l1, "CODE READ");
        snprintf(l2, sizeof l2, "%s", k->nobj ? "ON THE LEFT" : "");
    } else {
        /* the first two found with their scores; both too long for a line, without them (their boxes'
         * tags have them), so the two go in three lines */
        for (int pass = 0; pass < 2; pass++) {
            for (int i = 0; i < k->nobj && i < 2; i++) {
                char *l = i ? l2 : l1;
                if (!pass && k->obj[i].p >= 0) snprintf(l, 40, "%s %d", k->obj[i].type, k->obj[i].p);
                else snprintf(l, 40, "%s", k->obj[i].type);
                upper(l);
            }
            if (shell_text_w(l1, 2) <= pw - 12 || shell_text_w(l2, 2) <= pw - 12) break;
        }
        c2 = C_WHITE;
    }
    upper(l2);
    /* its lines at size 2, at most three: one too long for a line over two */
    char sl[3][LN];
    uint16_t scol[3];
    int ns = 0;
    const char *ls[2] = { s1, l2 };
    const uint16_t lc[2] = { c1, c2 };
    for (int j = 0; j < 2 && ns < 3; j++) {
        if (!ls[j][0]) continue;
        int m = says_wrap(ls[j], pw - 12, sl + ns, 3 - ns < 2 ? 3 - ns : 2);
        if (!m) {                               /* none says more than its lines hold; one that did: as it is */
            strlcpy(sl[ns], ls[j], sizeof sl[ns]);
            m = 1;
        }
        for (int i = 0; i < m; i++) scol[ns++] = lc[j];
    }
    ui_block(c, px, dy, pw, dh, UI_NORMAL);
    const int sy = dy + (dh - (13 * (ns - 1) + 10)) / 2;
    for (int i = 0; i < ns; i++) uc_text(c, px + 6, sy + i * 13, sl[i], 2, scol[i]);
}

/* ---------------------------------------------------------------- a thermal camera */
/* With its controls: the picture in TH_X, TOP, as large as 168 x 126 goes (down to the bottom bar), the
 * colour strip beside it, the read-outs and two buttons in the column right of it. Maximized (MAX, or
 * OPTIONS > MAXIMIZE): no header, the picture as tall as the panel is above the bottom bar, in the middle,
 * 196 x 147 for a 32 x 24 camera (blocky, 192 x 144: six screen pixels to each of the camera's); the
 * read-outs down the left, the colour scale with the picture's pixels counted along it (M5Stack's
 * histogram) down the right; a tap or back (the bottom button twice, a hold): the controls again. */
#define TH_X    4
#define TH_NW   168                  /* the picture's room with its controls ... */
#define TH_NH   (BOT - TOP)          /* ... 126, down to the bottom bar (32 x 24 to 168 x 126, 8 x 8 to 126 x 126) */
#define TH_MAXW 196                  /* maximized: the panel's height above the bar, 147, at 4:3 */
#define TH_MAXH UI_BODY_H
#define TH_SH   29                   /* a read-out's height: HOTTEST, CENTER, COLDEST, 4 apart */
#define TH_READ_MS 250               /* the read-outs (maximized, the histogram too) drawn again this often while frames come */
#define TH_AMB_MS  1000              /* the header's AMB looked at this often */
#define TH_MAX_RY  24                /* maximized: the read-outs' first row, clear of the panel's rounded corner */
#define TH_HIST_Y  38                /* ... the colour scale's top, under the span's hottest end ... */
#define TH_HIST_H  85                /* ... and its height, the span's coldest end under it */
#define TH_GLOW_MS 250               /* the lights follow the hottest pixel's temperature this smoothly (a time constant) */
#define TH_GLOW_EVERY_MS 100         /* ... looked at and said (feedback_colour) at most this often: ten times a second */
#define TH_GLOW_LO 1500              /* the lights' scale: the palette's coldest colour at 15 C ... */
#define TH_GLOW_HI 4500              /* ... and its hottest at 45 C: a room in the cool colours, a face in the warm ones, a
                                        hot drink at the top. The screen's own colours follow the scene, so there the
                                        hottest pixel is about the hottest colour whatever it is: the lights would never
                                        move on them */
#define TH_ALARM_MS 1000             /* an alarm beeps this often while it holds */
#define TH_ALARM_BACK 50             /* ... and is over once the temperature is half a degree back */

static const char *const k_pals[TH_PALS] = { "HEAT", "WHITE HOT", "RAINBOW", "GOLDEN", "SPECTRUM", "IRON BLACK", "CAM" };
/* RAINBOW: deep blue through cyan, green, yellow and red to hot pink, the most colours to a degree */
static const uint8_t k_rainbow[7][4] = {
    { 0, 16, 0, 96 },     { 42, 40, 40, 255 }, { 85, 0, 200, 255 },   { 128, 30, 255, 100 },
    { 170, 255, 235, 0 }, { 213, 255, 60, 0 }, { 255, 255, 40, 200 },
};
/* M5Stack's own (thermal_m5_maps.h), as its demo has them */
static const uint16_t *const k_m5pal[TH_PALS] = { NULL, NULL, NULL, k_m5_golden, k_m5_rainbow, k_m5_ironblack, k_m5_cam };

static thermal_opts_t s_to;          /* the options in use (thermal_opts.h), as the screen was last drawn */
static uint16_t s_lut[256];          /* the palette, coldest to hottest */
static uint16_t s_vlut[256];         /* a frame's pixel bytes in the palette's colours, through the span */
static int s_lutFor = -1;
static thermal_span_t s_span;        /* the colours' span (thermal_img.h): steady from frame to frame */
static uint32_t s_spanAt, s_spanN;   /* the frame it last took: when it came, its number */
static bool s_frozen;
static sensors_image_t s_frz;        /* the picture held, its pixels in s_frzPx */
static uint8_t s_frzPx[THERMAL_MAX_PX];
static thermal_span_t s_frzSpan;     /* ... and the span it was coloured by */
static bool s_spot;
static float s_sx, s_sy;             /* the spot, in the picture's pixels */
static bool s_max;                   /* maximized */
static int s_thW, s_thH;             /* the picture as last drawn (w 0: none), for a tap on it */
static int s_thX0, s_thY0, s_thDw, s_thDh;   /* ... where, and the size it was drawn at */
static bool s_opts;                  /* its options are up ... */
static int s_optPage;                /* ... this page of them */
/* The screen up, drawn whole only when what it is drawn for changes (th_key): each new frame goes
 * into the picture's own area and only that area goes to the panel, the read-outs four times a
 * second, the header's AMB when it changes (sensors_tick, thermal_live). */
static bool s_thUp;                  /* the picture (live or frozen) or the options are up */
static bool s_thLive;                /* ... frames going into the picture */
static uint32_t s_thKey;             /* what it was drawn for */
static uint32_t s_thN;               /* the frame in the picture */
static uint32_t s_thReadAt, s_thAmbAt;
static char s_thRead[3][16];         /* the read-outs as drawn */
static char s_thAmb[24];             /* the header's AMB as drawn */
static char s_thUnit[24];            /* the unit in the header */
static int s_thPx, s_thPw;           /* the read-outs' column */
static uint8_t s_thAlarm;            /* the alarms holding: 1 too hot, 2 too cold */
static uint8_t s_thAlarmDrawn;       /* ... as the read-outs show them */
static uint32_t s_thAlarmN, s_thBeepAt;
static bool s_glowOn;                /* the lights in a colour of the picture's (LIGHTS on CROSS or HOTTEST) ... */
static uint8_t s_glowMode;           /* ... for this LIGHTS */
static bool s_xhHave;                /* CROSS: the colour where the crosshair points, as last drawn (th_pic) ... */
static uint8_t s_xhR, s_xhG, s_xhB;
static uint32_t s_xhSaidAt;          /* ... last said */
static float s_glow;                 /* ... its temperature, smoothed (hundredths of a degree C) */
static uint32_t s_glowN, s_glowAt, s_glowSaidAt;
static bool s_kbHigh;                /* the keyboard is for the high alarm (else the low) */
static uint32_t th_key(void);

static void stops_rgb(const uint8_t (*k)[4], int n, uint8_t v, uint8_t *r, uint8_t *g, uint8_t *b)
{
    int i = 0;
    while (i < n - 2 && v > k[i + 1][0]) i++;
    const uint8_t *a = k[i], *z = k[i + 1];
    int span = z[0] - a[0], f = v - a[0];
    if (span <= 0) span = 1;
    if (f < 0) f = 0;
    if (f > span) f = span;
    *r = (uint8_t)(a[1] + (z[1] - a[1]) * f / span);
    *g = (uint8_t)(a[2] + (z[2] - a[2]) * f / span);
    *b = (uint8_t)(a[3] + (z[3] - a[3]) * f / span);
}

/* Palette pal's colour for v, coldest (0) to hottest (255), eight bits a channel (M5Stack's RGB565
 * widened: narrowed again it is theirs exactly). */
static void pal_rgb(int pal, uint8_t v, uint8_t *r, uint8_t *g, uint8_t *b)
{
    const uint16_t *m = pal >= 0 && pal < TH_PALS ? k_m5pal[pal] : NULL;
    if (m) {
        uint16_t k = m[v];
        *r = (uint8_t)(((k >> 11) & 31) * 255 / 31);
        *g = (uint8_t)(((k >> 5) & 63) * 255 / 63);
        *b = (uint8_t)((k & 31) * 255 / 31);
    } else if (pal == TH_PAL_WHITE) {
        *r = *g = *b = v;
    } else if (pal == TH_PAL_RAINBOW) {
        stops_rgb(k_rainbow, 7, v, r, g, b);
    } else {
        thermal_color(v, r, g, b);
    }
}

static uint16_t pal_colour(int pal, uint8_t v)
{
    uint8_t r, g, b;
    pal_rgb(pal, v, &r, &g, &b);
    return rgb565_swapped(r, g, b);
}

static void lut_make(int pal)
{
    for (int i = 0; i < 256; i++) s_lut[i] = pal_colour(pal, (uint8_t)i);
    s_lutFor = pal;
}

/* The frame to dw x dh at x0, y0, smoothed (bilinear) or blocky, each pixel byte's colour from lut
 * (thermal_pic.h: on its own for the host tests' hold on its result and speed). */
static_assert(TH_MAXW <= THERMAL_PIC_MAXW && TH_MAXH <= THERMAL_PIC_MAXH, "the largest picture fits thermal_pic.h's tables");
static void thermal_pic(ui_canvas_t *c, const uint8_t *px, int w, int h, int dw, int dh, int x0, int y0, const uint16_t *lut,
                        bool blocky)
{
    thermal_pic_draw(c->px, c->w, c->h, px, w, h, dw, dh, x0, y0, lut, blocky);
}

/* The temperature at a point of the picture (its pixels), from the frame's coldest and hottest. */
static int16_t thermal_at(const sensors_image_t *im, float sx, float sy)
{
    if (sx < 0) sx = 0;
    if (sy < 0) sy = 0;
    if (sx > im->w - 1) sx = (float)(im->w - 1);
    if (sy > im->h - 1) sy = (float)(im->h - 1);
    int x0 = (int)sx, y0 = (int)sy;
    int x1 = x0 + 1 < im->w ? x0 + 1 : x0, y1 = y0 + 1 < im->h ? y0 + 1 : y0;
    float fx = sx - (float)x0, fy = sy - (float)y0;
    const uint8_t *p = im->px;
    float v = p[y0 * im->w + x0] * (1 - fx) * (1 - fy) + p[y0 * im->w + x1] * fx * (1 - fy) +
              p[y1 * im->w + x0] * (1 - fx) * fy + p[y1 * im->w + x1] * fx * fy;
    if (im->lo == INT16_MIN || im->hi == INT16_MIN) return INT16_MIN;
    return (int16_t)lrintf((float)im->lo + (float)(im->hi - im->lo) * v / 255.0f);
}

/* Hundredths of a degree C (INT16_MIN: none) in the unit picked: "72.3 F", "22.4 C", "--". */
static void cc_text(int16_t cc, char *out, size_t n) { temp_text(cc == INT16_MIN ? NAN : cc / 100.0f, out, n); }

/* A reading as the screen shows it: a temperature in the unit picked (temp_unit.h), the rest as kept. */
static const char *shown(const sensor_val_t *v, char *buf, size_t n)
{
    if (!v) return "--";
    if (!isnan(v->num) && sensors_is_temp(v->key)) {
        temp_text(v->num, buf, n);
        return buf;
    }
    return v->val;
}

/* The area HOTTEST, COLDEST, the alarms and the lights look at, in the picture's pixels (thermal_opts.h). */
static void th_area(int w, int h, int *ax, int *ay, int *aw, int *ah)
{
    int d = s_to.area == TH_AREA_QUARTER ? 4 : s_to.area == TH_AREA_HALF ? 2 : 1;
    *aw = w / d > 0 ? w / d : 1;
    *ah = h / d > 0 ? h / d : 1;
    *ax = (w - *aw) / 2;
    *ay = (h - *ah) / 2;
}

/* The hottest and the coldest pixel in the area: where (an index into the picture), and their temperatures
 * (the frame's own over the whole picture; inside a part of it, from their bytes). */
typedef struct {
    int hi, lo;
    int16_t hiC, loC;
} th_ext_t;
static void th_ext(const sensors_image_t *im, th_ext_t *e)
{
    int ax, ay, aw, ah;
    th_area(im->w, im->h, &ax, &ay, &aw, &ah);
    int hi = ay * im->w + ax, lo = hi;
    for (int y = ay; y < ay + ah; y++)
        for (int x = ax; x < ax + aw; x++) {
            int i = y * im->w + x;
            if (im->px[i] > im->px[hi]) hi = i;
            if (im->px[i] < im->px[lo]) lo = i;
        }
    e->hi = hi;
    e->lo = lo;
    if (im->lo == INT16_MIN || im->hi == INT16_MIN) {
        e->hiC = e->loC = INT16_MIN;
    } else if (s_to.area == TH_AREA_WHOLE) {
        e->hiC = im->hi;
        e->loC = im->lo;
    } else {
        e->hiC = (int16_t)lrintf(im->lo + (im->hi - im->lo) * im->px[hi] / 255.0f);
        e->loC = (int16_t)lrintf(im->lo + (im->hi - im->lo) * im->px[lo] / 255.0f);
    }
}

/* A spot marked on the picture: col's frame, black around it so it shows on any colour. Marks stay inside the
 * picture (s_thX0 .. s_thDh): only its area goes to the panel with each frame, so nothing may be left beside it. */
static int th_clamp(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static void mark(ui_canvas_t *c, int x, int y, uint16_t col)
{
    x = th_clamp(x, s_thX0 + 6, s_thX0 + s_thDw - 7);
    y = th_clamp(y, s_thY0 + 6, s_thY0 + s_thDh - 7);
    uc_frame(c, x - 6, y - 6, 13, 13, 1, C_BLACK);
    uc_frame(c, x - 5, y - 5, 11, 11, 2, col);
}

/* A cross at a point of the picture: white edged in black, its arms short of the picture's edge. */
static void cross(ui_canvas_t *c, int x, int y)
{
    static const int8_t d[4][2] = { { 1, 0 }, { -1, 0 }, { 0, 1 }, { 0, -1 } };
    const int lx = s_thX0 + 2, hx = s_thX0 + s_thDw - 3, ly = s_thY0 + 2, hy = s_thY0 + s_thDh - 3;
    x = th_clamp(x, lx, hx);
    y = th_clamp(y, ly, hy);
    for (int pass = 0; pass < 2; pass++)
        for (int k = 0; k < 4; k++) {
            int x0 = x + d[k][0] * 3, y0 = y + d[k][1] * 3;
            int x1 = th_clamp(x + d[k][0] * 9, lx, hx), y1 = th_clamp(y + d[k][1] * 9, ly, hy);
            if ((x1 - x0) * d[k][0] + (y1 - y0) * d[k][1] <= 0) continue;   /* no room that way */
            uc_line(c, x0, y0, x1, y1, pass ? 2 : 4, pass ? C_WHITE : C_BLACK);
        }
}

/* One mark's temperature beside it, as M5Stack's demo writes it: white edged in black, right of the mark (left of
 * it near the picture's right edge), inside the picture. */
static void mark_text(ui_canvas_t *c, int x, int y, int16_t cc)
{
    char t[16];
    cc_text(cc, t, sizeof t);
    int tw = shell_text_w(t, 2), tx = x + 11, ty = y - 5;
    if (tx + tw > s_thX0 + s_thDw - 3) tx = x - 11 - tw;
    if (tx < s_thX0 + 3) tx = s_thX0 + 3;
    if (ty < s_thY0 + 3) ty = s_thY0 + 3;
    if (ty > s_thY0 + s_thDh - 13) ty = s_thY0 + s_thDh - 13;
    static const int8_t o[4][2] = { { -1, 0 }, { 1, 0 }, { 0, -1 }, { 0, 1 } };
    for (int k = 0; k < 4; k++) uc_text(c, tx + o[k][0], ty + o[k][1], t, 2, C_BLACK);
    uc_text(c, tx, ty, t, 2, C_WHITE);
}

/* The picture's place for a w x h camera: as large as its room takes it, its shape kept (blocky: a whole
 * number of screen pixels to each of the camera's). With its controls at TH_X, its colour strip and column
 * right of it; maximized in the middle of the panel above the bottom bar. */
static void th_place(int w, int h, int *x0, int *y0, int *dw, int *dh)
{
    const int rw = s_max ? LCD_W : TH_NW, rh = s_max ? TH_MAXH : TH_NH;
    int W = rw, H = rw * h / w;
    if (H > rh) {
        H = rh;
        W = rh * w / h;
    }
    if (W > TH_MAXW) {
        W = TH_MAXW;
        H = TH_MAXW * h / w;
    }
    if (s_to.blocky) {
        int k = W / w < H / h ? W / w : H / h;
        if (k < 1) k = 1;
        W = k * w;
        H = k * h;
    }
    *dw = W;
    *dh = H;
    *x0 = s_max ? (LCD_W - W) / 2 : TH_X;
    *y0 = s_max ? (TH_MAXH - H) / 2 : TOP + (TH_NH - H) / 2;
}

/* A live frame into the colours' span, once: to its own span at once when it is the first, or the
 * first after a pause (a second without one: frozen, another screen, the camera back). */
static void th_span_take(const sensors_image_t *im)
{
    if (s_span.on && im->n == s_spanN) return;
    thermal_span_step(&s_span, im->lo, im->hi, !s_span.on || im->at - s_spanAt > 1000);
    s_spanAt = im->at;
    s_spanN = im->n;
}

/* The picture (frozen: the one held) at s_thX0, s_thY0, its marks (thermal_opts.h: the hottest and the coldest
 * pixel ringed in the theme's two colours and the centre or a spot crossed, or one of them with its
 * temperature beside it), the area the read-outs look at framed when it is not the whole, rounded as a block,
 * its frame red while an alarm holds. */
/* LIGHTS on CROSS: the colour on the canvas where the crosshair points (3 x 3 pixels around it, at the place
 * cross() draws it), eight bits a channel, read before the cross and the marks go over the picture. */
static void th_xh_take(const ui_canvas_t *c, int x, int y)
{
    x = th_clamp(x, s_thX0 + 2, s_thX0 + s_thDw - 3);
    y = th_clamp(y, s_thY0 + 2, s_thY0 + s_thDh - 3);
    uint32_t r = 0, g = 0, b = 0;
    for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++) {
            uint16_t v = c->px[(y + dy) * c->w + x + dx];
            v = (uint16_t)((v >> 8) | (v << 8));                /* the panel's byte order (rgb565_swapped) back */
            const uint32_t r5 = v >> 11, g6 = (v >> 5) & 63u, b5 = v & 31u;
            r += (r5 << 3) | (r5 >> 2);
            g += (g6 << 2) | (g6 >> 4);
            b += (b5 << 3) | (b5 >> 2);
        }
    s_xhR = (uint8_t)((r + 4) / 9);
    s_xhG = (uint8_t)((g + 4) / 9);
    s_xhB = (uint8_t)((b + 4) / 9);
    s_xhHave = true;
}

static void th_pic(ui_canvas_t *c, const sensors_image_t *im)
{
    if (s_lutFor != s_to.pal) lut_make(s_to.pal);
    if (!s_frozen) th_span_take(im);
    uint8_t m[256];
    thermal_span_map(s_frozen ? &s_frzSpan : &s_span, im->lo, im->hi, m);
    for (int v = 0; v < 256; v++) s_vlut[v] = s_lut[m[v]];
    const int w = im->w, h = im->h, x0 = s_thX0, y0 = s_thY0, dw = s_thDw, dh = s_thDh;
    thermal_pic(c, im->px, w, h, dw, dh, x0, y0, s_vlut, s_to.blocky);
    int cx = x0 + dw / 2, cy = y0 + dh / 2;     /* the crosshair: the centre, or the spot tapped */
    if (s_spot) {
        cx = x0 + (int)lrintf((s_sx + 0.5f) * dw / w);
        cy = y0 + (int)lrintf((s_sy + 0.5f) * dh / h);
    }
    if (s_to.lights == TH_LIGHTS_CROSS) {       /* the lights: that colour, with this picture (sent when it changed) */
        th_xh_take(c, cx, cy);
        if (feedback_colour_now(s_xhR, s_xhG, s_xhB)) sensors_thermal_lit();
        s_xhSaidAt = millis();
    }
    if (s_to.area != TH_AREA_WHOLE) {
        int ax, ay, aw, ah;
        th_area(w, h, &ax, &ay, &aw, &ah);
        int X = x0 + ax * dw / w, Y = y0 + ay * dh / h, W = aw * dw / w, H = ah * dh / h;
        uc_frame(c, X - 1, Y - 1, W + 2, H + 2, 3, C_BLACK);
        uc_frame(c, X, Y, W, H, 1, C_ACCENT);
    }
    th_ext_t e;
    th_ext(im, &e);
    const bool all = s_to.mark == TH_MARK_ALL;
#define PX(i) (x0 + (2 * ((i) % w) + 1) * dw / (2 * w))
#define PY(i) (y0 + (2 * ((i) / w) + 1) * dh / (2 * h))
    if (im->hi > im->lo) {
        if (all || s_to.mark == TH_MARK_COLDEST) mark(c, PX(e.lo), PY(e.lo), C_TITLE);
        if (all || s_to.mark == TH_MARK_HOTTEST) mark(c, PX(e.hi), PY(e.hi), C_ACCENT);
    }
    if (all || s_to.mark == TH_MARK_CENTER || s_spot) cross(c, cx, cy);
    if (s_to.mark == TH_MARK_HOTTEST && im->hi > im->lo) mark_text(c, PX(e.hi), PY(e.hi), e.hiC);
    else if (s_to.mark == TH_MARK_COLDEST && im->hi > im->lo) mark_text(c, PX(e.lo), PY(e.lo), e.loC);
    else if (s_to.mark == TH_MARK_CENTER) mark_text(c, cx, cy, s_spot ? thermal_at(im, s_sx, s_sy) : im->ctr);
#undef PX
#undef PY
    if (s_frozen) {
        fill_round(c, x0 + 3, y0 + 3, shell_text_w("FROZEN", 2) + 8, 15, UI_RADIUS, C_BLACK);
        uc_text(c, x0 + 7, y0 + 5, "FROZEN", 2, C_YELLOW);
    }
    if (s_thAlarm) ui_area_frame(c, x0, y0, dw, dh, 1, C_RED);
    else ui_area_round(c, x0, y0, dw, dh);
}

/* The read-outs' text, HOTTEST, CENTER (or the SPOT) and COLDEST: the frame's own (in the area); with no
 * picture, the readings as the C5 last sent them. */
static void th_reads_text(const sensors_image_t *im, bool have, char t[3][16])
{
    memset(t, 0, 3 * 16);
    if (have) {
        th_ext_t e;
        th_ext(im, &e);
        cc_text(e.hiC, t[0], 16);
        cc_text(s_spot ? thermal_at(im, s_sx, s_sy) : im->ctr, t[1], 16);
        cc_text(e.loC, t[2], 16);
        return;
    }
    char b[16];
    strlcpy(t[0], shown(val("tmax"), b, sizeof b), 16);
    strlcpy(t[1], shown(val("tc"), b, sizeof b), 16);
    strlcpy(t[2], shown(val("tmin"), b, sizeof b), 16);
}

static const char *th_read_label(int i) { return i == 0 ? "HOTTEST" : i == 2 ? "COLDEST" : s_spot ? "SPOT" : "CENTER"; }

static uint16_t th_read_col(int i) { return (i == 0 && (s_thAlarm & 1)) || (i == 2 && (s_thAlarm & 2)) ? C_RED : C_WHITE; }

/* The read-outs' column beside the picture, each with its mark from the picture at its label's end. */
static void th_reads(ui_canvas_t *c, char t[3][16])
{
    for (int i = 0; i < 3; i++) {
        const int y = TOP + i * (TH_SH + 4), gx = s_thPx + s_thPw - 15, gy = y + 4;
        stat(c, s_thPx, y, s_thPw, TH_SH, UI_NORMAL, th_read_label(i), t[i], th_read_col(i));
        if (i == 1) {
            uc_fill(c, gx + 3, gy, 2, 9, C_WHITE);
            uc_fill(c, gx, gy + 3, 9, 2, C_WHITE);
        } else {
            uc_frame(c, gx, gy, 9, 9, 2, i == 0 ? C_ACCENT : C_TITLE);
        }
    }
    s_thAlarmDrawn = s_thAlarm;
}

/* Maximized: the read-outs down the left of the picture, each label over its value. */
static void th_max_reads(ui_canvas_t *c, char t[3][16])
{
    uc_fill(c, 0, 0, s_thX0 - 1, UI_BODY_H, C_BLACK);
    for (int i = 0; i < 3; i++) {
        const int y = TH_MAX_RY + i * 40;
        uc_text(c, 4, y, th_read_label(i), 2, C_DIM);
        uc_text(c, 4, y + 14, t[i], 2, th_read_col(i));
    }
    s_thAlarmDrawn = s_thAlarm;
}

/* Maximized: down the right, the colour scale (the hottest at the top) with how many of the picture's pixels
 * have each of its colours as a bar beside it (M5Stack's demo's histogram), the span's two ends over and
 * under it. */
static void th_hist(ui_canvas_t *c, const sensors_image_t *im)
{
    const int x = s_thX0 + s_thDw + 4, w = LCD_W - 4 - x, bx = x + 8, bw = w - 8;
    uc_fill(c, x - 1, 0, LCD_W - x + 1, UI_BODY_H, C_BLACK);
    if (w < 20) return;
    const thermal_span_t *sp = s_frozen ? &s_frzSpan : &s_span;
    uint8_t m[256];
    thermal_span_map(sp, im->lo, im->hi, m);
    uint16_t n[TH_HIST_H] = { 0 }, most = 1;
    for (int i = 0; i < im->w * im->h; i++) {
        int r = (255 - m[im->px[i]]) * TH_HIST_H / 256;
        if (++n[r] > most) most = n[r];
    }
    for (int r = 0; r < TH_HIST_H; r++) {
        const uint16_t col = s_lut[255 - r * 255 / (TH_HIST_H - 1)];
        uc_fill(c, x, TH_HIST_Y + r, 6, 1, col);
        int len = n[r] * bw / most;
        if (n[r] && len < 1) len = 1;
        if (len) uc_fill(c, bx, TH_HIST_Y + r, len, 1, col);
    }
    char t[16];
    if (sp->on) {
        cc_text((int16_t)lrintf(sp->hi), t, sizeof t);
        uc_text(c, x, TH_MAX_RY, t, ui_fit(t, w, 2), C_WHITE);
        cc_text((int16_t)lrintf(sp->lo), t, sizeof t);
        uc_text(c, x, TH_HIST_Y + TH_HIST_H + 5, t, ui_fit(t, w, 2), C_WHITE);
    }
}

/* The header's AMB: the camera's estimate of its surroundings ("" none). */
static void th_amb(const sensors_image_t *im, bool have, char *out, size_t n)
{
    char t[16];
    float a;
    out[0] = 0;
    if (have && im->amb != INT16_MIN) {
        cc_text(im->amb, t, sizeof t);
        snprintf(out, n, "AMB %s", t);
    } else if (num("amb", &a)) {
        temp_text(a, t, sizeof t);
        snprintf(out, n, "AMB %s", t);
    }
}

static bool th_is_t2(void) { return !strcmp(s_thUnit, "THERMAL2"); }

/* Its options, three pages of eight (a swipe between them; the top button or back: to the picture):
 *   COLOURS  the palettes, each with its colours (the Recon's HEAT, WHITE HOT and RAINBOW, M5Stack's GOLDEN,
 *            its rainbow as SPECTRUM, IRON BLACK and CAM), the one in use lit; LIGHTS: the NeoPixels in the
 *            colour where the crosshair points (CROSS HAIR, with every picture), the hottest pixel's, or the
 *            theme's look;
 *   PICTURE  MARKS (all, or one with its temperature: M5Stack's highest, lowest, centre), PIXELS (smoothed or
 *            blocky), MIRROR, FLIP, AREA (what HOTTEST, COLDEST, the alarms and the lights look at: the whole,
 *            the middle half, the middle quarter), UNITS (F or C, every temperature on these screens),
 *            FREEZE and MAXIMIZE (each back to the picture);
 *   CAMERA   Thermal2's RATE (32 a second down to one every 2 s) and NOISE filter (grey on another camera),
 *            HIGH ALARM and LOW ALARM (the keyboard for the level, empty: off; armed, yellow).
 * Each kept (thermal_opts.h). */
enum {
    TO_LIGHTS = TH_PALS,
    TO_MARK = 8, TO_PIXELS, TO_MIRROR, TO_FLIP, TO_AREA, TO_UNITS, TO_FREEZE, TO_MAXIMIZE,
    TO_RATE = 16, TO_NOISE, TO_HIGH, TO_LOW, TO_N
};
#define TO_PER   8
#define TO_PAGES ((TO_N + TO_PER - 1) / TO_PER)
static const char *const k_toPage[TO_PAGES] = { "COLOURS", "PICTURE", "CAMERA" };
static const char *const k_marks[TH_MARKS] = { "ALL", "HOTTEST", "COLDEST", "CENTER" };
static const char *const k_areas[TH_AREAS] = { "WHOLE", "HALF", "QUARTER" };
static const uint8_t k_noises[] = { 0, 4, 8, 12, 15 };

static void opts_draw(ui_canvas_t *c, const char *unit)
{
    if (s_optPage < 0) s_optPage = 0;
    if (s_optPage >= TO_PAGES) s_optPage = TO_PAGES - 1;
    unit_header(c, unit, k_toPage[s_optPage]);
    const bool t2 = th_is_t2();
    for (int s = 0; s < TO_PER; s++) {
        const int i = s_optPage * TO_PER + s;
        if (i >= TO_N) break;
        const int x = 4 + (s % 4) * (PK_W + 4), y = TOP + (s / 4) * (PK_H + UI_GY);
        int state = UI_NORMAL;
        const char *lbl = "", *v = NULL;
        uint16_t vcol = C_WHITE;
        char b[16];
        if (i < TH_PALS) {
            lbl = k_pals[i];
            if (i == s_to.pal) state = UI_LIVE;
        } else {
            switch (i) {
            case TO_LIGHTS:
                lbl = "LIGHTS";
                v = s_to.lights == TH_LIGHTS_CROSS ? "CROSS HAIR" : s_to.lights == TH_LIGHTS_HOTTEST ? "HOTTEST" : "THEME";
                break;
            case TO_MARK: lbl = "MARKS"; v = k_marks[s_to.mark]; break;
            case TO_PIXELS: lbl = "PIXELS"; v = s_to.blocky ? "BLOCKY" : "SMOOTH"; break;
            case TO_MIRROR:
                lbl = "MIRROR";
                v = (s_to.orient & THERMAL_MIRROR) ? "ON" : "OFF";
                if (s_to.orient & THERMAL_MIRROR) state = UI_LIVE;
                break;
            case TO_FLIP:
                lbl = "FLIP";
                v = (s_to.orient & THERMAL_FLIP) ? "ON" : "OFF";
                if (s_to.orient & THERMAL_FLIP) state = UI_LIVE;
                break;
            case TO_AREA: lbl = "AREA"; v = k_areas[s_to.area]; break;
            case TO_UNITS: lbl = "UNITS"; v = temp_unit(); break;
            case TO_FREEZE:
                lbl = s_frozen ? "FROZEN" : "FREEZE";
                if (s_frozen) state = UI_LIVE;
                break;
            case TO_MAXIMIZE: lbl = "MAXIMIZE"; break;
            case TO_RATE:
                lbl = "RATE";
                if (s_to.rate) snprintf(b, sizeof b, "%u/S", 1u << (s_to.rate - 1));
                else snprintf(b, sizeof b, "0.5/S");
                v = b;
                if (!t2) state = UI_OFF;
                break;
            case TO_NOISE:
                lbl = "NOISE";
                if (s_to.noise) snprintf(b, sizeof b, "%u", s_to.noise);
                else snprintf(b, sizeof b, "OFF");
                v = b;
                if (!t2) state = UI_OFF;
                break;
            case TO_HIGH:
            case TO_LOW: {
                const bool hi = i == TO_HIGH, on = hi ? s_to.hiOn : s_to.loOn;
                lbl = hi ? "HIGH ALARM" : "LOW ALARM";
                if (on) {
                    cc_text(hi ? s_to.hiAt : s_to.loAt, b, sizeof b);
                    v = b;
                    state = UI_ARMED;
                    if (s_thAlarm & (hi ? 1 : 2)) vcol = C_RED;
                } else {
                    v = "OFF";
                }
                break;
            }
            }
        }
        ui_button(c, x, y, PK_W, PK_H, state, lbl, state == UI_OFF ? C_DIM : C_WHITE, v, state == UI_OFF ? C_DIM : vcol);
        if (i < TH_PALS)
            for (int k = 0; k < PK_W - 16; k++) uc_fill(c, x + 8 + k, y + PK_H - 14, 1, 7, pal_colour(i, (uint8_t)(k * 255 / (PK_W - 17))));
        hit_add(H_OPT + i, x, y, PK_W, PK_H);
    }
    ui_bar_dots(TO_PAGES, s_optPage);
}

/* The fullscreen sign: four corners, in w x h at x, y. */
static void max_sign(ui_canvas_t *c, int x, int y, int w, int h)
{
    const int cw = 22, ch = 14, l = 6, X = x + (w - cw) / 2, Y = y + (h - ch) / 2;
    uc_fill(c, X, Y, l, 2, C_WHITE);
    uc_fill(c, X, Y, 2, l, C_WHITE);
    uc_fill(c, X + cw - l, Y, l, 2, C_WHITE);
    uc_fill(c, X + cw - 2, Y, 2, l, C_WHITE);
    uc_fill(c, X, Y + ch - 2, l, 2, C_WHITE);
    uc_fill(c, X, Y + ch - l, 2, l, C_WHITE);
    uc_fill(c, X + cw - l, Y + ch - 2, l, 2, C_WHITE);
    uc_fill(c, X + cw - 2, Y + ch - l, 2, l, C_WHITE);
}

static void thermal_draw(ui_canvas_t *c, const char *unit)
{
    strlcpy(s_thUnit, unit, sizeof s_thUnit);
    s_to = *thermal_opts();
    s_thUp = true;
    if (s_opts) {
        opts_draw(c, unit);
        s_thKey = th_key();
        return;
    }
    sensors_image_t im{};
    bool have = s_frozen || sensors_image(&im);
    if (s_frozen) im = s_frz;
    if (!have) s_max = false;                   /* nothing to make larger */
    if (s_lutFor != s_to.pal) lut_make(s_to.pal);
    int w = 32, h = 24;                         /* no picture yet: the room a 32 x 24 one takes */
    if (have) {
        w = im.w;
        h = im.h;
    }
    th_place(w, h, &s_thX0, &s_thY0, &s_thDw, &s_thDh);
    s_thW = have ? w : 0;
    s_thH = h;
    th_reads_text(&im, have, s_thRead);
    if (s_max) {
        th_pic(c, &im);
        th_max_reads(c, s_thRead);
        th_hist(c, &im);
        hit_add(H_MAXOFF, 0, 0, LCD_W, UI_BODY_H);   /* a tap anywhere: the controls again */
        s_thN = im.n;
    } else {
        th_amb(&im, have, s_thAmb, sizeof s_thAmb);
        unit_header(c, unit, s_thAmb);
        if (have) {
            th_pic(c, &im);
            hit_add(H_IMAGE, s_thX0, s_thY0, s_thDw, s_thDh);
            if (s_frozen) hit_add(H_FREEZE, s_thX0, s_thY0, shell_text_w("FROZEN", 2) + 14, 21);   /* FROZEN: a tap, live again */
            s_thN = im.n;
        } else {                                /* its readings as the C5 last sent them, the picture to come */
            ui_block(c, s_thX0, s_thY0, s_thDw, s_thDh, UI_NORMAL);
            uc_text_c(c, s_thX0, s_thDw, s_thY0 + s_thDh / 2 - 5, "NO PICTURE", 2, C_DIM);
        }
        /* the colour strip: the hottest at the top */
        const int bx = s_thX0 + s_thDw + 3;
        for (int y = 0; y < s_thDh; y++) uc_fill(c, bx, s_thY0 + y, 4, 1, s_lut[255 - y * 255 / (s_thDh > 1 ? s_thDh - 1 : 1)]);
        /* the read-outs, then the options (the palette's colours and the unit) and MAX: 21..49, 54..82, 87..115,
         * 120..146 */
        s_thPx = bx + 7;
        s_thPw = LCD_W - 4 - s_thPx;
        th_reads(c, s_thRead);
        if (s_spot) hit_add(H_SPOT, s_thPx, TOP + TH_SH + 4, s_thPw, TH_SH);
        const int px = s_thPx, pw = s_thPw, by = TOP + 3 * (TH_SH + 4), bh = BOT - by, bw = (pw - 3) / 2;
        ui_button_block(c, px, by, bw, bh, UI_NORMAL);
        const char *u = temp_unit();
        int uw = shell_text_w(u, 2), sw = bw - 12 - uw - 6;
        for (int i = 0; i < sw; i++) uc_fill(c, px + 6 + i, by + bh / 2 - 6, 1, 12, s_lut[i * 255 / (sw > 1 ? sw - 1 : 1)]);
        uc_text(c, px + bw - 6 - uw, by + bh / 2 - 5, u, 2, C_WHITE);
        hit_add(H_PAL, px, by, bw, bh);
        ui_button_block(c, px + bw + 3, by, pw - bw - 3, bh, have ? UI_NORMAL : UI_OFF);
        max_sign(c, px + bw + 3, by, pw - bw - 3, bh);
        if (have) hit_add(H_MAX, px + bw + 3, by, pw - bw - 3, bh);
    }
    s_thUp = have;
    s_thLive = have && !s_frozen;
    s_thKey = th_key();
    s_thReadAt = s_thAmbAt = millis();
}

static void freeze_toggle(void)
{
    if (s_frozen) s_frozen = false;
    else {
        sensors_image_t im;
        if (!sensors_image(&im)) return;
        memcpy(s_frzPx, im.px, (size_t)(im.w * im.h));
        s_frz = im;
        s_frz.px = s_frzPx;
        th_span_take(&im);                      /* coloured as it was on the screen */
        s_frzSpan = s_span;
        s_frozen = true;
    }
    shell_beep(1800, 30);
}

/* An alarm's level typed: in the unit picked (a trailing F or C says another), empty or OFF: off. */
static void alarm_done(const char *text, bool ok)
{
    if (ok) {
        thermal_opts_t o = *thermal_opts();
        uint8_t &on = s_kbHigh ? o.hiOn : o.loOn;
        int16_t &at = s_kbHigh ? o.hiAt : o.loAt;
        const char *p = text;
        while (*p == ' ') ++p;
        if (!*p || !strcasecmp(p, "OFF")) {
            on = 0;
        } else {
            char *e = nullptr;
            float v = strtof(p, &e);
            bool f = temp_f();
            while (e && *e == ' ') ++e;
            if (e && (*e == 'F' || *e == 'f')) {
                f = true;
                ++e;
            } else if (e && (*e == 'C' || *e == 'c')) {
                f = false;
                ++e;
            }
            while (e && *e == ' ') ++e;
            long cc = lrintf((f ? (v - 32.0f) * 5.0f / 9.0f : v) * 100.0f);
            if (!e || e == p || *e || !isfinite(v)) shell_toast("NOT A TEMPERATURE", C_RED, 2000);
            else if (cc < TH_ALARM_MIN || cc > TH_ALARM_MAX) shell_toast("OUT OF THE CAMERA'S RANGE", C_RED, 2000);
            else {
                at = (int16_t)cc;
                on = 1;
            }
        }
        thermal_opts_set(&o);
        s_thAlarm = 0;                          /* judged again against the new level */
    }
    s_drawn = 0xFFFFFFFFu;
    sensors_draw();
}

static void alarm_open(bool high)
{
    s_kbHigh = high;
    const thermal_opts_t *o = thermal_opts();
    static char title[40];                      /* the keyboard keeps the pointer while it is up */
    char init[16] = "";
    if (high ? o->hiOn : o->loOn) {
        float c = (high ? o->hiAt : o->loAt) / 100.0f;
        snprintf(init, sizeof init, "%.1f", temp_f() ? c * 9.0f / 5.0f + 32.0f : c);
    }
    snprintf(title, sizeof title, "%s ALARM IN %s (EMPTY: OFF)", high ? "HIGH" : "LOW", temp_unit());   /* 28 at most: fits */
    ui_kb_open(title, init, 8, alarm_done);
}

/* An option's tile tapped (opts_draw): changed and kept; FREEZE and MAXIMIZE back to the picture. */
static void opt_tap(int i)
{
    thermal_opts_t o = *thermal_opts();
    bool back = false;
    if (i < TH_PALS) o.pal = (uint8_t)i;
    else switch (i) {
        case TO_LIGHTS:                         /* CROSS HAIR, HOTTEST, THEME, round */
            o.lights = (uint8_t)(o.lights == TH_LIGHTS_CROSS ? TH_LIGHTS_HOTTEST
                                 : o.lights == TH_LIGHTS_HOTTEST ? TH_LIGHTS_THEME : TH_LIGHTS_CROSS);
            break;
        case TO_MARK: o.mark = (uint8_t)((o.mark + 1) % TH_MARKS); break;
        case TO_PIXELS: o.blocky = !o.blocky; break;
        case TO_MIRROR:
        case TO_FLIP:
            o.orient ^= i == TO_MIRROR ? THERMAL_MIRROR : THERMAL_FLIP;
            s_spot = false;                     /* the picture turned round under it */
            s_frozen = false;
            break;
        case TO_AREA: o.area = (uint8_t)((o.area + 1) % TH_AREAS); break;
        case TO_UNITS: temp_set_f(!temp_f()); break;
        case TO_FREEZE: freeze_toggle(); back = true; break;
        case TO_MAXIMIZE: s_max = true; back = true; break;
        case TO_RATE:
            if (!th_is_t2()) return;
            o.rate = (uint8_t)(o.rate ? o.rate - 1 : TH_RATE_MAX);   /* 32 a second, 16, ... one every 2 s, round */
            break;
        case TO_NOISE: {
            if (!th_is_t2()) return;
            size_t k = 0;
            while (k < sizeof k_noises && k_noises[k] <= o.noise) ++k;
            o.noise = k < sizeof k_noises ? k_noises[k] : k_noises[0];
            break;
        }
        case TO_HIGH:
        case TO_LOW:
            shell_beep(1800, 30);
            alarm_open(i == TO_HIGH);
            return;
        default: return;
        }
    thermal_opts_set(&o);
    if (i == TO_RATE || i == TO_NOISE) sensors_thermal_opts();
    if (back) s_opts = false;
    if (i != TO_FREEZE) shell_beep(1800, 30);
    sensors_draw();
}

/* While the thermal screen is up (its options too), every pass: the alarms against the live frames (beeping
 * through the buzzer, under its switch), and the lights as LIGHTS says: CROSS, the colour on the screen where
 * the crosshair points, said with every picture drawn (th_pic) and only kept said here; HOTTEST, the colour of
 * the hottest pixel shown, on TH_GLOW_LO .. TH_GLOW_HI in the palette in use, its temperature smoothed over
 * TH_GLOW_MS (feedback_colour glides from one to the next); THEME, the theme's look. Off the screen, both stop. */
static void th_watch(uint32_t now)
{
    if (!s_thUp) {
        if (s_glowOn) feedback_colour(false, 0, 0, 0);
        s_glowOn = false;
        s_xhHave = false;
        s_thAlarm = 0;
        return;
    }
    const thermal_opts_t *o = thermal_opts();
    sensors_image_t im;
    const bool live = sensors_image(&im);
    if (live && im.n != s_thAlarmN) {
        s_thAlarmN = im.n;
        th_ext_t e;
        th_ext(&im, &e);
        bool hot = o->hiOn && e.hiC != INT16_MIN &&
                   (e.hiC >= o->hiAt || ((s_thAlarm & 1) && e.hiC > o->hiAt - TH_ALARM_BACK));
        bool cold = o->loOn && e.loC != INT16_MIN &&
                    (e.loC <= o->loAt || ((s_thAlarm & 2) && e.loC < o->loAt + TH_ALARM_BACK));
        uint8_t a = (uint8_t)((hot ? 1 : 0) | (cold ? 2 : 0));
        if (a && (!s_thAlarm || now - s_thBeepAt >= TH_ALARM_MS)) {
            /* hot on the piezo's resonance (its loudest), cold a fourth under it (they were 2.6 and 1.3 kHz);
             * silent while the buzzer is muted (rb_buzz.h's gate) */
            shell_beep((a & 1) ? RB_PIEZO_HZ : RB_PIEZO_HZ * 3 / 4, 90);
            s_thBeepAt = now;
        }
        s_thAlarm = a;
    } else if (!live) {
        s_thAlarm = 0;
    }
    /* the lights */
    const sensors_image_t *shownIm = s_frozen ? &s_frz : live ? &im : nullptr;
    if (s_glowOn && s_glowMode != o->lights) {  /* LIGHTS changed: the old colour over, the new one from afresh */
        feedback_colour(false, 0, 0, 0);
        s_glowOn = false;
    }
    if (o->lights == TH_LIGHTS_CROSS) {
        /* th_pic says the crosshair's colour with every picture it draws; here it is only kept said while no new
         * picture comes (FROZEN: feedback_colour's lasts half a second), and ended with the picture */
        if (!shownIm || !s_xhHave) {
            if (s_glowOn) feedback_colour(false, 0, 0, 0);
            s_glowOn = false;
            return;
        }
        if (!s_glowOn || now - s_xhSaidAt >= TH_GLOW_EVERY_MS) {
            feedback_colour_now(s_xhR, s_xhG, s_xhB);
            s_xhSaidAt = now;
        }
        s_glowOn = true;
        s_glowMode = o->lights;
        return;
    }
    /* HOTTEST: at most ten times a second, a frame looked at only when it is new (feedback_colour holds the
     * colour for half a second, so ten times a second keeps it) */
    if (s_glowOn && now - s_glowSaidAt < TH_GLOW_EVERY_MS) return;
    th_ext_t e = { 0, 0, INT16_MIN, INT16_MIN };
    const bool hottest = o->lights == TH_LIGHTS_HOTTEST;
    const bool fresh = shownIm && (!s_glowOn || shownIm->n != s_glowN);
    if (hottest && shownIm && fresh) th_ext(shownIm, &e);
    if (!hottest || !shownIm || (fresh && e.hiC == INT16_MIN)) {   /* LIGHTS on THEME, no picture, no temperatures */
        if (s_glowOn) feedback_colour(false, 0, 0, 0);
        s_glowOn = false;
        return;
    }
    s_glowSaidAt = now;
    if (!s_glowOn) {
        s_glow = e.hiC;
        s_glowN = shownIm->n;
        s_glowAt = now;
    } else if (fresh) {
        float dt = (float)(now - s_glowAt);
        s_glow += (e.hiC - s_glow) * dt / (TH_GLOW_MS + dt);
        s_glowN = shownIm->n;
        s_glowAt = now;
    }
    s_glowOn = true;
    s_glowMode = o->lights;
    long v = lrintf((s_glow - TH_GLOW_LO) * 255.0f / (TH_GLOW_HI - TH_GLOW_LO));
    uint8_t r, g, b;
    pal_rgb(o->pal, (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v), &r, &g, &b);
    feedback_colour(true, r, g, b);
}

/* ---------------------------------------------------------------- units with a value to show large */
static uint32_t s_tareSeen;          /* the tare answer already told */

/* The hero, two read-outs beside it (21..58, 63..100), and the bottom row: a trace, the full width,
 * ending where the bottom bar starts (105..146). */
#define HERO_W 204
#define HERO_H 80
#define SIDE_X (4 + HERO_W + 4)
#define SIDE_W (LCD_W - 4 - SIDE_X)
#define SIDE_H ((HERO_H - 4) / 2)
#define TR_Y   (TOP + HERO_H + 4)
#define TR_H   (BOT - TR_Y)

static void side_stat(ui_canvas_t *c, int row, const char *label, const char *value, uint16_t col)
{
    stat(c, SIDE_X, TOP + row * (SIDE_H + 4), SIDE_W, SIDE_H, UI_NORMAL, label, value, col);
}

static void mm_text(float mm, char *n, size_t nn, char *u, size_t un)
{
    if (mm < 1000) {
        snprintf(n, nn, "%.1f", mm / 10.0f);
        snprintf(u, un, "CM");
    } else {
        snprintf(n, nn, "%.2f", mm / 1000.0f);
        snprintf(u, un, "M");
    }
}

static void dist_draw(ui_canvas_t *c, const char *unit)
{
    const sensor_val_t *v = val("mm");
    float range = !strcmp(unit, "TOF4M") ? 4000.0f : !strcmp(unit, "SONIC") ? 4500.0f : 2000.0f;
    char rl[16];
    snprintf(rl, sizeof rl, "%.0f M", range / 1000.0f);
    unit_header(c, unit, NULL);
    char n[16] = "--", u[4] = "";
    bool far = v && isnan(v->num);
    if (v && !far) mm_text(v->num, n, sizeof n, u, sizeof u);
    else if (far) snprintf(n, sizeof n, "FAR");
    hero(c, 4, TOP, HERO_W, HERO_H, "DISTANCE", n, u, far ? C_DIM : C_WHITE, far ? "NOTHING IN RANGE" : " ", C_DIM);
    if (!far) {                                 /* the bar across its range, in the hero's foot */
        int gx = 12, gw = HERO_W - 16 - shell_text_w(rl, 2) - 6, gy = TOP + HERO_H - 13;
        uc_fill(c, gx, gy, gw, 6, C_DARK);
        if (v) {
            float f = v->num / range;
            if (f > 1) f = 1;
            if (f < 0) f = 0;
            uc_fill(c, gx, gy, (int)(f * gw), 6, C_ACCENT);
        }
        uc_text_r(c, 4 + HERO_W - 8, gy - 3, rl, 2, C_DIM);
    }
    char a[16], b[4], t[24];
    if (v && !isnan(v->lo)) {
        mm_text(v->lo, a, sizeof a, b, sizeof b);
        snprintf(t, sizeof t, "%s %s", a, b);
    } else snprintf(t, sizeof t, "--");
    side_stat(c, 0, "NEAREST", t, C_WHITE);
    if (v && !isnan(v->hi)) {
        mm_text(v->hi, a, sizeof a, b, sizeof b);
        snprintf(t, sizeof t, "%s %s", a, b);
    } else snprintf(t, sizeof t, "--");
    side_stat(c, 1, "FARTHEST", t, C_WHITE);
    trace(c, 4, TR_Y, LCD_W - 8, TR_H, v, 20.0f, "%.0f MM", C_ACCENT);
}

static void g_text(float g, char *n, size_t nn, char *u, size_t un)
{
    if (fabsf(g) < 1000) {
        snprintf(n, nn, "%.1f", g);
        snprintf(u, un, "G");
    } else {
        snprintf(n, nn, "%.3f", g / 1000.0f);
        snprintf(u, un, "KG");
    }
}

static void weight_draw(ui_canvas_t *c, const char *unit, uint32_t now)
{
    const sensor_val_t *v = val("wt");
    unit_header(c, unit, NULL);
    char n[16] = "--", u[4] = "";
    if (v && !isnan(v->num)) g_text(v->num, n, sizeof n, u, sizeof u);
    /* steady: its last four readings within a gram */
    const char *sub = " ";
    uint16_t scol = C_DIM;
    float p[4];
    int k = v ? sensors_hist(v, p, 4) : 0;
    if (k == 4) {
        float lo = p[0], hi = p[0];
        for (int i = 1; i < 4; i++) {
            if (p[i] < lo) lo = p[i];
            if (p[i] > hi) hi = p[i];
        }
        sub = hi - lo <= 1.0f ? "STEADY" : "SETTLING";
    }
    uint32_t at = 0;
    bool ok = sensors_tared(&at);
    if (at && now - at < 3000) {
        sub = ok ? "ZEROED" : "NOT ZEROED";
        scol = ok ? C_GREEN : C_RED;
    }
    hero(c, 4, TOP, HERO_W, HERO_H, "WEIGHT", n, u, C_WHITE, sub, scol);
    ui_button(c, SIDE_X, TOP, SIDE_W, SIDE_H, UI_NORMAL, "TARE", C_WHITE, NULL, C_WHITE);
    hit_add(H_TARE, SIDE_X, TOP, SIDE_W, SIDE_H);
    char a[16], b[4], t[24];
    if (v && !isnan(v->hi)) {
        g_text(v->hi, a, sizeof a, b, sizeof b);
        snprintf(t, sizeof t, "%s %s", a, b);
    } else snprintf(t, sizeof t, "--");
    side_stat(c, 1, "PEAK", t, C_WHITE);
    trace(c, 4, TR_Y, LCD_W - 8, TR_H, v, 2.0f, "%.1f G", C_ACCENT);
}

static void tare(void)
{
    const char *why = sensors_tare();
    if (why) {
        char t[40];
        snprintf(t, sizeof t, "NOT ZEROED: %s", why);
        upper(t);
        shell_toast(t, C_RED, 2000);
        return;
    }
    shell_beep(1800, 30);
}

/* NCIR, NCIR2 (the object's temperature), KMETER (its thermocouple's). */
static void temp_draw(ui_canvas_t *c, const char *unit)
{
    bool km = !strcmp(unit, "KMETER");
    const char *key = km ? "tp" : "obj";
    const sensor_val_t *v = val(key), *f = km ? val("probe") : NULL;
    unit_header(c, unit, NULL);
    bool fault = f && (!v || f->at >= v->at);   /* the probe's fault is newer than its last reading */
    char n[16] = "--", t[24];
    if (fault) snprintf(n, sizeof n, "FAULT");
    else if (v && !isnan(v->num)) snprintf(n, sizeof n, "%.1f", temp_show(v->num));
    hero(c, 4, TOP, HERO_W, HERO_H, km ? "PROBE" : "OBJECT", n, fault ? "" : temp_unit(), fault ? C_RED : C_WHITE,
         fault ? "CHECK THE THERMOCOUPLE" : NULL, C_DIM);
    float a;
    temp_text(num("amb", &a) ? a : NAN, t, sizeof t);
    side_stat(c, 0, km ? "INSIDE" : "AMBIENT", t, C_WHITE);
    temp_text(v ? v->hi : NAN, t, sizeof t);
    side_stat(c, 1, "PEAK", t, C_MAGENTA);
    trace_temp(c, 4, TR_Y, LCD_W - 8, TR_H, v, C_MAGENTA);
}

/* CO2 (ppm) and TVOC (ppb): the level and what it means. Warming up (the TVOC unit's first 15 s after
 * the C5 sets it up, again whenever it sets it up again): no reading, how long until one. */
static void air_draw(ui_canvas_t *c, const char *unit)
{
    bool co2 = !strcmp(unit, "CO2");
    const char *key = co2 ? "co2" : "tvoc";
    const sensor_val_t *v = val(key);
    int warm = sensors_warmup(s_ch, NULL);
    unit_header(c, unit, NULL);
    char n[16] = "--", t[24], w[24];
    const char *band = NULL;
    uint16_t bc = C_DIM;
    if (warm) {                                 /* what it read before is not what it reads now */
        snprintf(w, sizeof w, "WARMING UP, %d S", warm);
        band = w;
    } else if (v && !isnan(v->num)) {
        snprintf(n, sizeof n, "%.0f", v->num);
        float good = co2 ? 1000.0f : 220.0f, fair = co2 ? 2000.0f : 660.0f;
        band = v->num < good ? "GOOD" : v->num < fair ? "FAIR" : "POOR";
        bc = v->num < good ? C_GREEN : v->num < fair ? C_YELLOW : C_RED;
    }
    hero(c, 4, TOP, HERO_W, HERO_H, co2 ? "CO2" : "TVOC", n, co2 ? "PPM" : "PPB", C_WHITE, band, bc);
    float a;
    if (co2) {
        temp_text(num("t", &a) ? a : NAN, t, sizeof t);
        side_stat(c, 0, "TEMP", t, C_WHITE);
        if (num("h", &a)) snprintf(t, sizeof t, "%.0f %%", a);
        else snprintf(t, sizeof t, "--");
        side_stat(c, 1, "HUMIDITY", t, C_WHITE);
    } else {
        if (!warm && num("eco2", &a)) snprintf(t, sizeof t, "%.0f PPM", a);
        else snprintf(t, sizeof t, "--");
        side_stat(c, 0, "ECO2", t, C_WHITE);
        if (v && !isnan(v->hi)) snprintf(t, sizeof t, "%.0f PPB", v->hi);
        else snprintf(t, sizeof t, "--");
        side_stat(c, 1, "PEAK", t, C_WHITE);
    }
    trace(c, 4, TR_Y, LCD_W - 8, TR_H, v, co2 ? 50.0f : 20.0f, "%.0f", C_ACCENT);
}

/* DLIGHT, VMETER, AMETER, ADC: the value large, its range, its trace. */
static void big_draw(ui_canvas_t *c, const char *unit)
{
    static const struct { const char *unit, *key, *label, *fmt, *u; float span; } k[] = {
        { "DLIGHT", "lux", "LIGHT", "%.0f", "LX", 10.0f },   { "VMETER", "v", "VOLTS", "%.3f", "V", 0.05f },
        { "AMETER", "i", "CURRENT", "%.3f", "A", 0.01f },    { "ADC", "adc", "ADC", "%.0f", "", 10.0f },
    };
    int i = 0;
    while (i < 3 && strcmp(k[i].unit, unit)) i++;
    const sensor_val_t *v = val(k[i].key);
    unit_header(c, unit, NULL);
    char n[16] = "--", t[24];
    const char *sub = NULL;
    if (v && !isnan(v->num)) {
        snprintf(n, sizeof n, k[i].fmt, v->num);
        if (i == 0)
            sub = v->num < 10 ? "DARK" : v->num < 200 ? "DIM" : v->num < 1000 ? "INDOOR" : v->num < 10000 ? "BRIGHT" : "SUNLIGHT";
    }
    hero(c, 4, TOP, HERO_W, HERO_H, k[i].label, n, k[i].u, C_WHITE, sub, C_DIM);
    char f[16];
    snprintf(f, sizeof f, "%s%s%s", k[i].fmt, k[i].u[0] ? " " : "", k[i].u);
    if (v && !isnan(v->lo)) snprintf(t, sizeof t, f, v->lo);
    else snprintf(t, sizeof t, "--");
    side_stat(c, 0, "LOWEST", t, C_WHITE);
    if (v && !isnan(v->hi)) snprintf(t, sizeof t, f, v->hi);
    else snprintf(t, sizeof t, "--");
    side_stat(c, 1, "HIGHEST", t, C_WHITE);
    trace(c, 4, TR_Y, LCD_W - 8, TR_H, v, k[i].span, k[i].fmt, C_ACCENT);
}

/* TMOS PIR: someone there, something moving. */
static void pir_draw(ui_canvas_t *c, const char *unit, uint32_t now)
{
    unit_header(c, unit, NULL);
    static const char *const keys[2] = { "pres", "mot" }, *const lbl[2] = { "PRESENCE", "MOTION" };
    const int bw = (LCD_W - 12) / 2;
    for (int k = 0; k < 2; k++) {
        const sensor_val_t *v = val(keys[k]);
        bool yes = v && v->num > 0;
        char sub[24];
        if (yes) snprintf(sub, sizeof sub, "NOW");
        else if (v && v->onAt) {
            char s[12];
            since_text(now - v->onAt, s, sizeof s);
            snprintf(sub, sizeof sub, "LAST %s AGO", s);
        } else snprintf(sub, sizeof sub, "NOT YET");
        int x = 4 + k * (bw + 4);
        hero(c, x, TOP, bw, HERO_H, lbl[k], v ? (yes ? "YES" : "NO") : "--", "", yes ? C_MAGENTA : C_DIM, sub,
             yes ? C_MAGENTA : C_DIM);
        if (yes) ui_area_frame(c, x, TOP, bw, HERO_H, 2, C_MAGENTA);   /* lit: its frame, on the block's arc */
    }
    /* the timeline: presence over motion, newest at the right */
    const int tw = LCD_W - 8 - 84 - 4;
    ui_block(c, 4, TR_Y, tw, TR_H, UI_NORMAL);
    uc_text(c, 10, TR_Y + 6, "P", 2, C_DIM);
    uc_text(c, 10, TR_Y + TR_H - 17, "M", 2, C_DIM);
    for (int k = 0; k < 2; k++) {
        float p[SENSORS_HIST];
        int n = sensors_hist(val(keys[k]), p, SENSORS_HIST);
        int gx = 22, gw = tw - 24, ry = k ? TR_Y + TR_H / 2 + 2 : TR_Y + 5, rh = TR_H / 2 - 7;
        uc_fill(c, gx, ry + rh - 1, gw, 1, C_DARK);
        for (int i = 0; i < n; i++) {
            if (!(p[i] > 0)) continue;
            int x0 = gx + gw - (n - i) * gw / SENSORS_HIST, x1 = gx + gw - (n - 1 - i) * gw / SENSORS_HIST;
            uc_fill(c, x0, ry, x1 - x0 > 1 ? x1 - x0 - 1 : 1, rh, k ? C_ACCENT : C_MAGENTA);
        }
    }
    float a;
    char t[16];
    temp_text(num("amb", &a) ? a : NAN, t, sizeof t);
    stat(c, 4 + tw + 4, TR_Y, LCD_W - 8 - tw - 4, TR_H, UI_NORMAL, "AMBIENT", t, C_WHITE);
}

/* ---------------------------------------------------------------- units drawn as what they are */
#define DIAL_W 148                    /* the left block: a level, a dial, a swatch, a pad */
#define DIAL_CX (4 + DIAL_W / 2)
#define DIAL_CY (TOP + (BOT - TOP) / 2)
#define DIAL_R  56                    /* a dial's rim: 7 px in from the block's top and foot */
#define PANEL_X (4 + DIAL_W + 4)
#define PANEL_W (LCD_W - 4 - PANEL_X)
#define PANEL_H 35                    /* the read-outs beside it: 21..55, 60..94, the last 99..146 */

static void imu_draw(ui_canvas_t *c, const char *unit)
{
    unit_header(c, unit, NULL);
    float ax = 0, ay = 0, az = 1;
    bool have = num("ax", &ax) & num("ay", &ay) & num("az", &az);
    float pitch = atan2f(ax, sqrtf(ay * ay + az * az)) * 57.2958f, roll = atan2f(ay, az) * 57.2958f;
    bool level = have && fabsf(pitch) < 2.0f && fabsf(roll) < 2.0f;
    ui_block(c, 4, TOP, DIAL_W, BOT - TOP, UI_NORMAL);
    const int r = DIAL_R;
    uc_ring(c, DIAL_CX, DIAL_CY, r, r - 2, C_DARK);
    uc_ring(c, DIAL_CX, DIAL_CY, r / 2, r / 2 - 1, C_DARK);
    uc_fill(c, DIAL_CX - r + 4, DIAL_CY, 2 * r - 8, 1, C_DARK);
    uc_fill(c, DIAL_CX, DIAL_CY - r + 4, 1, 2 * r - 8, C_DARK);
    uc_ring(c, DIAL_CX, DIAL_CY, 13, 11, C_DIM);
    if (have) {                                 /* the bubble: 45 degrees to the rim */
        float bx = ax, by = ay, m = sqrtf(bx * bx + by * by), lim = 0.7071f;
        if (m > lim) {
            bx *= lim / m;
            by *= lim / m;
        }
        int x = DIAL_CX + (int)lrintf(bx / lim * (r - 12)), y = DIAL_CY + (int)lrintf(by / lim * (r - 12));
        uc_ring(c, x, y, 10, -1, level ? C_GREEN : C_ACCENT);
    }
    char t[24];
    if (have) snprintf(t, sizeof t, "%.1f DEG", pitch);
    else snprintf(t, sizeof t, "--");
    stat(c, PANEL_X, TOP, PANEL_W, PANEL_H, UI_NORMAL, "PITCH", t, level ? C_GREEN : C_WHITE);
    if (have) snprintf(t, sizeof t, "%.1f DEG", roll);
    else snprintf(t, sizeof t, "--");
    stat(c, PANEL_X, TOP + PANEL_H + 4, PANEL_W, PANEL_H, UI_NORMAL, "ROLL", t, level ? C_GREEN : C_WHITE);
    int y = TOP + 2 * (PANEL_H + 4);
    ui_block(c, PANEL_X, y, PANEL_W, BOT - y, UI_NORMAL);
    uc_text(c, PANEL_X + 6, y + 5, level ? "LEVEL" : "ACCEL, G", 2, level ? C_GREEN : C_DIM);
    char l[32];
    if (have) {                                 /* 16 characters at most: size 2 fits */
        snprintf(l, sizeof l, "X %.2f  Y %.2f", ax, ay);
        uc_text(c, PANEL_X + 6, y + 20, l, 2, C_WHITE);
        float tc;
        if (num("t", &tc)) snprintf(l, sizeof l, "Z %.2f  %.1f %s", az, temp_show(tc), temp_unit());
        else snprintf(l, sizeof l, "Z %.2f", az);
        uc_text(c, PANEL_X + 6, y + 34, l, 2, C_WHITE);
    }
}

static const char *cardinal(float d)
{
    static const char *const k[8] = { "NORTH", "NORTH EAST", "EAST", "SOUTH EAST", "SOUTH", "SOUTH WEST", "WEST", "NORTH WEST" };
    int i = (int)floorf(fmodf(d + 22.5f + 360.0f, 360.0f) / 45.0f);
    return k[i & 7];
}

static void compass_draw(ui_canvas_t *c, const char *unit)
{
    unit_header(c, unit, NULL);
    float hdg = 0;
    bool have = num("hdg", &hdg);
    ui_block(c, 4, TOP, DIAL_W, BOT - TOP, UI_NORMAL);
    const int r = DIAL_R;
    uc_ring(c, DIAL_CX, DIAL_CY, r, r - 2, C_DARK);
    for (int d = 0; d < 360; d += 30) {
        float a = d * 0.0174533f;
        int in = d % 90 ? r - 7 : r - 11;
        uc_line(c, DIAL_CX + (int)lrintf(sinf(a) * in), DIAL_CY - (int)lrintf(cosf(a) * in),
                DIAL_CX + (int)lrintf(sinf(a) * (r - 2)), DIAL_CY - (int)lrintf(cosf(a) * (r - 2)), 1, C_DIM);
    }
    static const char *const k_nesw[4] = { "N", "E", "S", "W" };
    for (int i = 0; i < 4; i++) {
        float a = i * 1.5708f;
        int x = DIAL_CX + (int)lrintf(sinf(a) * (r - 22)), y = DIAL_CY - (int)lrintf(cosf(a) * (r - 22));
        uc_text(c, x - 3, y - 5, k_nesw[i], 2, i ? C_DIM : C_RED);
    }
    if (have) {                                 /* the unit's heading from north */
        float a = hdg * 0.0174533f;
        int tx = DIAL_CX + (int)lrintf(sinf(a) * (r - 8)), ty = DIAL_CY - (int)lrintf(cosf(a) * (r - 8));
        int bx = DIAL_CX - (int)lrintf(sinf(a) * 16), by = DIAL_CY + (int)lrintf(cosf(a) * 16);
        uc_line(c, bx, by, DIAL_CX, DIAL_CY, 3, C_DIM);
        uc_line(c, DIAL_CX, DIAL_CY, tx, ty, 3, C_MAGENTA);
        uc_ring(c, DIAL_CX, DIAL_CY, 4, -1, C_WHITE);
    }
    char n[8] = "--";
    if (have) snprintf(n, sizeof n, "%.0f", hdg);
    hero(c, PANEL_X, TOP, PANEL_W, BOT - TOP, "HEADING", n, have ? "DEG" : "", C_WHITE, have ? cardinal(hdg) : NULL, C_ACCENT);
}

static void color_draw(ui_canvas_t *c, const char *unit)
{
    unit_header(c, unit, NULL);
    const sensor_val_t *v = val("rgb");
    unsigned long hex = 0;
    bool have = v && v->val[0] == '#' && strlen(v->val) == 7;
    if (have) hex = strtoul(v->val + 1, NULL, 16);
    uint8_t rgb[3] = { (uint8_t)(hex >> 16), (uint8_t)(hex >> 8), (uint8_t)hex };
    ui_block(c, 4, TOP, DIAL_W, BOT - TOP, UI_NORMAL);
    if (have) {                                 /* the colour itself, rounded as a block is */
        const int sx = 10, sy = TOP + 6, sw = DIAL_W - 12, sh = BOT - TOP - 12;
        const uint16_t col = rgb565_swapped(rgb[0], rgb[1], rgb[2]);
        const int r[4] = { UI_RADIUS, UI_RADIUS, UI_RADIUS, UI_RADIUS };
        uc_fill(c, sx, sy, sw, sh, col);
        uc_round(c, sx, sy, sw, sh, r, 1, col, col, UI_NAVY);
    } else uc_text_c(c, 4, DIAL_W, DIAL_CY - 5, "NO COLOR YET", 2, C_DIM);
    stat(c, PANEL_X, TOP, PANEL_W, PANEL_H, UI_NORMAL, "COLOR", have ? v->val : "--", C_WHITE);
    int y = TOP + PANEL_H + 4;
    ui_block(c, PANEL_X, y, PANEL_W, BOT - y, UI_NORMAL);
    static const char *const k_rgb[3] = { "R", "G", "B" };
    const uint16_t k_col[3] = { C_RED, C_GREEN, rgb565_swapped(80, 140, 255) };
    for (int i = 0; i < 3; i++) {
        int ry = y + 8 + i * 26;
        char t[8];
        snprintf(t, sizeof t, "%u", have ? rgb[i] : 0);
        uc_text(c, PANEL_X + 6, ry, k_rgb[i], 2, C_DIM);
        uc_text_r(c, PANEL_X + PANEL_W - 6, ry, have ? t : "--", 2, C_WHITE);
        int gx = PANEL_X + 6, gw = PANEL_W - 12;
        uc_fill(c, gx, ry + 15, gw, 6, C_DARK);
        if (have) uc_fill(c, gx, ry + 15, rgb[i] * gw / 255, 6, k_col[i]);
    }
}

static void stick_draw(ui_canvas_t *c, const char *unit)
{
    unit_header(c, unit, NULL);
    float jx = 128, jy = 128, bt = 0;
    bool have = num("jx", &jx) & num("jy", &jy);
    num("btn", &bt);
    bool down = bt > 0;
    ui_block(c, 4, TOP, DIAL_W, BOT - TOP, UI_NORMAL);
    const int pad = BOT - TOP - 16, px0 = DIAL_CX - pad / 2, py0 = DIAL_CY - pad / 2;
    const int pr[4] = { UI_RADIUS, UI_RADIUS, UI_RADIUS, UI_RADIUS };
    uc_frame(c, px0, py0, pad, pad, 1, C_DARK);
    uc_round(c, px0, py0, pad, pad, pr, 1, UI_NAVY, C_DARK, UI_NAVY);   /* its pad, rounded as a block is */
    uc_fill(c, px0 + 4, DIAL_CY, pad - 8, 1, C_DARK);
    uc_fill(c, DIAL_CX, py0 + 4, 1, pad - 8, C_DARK);
    uc_ring(c, DIAL_CX, DIAL_CY, 14, 13, C_DARK);
    if (have) {
        int x = px0 + 8 + (int)lrintf(jx * (pad - 16) / 255.0f), y = py0 + 8 + (int)lrintf(jy * (pad - 16) / 255.0f);
        uc_line(c, DIAL_CX, DIAL_CY, x, y, 2, C_DIM);
        uc_ring(c, x, y, 10, -1, down ? C_MAGENTA : C_ACCENT);
    }
    char t[8] = "--";
    if (have) snprintf(t, sizeof t, "%.0f", jx);
    stat(c, PANEL_X, TOP, PANEL_W, PANEL_H, UI_NORMAL, "X", t, C_WHITE);
    if (have) snprintf(t, sizeof t, "%.0f", jy);
    stat(c, PANEL_X, TOP + PANEL_H + 4, PANEL_W, PANEL_H, UI_NORMAL, "Y", t, C_WHITE);
    int y = TOP + 2 * (PANEL_H + 4);
    stat(c, PANEL_X, y, PANEL_W, BOT - y, down ? UI_LIVE : UI_NORMAL, "BUTTON", down ? "PRESSED" : "UP",
         down ? C_MAGENTA : C_WHITE);
}

static void clock_draw(ui_canvas_t *c, const char *unit)
{
    unit_header(c, unit, NULL);
    const sensor_val_t *t = val("time"), *d = val("date");
    hero(c, 4, TOP, LCD_W - 8, 76, "TIME", t ? t->val : "--", "", C_WHITE, NULL, C_DIM);   /* 21..96 */
    hero(c, 4, TOP + 80, LCD_W - 8, BOT - TOP - 80, "DATE", d ? d->val : "--", "", C_WHITE, NULL, C_DIM);   /* 101..146 */
}

/* ---------------------------------------------------------------- M5Stack's dust, voice, outputs, screens */
enum { K_TILES, K_THERMAL, K_DIST, K_WEIGHT, K_TEMP, K_AIR, K_PIR, K_IMU, K_COMPASS, K_COLOR, K_STICK, K_CLOCK, K_BIG, K_DUST, K_ASR, K_GESTURE,
       K_RELAY, K_DAC, K_SERVO, K_ROLLER, K_SCREEN, K_ID, K_PINS, K_LASERRX, K_LASERTX, K_MIDI };
static char s_kindUnit[24];   /* the unit the screen up was drawn for (a DAC or a DAC2) */
#include "pms_core.h"

/* PM2.5: fine dust large, its band (the US EPA's), PM1.0 and PM10 beside it, its trace. */
static void dust_draw(ui_canvas_t *c, const char *unit)
{
    static const char *const k_band[6] = { "GOOD", "MODERATE", "UNHEALTHY FOR SOME", "UNHEALTHY", "VERY UNHEALTHY", "HAZARDOUS" };
    const sensor_val_t *v = val("pm25");
    unit_header(c, unit, NULL);
    char n[16] = "--", t[24];
    const char *band = NULL;
    uint16_t bc = C_DIM;
    if (v && !isnan(v->num)) {
        snprintf(n, sizeof n, "%.0f", v->num);
        int b = pms_band(v->num);
        band = k_band[b];
        bc = b == 0 ? C_GREEN : b <= 2 ? C_YELLOW : C_RED;
    }
    hero(c, 4, TOP, HERO_W, HERO_H, "PM2.5", n, "UG/M3", C_WHITE, band, bc);
    float a;
    if (num("pm1", &a)) snprintf(t, sizeof t, "%.0f UG/M3", a);
    else snprintf(t, sizeof t, "--");
    side_stat(c, 0, "PM1.0", t, C_WHITE);
    if (num("pm10", &a)) snprintf(t, sizeof t, "%.0f UG/M3", a);
    else snprintf(t, sizeof t, "--");
    side_stat(c, 1, "PM10", t, C_WHITE);
    trace(c, 4, TR_Y, LCD_W - 8, TR_H, v, 5.0f, "%.0f", C_ACCENT);
}

/* ASR: the newest command heard, whole, wrapped; how many, how long ago; the two before it. */
static void gesture_draw(ui_canvas_t *c, const char *unit, uint32_t now)
{
    unit_header(c, unit, NULL);
    const sensor_val_t *g = val("gest"), *count = val("gcnt");
    const bool recent = g && now - g->at < 1500;
    ui_block(c, 4, TOP, LCD_W - 8, 106, recent ? UI_LIVE : UI_NORMAL);
    uc_text_c(c, 4, LCD_W - 8, TOP + 10, g ? "LAST GESTURE" : "READY", 2, C_DIM);
    const char *word = g ? g->val : "MOVE YOUR HAND";
    int size = ui_fit(word, LCD_W - 30, 4);
    uc_text_c(c, 4, LCD_W - 8, TOP + 49 - 3 * size, word, size, recent ? C_GREEN : C_WHITE);
    char footer[48] = "SWIPE, ROTATE OR WAVE";
    if (g) {
        char ago[16];
        since_text(now - g->at, ago, sizeof ago);
        snprintf(footer, sizeof footer, "%s AGO   /   %s TOTAL", ago, count ? count->val : "1");
    }
    uc_text_c(c, 4, LCD_W - 8, TOP + 80, footer, ui_fit(footer, LCD_W - 24, 2), C_DIM);
}

static void asr_draw(ui_canvas_t *c, const char *unit, uint32_t now)
{
    const sensors_asr_t *a = sensors_asr();
    unit_header(c, unit, NULL);
    const int h1 = 80;
    ui_block(c, 4, TOP, LCD_W - 8, h1, a->at ? UI_LIVE : UI_NORMAL);
    char lbl[40];
    if (a->at) {
        char ago[16];
        since_text(now - a->at, ago, sizeof ago);
        snprintf(lbl, sizeof lbl, "HEARD %s AGO, %lu SO FAR", ago, (unsigned long)a->n);
    } else snprintf(lbl, sizeof lbl, "LISTENING");
    uc_text_c(c, 4, LCD_W - 8, TOP + 5, lbl, ui_fit(lbl, LCD_W - 24, 2), C_DIM);
    char w[48];
    strlcpy(w, a->at ? a->cmd : "SAY ITS WAKE WORD, THEN A COMMAND", sizeof w);
    upper(w);
    int sz = ui_fit(w, LCD_W - 24, 4);
    if (sz >= 3) uc_text_c(c, 4, LCD_W - 8, TOP + 21 + (h1 - 21 - 5 * sz) / 2, w, sz, a->at ? C_WHITE : C_DIM);
    else lines2(c, 10, LCD_W - 20, TOP + 26, w, 3, a->at ? C_WHITE : C_DIM);
    const int y = TOP + h1 + 4, hw = (LCD_W - 12) / 2;
    for (int i = 0; i < 2; i++) {
        char l[48];
        strlcpy(l, a->last[i][0] ? a->last[i] : "--", sizeof l);
        upper(l);
        stat(c, 4 + i * (hw + 4), y, i ? LCD_W - 8 - hw - 4 : hw, BOT - y, UI_NORMAL, i ? "BEFORE THAT" : "BEFORE", l, C_WHITE);
    }
}

/* The units the Recon drives: a grid of big buttons, three to a row, two rows under the header. */
#define GB_W ((LCD_W - 8 - 8) / 3)
#define GB_H ((BOT - TOP - 4) / 2)
static void grid_button(ui_canvas_t *c, int i, int state, const char *label, const char *value, uint16_t vcol)
{
    int x = 4 + (i % 3) * (GB_W + 4), y = TOP + (i / 3) * (GB_H + 4);
    int w = (i % 3) == 2 ? LCD_W - 4 - x : GB_W;
    ui_button(c, x, y, w, GB_H, state, label, C_WHITE, value, vcol);
    hit_add(H_SET + i, x, y, w, GB_H);
}

/* The PaHub channel's "@ch " for a command, "" for the port's own unit. */
static const char *on_ch(void)
{
    static char b[8];
    if (s_ch < 0) b[0] = 0;
    else snprintf(b, sizeof b, "@%d ", s_ch);
    return b;
}

static bool set_say(const char *cmd, bool beep = true)
{
    const char *why = sensors_set(cmd);
    if (why) {
        char t[64];
        snprintf(t, sizeof t, "NOT SENT: %s", why);
        upper(t);
        shell_toast(t, C_RED, 2000);
        return false;
    }
    if (beep) shell_beep(1800, 30);
    return true;
}

/* 4RELAY: RELAY 1-4, each lit while on; ALL OFF, ALL ON. */
static void relay_draw(ui_canvas_t *c, const char *unit)
{
    unit_header(c, unit, NULL);
    float m = 0;
    bool have = num("rl", &m);
    int mask = have ? (int)m : 0;
    for (int i = 0; i < 4; i++) {
        char l[12];
        snprintf(l, sizeof l, "RELAY %d", i + 1);
        bool on = have && (mask >> i & 1);
        grid_button(c, i, on ? UI_LIVE : UI_NORMAL, l, have ? (on ? "ON" : "OFF") : "--", on ? C_GREEN : C_WHITE);
    }
    grid_button(c, 4, UI_NORMAL, "ALL OFF", NULL, C_WHITE);
    grid_button(c, 5, UI_NORMAL, "ALL ON", NULL, C_WHITE);
}

/* DAC, DAC2: each output's volts on its button (a tap: the number pad, in mV); 0 V. */
static void dac_draw(ui_canvas_t *c, const char *unit)
{
    unit_header(c, unit, NULL);
    bool two = !strcmp(unit, "DAC2");
    float a;
    char t[16];
    for (int i = 0; i < (two ? 2 : 1); i++) {
        if (num(i ? "vo2" : "vo", &a)) snprintf(t, sizeof t, "%.2f V", a);
        else snprintf(t, sizeof t, "--");
        grid_button(c, i, UI_NORMAL, two ? (i ? "OUTPUT 2" : "OUTPUT 1") : "OUTPUT", t, C_WHITE);
    }
    grid_button(c, 2, UI_NORMAL, "0 V", NULL, C_WHITE);
    lines2(c, 10, LCD_W - 20, TOP + GB_H + 4 + 10, two ? "TAP AN OUTPUT: ITS VOLTS IN MV, 0-10000" : "TAP OUTPUT: ITS VOLTS IN MV, 0-3300", 2,
           C_DIM);
}

/* 8SERVOS: each servo's angle on its button (a tap: the number pad, 0-180). */
static void servo_draw(ui_canvas_t *c, const char *unit)
{
    unit_header(c, unit, NULL);
    const int w = (LCD_W - 8 - 12) / 4;
    for (int i = 0; i < 8; i++) {
        char k[4], l[10], t[12];
        snprintf(k, sizeof k, "s%d", i + 1);
        snprintf(l, sizeof l, "SERVO %d", i + 1);
        float a;
        if (num(k, &a)) snprintf(t, sizeof t, "%.0f DEG", a);
        else snprintf(t, sizeof t, "--");
        int x = 4 + (i % 4) * (w + 4), y = TOP + (i / 4) * (GB_H + 4);
        ui_button(c, x, y, (i % 4) == 3 ? LCD_W - 4 - x : w, GB_H, UI_NORMAL, l, C_WHITE, t, C_WHITE);
        hit_add(H_SET + i, x, y, (i % 4) == 3 ? LCD_W - 4 - x : w, GB_H);
    }
}

/* ROLLER: its speed, position and current; OFF, SPEED (the number pad), POSITION (the number pad), and the
 * way it turns for the next speed or position (FORWARD / REVERSE). */
static bool s_rev;
static void roller_draw(ui_canvas_t *c, const char *unit)
{
    unit_header(c, unit, NULL);
    float on = 0, a;
    num("on", &on);
    char t[16];
    if (num("rpm", &a)) snprintf(t, sizeof t, "%.0f RPM", a);
    else snprintf(t, sizeof t, "--");
    grid_button(c, 0, on > 0 ? UI_LIVE : UI_NORMAL, "SPEED", t, C_WHITE);
    if (num("pos", &a)) snprintf(t, sizeof t, "%.1f DEG", a);
    else snprintf(t, sizeof t, "--");
    grid_button(c, 1, UI_NORMAL, "POSITION", t, C_WHITE);
    if (num("i", &a)) snprintf(t, sizeof t, "%.3f A", a);
    else snprintf(t, sizeof t, "--");
    grid_button(c, 2, UI_NORMAL, "CURRENT", t, C_WHITE);
    grid_button(c, 3, on > 0 ? UI_NORMAL : UI_LIVE, "OFF", on > 0 ? "TAP TO STOP" : "STOPPED", C_WHITE);
    grid_button(c, 4, UI_NORMAL, "TURN", s_rev ? "REVERSE" : "FORWARD", C_WHITE);
    float v;
    if (num("vin", &v)) snprintf(t, sizeof t, "%.1f V", v);
    else snprintf(t, sizeof t, "--");
    stat(c, 4 + 2 * (GB_W + 4), TOP + GB_H + 4, LCD_W - 8 - 2 * (GB_W + 4), GB_H, UI_NORMAL, "SUPPLY", t, C_WHITE);
}

/* A small screen: what the Recon puts on it, line by line, and from where. */
static void screen_draw(ui_canvas_t *c, const char *unit)
{
    unit_header(c, unit, NULL);
    bool clock = !strcmp(unit, "DIGI-CLOCK");
    bool glass = !strcmp(unit,"LCD") || !strcmp(unit, "OLED") || !strcmp(unit, "GLASS") || !strcmp(unit, "GLASS2") || !strcmp(unit, "MINI / GLASS2");
    const char *t = clock ? sensors_clock_shown() : sensors_shown();
    if (glass) t = shell_glass_app() ? shell_glass_app() : "LIVE MIRROR";
    if (glass) {
        static const char *const mode[] = {"MIRROR", "1:1", "ALERTS", "CLOCK"};
        static const char *const rot[] = {"0 DEG", "FLIP X", "180", "FLIP Y"};
        const bool transparent = strstr(unit, "GLASS");
        for (int i = 0; i < 4; ++i) {
            bool active = i == shell_glass_mode();
            ui_block(c, 4 + 79*i, TOP, 75, 37, active ? UI_LIVE : UI_NORMAL);
            uc_text_c(c, 4 + 79*i, 75, TOP+12, mode[i], 2, active ? C_ACCENT : C_WHITE);
            if (!transparent) continue;
            active = i == shell_glass_orientation();
            ui_block(c, 4 + 79*i, TOP + 41, 75, 34, active ? UI_LIVE : UI_NORMAL);
            uc_text_c(c, 4 + 79*i, 75, TOP + 52, rot[i], 2, active ? C_ACCENT : C_WHITE);
        }
        if (transparent) {
            static const char *const extra[]={"GPS","BATTERY","MESSAGES","AUTO"};
            for (int i=0;i<4;++i) {
                bool active=shell_glass_mode()==4+i;
                ui_block(c,4+79*i,TOP+79,75,29,active?UI_LIVE:UI_NORMAL);
                uc_text_c(c,4+79*i,75,TOP+88,extra[i],2,active?C_ACCENT:C_WHITE);
            }
            const char *hint=shell_glass_mode()==6 ? "FLEET CHAT ONLY" :
                shell_glass_app() ? "SWIPE UP AT HOME TO UNPIN" : "SWIPE UP TO PIN AN APP";
            uc_text_c(c,4,LCD_W-8,TOP+112,hint,2,C_DIM);
            return;
        }
        const char *info = shell_glass_app() ? t : shell_glass_mode()==2 ? "ALERT TICKER" : shell_glass_mode()==3 ? "CLOCK" : shell_glass_mode() == 1 ? "1:1 FOLLOWS YOUR TAPS" : "SWIPE UP TO PIN AN APP";
        uc_text_c(c, 4, LCD_W - 8, TOP + 84, info, ui_fit(info, 300, 2), C_WHITE);
        uc_text_c(c, 4, LCD_W - 8, TOP + 103, "SWIPE UP AT HOME TO UNPIN", 2, C_DIM);
        return;
    }
    ui_block(c, 4, TOP, LCD_W - 8, 84, UI_NORMAL);
    uc_text_c(c, 4, LCD_W - 8, TOP + 5, "ON ITS SCREEN", 2, C_DIM);
    char l[3][40];
    int n = 0;
    for (const char *p = t; *p && n < 3; n++) {
        const char *e = strchr(p, '|');
        size_t k = e ? (size_t)(e - p) : strlen(p);
        if (k >= sizeof l[0]) k = sizeof l[0] - 1;
        memcpy(l[n], p, k);
        l[n][k] = 0;
        p = e ? e + 1 : p + k;
    }
    if (!n) uc_text_c(c, 4, LCD_W - 8, TOP + 45, "NOTHING YET", 2, C_DIM);
    for (int i = 0; i < n; i++) {
        int sz = ui_fit(l[i], LCD_W - 24, 3);
        uc_text_c(c, 4, LCD_W - 8, TOP + 24 + i * (60 / n), l[i], sz, C_WHITE);
    }
    lines2(c, 10, LCD_W - 20, TOP + 92,
           clock ? "THE FIRST NUMBER ANOTHER UNIT ON THE PORT READS, ELSE THE RECON'S LOCAL CLOCK"
                 : "THE FIRST READING OF ANOTHER UNIT ON THE PORT, ELSE THE RECON'S LOCAL CLOCK",
           2, C_DIM);
}

/* ID: its serial number. */
static void id_draw(ui_canvas_t *c, const char *unit)
{
    unit_header(c, unit, NULL);
    const sensor_val_t *v = val("sn");
    hero(c, 4, TOP, LCD_W - 8, BOT - TOP, "SERIAL NUMBER", v ? v->val : "--", "", C_WHITE, "ATECC608B, ASLEEP BETWEEN LOOKS", C_DIM);
}

/* EXT.IO: its eight pins, high lit, an output named. */
static void pins_draw(ui_canvas_t *c, const char *unit)
{
    unit_header(c, unit, NULL);
    float io = 0, dir = 255;
    bool have = num("io", &io);
    num("dir", &dir);
    const int w = (LCD_W - 8 - 12) / 4;
    for (int i = 0; i < 8; i++) {
        char l[12];
        snprintf(l, sizeof l, "PIN %d%s", i, ((int)dir >> i & 1) ? "" : " OUT");
        bool hi = have && ((int)io >> i & 1);
        int x = 4 + (i % 4) * (w + 4), y = TOP + (i / 4) * (GB_H + 4);
        ui_button(c, x, y, (i % 4) == 3 ? LCD_W - 4 - x : w, GB_H, hi ? UI_LIVE : UI_NORMAL, l, C_WHITE, have ? (hi ? "HIGH" : "LOW") : "--",
                  hi ? C_GREEN : C_WHITE);
    }
}

/* M5Stack's Laser RX (picked by the port's mode): the beam, received or broken, the breaks counted, the
 * last one's length, how long ago the last two were; AUTO gives the port back to the units found by themselves. */
static void ago(char *b, size_t n, uint32_t at, uint32_t now)
{
    if (!at) {
        snprintf(b, n, "--");
        return;
    }
    uint32_t sec = (now - at) / 1000u;
    if (sec < 120) snprintf(b, n, "%lu S AGO", (unsigned long)sec);
    else if (sec < 7200) snprintf(b, n, "%lu MIN AGO", (unsigned long)(sec / 60));
    else snprintf(b, n, "%lu H AGO", (unsigned long)(sec / 3600));
}

static void laserrx_draw(ui_canvas_t *c, const char *unit, uint32_t now)
{
    unit_header(c, unit, NULL);
    const sensors_laser_t *l = sensors_laser();
    char t[24];
    grid_button(c, 0, l->seen && !l->beam ? UI_LIVE : UI_NORMAL, "BEAM", !l->seen ? "--" : l->beam ? "RECEIVED" : "BROKEN",
                !l->seen ? C_DIM : l->beam ? C_GREEN : C_RED);
    snprintf(t, sizeof t, "%lu", (unsigned long)l->n);
    grid_button(c, 1, UI_NORMAL, "BREAKS", l->seen ? t : "--", C_WHITE);
    if (l->lastMs) snprintf(t, sizeof t, "%lu MS", (unsigned long)l->lastMs);
    else snprintf(t, sizeof t, "--");
    grid_button(c, 2, UI_NORMAL, "LAST LENGTH", t, C_WHITE);
    ago(t, sizeof t, l->at[0], now);
    grid_button(c, 3, UI_NORMAL, "LAST BREAK", t, C_WHITE);
    ago(t, sizeof t, l->at[1], now);
    grid_button(c, 4, UI_NORMAL, "BEFORE IT", t, C_WHITE);
    grid_button(c, 5, UI_NORMAL, "PORT MODE", "AUTO", C_CYAN);
}

/* M5Stack's Laser TX: on, off, blinking (its period on the number pad), lent to a serial link over the beam
 * (9600, `grove send` sends through it); AUTO as above. */
static void lasertx_draw(ui_canvas_t *c, const char *unit)
{
    unit_header(c, unit, NULL);
    float on = 0, blink = 0, link = 0;
    bool have = num("laser", &on);
    num("blink", &blink);
    num("link", &link);
    char t[16];
    bool steady = have && !blink && !link;
    grid_button(c, 0, steady && on ? UI_LIVE : UI_NORMAL, "LASER ON", NULL, C_WHITE);
    grid_button(c, 1, steady && !on ? UI_LIVE : UI_NORMAL, "LASER OFF", NULL, C_WHITE);
    if (blink > 0) snprintf(t, sizeof t, "%.0f MS", blink);
    else snprintf(t, sizeof t, "OFF");
    grid_button(c, 2, blink > 0 ? UI_LIVE : UI_NORMAL, "BLINK", have ? t : "--", blink > 0 ? C_GREEN : C_WHITE);
    grid_button(c, 3, link > 0 ? UI_LIVE : UI_NORMAL, "SERIAL LINK", have ? (link > 0 ? "ON, 9600" : "OFF") : "--",
                link > 0 ? C_GREEN : C_WHITE);
    grid_button(c, 4, UI_NORMAL, "STATE", !have ? "--" : link > 0 ? "LINK" : blink > 0 ? "BLINKING" : on ? "ON" : "OFF", C_WHITE);
    grid_button(c, 5, UI_NORMAL, "PORT MODE", "AUTO", C_CYAN);
}

/* A number for one of the units the Recon drives, on the number pad: what it is for (s_padFor). */
enum { PAD_DAC1, PAD_DAC2, PAD_SERVO, PAD_SPD = PAD_SERVO + 8, PAD_POS, PAD_BLINK, PAD_PROG, PAD_VOL };
static int s_padFor;
static char s_padTitle[40];

static void inst_pick(long prog);     /* the synthesizer's instrument (M5Stack's MIDI units, below) */

static void pad_done(const char *text, bool ok)
{
    if (ok && text[0] && s_padFor == PAD_PROG) inst_pick(strtol(text, nullptr, 10));
    else if (ok && text[0]) {
        long v = strtol(text, nullptr, 10);
        char cmd[48];
        float a = 0, b = 0;
        bool two = !strcmp(s_kindUnit, "DAC2");
        if (s_padFor == PAD_DAC1 || s_padFor == PAD_DAC2) {
            long top = two ? 10000 : 3300;
            if (v > top) v = top;
            num("vo", &a);
            num("vo2", &b);
            if (!two) snprintf(cmd, sizeof cmd, "dac %s%ld", on_ch(), v);
            else if (s_padFor == PAD_DAC1) snprintf(cmd, sizeof cmd, "dac %s%ld %ld", on_ch(), v, lrintf(b * 1000));
            else snprintf(cmd, sizeof cmd, "dac %s%ld %ld", on_ch(), lrintf(a * 1000), v);
        } else if (s_padFor >= PAD_SERVO && s_padFor < PAD_SERVO + 8) {
            snprintf(cmd, sizeof cmd, "servo %s%d %ld", on_ch(), s_padFor - PAD_SERVO + 1, v > 180 ? 180 : v);
        } else if (s_padFor == PAD_BLINK) {
            snprintf(cmd, sizeof cmd, "laser blink %ld", v < 50 ? 50 : v > 10000 ? 10000 : v);
        } else if (s_padFor == PAD_VOL) {
            snprintf(cmd, sizeof cmd, "synth vol %ld", v > 100 ? 100 : v);
        } else if (s_padFor == PAD_SPD) {
            snprintf(cmd, sizeof cmd, "roller %sspd %ld", on_ch(), s_rev ? -v : v);
        } else {
            snprintf(cmd, sizeof cmd, "roller %spos %ld", on_ch(), s_rev ? -v : v);
        }
        set_say(cmd);
    }
    s_drawn = 0xFFFFFFFFu;
    sensors_draw();
}

static void pad_open(int what, const char *title, const char *key, int digits)
{
    s_padFor = what;
    strlcpy(s_padTitle, title, sizeof s_padTitle);   /* the pad keeps the pointer while it is up */
    char init[12] = "";
    float a;
    if (key && num(key, &a)) snprintf(init, sizeof init, "%ld", labs(lrintf(a)));
    ui_numpad_open(s_padTitle, init, digits, pad_done);
}

/* A tap on one of their buttons. */
static void set_tap(int kind, int i)
{
    char cmd[48];
    float m = 0;
    switch (kind) {
    case K_RELAY:
        num("rl", &m);
        if (i < 4) snprintf(cmd, sizeof cmd, "relay %s%d", on_ch(), (int)m ^ (1 << i));
        else snprintf(cmd, sizeof cmd, "relay %s%d", on_ch(), i == 4 ? 0 : 15);
        set_say(cmd);
        return;
    case K_DAC: {
        bool two = !strcmp(s_kindUnit, "DAC2");
        if (i == 2) {
            snprintf(cmd, sizeof cmd, two ? "dac %s0 0" : "dac %s0", on_ch());
            set_say(cmd);
        } else if (i == 0 || two)
            pad_open(i ? PAD_DAC2 : PAD_DAC1, two ? "MV, 0-10000" : "MV, 0-3300", NULL, 5);
        return;
    }
    case K_SERVO: {
        char t[24];
        snprintf(t, sizeof t, "SERVO %d: DEG, 0-180", i + 1);
        char k[4];
        snprintf(k, sizeof k, "s%d", i + 1);
        pad_open(PAD_SERVO + i, t, k, 3);
        return;
    }
    case K_LASERRX:
    case K_LASERTX:
        if (i == 5) {
            sensors_set_port_mode(SENSORS_PORT_AUTO);
            shell_toast("PORT MODE: AUTO", C_CYAN, 1500);
            return;
        }
        if (kind == K_LASERRX) return;
        if (i == 0 || i == 1) set_say(i ? "laser off" : "laser on");
        else if (i == 2) {
            float b = 0;
            if (num("blink", &b) && b > 0) set_say("laser on");          /* blinking: a tap stops it */
            else pad_open(PAD_BLINK, "BLINK PERIOD, MS 50-10000", NULL, 5);
        } else if (i == 3) {
            float k = 0;
            num("link", &k);
            set_say(k > 0 ? "laser link off" : "laser link on");
        }
        return;
    case K_ROLLER:
        if (i == 0) pad_open(PAD_SPD, s_rev ? "RPM, REVERSE" : "RPM, FORWARD", "rpm", 4);
        else if (i == 1) pad_open(PAD_POS, s_rev ? "DEG, REVERSE" : "DEG, FORWARD", "pos", 5);
        else if (i == 3) {
            snprintf(cmd, sizeof cmd, "roller %soff", on_ch());
            set_say(cmd);
        } else if (i == 4) {
            s_rev = !s_rev;
            shell_beep(1800, 30);
        }
        return;
    }
}

/* ---------------------------------------------------------------- M5Stack's MIDI units */
/* The Unit Synth's pages are KEYS, PADS and SOUND; the Unit MIDI has PLAYED before them. On KEYS and PADS what
 * a finger strikes goes out in the pass that sees it (play_tick) and only the keys that changed are drawn
 * again; the whole screen only for another page, octave or instrument, or the unit gone (play_sig). SOUND's
 * INSTRUMENT opens General MIDI's sixteen families, and each its eight instruments: a tap sets one and plays it. */
enum { MP_IN, MP_KEYS, MP_PADS, MP_SOUND };
enum { MB_DOWN, MB_UP, MB_KEYS, MB_PADS, MB_SOUND, MB_PROG, MB_VOL, MB_REV, MB_STOP, MB_THRU, MB_MODE, MB_NUM, MB_CELL };   /* H_SET +: its buttons */
#define KEY_VEL     100
#define DRUM_VEL    115
#define KEY_TAP_MS  250      /* a key tapped between two passes (no finger seen on it): its note's length */
#define HEAR_MS     600      /* an instrument picked plays a C4 this long */
#define HIT_LIT_MS  120      /* a key or a pad struck is lit this long at least */
#define MK_JUST_MS  150      /* a finger this lately on a key: the tap or hold its lift is said as is its note's */
#define HEARD_LIT_MS 5000    /* the keys played in stay lit this long without a line (the C5 says them every 2 s) */
#define OCT_LOW     12       /* the lowest and the highest C the keyboard starts from: C0 and C8 */
#define OCT_HIGH    108
#define MB_H        30       /* the row of buttons over the keys: 21..50 */
#define PADS_W      (MK_PADS_X + 4 * (MK_PAD_W + MK_PAD_GAP) - 2)   /* a finger left of this plays the pads */
static_assert(TOP + MB_H + 4 == MK_KEYS_Y && MIDI_PADS <= MK_KEYS, "the keys under their row of buttons; a pad's bit among the keys'");
static int s_mp = MP_KEYS;   /* the page up */
static int s_oct = 60;       /* the C at the keyboard's left: C4 */
static bool s_play;          /* KEYS or PADS is up, drawn for s_playSig */
static uint32_t s_playSig;
static mk_touch_t s_mk = { false, 0, { -1, -1 }, false, 0, -1, -1 };
static uint32_t s_mkAt;      /* millis() a finger last held a key or a pad; 0 never */
static uint32_t s_hitAt[MK_KEYS];   /* ... each was last struck here */
static uint32_t s_lit;       /* the keys or pads drawn lit, a bit each */
static int s_inst;           /* over SOUND: 0 nothing, 1 the families of instruments, 2 one's eight */
static int s_fam;            /* the family: the one up, or whose page of eight is */

static int midi_first(void) { return sensors_midi_in() ? MP_IN : MP_KEYS; }

/* Less than ms since at (an ms_stamp: 0 never); one a millisecond ahead of now, read before it, counts too. */
static bool lately(uint32_t at, uint32_t now, uint32_t ms) { return at && now + 1 - at < ms; }

static void note_out(int i, bool on)
{
    char cmd[32];
    if (s_mk.pads) {
        if (!on) return;                        /* a drum ends by itself */
        snprintf(cmd, sizeof cmd, "synth drum %d %d", midi_pad(i)->note, DRUM_VEL);
    } else if (on) snprintf(cmd, sizeof cmd, "synth on %d %d", s_oct + i, KEY_VEL);
    else snprintf(cmd, sizeof cmd, "synth off %d", s_oct + i);
    sensors_set(cmd);
    if (on) s_hitAt[i] = ms_stamp(millis());
}

/* What is held here let go (the unit gone: nothing to tell). */
static void play_release(void)
{
    for (int h = 0; h < 2; h++)
        if (s_mk.held[h] >= 0 && sensors_midi_on()) note_out(s_mk.held[h], false);
    mk_clear(&s_mk, s_mk.pads);
}

/* The keys lit: held here, struck a moment ago, or (the MIDI unit) held on what is plugged into it. */
static uint32_t play_lit(uint32_t now)
{
    uint32_t m = 0;
    for (int h = 0; h < 2; h++)
        if (s_mk.held[h] >= 0) m |= 1u << s_mk.held[h];
    for (int i = 0; i < (s_mk.pads ? MIDI_PADS : MK_KEYS); i++)
        if (lately(s_hitAt[i], now, HIT_LIT_MS)) m |= 1u << i;
    const sensors_midi_t *in = sensors_midi();
    if (!s_mk.pads && in->inAt && now - in->inAt < HEARD_LIT_MS)
        for (int k = 0; k < in->nkeys; k++) {
            const int i = in->keys[k] - s_oct;
            if (i >= 0 && i < MK_KEYS) m |= 1u << i;
        }
    return m;
}

/* What KEYS and PADS were drawn for. */
static uint32_t play_sig(void)
{
    const sensors_midi_t *m = sensors_midi();
    return (uint32_t)sensors_midi_on() | (uint32_t)sensors_midi_in() << 1 | (uint32_t)sensors_midi_here() << 2 |
           (uint32_t)(m->setAt != 0) << 3 | (uint32_t)s_mp << 4 | (uint32_t)s_oct << 8 | (uint32_t)m->prog << 16;
}

/* The white keys in the theme's title colour, the black ones dark over them, a lit one in its accent; each C
 * with its octave. */
static void keys_draw(ui_canvas_t *c)
{
    uc_fill(c, 0, MK_KEYS_Y, LCD_W, MK_KEYS_H, C_BLACK);
    for (int black = 0; black < 2; black++)
        for (int i = 0; i < MK_KEYS; i++) {
            if (midi_black(i) != (black != 0)) continue;
            const mk_rect_t r = mk_key(i);
            const uint16_t fill = s_lit >> i & 1 ? C_ACCENT : black ? C_BLACK : C_TITLE;
            uc_fill(c, r.x, r.y, r.w, r.h, fill);
            if (black) {                        /* its two lower corners on the keys it lies over, lit or not */
                const int left[4] = { 0, 0, 3, 0 }, right[4] = { 0, 0, 0, 3 };
                uc_round(c, r.x, r.y, r.w, r.h, left, 0, fill, fill, s_lit >> (i - 1) & 1 ? C_ACCENT : C_TITLE);
                uc_round(c, r.x, r.y, r.w, r.h, right, 0, fill, fill, s_lit >> (i + 1) & 1 ? C_ACCENT : C_TITLE);
                continue;
            }
            const int foot[4] = { 0, 0, UI_RADIUS, UI_RADIUS };
            uc_round(c, r.x, r.y, r.w, r.h, foot, 0, fill, fill, C_BLACK);
            char n[6];
            midi_note_name(s_oct + i, n);
            if (i % 12) n[1] = 0;
            uc_text_c(c, r.x, r.w, r.y + r.h - 16, n, 2, C_BLACK);
        }
}

static void pad_draw(ui_canvas_t *c, int i)
{
    const mk_rect_t r = mk_pad(i);
    const bool on = s_lit >> i & 1;
    ui_button_block(c, r.x, r.y, r.w, r.h, UI_NORMAL);
    if (on) fill_round(c, r.x, r.y, r.w, r.h, UI_RADIUS, C_ACCENT);
    ui_text_box(c, r.x + 4, r.y + 4, r.w - 8, r.h - 8, midi_pad(i)->name, 2, on ? C_BLACK : C_WHITE);
}

/* Every pass while KEYS or PADS is up: what the fingers strike and let go out, then what changed drawn. */
static void play_tick(uint32_t now)
{
    int x[2] = { 0, 0 }, y[2] = { 0, 0 }, on[2], off[2], non, noff;
    uint32_t gen = s_mk.gen;
    const int n = shell_touches(&x[0], &y[0], &x[1], &y[1], &gen);
    mk_step(&s_mk, now, n, x, y, gen, on, &non, off, &noff);
    for (int i = 0; i < noff; i++) note_out(off[i], false);
    for (int i = 0; i < non; i++) note_out(on[i], true);
    if (s_mk.held[0] >= 0) s_mkAt = ms_stamp(now);
    const uint32_t lit = play_lit(now), was = s_lit;
    if (lit == was) return;
    s_lit = lit;
    ui_canvas_t *c = ui_screen();
    if (!s_mk.pads) keys_draw(c);
    for (int i = 0; i < MK_KEYS; i++) {
        if (!((lit ^ was) >> i & 1)) continue;
        if (s_mk.pads) pad_draw(c, i);
        const mk_rect_t r = s_mk.pads ? mk_pad(i) : mk_key(i);
        ui_push(r.x, r.y, r.w, r.h);
    }
}

/* KEYS or PADS about to be drawn: the fingers are its from here on. */
static void play_open(bool pads)
{
    if (pads != s_mk.pads) {
        play_release();
        mk_clear(&s_mk, pads);
        memset(s_hitAt, 0, sizeof s_hitAt);
    }
    s_play = true;
    s_playSig = play_sig();
    s_lit = play_lit(millis());
}

static void midi_button(ui_canvas_t *c, int id, int x, int y, int w, int h, int state, const char *label, uint16_t lcol,
                        const char *value, uint16_t vcol)
{
    ui_button(c, x, y, w, h, state, label, lcol, value, vcol);
    hit_add(H_SET + id, x, y, w, h);
}

/* PLAYED: the newest message large, the keys held under it, its channel, the tempo, and a keyboard of all 128
 * notes with those held lit. */
static void played_draw(ui_canvas_t *c)
{
    const sensors_midi_t *m = sensors_midi();
    const bool live = m->inAt && millis() - m->inAt < HEARD_LIT_MS;
    const int nk = live ? m->nkeys : 0;
    char sub[SENSORS_MIDI_KEYS * 5 + 8] = "", nm[6], t[16];
    for (int i = 0; i < nk; i++) {
        if (i) strlcat(sub, " ", sizeof sub);
        strlcat(sub, midi_note_name(m->keys[i], nm), sizeof sub);
    }
    if (nk && shell_text_w(sub, 2) > HERO_W - 16) snprintf(sub, sizeof sub, "%d KEYS HELD", nk);
    if (!nk) {
        if (!sensors_midi_here()) snprintf(sub, sizeof sub, "NOT PLUGGED IN");
        else if (!m->n) snprintf(sub, sizeof sub, "NOTHING PLAYED YET");
        else snprintf(sub, sizeof sub, "%lu MESSAGES", (unsigned long)m->n);
    }
    hero(c, 4, TOP, HERO_W, HERO_H, "LAST MESSAGE", m->msg[0] ? m->msg : "--", "", C_WHITE, sub, nk ? C_ACCENT : C_DIM);
    if (m->ch) snprintf(t, sizeof t, "%d", m->ch);
    else snprintf(t, sizeof t, "--");
    side_stat(c, 0, "CHANNEL", t, C_WHITE);
    if (m->bpm) snprintf(t, sizeof t, "%d BPM", m->bpm);
    else snprintf(t, sizeof t, "NO CLOCK");
    side_stat(c, 1, "TEMPO", t, m->bpm ? C_WHITE : C_DIM);

    ui_block(c, 4, TR_Y, LCD_W - 8, TR_H, UI_NORMAL);
    const int kx = 10, ky = TR_Y + 7, kw = 4, kh = 17, bh = 10;   /* 75 white keys, 300 px */
    for (int layer = 0; layer < 3; layer++)     /* the white keys, the black ones over them, those held over all */
        for (int note = 0; note < 128; note++) {
            const bool black = midi_black(note);
            const int x = kx + (note / 12 * 7 + mk_whites(note % 12)) * kw;
            if (layer == 0 && !black) uc_fill(c, x, ky, kw - 1, kh, C_TITLE);
            if (layer == 0 && note % 12 == 0 && note) uc_text(c, x, TR_Y + 28, midi_note_name(note, nm), 2, C_DIM);
            if (layer == 1 && black) uc_fill(c, x - 2, ky, 3, bh, C_BLACK);
            if (layer < 2) continue;
            bool on = false;
            for (int i = 0; i < nk; i++) on |= m->keys[i] == note;
            if (on) {                           /* a bar wider than its key and past both its ends */
                uc_fill(c, black ? x - 4 : x - 2, TR_Y + 2, 7, black ? bh + 7 : kh + 8, C_BLACK);
                uc_fill(c, black ? x - 3 : x - 1, TR_Y + 3, 5, black ? bh + 5 : kh + 6, C_ACCENT);
            }
        }
}

/* SOUND: what is set on the synthesizer, each on a button. */
static void sound_draw(ui_canvas_t *c)
{
    const sensors_midi_t *m = sensors_midi();
    const bool in = sensors_midi_in(), have = m->setAt != 0;
    /* three to a row, the first a little wider: "GLOCKENSPIEL" in it */
    const int w1 = GB_W + 2, w2 = GB_W - 2, x2 = 4 + w1 + 4, x3 = x2 + w2 + 4, w3 = LCD_W - 4 - x3, y2 = TOP + GB_H + 4;
    char prog[32] = "--", vol[8] = "--";
    const char *rev = have ? midi_reverb_name(m->rev) : "--";
    if (have) {
        snprintf(prog, sizeof prog, "%d %s", m->prog, midi_prog_name(m->prog));
        snprintf(vol, sizeof vol, "%d %%", m->vol);
    }
    const uint16_t rc = have && m->rev ? C_ACCENT : C_WHITE;
    const int rs = have && m->rev ? UI_LIVE : UI_NORMAL;
    if (in) {
        midi_button(c, MB_PROG, 4, TOP, w1, GB_H, UI_NORMAL, "INSTRUMENT", C_WHITE, prog, C_WHITE);
        midi_button(c, MB_VOL, x2, TOP, w2, GB_H, UI_NORMAL, "VOLUME", C_WHITE, vol, C_WHITE);
        midi_button(c, MB_REV, x3, TOP, w3, GB_H, rs, "REVERB", C_WHITE, rev, rc);
        const bool thru = have && m->thru == 1;
        midi_button(c, MB_THRU, 4, y2, w1, GB_H, thru ? UI_LIVE : UI_NORMAL, "THRU", C_WHITE, !have ? "--" : thru ? "ON" : "OFF",
                    thru ? C_ACCENT : C_WHITE);
    } else {
        midi_button(c, MB_PROG, 4, TOP, x3 - 8, GB_H, UI_NORMAL, "INSTRUMENT", C_WHITE, prog, C_WHITE);
        midi_button(c, MB_VOL, x3, TOP, w3, GB_H, UI_NORMAL, "VOLUME", C_WHITE, vol, C_WHITE);
        midi_button(c, MB_REV, 4, y2, w1, GB_H, rs, "REVERB", C_WHITE, rev, rc);
    }
    midi_button(c, MB_STOP, x2, y2, w2, GB_H, UI_NORMAL, "STOP ALL", C_WHITE, NULL, C_WHITE);
    char pm[16];
    strlcpy(pm, sensors_port_mode_name(sensors_port_mode()), sizeof pm);
    upper(pm);
    midi_button(c, MB_MODE, x3, y2, w3, GB_H, UI_NORMAL, "PORT MODE", C_WHITE, pm, C_WHITE);
}

/* The instruments by name, three to a row: the families, eight to a page, and NUMBER (1-128, the number pad);
 * or a family's eight, and KEYS to play the one picked. The one set is lit, and its family. */
#define IN_H        ((BOT - TOP - 2 * 4) / 3)
static void inst_draw(ui_canvas_t *c, const char *unit)
{
    const sensors_midi_t *m = sensors_midi();
    const int set = m->setAt ? m->prog - 1 : -1;
    const bool fams = s_inst == 1;
    unit_header(c, unit, fams ? "INSTRUMENT" : midi_fam_name(s_fam));
    for (int i = 0; i < 9; i++) {
        const int x = 4 + (i % 3) * (GB_W + 4) + (i % 3 == 2), y = TOP + (i / 3) * (IN_H + 4), w = GB_W + (i % 3 == 1);
        if (i == 8) {
            midi_button(c, fams ? MB_NUM : MB_KEYS, x, y, w, IN_H, UI_NORMAL, fams ? "NUMBER" : "KEYS", C_ACCENT, NULL, C_WHITE);
            break;
        }
        const int n = fams ? s_fam / 8 * 8 + i : s_fam * MIDI_FAM_PROGS + i;
        const bool on = set >= 0 && (fams ? set / MIDI_FAM_PROGS == n : set == n);
        midi_button(c, MB_CELL + i, x, y, w, IN_H, on ? UI_LIVE : UI_NORMAL, fams ? midi_fam_name(n) : midi_prog_name(n + 1),
                    on ? C_ACCENT : C_WHITE, NULL, C_WHITE);
    }
    if (fams) ui_bar_dots(MIDI_FAMS / 8, s_fam / 8);
    else ui_bar_dots(0, 0);
}

/* An instrument tapped, or its number typed: set, and heard; its family's eight are up. */
static void inst_pick(long prog)
{
    prog = prog < 1 ? 1 : prog > MIDI_PROGS ? (long)MIDI_PROGS : prog;
    s_inst = 2;
    s_fam = (int)(prog - 1) / MIDI_FAM_PROGS;
    char cmd[32];
    snprintf(cmd, sizeof cmd, "synth prog %ld", prog);
    if (!set_say(cmd, false)) return;
    snprintf(cmd, sizeof cmd, "synth note 60 %d %d", KEY_VEL, HEAR_MS);
    sensors_set(cmd);
}

static void midi_draw(ui_canvas_t *c, const char *unit)
{
    const sensors_midi_t *m = sensors_midi();
    if (s_mp < midi_first() || s_mp > MP_SOUND) s_mp = midi_first();
    if (s_mp != MP_SOUND) s_inst = 0;
    if (s_inst) {
        inst_draw(c, unit);
        return;
    }
    static const char *const k_page[] = { "PLAYED IN", "KEYS", "PADS", "SOUND" };
    unit_header(c, unit, !sensors_midi_here() ? "NOT PLUGGED IN" : s_mp == MP_KEYS && m->setAt ? midi_prog_name(m->prog) : k_page[s_mp]);
    switch (s_mp) {
    case MP_IN: played_draw(c); break;
    case MP_SOUND: sound_draw(c); break;
    case MP_KEYS: {
        play_open(false);
        const int w = (LCD_W - 8 - 12) / 4;
        static const struct { uint8_t id; const char *label; } k[4] = {
            { MB_DOWN, "OCTAVE -" }, { MB_UP, "OCTAVE +" }, { MB_PADS, "PADS" }, { MB_SOUND, "SOUND" } };
        for (int i = 0; i < 4; i++) {
            const bool end = (k[i].id == MB_DOWN && s_oct <= OCT_LOW) || (k[i].id == MB_UP && s_oct >= OCT_HIGH);
            midi_button(c, k[i].id, 4 + i * (w + 4), TOP, w, MB_H, end ? UI_OFF : UI_NORMAL, k[i].label, end ? C_DARK : C_WHITE, NULL,
                        C_WHITE);
        }
        keys_draw(c);
        break;
    }
    case MP_PADS: {
        play_open(true);
        for (int i = 0; i < MIDI_PADS; i++) pad_draw(c, i);
        const int x = MK_PADS_X + 4 * (MK_PAD_W + MK_PAD_GAP), w = LCD_W - 4 - x;
        midi_button(c, MB_KEYS, x, TOP, w, MK_PAD_H, UI_NORMAL, "KEYS", C_ACCENT, NULL, C_WHITE);
        midi_button(c, MB_SOUND, x, TOP + MK_PAD_H + MK_PAD_GAP, w, MK_PAD_H, UI_NORMAL, "SOUND", C_ACCENT, NULL, C_WHITE);
        break;
    }
    }
    ui_bar_dots(MP_SOUND + 1 - midi_first(), s_mp - midi_first());
}

/* What a finger does on them: the keys and the pads have played what a pass saw (play_tick), so only a tap none
 * saw plays here; a swipe, its next page; a tap, its button. */
static bool midi_touch(touch_event_t ev, int x, int y)
{
    if (s_inst && (ev == TOUCH_SWIPE_LEFT || ev == TOUCH_SWIPE_RIGHT)) {   /* the other families; another one's eight */
        const int f = s_fam + (ev == TOUCH_SWIPE_LEFT ? 1 : -1) * (s_inst == 1 ? 8 : 1);
        if (f < 0 || f >= MIDI_FAMS) return true;
        s_fam = f;
        sensors_draw();
        return true;
    }
    if (ev == TOUCH_SWIPE_LEFT || ev == TOUCH_SWIPE_RIGHT) {
        const int p = s_mp + (ev == TOUCH_SWIPE_LEFT ? 1 : -1);
        if (p < midi_first() || p > MP_SOUND) return true;
        s_mp = p;
        sensors_draw();
        return true;
    }
    if (s_play && (s_mk.pads ? x < PADS_W : y >= MK_KEYS_Y)) {
        const uint32_t now = millis();
        const int i = mk_at(&s_mk, x, y);
        if (ev != TOUCH_TAP || i < 0 || lately(s_mkAt, now, MK_JUST_MS)) return true;
        if (s_mk.pads) note_out(i, true);
        else {
            char cmd[32];
            snprintf(cmd, sizeof cmd, "synth note %d %d %d", s_oct + i, KEY_VEL, KEY_TAP_MS);
            sensors_set(cmd);
            s_hitAt[i] = ms_stamp(now);
        }
        return true;
    }
    const int h = ev == TOUCH_TAP ? hit_at(x, y) - H_SET : -1;
    const sensors_midi_t *m = sensors_midi();
    char cmd[24];
    if (h >= MB_CELL) {
        if (s_inst == 1) {
            s_fam = s_fam / 8 * 8 + h - MB_CELL;
            s_inst = 2;
            shell_beep(1800, 30);
        } else inst_pick(s_fam * MIDI_FAM_PROGS + h - MB_CELL + 1);
        sensors_draw();
        return true;
    }
    switch (h) {
    case MB_DOWN:
    case MB_UP: {
        const int to = s_oct + (h == MB_UP ? 12 : -12);
        if (to < OCT_LOW || to > OCT_HIGH) return true;
        play_release();                         /* what is held is of the octave it was struck in */
        s_oct = to;
        shell_beep(1800, 30);
        break;
    }
    case MB_KEYS: s_mp = MP_KEYS; shell_beep(1800, 30); break;
    case MB_PADS: s_mp = MP_PADS; shell_beep(1800, 30); break;
    case MB_SOUND: s_mp = MP_SOUND; shell_beep(1800, 30); break;
    case MB_PROG:
        s_inst = 1;
        s_fam = m->setAt ? (m->prog - 1) / MIDI_FAM_PROGS : 0;
        shell_beep(1800, 30);
        break;
    case MB_NUM: pad_open(PAD_PROG, "INSTRUMENT, 1-128", "prog", 3); return true;
    case MB_VOL: pad_open(PAD_VOL, "VOLUME, % 0-100", "vol", 3); return true;
    case MB_REV:
        snprintf(cmd, sizeof cmd, "synth reverb %d", m->setAt ? (m->rev + 1) % (MIDI_REVERBS + 1) : 0);
        set_say(cmd);
        break;
    case MB_STOP: set_say("synth stop"); break;
    case MB_THRU: set_say(m->thru == 1 ? "synth thru off" : "synth thru on"); break;
    case MB_MODE: s_modes = true; shell_beep(1800, 30); break;
    default: return false;
    }
    sensors_draw();
    return true;
}

/* ---------------------------------------------------------------- any other unit: tiles */
static int s_page;           /* its page of tiles */
static int s_tilePages = 1;

/* A tile: its label, its value, and with tr its trace across the foot. */
static void tile(ui_canvas_t *c, int x, int y, int w, int h, const char *label, const char *value, uint16_t vcol,
                 const sensor_val_t *tr)
{
    ui_block(c, x, y, w, h, UI_NORMAL);
    uc_text_c(c, x, w, y + 5, label, ui_fit(label, w - 8, 2), C_DIM);
    int tb = tr && tr->nh >= 2 && h >= 54 ? 14 : 0;
    int top = y + 18, room = y + h - 4 - tb - top;
    int s = ui_fit(value, w - 8, 3);
    while (s > 2 && 5 * s > room) --s;
    if (s >= 2) uc_text_c(c, x, w, top + (room - 5 * s) / 2, value, s, vcol);
    else {                                      /* too long for a line at size 2: two of them, the trace left out */
        char l[2][UI_WRAP_LEN];
        int n = ui_wrap(value, 2, w - 8, l, 2);
        if (!n) {
            strlcpy(l[0], value, sizeof l[0]);
            n = 1;
        }
        room += tb;
        for (int i = 0; i < n; i++) uc_text_c(c, x, w, top + (room - (14 * n - 4)) / 2 + 14 * i, l[i], 2, vcol);
        return;
    }
    if (!tb) return;
    float p[SENSORS_HIST];
    int n = sensors_hist(tr, p, SENSORS_HIST);
    float lo = NAN, hi = NAN, sum = 0;
    int cnt = 0;
    for (int i = 0; i < n; i++) {
        if (isnan(p[i])) continue;
        if (isnan(lo) || p[i] < lo) lo = p[i];
        if (isnan(hi) || p[i] > hi) hi = p[i];
        sum += p[i];
        cnt++;
    }
    if (cnt < 2) return;
    float span = fabsf(sum / cnt) * 0.05f;
    if (span < 0.5f) span = 0.5f;
    if (hi - lo < span) {
        float m = (hi + lo) / 2;
        lo = m - span / 2;
        hi = m + span / 2;
    }
    int gx = x + 6, gw = w - 12, gy = y + h - 4 - tb + 2, gh = tb - 4;
    int px = 0, py = 0;
    bool on = false;
    for (int i = 0; i < n; i++) {
        if (isnan(p[i])) {
            on = false;
            continue;
        }
        int X = gx + gw - 1 - (n - 1 - i) * (gw - 1) / (SENSORS_HIST - 1);
        int Y = gy + gh - 1 - (int)lrintf((p[i] - lo) / (hi - lo) * (float)(gh - 1));
        if (on) uc_line(c, px, py, X, Y, 1, C_ACCENT);
        px = X;
        py = Y;
        on = true;
    }
}

static void tiles_draw(ui_canvas_t *c, const char *unit)
{
    bool chipsUp = unit_header(c, unit, NULL);
    const char *list = unit_list();
    int y0 = TOP;
    if (!chipsUp && list[0]) {                  /* its chips, whole, under the header: with their addresses */
        char chips[200], names[200] = "", name[16];   /* in a line, else their names in one or two, else not */
        chips_text(list, chips, sizeof chips);
        for (int i = 0; chip_name(list, i, name, sizeof name); i++) {
            if (i) strlcat(names, ", ", sizeof names);
            strlcat(names, name, sizeof names);
        }
        int nl = 0;
        if (shell_text_w(chips, 2) <= LCD_W - 16) nl = lines2(c, 4, LCD_W - 8, y0, chips, 1, C_DIM);
        else nl = lines2(c, 4, LCD_W - 8, y0, names, 2, C_DIM);
        y0 += nl * 14;
    }
    /* this unit's readings (its channel's) */
    const sensor_val_t *all;
    int na = sensors_vals(&all);
    const sensor_val_t *v[48];
    int n = 0;
    for (int i = 0; i < na && n < 48; i++)
        if (all[i].ch == s_ch) v[n++] = &all[i];
    int chipsN = 0;
    char name[16];
    if (!n)
        while (chipsN < 16 && chip_name(list, chipsN, name, sizeof name)) chipsN++;
    int items = n ? n : chipsN;
    int pages = items > TILES ? (items + TILES - 1) / TILES : 1;
    s_tilePages = pages;
    if (s_page >= pages) s_page = pages - 1;
    if (s_page < 0) s_page = 0;
    const int tw = (LCD_W - 8 - 8) / 3, bottom = BOT;   /* the page dots are the bottom bar's */
    const int th = (bottom - y0 - 4) / 2;
    if (!items) {
        ui_block(c, 4, y0, LCD_W - 8, bottom - y0, UI_NORMAL);
        uc_text_c(c, 4, LCD_W - 8, y0 + (bottom - y0) / 2 - 7, "READING", 2, C_DIM);
        return;
    }
    bool reading = sensors_unit_age() < READING_MS;
    s_reading = !n && reading;
    s_live = n > 0;
    for (int k = 0; k < TILES; k++) {
        int i = s_page * TILES + k;
        if (i >= items) break;
        int x = 4 + (k % 3) * (tw + 4), y = y0 + (k / 3) * (th + 4);
        int w = (k % 3) == 2 ? LCD_W - 4 - x : tw;
        char vb[16];
        if (n) tile(c, x, y, w, th, sensors_label(v[i]->key), shown(v[i], vb, sizeof vb), C_WHITE, isnan(v[i]->num) ? NULL : v[i]);
        else {
            chip_name(list, i, name, sizeof name);
            tile(c, x, y, w, th, name, reading ? "READING" : "ON THE PORT", reading ? C_DIM : C_WHITE, NULL);
        }
    }
    if (!sensors_hub() || pages > 1) ui_bar_dots(pages, s_page);   /* on a PaHub's page with one: the hub's */
}

/* ---------------------------------------------------------------- a unit's own screen */


static int kind_of(const char *unit)
{
    static const struct { const char *unit; uint8_t kind; } k[] = {
        { "THERMAL", K_THERMAL }, { "THERMAL2", K_THERMAL }, { "TOF", K_DIST },        { "TOF4M", K_DIST },
        { "SONIC", K_DIST },      { "WEIGHT", K_WEIGHT },    { "NCIR", K_TEMP },        { "NCIR2", K_TEMP },
        { "KMETER", K_TEMP },     { "CO2", K_AIR },          { "TVOC", K_AIR },         { "TMOS PIR", K_PIR },
        { "IMU", K_IMU },         { "COMPASS", K_COMPASS },  { "COLOR", K_COLOR },      { "JOYSTICK", K_STICK },
        { "RTC", K_CLOCK },       { "DLIGHT", K_BIG },       { "VMETER", K_BIG },       { "AMETER", K_BIG },
        { "ADC", K_BIG },         { "PM2.5", K_DUST },       { "ASR", K_ASR }, { "GESTURE", K_GESTURE },          { "4RELAY", K_RELAY },
        { "DAC", K_DAC },         { "DAC2", K_DAC },         { "8SERVOS", K_SERVO },    { "ROLLER", K_ROLLER },
        { "OLED", K_SCREEN },     { "MINI OLED", K_SCREEN },
        { "GLASS", K_SCREEN },    { "GLASS2", K_SCREEN },   { "MINI / GLASS2", K_SCREEN },
        { "LCD", K_SCREEN },      { "DIGI-CLOCK", K_SCREEN },{ "ID", K_ID },            { "EXT.IO", K_PINS },
        { "LASER RX", K_LASERRX },{ "LASER TX", K_LASERTX }, { "SYNTH", K_MIDI },      { "MIDI", K_MIDI },
    };
    for (auto &e : k)
        if (!strcmp(e.unit, unit)) return e.kind;
    return K_TILES;
}

static int s_kind = K_TILES;          /* the kind last drawn, for the top button */

static void unit_draw(ui_canvas_t *c, const char *unit, uint32_t now)
{
    s_kind = kind_of(unit);
    strlcpy(s_kindUnit, unit, sizeof s_kindUnit);
    if (s_kind != K_TILES && s_kind != K_MIDI) s_live = true;   /* (a MIDI unit's has nothing that ages) */
    switch (s_kind) {
    case K_DUST: dust_draw(c, unit); break;
    case K_GESTURE: gesture_draw(c, unit, now); break;
    case K_ASR: asr_draw(c, unit, now); break;
    case K_RELAY: relay_draw(c, unit); break;
    case K_DAC: dac_draw(c, unit); break;
    case K_SERVO: servo_draw(c, unit); break;
    case K_ROLLER: roller_draw(c, unit); break;
    case K_SCREEN: screen_draw(c, unit); break;
    case K_ID: id_draw(c, unit); break;
    case K_PINS: pins_draw(c, unit); break;
    case K_LASERRX: laserrx_draw(c, unit, now); break;
    case K_LASERTX: lasertx_draw(c, unit); break;
    case K_MIDI: midi_draw(c, unit); break;
    case K_THERMAL: thermal_draw(c, unit); break;
    case K_DIST: dist_draw(c, unit); break;
    case K_WEIGHT: weight_draw(c, unit, now); break;
    case K_TEMP: temp_draw(c, unit); break;
    case K_AIR: air_draw(c, unit); break;
    case K_PIR: pir_draw(c, unit, now); break;
    case K_IMU: imu_draw(c, unit); break;
    case K_COMPASS: compass_draw(c, unit); break;
    case K_COLOR: color_draw(c, unit); break;
    case K_STICK: stick_draw(c, unit); break;
    case K_CLOCK: clock_draw(c, unit); break;
    case K_BIG: big_draw(c, unit); break;
    default: tiles_draw(c, unit); break;
    }
}

/* ---------------------------------------------------------------- M5Stack's PaHub */
static int s_hubPage;        /* 0 its channels; then each channel with a unit; then the port's own readings */

static int hub_chs(int *chs)
{
    int n = 0;
    for (int ch = 0; ch < SENSORS_HUB_CHS; ch++)
        if (sensors_hub_unit(ch)[0]) chs[n++] = ch;
    return n;
}

static bool hub_port_vals(void)
{
    const sensor_val_t *v;
    int n = sensors_vals(&v);
    for (int i = 0; i < n; i++)
        if (v[i].ch < 0) return true;
    return false;
}

static int hub_pages(void)
{
    int chs[SENSORS_HUB_CHS];
    return 1 + hub_chs(chs) + (hub_port_vals() ? 1 : 0);
}

static void hub_draw(ui_canvas_t *c, int pages)
{
    int chs[SENSORS_HUB_CHS], n = hub_chs(chs);
    char r[16];
    snprintf(r, sizeof r, "%d UNIT%s", n, n == 1 ? "" : "S");
    ui_header(c, "SENSORS", "PAHUB", r, C_DIM);
    const sensor_val_t *all;
    int na = sensors_vals(&all);
    for (int ch = 0; ch < SENSORS_HUB_CHS; ch++) {
        int x, y;
        ui_grid_rect(ch, &x, &y);
        const char *u = sensors_hub_unit(ch);
        char tag[8];
        snprintf(tag, sizeof tag, "CH %d", ch);
        if (!u[0]) {
            ui_button_block(c, x, y, UI_TW, UI_TH, UI_OFF);
            uc_text_c(c, x, UI_TW, y + 14, tag, 2, C_DARK);
            uc_text_c(c, x, UI_TW, y + 36, "EMPTY", 2, C_DARK);
            continue;
        }
        /* its unit (one line, or two), its first reading under it (warming up: none yet), its channel at
         * the foot: none over another */
        ui_button_block(c, x, y, UI_TW, UI_TH, UI_NORMAL);
        int vy = y + 21, vs = 3;
        if (lines2(c, x, UI_TW, y + 5, u, 1, C_WHITE) == 0 && lines2(c, x, UI_TW, y + 3, u, 2, C_WHITE) == 2) {
            vy = y + 31;
            vs = 2;
        }
        const sensor_val_t *v = NULL;
        for (int i = 0; i < na && !v; i++)
            if (all[i].ch == ch) v = &all[i];
        char vb[16];
        bool warm = sensors_warmup(ch, NULL) != 0;
        const char *vt = warm ? "WARMING UP" : v ? shown(v, vb, sizeof vb) : NULL;
        if (vt) {
            uint16_t vc = v && !warm ? C_ACCENT : C_DIM;
            int s = ui_fit(vt, UI_TW - 8, vs);
            if (s >= 2) uc_text_c(c, x, UI_TW, vy + (vs == 3 && s == 2 ? 3 : 0), vt, s, vc);
            else if (vs == 2 || !lines2(c, x, UI_TW, y + 19, vt, 2, vc)) uc_text_c(c, x, UI_TW, vy, vt, 2, vc);
        }
        uc_text(c, x + 6, y + UI_TH - 15, tag, 2, C_DIM);
        hit_add(H_CH + ch, x, y, UI_TW, UI_TH);
    }
    ui_bar_dots(pages, 0);
}

static void hub_page_draw(ui_canvas_t *c, uint32_t now)
{
    int chs[SENSORS_HUB_CHS], n = hub_chs(chs);
    int pages = 1 + n + (hub_port_vals() ? 1 : 0);
    if (s_hubPage >= pages || s_hubPage < 0) s_hubPage = 0;
    if (s_hubPage == 0) {
        s_ch = -1;
        s_kind = K_TILES;
        s_live = true;
        hub_draw(c, pages);
        return;
    }
    if (s_hubPage <= n) {
        s_ch = chs[s_hubPage - 1];
        unit_draw(c, sensors_hub_unit(s_ch), now);
    } else {
        s_ch = -1;
        s_kind = K_TILES;
        tiles_draw(c, "PORT");
    }
    if (s_kind != K_TILES || s_tilePages < 2) ui_bar_dots(pages, s_hubPage);   /* the hub's pages, a swipe apart */
}

/* ---------------------------------------------------------------- the screen */
static int s_emptyPage;      /* nothing on the port: its page */

/* A unit plugged in or pulled out: its screen from the start. */
static void unit_fresh(const char *unit)
{
    if (!strcmp(unit, s_unitSeen)) return;
    strlcpy(s_unitSeen, unit, sizeof s_unitSeen);
    s_page = 0;
    s_emptyPage = 0;
    s_hubPage = 0;
    s_spot = false;
    s_frozen = false;
    s_opts = false;
    s_span.on = 0;                              /* another camera's colours from its first frame */
    s_pick = false;
    s_pickPage = 0;
    s_modes = false;
    s_inst = 0;
    /* a MIDI unit found is being played into; one picked by hand is to be played from here */
    s_mp = !strcmp(unit, "MIDI") && sensors_port_mode() != SENSORS_PORT_MIDI ? MP_IN : MP_KEYS;
}

/* PORT MODE: the units that are not found by themselves, each on its button, the one picked lit. */
static void modes_draw(ui_canvas_t *c)
{
    static const struct { const char *label, *sub; } k[SENSORS_PORT_MODES] = {
        { "AUTO", "FOUND BY ITSELF" }, { "LASER RX", "BEAM BREAKS" }, { "LASER TX", "ON, OFF, BLINK" },
        { "SYNTH", "M5STACK'S UNIT SYNTH" }, { "MIDI", "M5STACK'S UNIT MIDI" }, { "KEY", "BUTTON U144" } };
    const int m = sensors_port_mode();
    ui_header(c, "SENSORS", "PORT MODE", "GROVE PORT", C_DIM);
    for (int i = 0; i < SENSORS_PORT_MODES; i++)
        grid_button(c, i, i == m ? UI_LIVE : UI_NORMAL, k[i].label, k[i].sub, i == m ? C_ACCENT : C_WHITE);

}

static void mode_pick(int m)
{
    sensors_set_port_mode(m);
    shell_beep(1800, 30);
}

/* Nothing on the port, two pages (a swipe either way): what it is doing and which units it takes; its
 * mode. */
static void empty_draw(ui_canvas_t *c, bool heard)
{
    const int y1 = TOP, y2 = TOP + UI_TH + UI_GY;   /* the main menu's two rows */
    if (s_emptyPage < 0 || s_emptyPage > 1) s_emptyPage = 0;
    if (s_emptyPage == 1) modes_draw(c);
    else {
        ui_header(c, "SENSORS", NULL, "GROVE PORT", C_DIM);
        ui_block(c, 4, y1, LCD_W - 8, UI_TH, UI_NORMAL);
        uc_text_c(c, 4, LCD_W - 8, y1 + 12, heard ? "NOTHING ON THE PORT" : "LOOKING", 3, heard ? C_WHITE : C_DIM);
        lines2(c, 10, LCD_W - 20, y1 + 37, heard ? "PLUG IN A UNIT: IT IS FOUND BY ITSELF" : "THE C5 READS THE PORT WHEN IT SCANS",
               1, C_DIM);
        /* which units work: the public repository's list, not this screen's */
        static const char k_u1[] = "GITHUB.COM/COLONELPANICHACKS", k_u2[] = "/OUI-SPY-RECON";
        int us = ui_fit(k_u1, LCD_W - 20, 2);
        if (us < 1) us = 1;
        ui_block(c, 4, y2, LCD_W - 8, UI_TH, UI_NORMAL);
        uc_text_c(c, 4, LCD_W - 8, y2 + 5, "COMPATIBLE UNITS", 1, C_DIM);
        uc_text_c(c, 4, LCD_W - 8, y2 + 17, k_u1, us, C_CYAN);
        uc_text_c(c, 4, LCD_W - 8, y2 + 19 + 6 * us, k_u2, us, C_CYAN);
    }
    ui_bar_dots(2, s_emptyPage);
}

/* ---------------------------------------------------------------- a thermal camera's frames, live */
static uint32_t fnv(uint32_t h, const void *p, size_t n)
{
    for (const uint8_t *b = (const uint8_t *)p; n--; ++b) h = (h ^ *b) * 16777619u;
    return h;
}

/* What the thermal screen was drawn for: the unit (the port's, or a PaHub channel's), a picture there
 * or not and its size, F or C. Any of it changed: the screen drawn whole again. */
static uint32_t th_key(void)
{
    sensors_image_t im;
    bool have = sensors_image(&im);
    uint8_t b[8] = { (uint8_t)sensors_heard(), (uint8_t)sensors_uart(), (uint8_t)sensors_cam_on(), (uint8_t)sensors_hub(),
                     (uint8_t)have,           (uint8_t)temp_f(),      (uint8_t)(have ? im.w : 0), (uint8_t)(have ? im.h : 0) };
    uint32_t h = fnv(2166136261u, b, sizeof b);
    const char *u = sensors_unit();
    h = fnv(h, u, strlen(u));
    int pg[2] = { s_ch, s_hubPage };
    h = fnv(h, pg, sizeof pg);
    if (s_ch >= 0) {
        const char *hu = sensors_hub_unit(s_ch);
        h = fnv(h, hu, strlen(hu));
    }
    return h;
}

/* The thermal screen up with frames coming: a new frame into the picture's area and only that to the
 * panel (about a third of the screen); in a pass of their own, the read-outs four times a second
 * (when they changed) and the header's AMB (when it changed). The canvas and the push timed for
 * `grove thermal`. */
/* The live picture's newest frame to the glass, if it is not there yet: drawn, pushed (only the picture),
 * its times counted (`grove thermal`). False: nothing new, or another size (the screen is drawn again first). */
static bool th_frame(void)
{
    ui_canvas_t *c = ui_screen();
    sensors_image_t im;
    if (!c->px || !sensors_image(&im) || im.n == s_thN || im.w != s_thW || im.h != s_thH) return false;
    uint32_t t0 = micros();
    th_pic(c, &im);
    uint32_t t1 = micros();
    ui_push(s_thX0, s_thY0, s_thDw, s_thDh);
    uint32_t t2 = micros();
    sensors_thermal_drawn(t1 - t0, t2 - t1, t2 - im.atUs);
    s_thN = im.n;
    return true;
}

/* shell_link_hook while SENSORS is open: a thermal frame just put together goes to the glass in the pass its
 * last piece came in, before the pass's other work (the running mode's loop, the services, this screen's
 * read-outs), and frames that came together are one, the newest: never a picture behind. */
static void th_hook(void)
{
    if (!s_thUp || !s_thLive || ui_kb_active()) return;
    sensors_image_t im;
    if (!sensors_image(&im) || im.n == s_thN) return;   /* nothing new: most passes */
    if (th_key() != s_thKey) return;                    /* the screen is to be drawn again first (sensors_tick) */
    th_frame();
}

static void thermal_live(uint32_t now)
{
    ui_canvas_t *c = ui_screen();
    sensors_image_t im;
    if (!c->px || !sensors_image(&im)) return;  /* gone: th_key has the screen drawn again */
    if (th_frame()) return;                     /* one th_hook did not get to */
    if (now - s_thReadAt >= TH_READ_MS || s_thAlarm != s_thAlarmDrawn) {
        s_thReadAt = now;
        char t[3][16];
        th_reads_text(&im, true, t);
        if (memcmp(t, s_thRead, sizeof t) || s_thAlarm != s_thAlarmDrawn) {
            memcpy(s_thRead, t, sizeof t);
            if (s_max) {
                th_max_reads(c, s_thRead);
                ui_push(0, 0, s_thX0 - 1, UI_BODY_H);
            } else {
                th_reads(c, s_thRead);
                ui_push(s_thPx, TOP, s_thPw, 3 * TH_SH + 8);
            }
        }
        if (s_max) {                            /* the histogram, as often as the read-outs */
            const int hx = s_thX0 + s_thDw + 3;
            th_hist(c, &im);
            ui_push(hx, 0, LCD_W - hx, UI_BODY_H);
        }
        return;
    }
    if (!s_max && now - s_thAmbAt >= TH_AMB_MS) {
        s_thAmbAt = now;
        char a[24];
        th_amb(&im, true, a, sizeof a);
        if (strcmp(a, s_thAmb)) {
            strlcpy(s_thAmb, a, sizeof s_thAmb);
            unit_header(c, s_thUnit, s_thAmb);
            ui_push(0, 0, LCD_W, UI_HDR_H);
        }
    }
}

static void sensors_draw(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    uint32_t now = millis();
    s_drawn = sensors_gen();
    s_drawnAt = now;
    s_reading = false;
    s_live = false;
    s_nhit = 0;
    s_ch = -1;
    s_kind = K_TILES;
    s_thUp = false;
    s_thLive = false;
    const bool played = s_play, pads = s_mk.pads;
    s_play = false;
    s_drawnF = temp_f();
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    const char *unit = sensors_unit();
    bool heard = sensors_heard();
    unit_fresh(heard ? unit : "");

    if (!sensors_cam_on()) s_pick = false;      /* the camera's functions: only while the C5 finds a UnitV2 */
    if (!unit[0] || !heard) empty_draw(c, heard);
    else if (s_modes) modes_draw(c);
    else if (s_pick) pick_draw(c);
    else if (sensors_cam_on()) cam_draw(c, now);
    else if (sensors_serial_reads()) unit_draw(c, unit, now);   /* PM2.5, ASR: readings, not messages */
    else if (sensors_uart()) {
        // A quiet TEXTMSG radio has no model ID. Hint only on the observed C6L pinout.
        // The C5 replaces SERIAL with MESHTASTIC after a sender-prefixed line.
        const sensors_msg_t *msgs = nullptr;
        bool candidate = !strcmp(unit, "SERIAL") && sensors_rx() == 9 && sensors_tx() == 8 &&
                         sensors_baud() == 38400;
        if (candidate) {
            const int count = sensors_msgs(&msgs);
            for (int i = 0; i < count; ++i)
                if (!msgs[i].mine) { candidate = false; break; }
        }
        ui_header(c, "SENSORS", NULL, candidate ? "C6L?" : unit, C_ACCENT);
        serial_draw(c, now);
    } else if (sensors_hub()) hub_page_draw(c, now);
    else unit_draw(c, unit, now);
    /* the keys and the pads take the fingers that land on them, and two quick taps there are two notes, not the
     * way out; a finger still down from another page is not theirs */
    if (played && !s_play) play_release();
    if (!s_play || !played || pads != s_mk.pads) shell_drag_area(0, 0, 0, 0);
    if (s_play && s_mk.pads) shell_drag_area(0, TOP, PADS_W, LCD_H - TOP);
    else if (s_play) shell_drag_area(0, MK_KEYS_Y, LCD_W, LCD_H - MK_KEYS_Y);
    shell_keypad(s_kind == K_MIDI && s_mp != MP_IN);
    ui_push_all();
}

static void sensors_enter(void)
{
    s_page = 0;
    s_emptyPage = 0;
    s_back = 0;
    s_part = 0;
    s_hubPage = 0;
    s_pick = false;
    s_modes = false;
    s_opts = false;
    s_optPage = 0;
    s_max = false;
    s_radarVals = false;
    s_unitSeen[0] = 0;
    uint32_t at = 0;
    sensors_tared(&at);
    s_tareSeen = at;                            /* only answers from here on are news */
    shell_link_hook(th_hook);                   /* a thermal frame to the glass in the pass it comes in */
    s_tracking = sensors_radar_on() && tracker_view_open();   /* the radar kit on the port: straight into the tracker */
    if (s_tracking) {
        ui_bar_dots(2, 0);                      /* the tracker, then the kit's readings */
        tracker_now(millis());
    } else sensors_draw();
}

static void sensors_exit(void)
{
    shell_link_hook(nullptr);
    ui_kb_abort();
    if (s_play) play_release();
    s_play = false;
    s_modes = false;
    s_tracking = false;
    s_radarVals = false;
    s_pick = false;
    s_thUp = false;
    th_watch(millis());                         /* the lights back to the theme's look at once, the alarms over */
    tracker_view_close();
}

static void sensors_tick(void)
{
    th_watch(millis());                         /* a thermal camera's alarms and lights, the keyboard up or not */
    if (ui_kb_active()) return;                 /* the keyboard has the screen */
    uint32_t now = millis();
    bool radar = sensors_radar_on();
    if (radar != s_tracking) {                  /* the radar kit plugged in or pulled out */
        s_tracking = radar && tracker_view_open();
        s_radarVals = false;
        if (s_tracking) ui_bar_dots(2, 0);
        else {
            tracker_view_close();
            s_drawn = 0xFFFFFFFFu;
        }
    }
    if (s_tracking) {
        if (!s_radarVals) {
            if (tracker_view_due(now)) tracker_now(now);
        } else if ((sensors_radar()->at != s_radarAt && now - s_drawnAt >= 250) || now - s_drawnAt >= 1000) {
            radar_vals_draw(now);
        }
        return;
    }
    if (sensors_uart()) {                       /* a message long without an answer: NOT SENT (sensors.cpp) */
        const sensors_msg_t *m;
        sensors_msgs(&m);
    }
    uint32_t tareAt = 0;                        /* the weight unit's answer to TARE */
    bool tared = sensors_tared(&tareAt);
    if (tareAt && tareAt != s_tareSeen) {
        s_tareSeen = tareAt;
        shell_toast(tared ? "ZEROED" : "NOT ZEROED", tared ? C_GREEN : C_RED, 1500);
    }
    if (s_thUp) {                               /* a thermal camera's screen: whole only for something else to draw */
        if (th_key() != s_thKey) sensors_draw();
        else if (s_thLive) thermal_live(now);
        return;
    }
    if (s_play) {                               /* a MIDI unit's keys or pads: played each pass, then drawn */
        if (sensors_midi_on()) play_tick(now);
        if (play_sig() != s_playSig) sensors_draw();
        return;
    }
    bool aged = s_reading && sensors_unit_age() >= READING_MS;   /* a unit with nothing to read: ON THE PORT */
    bool changed = sensors_gen() != s_drawn && now - s_drawnAt >= MIN_MS;
    if (changed || aged || temp_f() != s_drawnF || now - s_drawnAt > (s_live ? LIVE_MS : AGE_MS))
        sensors_draw();                         /* a change, or ages to show */
}

/* A swipe on a PaHub's pages (a channel's tiles first, while it has more that way). */
static void hub_swipe(bool next)
{
    if (s_kind == K_TILES && s_hubPage > 0) {
        int p = s_page + (next ? 1 : -1);
        if (p >= 0 && p < s_tilePages) {
            s_page = p;
            sensors_draw();
            return;
        }
    }
    int pages = hub_pages(), p = s_hubPage + (next ? 1 : -1);
    if (p < 0 || p >= pages) return;
    s_hubPage = p;
    s_page = 0;
    s_spot = false;
    s_frozen = false;
    s_opts = false;
    s_max = false;
    sensors_draw();
}

static bool sensors_touch(touch_event_t ev, int x, int y)
{
    if (ui_kb_active()) return ui_kb_touch(ev, x, y);
    uint32_t now = millis();
    if (s_tracking) {
        if (ev == TOUCH_SWIPE_LEFT || ev == TOUCH_SWIPE_RIGHT) {   /* the tracker, or the kit's readings */
            s_radarVals = !s_radarVals;
            if (s_radarVals) radar_vals_draw(now);
            else {
                ui_bar_dots(2, 0);              /* the tracker pushes only its own rows: its dot set here */
                tracker_now(now);
            }
            return true;
        }
        return ev == TOUCH_HOLD;
    }
    if (!sensors_heard() || !sensors_unit()[0]) {   /* nothing on the port: its two pages */
        if (ev == TOUCH_SWIPE_LEFT || ev == TOUCH_SWIPE_RIGHT) {
            s_emptyPage = (s_emptyPage + 1) % 2;
            sensors_draw();
            return true;
        }
        if (ev == TOUCH_TAP && s_emptyPage == 1) {  /* PORT MODE */
            int h = hit_at(x, y);
            if (h >= H_SET && h < H_SET + SENSORS_PORT_MODES) {
                mode_pick(h - H_SET);
                sensors_draw();
                return true;
            }
        }
        return ev == TOUCH_HOLD;
    }
    if (s_modes) {                              /* PORT MODE over a unit's screen: one picked, and back to it */
        int h = ev == TOUCH_TAP ? hit_at(x, y) : H_NONE;
        if (h < H_SET || h >= H_SET + SENSORS_PORT_MODES) return true;
        mode_pick(h - H_SET);
        s_modes = false;
        sensors_draw();
        return true;
    }
    if (s_pick) {
        int pages = (UV2_NFNS + PK_PER - 1) / PK_PER;
        if (ev == TOUCH_SWIPE_LEFT || ev == TOUCH_SWIPE_RIGHT) {
            int p = s_pickPage + (ev == TOUCH_SWIPE_LEFT ? 1 : -1);
            if (p >= 0 && p < pages) {
                s_pickPage = p;
                sensors_draw();
            }
            return true;
        }
        int h = ev == TOUCH_TAP ? hit_at(x, y) : H_NONE;
        if (h >= H_FN) {
            pick_run(h - H_FN);
            sensors_draw();
        }
        return true;
    }
    if (sensors_uart() && !sensors_cam_on() && !sensors_serial_reads()) {
        const sensors_msg_t *m;
        int n = sensors_msgs(&m);
        int h = ev == TOUCH_TAP ? hit_at(x, y) : H_NONE;
        if (h == H_SEND) {
            shell_beep(1800, 30);
            send_open();
            return true;
        }
        if (h == H_MODES) {
            shell_beep(1800, 30);
            s_modes = true;
            sensors_draw();
            return true;
        }
        if (h == H_BOX || ev == TOUCH_SWIPE_RIGHT) {   /* the rest of a long one, then older; past the oldest, the newest */
            if (s_part + 1 < s_parts) s_part++;
            else if (n > 1) {
                s_back = s_back + 1 < n ? s_back + 1 : 0;
                s_part = 0;
            } else if (s_part) s_part = 0;
            else return true;
            sensors_draw();
            return true;
        }
        if (ev == TOUCH_SWIPE_LEFT) {           /* back a part, or newer */
            if (s_part) s_part--;
            else if (s_back) s_back--;
            else return true;
            sensors_draw();
            return true;
        }
        return false;
    }
    if (s_kind == K_SCREEN && ev == TOUCH_TAP && x >= 4 && x < 316 &&
        (strstr(s_kindUnit, "GLASS") || !strcmp(s_kindUnit,"LCD") || !strcmp(s_kindUnit, "OLED"))) {
        int col = (x - 4) / 79;
        if (y >= TOP && y < TOP+37) shell_glass_mode_set(col);
        else if (strstr(s_kindUnit, "GLASS") && y >= TOP+41 && y < TOP+75) shell_glass_orientation_set(col);
        else if (strstr(s_kindUnit,"GLASS") && y>=TOP+79 && y<TOP+108) shell_glass_mode_set(4+col);
        else return true;
        sensors_draw();
        return true;
    }
    if (s_kind == K_MIDI) return midi_touch(ev, x, y);
    if (s_opts && s_kind == K_THERMAL) {        /* a thermal camera's options: a swipe to another page, a tap one changed */
        if (ev == TOUCH_SWIPE_LEFT || ev == TOUCH_SWIPE_RIGHT) {
            int p = s_optPage + (ev == TOUCH_SWIPE_LEFT ? 1 : -1);
            if (p >= 0 && p < TO_PAGES) {
                s_optPage = p;
                sensors_draw();
            }
            return true;
        }
        int h = ev == TOUCH_TAP ? hit_at(x, y) : H_NONE;
        if (h >= H_OPT && h < H_OPT + TO_N) opt_tap(h - H_OPT);
        return true;
    }
    if (s_max && s_kind == K_THERMAL) {         /* maximized: a tap, the controls again */
        if (ev != TOUCH_TAP) return true;
        s_max = false;
        shell_beep(900, 40);
        sensors_draw();
        return true;
    }
    if (ev == TOUCH_SWIPE_LEFT || ev == TOUCH_SWIPE_RIGHT) {
        if (sensors_hub()) hub_swipe(ev == TOUCH_SWIPE_LEFT);
        else if (s_kind == K_TILES) {           /* the readings' pages */
            int p = s_page + (ev == TOUCH_SWIPE_LEFT ? 1 : -1);
            if (p >= 0) {
                s_page = p;
                sensors_draw();                 /* tiles_draw keeps it to the pages there are */
            }
        }
        return true;
    }
    if (ev != TOUCH_TAP) return false;
    int h = hit_at(x, y);
    switch (h) {
    case H_FUNC:
        if (sensors_cam_fixed()) {              /* a UnitV: its firmware is its function */
            shell_toast("SET BY ITS FIRMWARE (M5BURNER)", C_YELLOW, 2500);
            break;
        }
        shell_beep(1800, 30);
        s_pick = true;
        s_pickPage = 0;
        break;
    case H_TARE: tare(); break;
    case H_PAL:                                 /* its options, from the first page */
        s_opts = true;
        s_optPage = 0;
        shell_beep(1800, 30);
        break;
    case H_MAX:                                 /* the picture as large as it goes */
        s_max = true;
        shell_beep(1800, 30);
        break;
    case H_FREEZE: freeze_toggle(); break;
    case H_SPOT: s_spot = false; break;
    case H_IMAGE:
        if (s_thW > 0 && s_thDw > 0 && s_thDh > 0) {
            s_sx = (float)(x - s_thX0) * s_thW / (float)s_thDw - 0.5f;
            s_sy = (float)(y - s_thY0) * s_thH / (float)s_thDh - 0.5f;
            if (s_sx < 0) s_sx = 0;
            if (s_sy < 0) s_sy = 0;
            if (s_sx > s_thW - 1) s_sx = (float)(s_thW - 1);
            if (s_sy > s_thH - 1) s_sy = (float)(s_thH - 1);
            s_spot = true;
        }
        break;
    default:
        if (h >= H_SET && h < H_SET + 16) {     /* a button of a unit the Recon drives */
            set_tap(s_kind, h - H_SET);
            if (ui_kb_active()) return true;    /* the number pad has the screen */
            break;
        }
        if (h >= H_CH && h < H_CH + SENSORS_HUB_CHS) {   /* a PaHub channel: its own screen */
            int chs[SENSORS_HUB_CHS], n = hub_chs(chs);
            for (int i = 0; i < n; i++)
                if (chs[i] == h - H_CH) s_hubPage = i + 1;
            s_page = 0;
            shell_beep(1800, 30);
            break;
        }
        return false;
    }
    sensors_draw();
    return true;
}

/* The top button: on the tracker its sound off or on again (kept; SETTINGS > DISPLAY has it too); with a
 * serial unit on the port, SEND; the camera's functions (and back); a thermal camera's FREEZE (on its
 * options: back to the picture); the weight unit's TARE; a MIDI unit's next page, round again. */
static bool sensors_button(int btn, bool long_press)
{
    if (ui_kb_active()) return true;
    if (long_press) return true;                /* (not sent: SENSORS owns no holds) */
    if (btn != 0) return false;
    if (s_tracking) {
        tracker_view_sound_toggle();
        return true;
    }
    if (!sensors_heard()) return false;
    if (s_modes || s_pick) {
        s_modes = s_pick = false;
        sensors_draw();
        return true;
    }
    if (sensors_cam_on() && !sensors_cam_fixed()) {
        s_pick = true;
        s_pickPage = 0;
        sensors_draw();
        return true;
    }
    if (sensors_uart() && !sensors_serial_reads()) {
        send_open();
        return true;
    }
    if (s_kind == K_THERMAL) {                  /* FREEZE; on its options, back to the picture */
        if (s_opts) s_opts = false;
        else freeze_toggle();
        sensors_draw();
        return true;
    }
    if (s_kind == K_WEIGHT) {
        tare();
        return true;
    }
    if (s_kind == K_MIDI) {
        if (s_inst) s_inst = 0;                 /* the instruments: back to SOUND */
        else s_mp = s_mp >= MP_SOUND ? midi_first() : s_mp + 1;
        sensors_draw();
        return true;
    }
    return false;
}

/* Back one level (the bottom button twice, a hold on the screen: shell_back): the camera's functions, PORT
 * MODE, the synthesizer's instruments, a thermal camera's options or its maximized picture back to its screen,
 * a PaHub channel's screen back to the channels. The screen of what is on the port, and the tracker, are SENSORS' top: the shell goes out to
 * its page of tiles (and beeps either way). */
static bool sensors_back(void)
{
    if (s_tracking) return false;
    if (s_modes) s_modes = false;
    else if (s_inst) s_inst--;                  /* an instrument's family, the families, SOUND */
    else if (s_pick) s_pick = false;
    else if (s_opts) s_opts = false;
    else if (s_max) s_max = false;
    else if (sensors_hub() && s_hubPage > 0) s_hubPage = 0;
    else return false;
    sensors_draw();
    return true;
}

/* A finger on a MIDI unit's keys or pads, or just off them: a key held is a note held, not the way back. */
static bool sensors_holds(void) { return s_play && lately(s_mkAt, millis(), MK_JUST_MS); }

const App k_app_sensors = { "SENSORS", sensors_enter, sensors_exit, sensors_tick, sensors_touch, sensors_button,
                            false, false, sensors_holds, sensors_back };

#include "glass_cards.h"
bool glass_sensor_card(mono_t &m) {
    if (s_modes || s_pick || s_opts || s_kind==K_SCREEN || !sensors_heard() ||
        (sensors_hub() && !s_hubPage)) return false;
    if (s_kind==K_THERMAL) {
        sensors_image_t im={};
        if (s_frozen) im=s_frz;
        else if (!sensors_image(&im)) { mono_render(&m,"THERMAL|WAITING"); return true; }
        char lo[16],hi[16];
        cc_text(im.lo,lo,sizeof lo);
        cc_text(im.hi,hi,sizeof hi);
        glass_heat(m,im.px,im.w,im.h,lo,hi);
        return true;
    }
    const sensor_val_t *all=nullptr;
    int n=sensors_vals(&all),count=0;
    const sensor_val_t *values[48];
    for (int i=0;i<n && count<48;++i) {
        if (all[i].ch==s_ch && strcmp(all[i].key,"txt") && *all[i].val)
            values[count++]=&all[i];
    }
    if (!count) return false;
    uint32_t now=millis();
    int first=s_kind==K_TILES ? s_page*TILES : 0;
    if (first<0 || first>=count) first=0;
    int span=count-first;
    if (s_kind==K_TILES && span>TILES) span=TILES;
    const sensor_val_t *v=values[first+(now/4000)%span];
    char temp[32],value[32];
    strlcpy(value,shown(v,temp,sizeof temp),sizeof value);
    for (char *p=value;*p;++p) if (*p=='|') *p=' ';
    glass_card(m,sensors_label(v->key),value,s_ch<0?sensors_unit():sensors_hub_unit(s_ch),now%4000);
    return true;
}
