/**
 * tracker_view.cpp - the motion tracker on the Recon's screen, for any radar (tracker_view.h).
 */
#include "tracker_view.h"

#include <Arduino.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "imu.h"
#include "rb_mesh.h"
#include "shell.h"
#include "tracker_core.h"
#include "ui_bar.h"
#include "ui_kit.h"

/* Thirty frames a second (the user: the motion tracker "has to be realtime"), each drawing and sending only
 * what changed (tracker_dirty: the wave's band, the blobs, text that changed), a few milliseconds where the
 * whole picture took about 50. A frame this long after the last is drawn whole: the screen may have shown
 * another page meanwhile (SENSORS' readings page, a menu), and the loop is back from something long. */
#define FRAME_MS 33
#define WHOLE_GAP_MS 120
#define VIEW_H UI_BODY_H   /* the picture ends where the bottom bar starts: only its rows are sent */

static uint16_t *s_bg;        /* its art without what moves, and its line art's coverage (PSRAM) */
static uint8_t *s_lines;
static uint32_t s_frameAt;
static uint32_t s_since;      /* the beat's time since its knock at the last frame (a new wave when it drops) */
static uint8_t s_reached;     /* this wave: each person it has reached (a bit each, by their place in s_follow) */
static uint32_t s_litAt[TRACKER_BLOBS];
static uint16_t s_litId[TRACKER_BLOBS];   /* whose light each is (tracker_slot_t.id) */
/* The people between the radar's readings (tracker_core.h tracker_follow): matched to those shown and eased
 * toward each new reading, so each blob is where they are now and never jumps. Kept in the world's bearings:
 * with the kit mounted on the Recon the radar turns with it, so each reading is turned by the gyro's
 * heading as it came, and every frame shown turned back by the heading now: the people stay put as you
 * turn, between the radar's readings too. The IMU as a helper, never needed (the user: "the imu can be a
 * helper but not necessary"): no IMU, or a radar standing still, nothing turned. */
static tracker_follow_t s_follow;
static uint32_t s_readAt;     /* the reading the people last came from (its tracker_in_t.at) */
static uint32_t s_stepAt;     /* the follow's last step */
/* the frame on the screen, for what changes (its text kept here), and the rectangles of the next */
static tracker_t s_shown;
static char s_shownL[16], s_shownR[16];
static bool s_have;           /* s_shown is on the screen */
static bool s_shownSnd, s_shownSil;
static tracker_rect_t s_rects[TRACKER_RECTS + 2];
static int8_t s_sound = -1;   /* its own sound switch, kept: -1 not read yet */
/* for the console (tracker_view_stats): since its last call */
static uint32_t s_stAt, s_stFrames, s_stWhole, s_stUs, s_stUsMax, s_stPx, s_stReads, s_stAge, s_stAgeMax,
    s_stGap, s_stGapN, s_stGapMax;

void tracker_view_close(void)
{
    shell_tracker_sound(false);
    heap_caps_free(s_bg);
    heap_caps_free(s_lines);
    s_bg = NULL;
    s_lines = NULL;
    s_have = false;
}

