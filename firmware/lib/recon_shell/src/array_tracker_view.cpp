/**
 * array_tracker_view.cpp - a radar array as the motion tracker, round (array_tracker_view.h).
 */
#include "array_tracker_view.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "array_tracker_core.h"
#include "rb_mesh.h"
#include "shell.h"
#include "tracker_core.h"
#include "tracker_view.h"
#include "ui_bar.h"
#include "ui_kit.h"

#define FRAME_MS 33
#define WHOLE_GAP_MS 120
#define VIEW_H UI_BODY_H
#define RECTS 96
#define PANEL_W 72   /* each side's text, beside the circle */

static uint16_t *s_bg, *s_cur, *s_prev;   /* PSRAM: the art, the frame drawn, the frame on the screen */
static uint8_t *s_lines;
static at_geom_t s_geom;
static bool s_geomOk, s_have;
static uint32_t s_frameAt, s_stepAt, s_readAt, s_since = UINT32_MAX;
static tracker_follow_t s_follow;
static uint8_t s_reached;
static uint32_t s_litAt[TRACKER_BLOBS];
static uint16_t s_litId[TRACKER_BLOBS];
static at_rect_t s_rects[RECTS];

bool array_tracker_is_open(void) { return s_bg != NULL; }

void array_tracker_close(void)
{
    if (s_bg) shell_tracker_sound(false);
    heap_caps_free(s_bg);
    heap_caps_free(s_cur);
    heap_caps_free(s_prev);
    heap_caps_free(s_lines);
    s_bg = s_cur = s_prev = NULL;
    s_lines = NULL;
    s_have = s_geomOk = false;
}

bool array_tracker_open(void)
{
    s_have = false;
    if (s_bg) return true;
    size_t px = (size_t)LCD_W * VIEW_H;
    const uint32_t caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
    s_bg = (uint16_t *)heap_caps_malloc(px * 2, caps);
    s_cur = (uint16_t *)heap_caps_malloc(px * 2, caps);
    s_prev = (uint16_t *)heap_caps_malloc(px * 2, caps);
    s_lines = (uint8_t *)heap_caps_malloc(px, caps);
    if (!s_bg || !s_cur || !s_prev || !s_lines) {
        array_tracker_close();
        return false;
    }
    s_geomOk = false;
    s_frameAt = s_stepAt = s_readAt = 0;
    s_since = UINT32_MAX;
    s_reached = 0;
    memset(s_litAt, 0, sizeof s_litAt);
    memset(s_litId, 0, sizeof s_litId);
    tracker_follow_clear(&s_follow);
    ui_bar_dots(0, 0);
    shell_tracker_sound(true);   /* the tracker's beat, on the buzzer's own timer */
    return true;
}

bool array_tracker_due(uint32_t now) { return !s_frameAt || now - s_frameAt >= FRAME_MS; }

/* The picture's corners cut on the arc, as a block's are (tracker_view.cpp's). */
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

static void geometry(const array_tracker_in_t *in)
{
    at_geom_t g;
    memset(&g, 0, sizeof g);
    g.R = (VIEW_H - 2 * 9) / 2;
    g.cx = LCD_W / 2;
    g.cy = VIEW_H / 2;
    g.nface = in->nface < AT_FACES ? in->nface : AT_FACES;
    for (int k = 0; k < g.nface; k++) g.face[k] = in->face[k];
    if (s_geomOk && !memcmp(&g, &s_geom, sizeof g)) return;
    s_geom = g;
    at_draw_bg(s_bg, s_lines, LCD_W, VIEW_H, &s_geom);
    s_geomOk = true;
    s_have = false;
}

/* The words on each side, over the frame drawn (cv: s_cur as a canvas). */
static void words(ui_canvas_t *cv, const array_tracker_in_t *in, float nearest)
{
    const uint16_t coral = at_colour(AT_CORAL), field = at_colour(AT_FIELD);
    const int xl = UI_SAFE_X, xr = LCD_W - UI_SAFE_X - PANEL_W;
    /* left: the metres to the nearest, the tracker's coral */
    uc_text(cv, xl, 8, "NEAREST", 2, field);
    char big[8], small[8], m[16];
    tracker_metres(nearest, big, sizeof big, small, sizeof small);
    snprintf(m, sizeof m, "%s%s", big, small);
    int s = ui_fit(m, PANEL_W, 5);
    uc_text(cv, xl, 28, m, s, coral);
    if (nearest >= 0) uc_text(cv, xl, 28 + 5 * s + 6, "M", 2, coral);
    if (!tracker_view_sound()) {
        uc_text(cv, xl, VIEW_H - 34, "SOUND", 2, field);
        uc_text(cv, xl, VIEW_H - 20, "OFF", 2, field);
    }
    /* right: its name, who is there, its radars heard */
    char lines[3][UI_WRAP_LEN];
    int ns = 2, n = ui_wrap(in->name, 2, PANEL_W, lines, 3), y = 8;
    if (!n) n = ui_wrap(in->name, ns = 1, PANEL_W, lines, 3);   /* a long word: smaller, never cut */
    for (int k = 0; k < n; k++, y += 7 * ns) uc_text(cv, xr, y, lines[k], ns, field);
    char t[24];
    if (!in->heard) snprintf(t, sizeof t, "NOT HEARD");
    else if (!in->ndot) snprintf(t, sizeof t, "NOBODY");
    else snprintf(t, sizeof t, in->ndot == 1 ? "1 PERSON" : "%d PEOPLE", in->ndot);
    uc_text(cv, xr, y + 4, t, ui_fit(t, PANEL_W, 2), in->ndot ? coral : field);
    uc_text(cv, xr, VIEW_H - 34, "RADARS", 2, field);
    snprintf(t, sizeof t, "%d OF %d", in->heard, in->nradars);
    uc_text(cv, xr, VIEW_H - 20, t, 2, in->heard == in->nradars ? field : coral);
}