bool tracker_view_open(void)
{
    s_have = false;               /* whatever the screen shows now, the next frame is whole */
    if (s_bg && s_lines) return true;
    tracker_view_close();
    s_bg = (uint16_t *)heap_caps_malloc((size_t)LCD_W * VIEW_H * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_lines = (uint8_t *)heap_caps_malloc((size_t)LCD_W * VIEW_H, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_bg || !s_lines) {
        tracker_view_close();
        return false;
    }
    const uint8_t *px;
    const uint32_t *off;
    int smin, smax;
    shell_font_aa(&px, &off, &smin, &smax);
    tracker_font(px, off, smin, smax);
    tracker_draw_bg(s_bg, s_lines, LCD_W, VIEW_H);
    s_frameAt = 0;
    s_since = UINT32_MAX;
    s_reached = 0;
    memset(s_litAt, 0, sizeof s_litAt);
    memset(s_litId, 0, sizeof s_litId);
    tracker_follow_clear(&s_follow);
    s_readAt = 0;
    s_stepAt = 0;
    ui_bar_dots(0, 0);           /* no pages of its own (SENSORS sets its two after this) */
    shell_tracker_sound(true);   /* its beat from now, on the buzzer's own timer */
    return true;
}

/* The picture's corners cut on the arc, as a block's are (ui_corner_radii): the panel's curve at the
 * top, UI_RADIUS over the bar. */
static void round_off(ui_canvas_t *c, int h)
{
    int r[4];
    ui_corner_radii(0, 0, c->w, h, r);
    for (int k = 0; k < 4; ++k) {
        int rr = r[k];
        bool right = k & 1, bottom = k & 2;
        int cx = right ? c->w - rr : rr - 1, cy = bottom ? h - rr : rr - 1;
        int sx = right ? c->w - rr : 0, sy = bottom ? h - rr : 0;
        for (int y = sy; y < sy + rr; ++y)
            for (int x = sx; x < sx + rr; ++x) {
                int dx = x - cx, dy = y - cy;
                if ((right ? dx < 0 : dx > 0) || (bottom ? dy < 0 : dy > 0)) continue;
                if (dx * dx + dy * dy > rr * rr) c->px[y * c->w + x] = C_BLACK;
            }
    }
}

bool tracker_view_due(uint32_t now) { return !s_frameAt || now - s_frameAt >= FRAME_MS; }

bool tracker_view_sound(void)
{
    if (s_sound < 0) {
        Preferences p;
        p.begin("tracker", true);
        s_sound = p.getBool("snd", true) ? 1 : 0;
        p.end();
    }
    return s_sound == 1;
}

void tracker_view_sound_toggle(void)
{
    s_sound = tracker_view_sound() ? 0 : 1;
    Preferences p;
    p.begin("tracker", false);
    p.putBool("snd", s_sound == 1);
    p.end();
    shell_toast(s_sound ? "TRACKER SOUND ON" : "TRACKER SOUND OFF", C_CYAN, 1500);
}

static bool sounding(void) { return rbmesh_buzzer_on() && tracker_view_sound(); }

/* SOUND OFF in the empty corner (its own switch off), and the pixels it takes (shell_text_to's cells) */
#define SND_TEXT "SOUND OFF"
#define SND_SZ 2
#define SND_Y 4

static tracker_rect_t snd_rect(void)
{
    tracker_rect_t r;
    r.x = (int16_t)(UI_SAFE_X - SND_SZ - 1);
    r.y = (int16_t)(SND_Y - 1);
    r.w = (int16_t)(shell_text_w(SND_TEXT, SND_SZ) + 2 * SND_SZ + 2);
    r.h = (int16_t)(5 * SND_SZ + 1 + 2);
    return r;
}

static bool crosses(const tracker_rect_t &a, const tracker_rect_t &b)
{
    return a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h && b.y < a.y + a.h;
}

/* RADAR SILENT in the other empty corner, a word a line (its radar gone quiet: nobody shown, nothing pinged,
 * never its old people), and the pixels it takes */
#define SIL_A "RADAR"
#define SIL_B "SILENT"
#define SIL_Y2 (SND_Y + 14)

static tracker_rect_t sil_rect(void)
{
    int w = shell_text_w(SIL_B, SND_SZ);   /* the wider */
    tracker_rect_t r;
    r.x = (int16_t)(LCD_W - UI_SAFE_X - w - SND_SZ - 1);
    r.y = (int16_t)(SND_Y - 1);
    r.w = (int16_t)(w + 2 * SND_SZ + 2);
    r.h = (int16_t)(SIL_Y2 - SND_Y + 5 * SND_SZ + 1 + 2);
    return r;
}

static void sil_put(ui_canvas_t *c)
{
    uc_text(c, LCD_W - UI_SAFE_X - shell_text_w(SIL_A, SND_SZ), SND_Y, SIL_A, SND_SZ, C_TITLE);
    uc_text(c, LCD_W - UI_SAFE_X - shell_text_w(SIL_B, SND_SZ), SIL_Y2, SIL_B, SND_SZ, C_TITLE);
}

void tracker_view_frame(const tracker_in_t *in, bool gyro, uint32_t now)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px || !s_bg) return;
    uint32_t t0 = micros();
    bool whole = !s_have || !s_frameAt || now - s_frameAt > WHOLE_GAP_MS;
    s_frameAt = now ? now : 1;

    tracker_t t;
    memset(&t, 0, sizeof t);
    t.range_m = in->range > 0 ? in->range : 6.0f;

    /* the people: each new reading's into the follow (turned into the world's bearings by the heading as it
     * came), eased toward it every frame, shown turned back by the heading now; else one straight ahead at
     * its distance */
    float yaw = gyro && imu_ok() ? imu_heading() : 0.0f;   /* cumulative: no wrap to mind */
    /* each reading carries its age: fresh by the caller's word (there, not silent), and never older than
     * TRACKER_STALE_MS whatever it says. Not fresh: nobody shown, nothing pinged; someone said but not fresh, or
     * the caller's silence: the screen says the radar is silent (the user: "i walked away and the alien one
     * kept on beeping") */
    bool fresh = in->there && !in->silent && in->at && (int32_t)(now - in->at) <= (int32_t)TRACKER_STALE_MS;
    bool silent = in->silent || (in->there && !fresh);
    if (!fresh) {
        tracker_follow_clear(&s_follow);
        s_readAt = in->at;
    } else if (in->at != s_readAt) {
        if (s_readAt && in->at) {   /* the gap since the last reading, and how long this one waited for its frame */
            uint32_t gap = in->at - s_readAt;
            s_stGap += gap;
            s_stGapN++;
            if (gap > s_stGapMax) s_stGapMax = gap;
        }
        s_readAt = in->at;
        uint32_t age = in->at ? now - in->at : 0;
        s_stReads++;
        s_stAge += age;
        if (age > s_stAgeMax) s_stAgeMax = age;
        float xy[2 * TRACKER_VIEW_TG];
        int n = 0;
        for (int i = 0; i < in->ntg && i < TRACKER_VIEW_TG; i++) {
            float x = in->tg[i][0], y = in->tg[i][1];
            tracker_rotate(&x, &y, yaw);
            xy[2 * n] = x;
            xy[2 * n + 1] = y;
            n++;
        }
        if (!in->ntg && !isnan(in->dist)) {
            float x = 0.0f, y = in->dist;
            tracker_rotate(&x, &y, yaw);
            xy[0] = x;
            xy[1] = y;
            n = 1;
        }
        tracker_follow_read(&s_follow, xy, n, in->at);   /* on the reading's own time: its age goes with it */
    }
    tracker_follow_expire(&s_follow, now, TRACKER_STALE_MS);   /* none shown from an old reading, readings or none */
    tracker_follow_step(&s_follow, s_stepAt ? now - s_stepAt : 0);
    s_stepAt = now ? now : 1;
    bool shown[TRACKER_BLOBS];
    t.nblob = TRACKER_BLOBS;   /* each in its own place, so what changes is each one's own */
    for (int i = 0; i < TRACKER_BLOBS; i++) {
        const tracker_slot_t *sl = &s_follow.s[i];
        if (s_litId[i] != sl->id) {   /* someone else here: the wave lights them afresh */
            s_litId[i] = sl->id;
            s_litAt[i] = 0;
            s_reached &= (uint8_t)~(1u << i);
        }
        float x = sl->x, y = sl->y;
        shown[i] = sl->id && tracker_turn(&x, &y, yaw);   /* swung behind it: gone till the radar sees them */
        t.blob[i].x = shown[i] ? x : 0.0f;
        t.blob[i].y = shown[i] ? y : 0.0f;
    }
    bool contact = false;   /* someone shown: only then the contact tone (never for a word with no one placed) */
    for (int i = 0; i < TRACKER_BLOBS; i++) contact = contact || shown[i];
    float nearest = fresh && !isnan(in->dist) ? in->dist : -1.0f;   /* its own distance, else the nearest shown */
    if (nearest < 0)
        for (int i = 0; i < TRACKER_BLOBS; i++) {
            if (!shown[i]) continue;
            float d = hypotf(t.blob[i].x, t.blob[i].y);
            if (nearest < 0 || d < nearest) nearest = d;
        }

    /* the beat (tracker_core.h, kept on the buzzer's timer: shell.cpp): the wave out on each knock, crossing
     * over 85 % of it; the contact tone while someone is shown, its pitch and how often by how close the
     * nearest is over the radar's own range. Each frame says so afresh: the buzzer's timer lets the tone go
     * by itself when the frames stop (shell.cpp TRACKER_FEED_US). */
    shell_tracker_contact(contact, tracker_tone_hz(nearest, t.range_m), tracker_tone_every_us(nearest, t.range_m), sounding());
    uint32_t since = shell_tracker_since_knock_ms();
    if (since < s_since) s_reached = 0;   /* a new wave */
    s_since = since;
    float k = (float)since / ((float)TRACKER_KNOCK_US / 1000.0f * 0.85f);
    t.wave = k <= 1.0f ? k * TRACKER_WAVE_END : -1.0f;

    /* each person lit as the wave reaches them, fading over a second */
    for (int i = 0; i < TRACKER_BLOBS; i++) {
        if (!shown[i]) {
            t.blob[i].lit = 0.0f;
            continue;
        }
        if (t.wave >= 0 && t.wave >= tracker_reach(t.blob[i].x, t.blob[i].y, t.range_m) && !(s_reached & (1u << i))) {
            s_reached |= (uint8_t)(1u << i);
            s_litAt[i] = now ? now : 1;
        }
        uint32_t age = now - s_litAt[i];
        t.blob[i].lit = s_litAt[i] && age < 1000 ? 1.0f - (float)age / 1000.0f : 0.0f;
    }

    /* the metres to the nearest; heart rate and breathing in the bar */
    t.dist_m = nearest;
    char left[16], right[16];
    if (fresh && !isnan(in->hr)) snprintf(left, sizeof left, "H.R. %.0f", in->hr);
    else snprintf(left, sizeof left, "H.R. --");
    if (fresh && !isnan(in->br)) snprintf(right, sizeof right, "B.R. %.0f", in->br);
    else snprintf(right, sizeof right, "B.R. --");
    t.left = left;
    t.right = right;

    /* only what changed (whole: the first frame, after a gap, too much changed): drawn, the corners cut
     * again, SOUND OFF put back where its corner was redrawn, and sent */
    bool snd = tracker_view_sound();
    int n = whole ? -1 : tracker_dirty(&s_shown, &t, LCD_W, VIEW_H, s_rects, TRACKER_RECTS);
    bool sndAgain = false, silAgain = false;
    if (n >= 0) {
        int drawn = n;   /* what the frame itself changed */
        tracker_rect_t sr = snd_rect(), lr = sil_rect();
        sndAgain = snd != s_shownSnd;
        for (int i = 0; i < drawn && !sndAgain && !snd; i++) sndAgain = crosses(s_rects[i], sr);
        silAgain = silent != s_shownSil;
        for (int i = 0; i < drawn && !silAgain && silent; i++) silAgain = crosses(s_rects[i], lr);
        if (sndAgain) s_rects[n++] = sr;   /* s_rects has room for both past TRACKER_RECTS */
        if (silAgain) s_rects[n++] = lr;
    }
    uint32_t px = 0;
    if (n < 0) {
        tracker_draw(c->px, s_bg, s_lines, LCD_W, VIEW_H, &t);   /* the screen's top VIEW_H rows, as one canvas */
        round_off(c, VIEW_H);
        if (!snd) uc_text(c, UI_SAFE_X, SND_Y, SND_TEXT, SND_SZ, C_DIM);   /* its own switch off: said, in the empty corner */
        if (silent) sil_put(c);                                             /* its radar quiet: said, in the other */
        ui_push(0, 0, LCD_W, VIEW_H);   /* above the bar only */
        px = (uint32_t)LCD_W * VIEW_H;
        s_stWhole++;
    } else {
        tracker_draw_rects(c->px, s_bg, s_lines, LCD_W, VIEW_H, &t, s_rects, n);
        round_off(c, VIEW_H);
        if (!snd && sndAgain) uc_text(c, UI_SAFE_X, SND_Y, SND_TEXT, SND_SZ, C_DIM);
        if (silent && silAgain) sil_put(c);
        for (int i = 0; i < n; i++) {
            ui_push(s_rects[i].x, s_rects[i].y, s_rects[i].w, s_rects[i].h);
            px += (uint32_t)s_rects[i].w * (uint32_t)s_rects[i].h;
        }
    }
    s_shown = t;
    snprintf(s_shownL, sizeof s_shownL, "%s", left);
    snprintf(s_shownR, sizeof s_shownR, "%s", right);
    s_shown.left = s_shownL;
    s_shown.right = s_shownR;
    s_shownSnd = snd;
    s_shownSil = silent;
    s_have = true;

    uint32_t us = micros() - t0;
    s_stFrames++;
    s_stUs += us;
    if (us > s_stUsMax) s_stUsMax = us;
    s_stPx += px;
}

void tracker_view_stats(tracker_view_stats_t *st)
{
    uint32_t now = millis();
    memset(st, 0, sizeof *st);
    st->ms = s_stAt ? now - s_stAt : 0;
    st->frames = s_stFrames;
    st->whole = s_stWhole;
    st->draw_us = s_stFrames ? s_stUs / s_stFrames : 0;
    st->draw_us_max = s_stUsMax;
    st->px = s_stFrames ? s_stPx / s_stFrames : 0;
    st->reads = s_stReads;
    st->age_ms = s_stReads ? s_stAge / s_stReads : 0;
    st->age_ms_max = s_stAgeMax;
    st->gap_ms = s_stGapN ? s_stGap / s_stGapN : 0;
    st->gap_ms_max = s_stGapMax;
    s_stAt = now ? now : 1;
    s_stFrames = s_stWhole = s_stUs = s_stUsMax = s_stPx = s_stReads = s_stAge = s_stAgeMax = s_stGap = s_stGapN = s_stGapMax = 0;
}