void array_tracker_frame(const array_tracker_in_t *in, uint32_t now)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px || !s_bg) return;
    geometry(in);
    bool whole = !s_have || !s_frameAt || now - s_frameAt > WHOLE_GAP_MS;
    s_frameAt = now ? now : 1;

    /* its people: each new reading into the follow, eased toward it every frame */
    if (!in->ndot) {
        tracker_follow_clear(&s_follow);
    } else if (in->at != s_readAt) {
        float xy[2 * TRACKER_BLOBS];
        int n = 0;
        for (int i = 0; i < in->ndot && n < TRACKER_BLOBS; i++, n++) {
            xy[2 * n] = in->dot[i][0];
            xy[2 * n + 1] = in->dot[i][1];
        }
        tracker_follow_read(&s_follow, xy, n, in->at);
    }
    s_readAt = in->at;
    tracker_follow_expire(&s_follow, now, TRACKER_STALE_MS);
    tracker_follow_step(&s_follow, s_stepAt ? now - s_stepAt : 0);
    s_stepAt = now ? now : 1;

    at_blob_t blob[TRACKER_BLOBS];
    bool shown[TRACKER_BLOBS];
    float nearest = -1.0f;
    for (int i = 0; i < TRACKER_BLOBS; i++) {
        const tracker_slot_t *sl = &s_follow.s[i];
        if (s_litId[i] != sl->id) {   /* someone else here: the wave lights them afresh */
            s_litId[i] = sl->id;
            s_litAt[i] = 0;
            s_reached &= (uint8_t)~(1u << i);
        }
        shown[i] = sl->id != 0;
        blob[i].x = sl->x;
        blob[i].y = sl->y;
        if (shown[i]) {
            float d = hypotf(sl->x, sl->y);
            if (nearest < 0 || d < nearest) nearest = d;
        }
    }

    /* the beat: the wave out on each knock, the contact tone while someone is shown, by the nearest */
    float reach = in->reach > 0 ? in->reach : 6.0f;
    bool audible = rbmesh_buzzer_on() && tracker_view_sound();
    shell_tracker_contact(nearest >= 0, tracker_tone_hz(nearest, reach), tracker_tone_every_us(nearest, reach), audible);
    uint32_t since = shell_tracker_since_knock_ms();
    if (since < s_since) s_reached = 0;   /* a new wave */
    s_since = since;
    float k = (float)since / ((float)TRACKER_KNOCK_US / 1000.0f * 0.85f);
    float wave = k <= 1.0f ? k * AT_WAVE_END : -1.0f;
    for (int i = 0; i < TRACKER_BLOBS; i++) {
        if (!shown[i]) {
            blob[i].lit = 0;
            continue;
        }
        if (wave >= 0 && wave >= at_reach(blob[i].x, blob[i].y, reach) && !(s_reached & (1u << i))) {
            s_reached |= (uint8_t)(1u << i);
            s_litAt[i] = now ? now : 1;
        }
        uint32_t age = now - s_litAt[i];
        blob[i].lit = s_litAt[i] && age < 1000 ? 1.0f - (float)age / 1000.0f : 0.0f;
    }

    /* drawn whole into its own buffer, the words over it, the corners cut; then only what differs sent */
    at_draw(s_cur, s_bg, s_lines, LCD_W, VIEW_H, &s_geom, reach, wave, blob, TRACKER_BLOBS);
    ui_canvas_t cv = { s_cur, LCD_W, VIEW_H };
    words(&cv, in, nearest);
    round_off(&cv, VIEW_H);
    int n = whole ? -1 : at_diff(s_prev, s_cur, LCD_W, VIEW_H, s_rects, RECTS);
    if (n < 0) {
        memcpy(c->px, s_cur, (size_t)LCD_W * VIEW_H * 2);
        ui_push(0, 0, LCD_W, VIEW_H);
    } else {
        for (int i = 0; i < n; i++) {
            const at_rect_t &r = s_rects[i];
            for (int y = r.y; y < r.y + r.h; y++)
                memcpy(c->px + (size_t)y * LCD_W + r.x, s_cur + (size_t)y * LCD_W + r.x, (size_t)r.w * 2);
            ui_push(r.x, r.y, r.w, r.h);
        }
    }
    uint16_t *t = s_prev;
    s_prev = s_cur;
    s_cur = t;
    s_have = true;
}
