#include "fpv_lock.h"
/**
 * app_video.cpp - the C5VRX FPV app: live picture, channel map, hop scan.
 * Everything the receiver reports is decoded by the shell's link service;
 * this app renders it and owns the receiver-facing gestures (channel
 * swipes, hop hold, sweep map) plus the picture-mode / smoothing toggles.
 * The picture fills the screen above the bottom bar (the link's frame at
 * 7/8); its bars and the channel map keep clear of the panel's corners.
 *
 * HUNT (the left bar, lit while video is locked): the drone hunted by its
 * video carrier on the tuned channel, in FOXHUNTER's views (fox_hunt.h):
 * turn for the bearing, tilt for the height, WALK to it. STOP or back: the
 * picture again.
 */
#include "shell.h"

#include <math.h>
#include <string.h>

#include "apps.h"
#include "fox_hunt.h"
#include "ui_bar.h"
#include "ui_kit.h"

/* ---------------------------------------------------------------- state */
#define CHANNELS     48
/* The picture: the link's 224 x 168 frame at 7/8, as tall as the screen above the bottom bar, in
 * the middle, its corners rounded as every picture's (ui_area_round); the NO SIGNAL card
 * and the hop's banner go in the same place. */
#define PIC_W        (IMG_W / 8 * 7)    /* 196 */
#define PIC_H        (IMG_H / 8 * 7)    /* 147: rows 0 .. 146 */
#define PIC_X        ((LCD_W - PIC_W) / 2)   /* 62: a bar either side, 62 px */
#define PIC_Y        0
#define PIC_R        (PIC_X + PIC_W)    /* 258: the right bar's left edge */
static_assert(IMG_W % 8 == 0 && IMG_H % 8 == 0, "the picture is the link's frame at 7/8");
static_assert(PIC_Y + PIC_H <= UI_BODY_H, "the picture ends above the bottom bar");
/* The channel map: the other apps' header, then 6 rows of 8 channels, UI_EDGE and more in from the
 * panel's sides, ending where the bottom bar starts. */
#define MAP_Y0       UI_GY0             /* 21 */
#define MAP_LABEL_W  20
#define MAP_CELL_W   36
#define MAP_CELL_H   21                 /* 21 + 6 x 21 = 147: the bottom bar under it */
#define MAP_X0       ((LCD_W - MAP_LABEL_W - 8 * MAP_CELL_W) / 2)   /* 6: the labels' left */
#define MAP_CELLS_X  (MAP_X0 + MAP_LABEL_W)                          /* 26 .. 313 */
static_assert(MAP_X0 >= UI_EDGE && MAP_Y0 + 6 * MAP_CELL_H <= UI_BODY_H, "the map inside the sides and above the bar");
#define MAP_RETURN_MS 2500              /* after a sweep that found video */
#define VIDEO_GONE_MS 4000              /* no frame for this long: NO SIGNAL card */

typedef enum { VIEW_LIVE, VIEW_MAP } view_t;
static view_t s_view;
static bool s_card_shown;
static int s_card_channel = -2;
static int s_shown_channel = -2;
static FpvLockCounter s_locks;

typedef enum { CH_UNKNOWN, CH_QUIET, CH_SYNC, CH_NEIGHBOUR, CH_UNTUNABLE } ch_state_t;
typedef struct {
    uint8_t state;
    uint8_t power;
    bool    visited;
} ch_cell_t;
static ch_cell_t s_map[CHANNELS];
static bool s_sweep_wanted;
static uint32_t s_sweep_wanted_ms;
static bool s_sweeping;
static int s_sweep_cursor = -1;
static bool s_sweep_done;
static int s_sweep_pass;
static int s_sweep_first = -1;
static int s_sweep_found;
static uint32_t s_map_return_at;
static bool s_map_touched;

static bool s_hopping;
static bool s_hop_wanted, s_hopOnOpen;
static uint32_t s_hop_wanted_ms;
static uint32_t s_hop_sent_ms, s_sweep_sent_ms;   /* the request's last send: again until the receiver takes it */
#define ASK_AGAIN_MS 400                /* a request not taken yet goes again this often while the receiver talks */
#define ASK_GIVE_UP_MS 8000             /* ...and is let go after this (a receiver still starting takes ~3 s) */

/* Channel steps go out at most every 60 ms. */
static int s_pending_steps;
static uint32_t s_t_step;

/* Statistics for the status bars. */
static uint32_t s_frames_drawn, s_t_status, s_frames_at_status;

static inline int32_t age_ms(uint32_t now, uint32_t t) { return (int32_t)(now - t); }

/* A block (ui_block) or a button's block (ui_button_block) on a small canvas, its corners rounded as
 * at screen position sx, sy: along the panel's curve in a corner of the panel, which the kit does
 * only on the full-screen canvas. */
static void block_at(ui_canvas_t *c, int x, int y, int w, int h, int state, bool button, int sx, int sy)
{
    if (button) ui_button_block(c, x, y, w, h, state);
    else ui_block(c, x, y, w, h, state);
    int r[4];
    ui_corner_radii(sx, sy, w, h, r);
    const bool thin = state == UI_NORMAL || state == UI_OFF;
    uint16_t bg = ui_block_bg(state), fr = thin ? C_DARK : ui_ink(state);
    if (button) {
        if (state != UI_LIVE && state != UI_ALERT) bg = rgb(K_NAVY);
        fr = state == UI_SEL ? C_TITLE : state == UI_ARMED ? C_YELLOW : state == UI_ALERT ? C_RED : state == UI_OFF ? C_DARK : C_ACCENT;
    }
    uc_round(c, x, y, w, h, r, thin ? 1 : 2, bg, fr, C_BLACK);
}

/* ------------------------------------------------------------- the picture */
/* The picture as the screen shows it (PIC_W x PIC_H, PSRAM): each frame made again from the link's
 * (shell_fb, which SDR's WATCH reads too, so nothing is drawn into it), or the NO SIGNAL card. */
static uint16_t *s_pic;
static bool pic_ready(void)
{
    if (!s_pic) s_pic = shell_px_alloc(PIC_W * PIC_H);
    return s_pic != NULL;
}

/* The link's frame at 7/8: of each 8 pixels, and of each 8 rows, the fifth is left out, so the
 * picture keeps its shape. */
static void pic_from_frame(void)
{
    for (int y = 0; y < PIC_H; ++y) {
        const uint16_t *s = shell_fb + (size_t)(y + (y + 3) / 7) * IMG_W;
        uint16_t *d = s_pic + (size_t)y * PIC_W;
        for (int g = 0; g < PIC_W / 7; ++g, s += 8, d += 7) {
            d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = s[3];
            d[4] = s[5]; d[5] = s[6]; d[6] = s[7];
        }
    }
}

/* While the receiver hops: the channel it is on, across the picture's top. */
static void overlay_hop_banner(void)
{
    char name[3], t[16];
    link_channel_name(shell_have_info ? shell_info[LINK_INFO_CHANNEL] : 0xffu, name);
    snprintf(t, sizeof(t), "%s %u", name, shell_info_mhz());
    const int h = 22;
    ui_canvas_t cv = { s_pic, PIC_W, PIC_H };
    uc_fill(&cv, 0, 0, PIC_W, h - 1, C_BLACK);
    uc_fill(&cv, 0, h - 1, PIC_W, 1, C_ACCENT);
    uc_text_c(&cv, 0, PIC_W, 3, t, 3, C_TITLE);
    uc_text(&cv, 6, 6, "HOP", 2, C_ACCENT);
}

/* The newest frame on the screen: scaled, the hop's banner over it, its corners rounded. */
static void pic_show(void)
{
    if (!pic_ready()) return;
    pic_from_frame();
    if (s_hopping) overlay_hop_banner();
    ui_canvas_t cv = { s_pic, PIC_W, PIC_H };
    ui_area_round(&cv, 0, 0, PIC_W, PIC_H);
    shell_lcd_draw(PIC_X, PIC_Y, PIC_W, PIC_H, s_pic);
}

static void draw_frame(void)
{
    s_card_shown = false;
    if (s_view != VIEW_LIVE) return;
    pic_show();
    s_frames_drawn++;
}

/* The picture's place without video: the channel in large type, the signal's power, and how to
 * find video. */
static void draw_no_signal_card(void)
{
    if (!pic_ready()) return;
    ui_canvas_t cv = { s_pic, PIC_W, PIC_H };                    /* a block: red without signal, a read-out's before the receiver's first word */
    ui_block(&cv, 0, 0, PIC_W, PIC_H, shell_have_info ? UI_ALERT : UI_NORMAL);
    if (shell_have_info) uc_fill(&cv, 2, 2, PIC_W - 4, PIC_H - 4, UI_NAVY);
    if (!shell_have_info) uc_text_c(&cv,0,PIC_W,54,"STARTING FPV",3,C_CYAN);
    if (shell_have_info) {
        uc_text_c(&cv, 0, PIC_W, 10, "NO SIGNAL", 2, C_RED);
        char name[3], mhz[12];
        link_channel_name(shell_info[LINK_INFO_CHANNEL], name);
        uc_text_c(&cv, 0, PIC_W, 28, name, 9, C_CYAN);
        snprintf(mhz, sizeof(mhz), "%u MHZ", shell_info_mhz());
        uc_text_c(&cv, 0, PIC_W, 80, mhz, 3, C_WHITE);
    }

    /* Power bar: what the receiver hears on this channel, in the theme's accent (flat). */
    int p = shell_have_info ? shell_info[LINK_INFO_POWER] : 0;
    const int bx = 24, bl = PIC_W - 2 * bx;
    uc_fill(&cv, bx, 101, bl, 6, C_DARK);
    uc_fill(&cv, bx, 101, bl * (p > 48 ? 48 : p) / 48, 6, C_ACCENT);

    uc_text_c(&cv, 0, PIC_W, 113, "HOLD SCREEN: HOP SCAN", 2, C_DIM);
    uc_text_c(&cv, 0, PIC_W, 128, "SWIPE DOWN: HOME", 2, C_DIM);
    shell_lcd_draw(PIC_X, PIC_Y, PIC_W, PIC_H, s_pic);
    s_card_shown = true;
    s_card_channel = shell_have_info ? shell_info[LINK_INFO_CHANNEL] : -1;
}

/* The bars either side of the picture: small blocks (ui_kit.h), each sent only when what it shows
 * changes, so nothing in them ever flickers. They run from UI_GY0 to the bottom bar, UI_EDGE in from
 * the panel's sides; above them, where the other apps' headers have their words, FPV on the left
 * and the link's state on the right, UI_SAFE_X in: nothing in the panel's rounded corners. */
enum { SB_TITLE, SB_CH, SB_STD, SB_HUNT, SB_STATE, SB_FPS, SB_MODE, SB_GAIN, SB_ERR, SB_COUNT };
#define HUNT_Y 105                      /* the left bar's HUNT block (NO TOUCH there without touch) */
#define HUNT_H 42
static char s_sb[SB_COUNT][48];

typedef struct { const char *t; int s; uint16_t c; } sb_line_t;

/* state < 0: no block, the bar stays black there. */
static void side_block(int id, int x, int y, int w, int h, int state, sb_line_t a, sb_line_t b = { NULL, 0, 0 },
                       sb_line_t c3 = { NULL, 0, 0 })
{
    char key[48];
    snprintf(key, sizeof(key), "%d|%s|%04x|%s|%04x|%s", state, a.t ? a.t : "", a.c, b.t ? b.t : "", b.c, c3.t ? c3.t : "");
    if (!strcmp(key, s_sb[id])) return;
    snprintf(s_sb[id], sizeof(s_sb[id]), "%s", key);
    static uint16_t *buf = shell_px_alloc((PIC_X - 2 * UI_EDGE) * 60);
    if (!buf) return;
    ui_canvas_t c = { buf, w, h };
    if (state < 0) {
        uc_fill(&c, 0, 0, w, h, C_BLACK);
    } else {
        block_at(&c, 0, 0, w, h, state, false, x, y);          /* clear of the panel's corners: UI_RADIUS */
        sb_line_t ln[3] = { a, b, c3 };
        int n = 0, th = 0;
        for (int i = 0; i < 3; ++i)
            if (ln[i].t && ln[i].t[0]) { th += (n ? 4 : 0) + 5 * ln[i].s; ++n; }
        int ty = (h - th) / 2;
        for (int i = 0; i < 3; ++i) {
            if (!ln[i].t || !ln[i].t[0]) continue;
            int sz = ui_fit(ln[i].t, w - 4, ln[i].s);
            uc_text_c(&c, 0, w, ty + (5 * ln[i].s - 5 * sz) / 2, ln[i].t, sz, ln[i].c);
            ty += 5 * ln[i].s + 4;
        }
    }
    shell_lcd_draw(x, y, w, h, buf);
}

/* A bar's word above its blocks, as the other apps' headers have theirs: on the left from
 * UI_SAFE_X, on the right ending UI_SAFE_X from the panel's side. */
static void side_word(int id, bool right, const char *t, uint16_t col)
{
    char key[48];
    snprintf(key, sizeof(key), "%s|%04x", t, col);
    if (!strcmp(key, s_sb[id])) return;
    snprintf(s_sb[id], sizeof(s_sb[id]), "%s", key);
    static uint16_t *buf = shell_px_alloc(PIC_X * UI_GY0);
    if (!buf) return;
    ui_canvas_t c = { buf, PIC_X, UI_GY0 };
    uc_fill(&c, 0, 0, PIC_X, UI_GY0, C_BLACK);
    if (right) uc_text_r(&c, PIC_X - UI_SAFE_X, 4, t, 2, col);
    else uc_text(&c, UI_SAFE_X, 4, t, 2, col);
    shell_lcd_draw(right ? PIC_R : 0, 0, PIC_X, UI_GY0, buf);
}

static void bars_invalidate(void)
{
    for (int i = 0; i < SB_COUNT; ++i) s_sb[i][0] = 0;
}

static_assert(LCD_W - PIC_R == PIC_X, "the bars are as wide");
#define SB_W  (PIC_X - 2 * UI_EDGE)     /* 54 */
#define SB_XL UI_EDGE
#define SB_XR (PIC_R + UI_EDGE)
/* The bars' blocks, UI_GY0 .. 146, 3 px apart: left the channel, PAL / NTSC and HUNT; right FPS,
 * the mode, the gain and the errors. */
#define SB_CH_Y    UI_GY0
#define SB_CH_H    56
#define SB_STD_Y   80
#define SB_STD_H   22
#define SB_FPS_Y   UI_GY0
#define SB_FPS_H   33
#define SB_MODE_Y  57
#define SB_MODE_H  30
#define SB_GAIN_Y  90
#define SB_GAIN_H  22
#define SB_ERR_Y   115
#define SB_ERR_H   32
static_assert(HUNT_Y + HUNT_H == UI_BODY_H && SB_ERR_Y + SB_ERR_H == UI_BODY_H, "the bars end where the bottom bar starts");

static bool video_now(uint32_t now)
{
    const uint8_t f=shell_info[LINK_INFO_FLAGS];
    return shell_have_info && (int32_t)(now-shell_info_ms)<1500 &&
           fpv_synced(f & LINK_F_VIDEO,f & LINK_F_SCANNING,
                      shell_info[LINK_INFO_ROWS],shell_info[LINK_INFO_ERROR]);
}

/* The channel block of the left bar (name and MHz), drawn the moment the
 * channel changes: the rest of the bars refresh once a second, which
 * trailed a hop (about 13 channels a second) by up to a second. */
static void draw_channel_block(void)
{
    char name[3], t[8];
    uint8_t ch = shell_have_info ? shell_info[LINK_INFO_CHANNEL] : 0xffu;
    link_channel_name(ch, name);
    snprintf(t, sizeof(t), "%u", shell_info_mhz());
    bool video = video_now(millis());
    side_block(SB_CH, SB_XL, SB_CH_Y, SB_W, SB_CH_H, video ? UI_LIVE : UI_NORMAL, { name, 4, video ? C_TITLE : C_ACCENT },
               { t, 2, C_WHITE }, { "MHZ", 2, C_DIM });
    s_shown_channel = ch;
}

static void draw_status(void)
{
    char t[16], e[16];
    uint32_t now = millis();
    bool linked = age_ms(now, shell_last_good_ms) < 1500;
    uint8_t err = shell_have_info ? shell_info[LINK_INFO_ERROR] : 0u;
    bool video = video_now(now);
    float dt = s_t_status ? (now - s_t_status) / 1000.0f : 1.0f;
    float fps = (s_frames_drawn - s_frames_at_status) / dt;

    side_word(SB_TITLE, false, "FPV", C_CYAN);
    draw_channel_block();
    if (shell_have_info)
        side_block(SB_STD, SB_XL, SB_STD_Y, SB_W, SB_STD_H, UI_NORMAL, { (shell_info[LINK_INFO_FLAGS] & LINK_F_PAL) ? "PAL" : "NTSC", 2, C_WHITE });
    else
        side_block(SB_STD, SB_XL, SB_STD_Y, SB_W, SB_STD_H, -1, { NULL, 0, 0 });
    /* HUNT, a tap, while video is locked; without a touch screen, why there is none */
    if (!shell_touch_ok())
        side_block(SB_HUNT, SB_XL, HUNT_Y, SB_W, HUNT_H, UI_ALERT, { "NO", 2, C_RED }, { "TOUCH", 2, C_RED });
    else
        side_block(SB_HUNT, SB_XL, HUNT_Y, SB_W, HUNT_H, video ? UI_LIVE : -1, { video ? "HUNT" : NULL, 2, C_TITLE });

    if (shell_have_info && shell_info[LINK_INFO_VERSION] != LINK_VERSION) side_word(SB_STATE, true, "C5FW?", C_RED);
    else side_word(SB_STATE, true, linked ? (video ? "VIDEO" : "NOSIG") : "NOLNK", video ? C_ACCENT : C_RED);
    snprintf(t, sizeof(t), "%.0f", fps);
    side_block(SB_FPS, SB_XR, SB_FPS_Y, SB_W, SB_FPS_H, UI_NORMAL, { t, 3, C_WHITE }, { "FPS", 2, C_DIM });
    uint8_t mode = shell_picture_mode();
    bool smooth = !shell_have_info || (shell_info[LINK_INFO_FLAGS] & LINK_F_SMOOTHING);
    side_block(SB_MODE, SB_XR, SB_MODE_Y, SB_W, SB_MODE_H, UI_NORMAL,
               { mode == LINK_MODE_RAW ? "RAW" : mode == LINK_MODE_AUTO ? "AUTO" : "FINE", 2, C_ACCENT },
               { smooth ? "SOFT" : "SHARP", 2, smooth ? C_DIM : C_TITLE });   /* 5 letters fit the bar at size 2 */
    snprintf(t, sizeof(t), "G%u", shell_have_info ? (unsigned)shell_info[LINK_INFO_GAIN] : 0u);
    side_block(SB_GAIN, SB_XR, SB_GAIN_Y, SB_W, SB_GAIN_H, UI_NORMAL, { t, 2, C_WHITE });
    const char *es = !shell_have_info || err == LINK_E_NONE ? "" : err == LINK_E_NO_HSYNC ? "SYNC" : err == LINK_E_NO_VSYNC ? "VSYNC"
                   : err == LINK_E_LOST || err == LINK_E_LOST_VSYNC ? "LOST" : err == LINK_E_TIMEOUT ? "SLOW" : "ERR";
    snprintf(e, sizeof(e), "E%lu", (unsigned long)(shell_link_errors > 999 ? 999 : shell_link_errors));
    bool bad = es[0] || shell_link_errors;
    side_block(SB_ERR, SB_XR, SB_ERR_Y, SB_W, SB_ERR_H, bad ? UI_ALERT : UI_NORMAL, { es, 2, C_RED }, { e, 2, shell_link_errors ? C_RED : C_DIM });

    s_t_status = now;
    s_frames_at_status = s_frames_drawn;
}

static void redraw_live(void)
{
    /* the bars black, then everything on them at once, and the picture or the card over the
     * middle: no full-screen clear */
    bool picture = age_ms(millis(), shell_last_frame_ms) < VIDEO_GONE_MS && s_frames_drawn;
    ui_bar_dots(0, 0);                          /* no pages here, and no whole push to clear the hunt's */
    shell_lcd_fill(0, 0, PIC_X, UI_BODY_H, C_BLACK);
    shell_lcd_fill(PIC_R, 0, LCD_W - PIC_R, UI_BODY_H, C_BLACK);
    bars_invalidate();
    s_shown_channel = -2;
    if (picture) pic_show();
    else draw_no_signal_card();
    s_t_status = 0;
    draw_status();
}

/* -------------------------------------------------------------- map view */
static void map_cell_rect(int idx, int *x, int *y)
{
    *x = MAP_CELLS_X + (idx % 8) * MAP_CELL_W;
    *y = MAP_Y0 + (idx / 8) * MAP_CELL_H;
}

static void map_draw_cell(int idx)
{
    static uint16_t *buf = shell_px_alloc(MAP_CELL_W * MAP_CELL_H);
    if (!buf) return;
    const ch_cell_t *c = &s_map[idx];
    const int w = MAP_CELL_W, h = MAP_CELL_H;
    bool tuned = idx == shell_tuned_channel();
    bool cursor = s_sweeping && idx == s_sweep_cursor;

    /* shaded in the theme: heard in the accent, video locked in the title colour, a neighbour of it between */
    rgb_t base = K_NAVY, tint = ui_theme_accent_rgb();
    float t = 0.0f;
    if (c->state == CH_SYNC) tint = ui_theme_title_rgb();
    if (c->state == CH_NEIGHBOUR) tint = rgb_mix(ui_theme_accent_rgb(), ui_theme_title_rgb(), 0.5f);
    if (c->state != CH_UNKNOWN && c->state != CH_UNTUNABLE) t = 0.15f + 0.85f * ((float)c->power - 1.0f) / 40.0f;
    if (c->state == CH_SYNC && t < 0.55f) t = 0.55f;
    uint16_t bg = c->state == CH_UNTUNABLE ? rgb(K_NAVY) : rgb(rgb_mix(base, tint, t));
    for (int i = 0; i < w * h; ++i) buf[i] = bg;

    for (int y = 0; y < h; ++y) buf[y * w + w - 1] = C_BLACK;
    for (int x = 0; x < w; ++x) buf[(h - 1) * w + x] = C_BLACK;
    uint16_t frame = cursor ? C_TITLE : tuned ? C_WHITE : c->state == CH_SYNC ? C_ACCENT : 0;
    int thick = cursor || tuned ? 2 : 1;
    if (frame)
        for (int k = 0; k < thick; ++k) {
            for (int x = 0; x < w - 1; ++x) {
                buf[k * w + x] = frame;
                buf[(h - 2 - k) * w + x] = frame;
            }
            for (int y = 0; y < h - 1; ++y) {
                buf[y * w + k] = frame;
                buf[y * w + w - 2 - k] = frame;
            }
        }
    /* rounded as the main menu's tiles: the corners cut on the arc, the frame (or the shade) along it */
    ui_canvas_t cv = { buf, w, h };
    const int r[4] = { UI_RADIUS, UI_RADIUS, UI_RADIUS, UI_RADIUS };
    uc_round(&cv, 0, 0, w - 1, h - 1, r, frame ? thick : 1, bg, frame ? frame : bg, C_BLACK);

    char label[8];
    uint16_t fg;
    if (c->state == CH_UNTUNABLE) {
        snprintf(label, sizeof(label), "--");
        fg = C_DARK;
    } else {
        snprintf(label, sizeof(label), "%u", shell_channel_nominal_mhz(idx));
        fg = t > 0.6f ? C_BLACK : c->state == CH_UNKNOWN ? C_DIM : C_WHITE;
    }
    shell_text_to(buf, w, w, h, (w - 1 - shell_text_w(label, 2)) / 2, (h - 1 - 10) / 2, label, 2, fg);
    int x, y;
    map_cell_rect(idx, &x, &y);
    shell_lcd_draw(x, y, w, h, buf);
}

static void map_draw_title(void)
{
    static uint16_t *buf = shell_px_alloc(LCD_W * MAP_Y0);
    if (!buf) return;
    ui_canvas_t c = { buf, LCD_W, MAP_Y0 };
    uc_fill(&c, 0, 0, LCD_W, MAP_Y0, C_BLACK);
    ui_header(&c, "FPV", "CHANNEL MAP", NULL, 0);

    char right[24];
    uint16_t color;
    int state;
    if (s_sweeping || s_sweep_wanted) {
        char name[3];
        link_channel_name(s_sweep_cursor >= 0 ? (uint8_t)s_sweep_cursor : 0xffu, name);
        if (s_sweep_pass > 1 && s_sweep_cursor >= 0) snprintf(right, sizeof(right), "PASS %d  %s", s_sweep_pass, name);
        else if (s_sweep_pass > 1) snprintf(right, sizeof(right), "PASS %d", s_sweep_pass);
        else if (s_sweep_cursor >= 0) snprintf(right, sizeof(right), "SWEEP %s", name);
        else snprintf(right, sizeof(right), "SWEEPING");
        color = C_TITLE;
        state = UI_SEL;
    } else if (s_sweep_done && s_sweep_found > 0) {
        char ch[12];
        shell_channel_text(ch, sizeof(ch));
        snprintf(right, sizeof(right), "BEST %s", ch);
        color = C_ACCENT;
        state = UI_LIVE;
    } else if (s_sweep_done) {
        snprintf(right, sizeof(right), "NO VIDEO  TAP: AGAIN");
        color = C_RED;
        state = UI_ALERT;
    } else {
        snprintf(right, sizeof(right), "TAP: SWEEP");
        color = C_CYAN;
        state = UI_NORMAL;
    }
    /* the sweep button (the whole header row is its touch area), right of the title and ending
     * where a header's words end (UI_SAFE_X in), its top-right corner along the panel's curve */
    const int bx = 140, bw = LCD_W - UI_SAFE_X - bx, bh = UI_HDR_H;
    block_at(&c, bx, 0, bw, bh, state, true, bx, 0);
    uc_text_c(&c, bx, bw, (bh - 10) / 2, right, ui_fit(right, bw - 8, 2), color);
    shell_lcd_draw(0, 0, LCD_W, MAP_Y0, buf);
}

static void map_draw_labels(void)
{
    static const char k_bands[] = "RABEFL";
    static uint16_t *buf = shell_px_alloc(MAP_LABEL_W * MAP_CELL_H);
    if (!buf) return;
    ui_canvas_t c = { buf, MAP_LABEL_W, MAP_CELL_H };
    for (int b = 0; b < 6; ++b) {
        char s[2] = { k_bands[b], 0 };
        uc_fill(&c, 0, 0, MAP_LABEL_W, MAP_CELL_H, C_BLACK);
        uc_text_c(&c, 0, MAP_LABEL_W, (MAP_CELL_H - 15) / 2, s, 3, C_ACCENT);
        shell_lcd_draw(MAP_X0, MAP_Y0 + b * MAP_CELL_H, MAP_LABEL_W, MAP_CELL_H, buf);
    }
}

static void map_redraw(void)
{
    /* only the strips the header, labels and cells leave: no full clear */
    const int right = MAP_CELLS_X + 8 * MAP_CELL_W, bottom = MAP_Y0 + 6 * MAP_CELL_H;
    shell_lcd_fill(0, MAP_Y0, MAP_X0, UI_BODY_H - MAP_Y0, C_BLACK);
    shell_lcd_fill(right, MAP_Y0, LCD_W - right, UI_BODY_H - MAP_Y0, C_BLACK);
    if (bottom < UI_BODY_H) shell_lcd_fill(0, bottom, LCD_W, UI_BODY_H - bottom, C_BLACK);
    map_draw_title();
    map_draw_labels();
    for (int i = 0; i < CHANNELS; ++i) map_draw_cell(i);
}

static void sweep_start(void)
{
    s_hopOnOpen = false;
    for (int i = 0; i < CHANNELS; ++i) {
        s_map[i].visited = false;
        if (s_map[i].state != CH_UNTUNABLE) s_map[i].state = CH_UNKNOWN;
        s_map[i].power = 0;
    }
    shell_link_command(LINK_CMD_SURVEY, 0);
    s_sweep_wanted = true;
    s_sweep_wanted_ms = s_sweep_sent_ms = millis();
    s_sweep_done = false;
    s_sweep_found = 0;
    s_sweep_cursor = -1;
    s_sweep_first = -1;
    s_sweep_pass = 1;
    s_map_return_at = 0;
    if (s_view == VIEW_MAP) map_redraw();
}

static void view_live(void)
{
    if (s_sweeping || s_sweep_wanted) {
        shell_link_command(LINK_CMD_SCAN_STOP, 0);  /* back to the channel the sweep started on */
        s_sweeping = false;
        s_sweep_wanted = false;
    }
    s_view = VIEW_LIVE;
    s_map_return_at = 0;
    s_card_shown = false;
    redraw_live();
}

static void view_map(bool sweep)
{
    s_view = VIEW_MAP;
    s_map_touched = false;
    if (sweep) sweep_start();
    else map_redraw();
}

/* The sweep reported a channel: update its cell, move the cursor. */
static void map_on_probe(int idx)
{
    if (s_sweep_first < 0) s_sweep_first = idx;
    else if (idx == s_sweep_first) {                             /* back at the first channel: a new pass */
        bool redraw = false;
        for (int i = 0; i < CHANNELS; ++i) {
            if (!s_map[i].visited && s_map[i].state != CH_UNTUNABLE) {
                s_map[i].state = CH_UNTUNABLE;
                redraw = true;
            }
            s_map[i].visited = false;
        }
        s_sweep_found = 0;
        s_sweep_pass++;
        if (redraw && s_view == VIEW_MAP)
            for (int i = 0; i < CHANNELS; ++i)
                if (s_map[i].state == CH_UNTUNABLE) map_draw_cell(i);
    }
    ch_cell_t *c = &s_map[idx];
    uint8_t e = shell_info[LINK_INFO_ERROR];
    c->visited = true;
    c->power = shell_info[LINK_INFO_POWER];
    c->state = e == LINK_E_NONE ? CH_SYNC : e == LINK_E_OFF_CARRIER ? CH_NEIGHBOUR : CH_QUIET;
    if (c->state == CH_SYNC) s_sweep_found++;
    int prev = s_sweep_cursor;
    s_sweep_cursor = idx;
    if (s_view != VIEW_MAP) return;
    if (prev >= 0 && prev != idx) map_draw_cell(prev);
    map_draw_cell(idx);
    map_draw_title();
}

/* The sweep ended: channels it never reached are ones the receiver cannot
 * tune. */
static void map_on_sweep_end(bool found)
{
    s_sweeping = false;
    s_sweep_done = true;
    for (int i = 0; i < CHANNELS; ++i)
        if (!s_map[i].visited) s_map[i].state = CH_UNTUNABLE;
    if (s_view == VIEW_MAP) {
        map_redraw();
        if (found && !s_map_touched) s_map_return_at = millis() + MAP_RETURN_MS;
    }
}

/* ------------------------------------------------------------- actions */
static void mode_next(void)
{
    uint8_t mode = (uint8_t)((shell_picture_mode() + 1u) % LINK_MODE_COUNT);
    shell_link_command(LINK_CMD_MODE, mode);
    shell_toast(mode == LINK_MODE_AUTO ? "AUTO: FASTEST" : mode == LINK_MODE_FINE ? "FINE: BEST" : "RAW: 8 BIT",
                C_ACCENT, 1500);
}

static void hop_toggle(void)
{
    s_hopOnOpen = false;
    if (s_hopping || s_hop_wanted) {
        shell_link_command(LINK_CMD_SCAN_STOP, 0);  /* stays on the channel on screen */
        s_hop_wanted = false;
        shell_toast("HOP STOPPED", C_TITLE, 1500);
        return;
    }
    shell_link_command(LINK_CMD_HOP, 0);
    s_hop_wanted = true;
    s_hop_wanted_ms = s_hop_sent_ms = millis();
    shell_toast(shell_have_info ? "HOP" : "HOP QUEUED", C_CYAN, 650);
}

static void smoothing_toggle(void)
{
    bool on = !(shell_have_info && (shell_info[LINK_INFO_FLAGS] & LINK_F_SMOOTHING));
    shell_link_command(LINK_CMD_SMOOTHING, on ? 1 : 0);
    shell_toast(on ? "SMOOTHING ON" : "SMOOTHING OFF", C_ACCENT, 1500);
}

/* A tap on the map: a channel cell tunes it and goes back to the picture. */
static void map_tap(int x, int y)
{
    if (y < MAP_Y0) {
        sweep_start();
        return;
    }
    if (x < MAP_CELLS_X) return;
    int col = (x - MAP_CELLS_X) / MAP_CELL_W, row = (y - MAP_Y0) / MAP_CELL_H;
    if (col > 7 || row > 5) return;
    int idx = row * 8 + col;
    if (s_map[idx].state == CH_UNTUNABLE) return;
    shell_link_command(LINK_CMD_CHANNEL_SET, (uint8_t)idx);
    char name[3], msg[20];
    link_channel_name((uint8_t)idx, name);
    snprintf(msg, sizeof(msg), "%s %u", name, shell_channel_nominal_mhz(idx));
    shell_toast(msg, C_CYAN, 2000);
    s_sweeping = false;
    view_live();
}

/* -------------------------------------------------------------- app face */
/* One INFO from the receiver: sweep/hop tracking, lock chirp. */
static void video_on_info(void)
{
    if (s_view == VIEW_LIVE && shell_info[LINK_INFO_CHANNEL] != s_shown_channel) draw_channel_block();
#if SERIAL_STATUS
    {
        static int prev_video = -1;
        int video = shell_info[LINK_INFO_ROWS] > 0;
        if (video != prev_video && !(shell_info[LINK_INFO_FLAGS] & LINK_F_SCANNING)) {
            char name[3];
            link_channel_name(shell_info[LINK_INFO_CHANNEL], name);
            Serial.printf("[VIDEO] %s on %s %u: rows %u err %s power %u clip %u%% gain %u nosync %u late %u jitter %u ns\n",
                          video ? "UP" : "DOWN", name, shell_info_mhz(), shell_info[LINK_INFO_ROWS],
                          shell_error_text(shell_info[LINK_INFO_ERROR]), shell_info[LINK_INFO_POWER],
                          shell_info[LINK_INFO_CLIP], shell_info[LINK_INFO_GAIN],
                          shell_info[LINK_INFO_NOSYNC], shell_info[LINK_INFO_LATE],
                          4u * shell_info[LINK_INFO_JITTER]);
            prev_video = video;
        }
    }
#endif

    bool hop = (shell_info[LINK_INFO_FLAGS] & LINK_F_SCANNING) && (shell_info[LINK_INFO_FLAGS] & LINK_F_HOP);
    if (hop) {
        s_hopping = true;
        s_hop_wanted = false;
    } else {
        s_hopping = false;
        /* asked while the receiver was still starting (FPV just opened): the request went to a chip
         * restarting. Again while it talks, until it hops; let go only after ASK_GIVE_UP_MS */
        if (s_hop_wanted && age_ms(millis(), s_hop_wanted_ms) > ASK_GIVE_UP_MS) s_hop_wanted = false;
        else if (s_hop_wanted && (s_locks.previous < 0 || age_ms(millis(), s_hop_sent_ms) >= ASK_AGAIN_MS)) {
            shell_link_command(LINK_CMD_HOP, 0);
            s_hop_sent_ms = millis();
        }
    }
    bool survey = (shell_info[LINK_INFO_FLAGS] & LINK_F_SCANNING) && (shell_info[LINK_INFO_FLAGS] & LINK_F_SURVEY);
    bool was_sweeping = s_sweeping;
    if (survey) {
        s_sweeping = true;
        s_sweep_wanted = false;
        if (shell_info[LINK_INFO_CHANNEL] < CHANNELS) map_on_probe(shell_info[LINK_INFO_CHANNEL]);
    } else if (s_sweep_wanted && age_ms(millis(), s_sweep_wanted_ms) > ASK_GIVE_UP_MS) {
        s_sweep_wanted = false;                     /* the receiver did not take the request */
    } else if (s_sweep_wanted && age_ms(millis(), s_sweep_sent_ms) >= ASK_AGAIN_MS) {
        shell_link_command(LINK_CMD_SURVEY, 0);     /* asked while it was still starting: again */
        s_sweep_sent_ms = millis();
    }

    int locks = shell_info[LINK_INFO_LOCKS];
    bool locked = s_locks.update(locks);
    if (s_hopOnOpen) {
        // Wait only for a fresh channel report, never for an idle timer.
        s_hopOnOpen = false;
        if (!locked && !(shell_info[LINK_INFO_FLAGS] & (LINK_F_VIDEO | LINK_F_SCANNING)) &&
            !s_hop_wanted && !s_sweep_wanted && !s_pending_steps && s_view == VIEW_LIVE)
            hop_toggle();
    }
    if (locked) s_hop_wanted = false;               /* a hop that found video between two lines: done, not asked again */
    if (was_sweeping && !survey) map_on_sweep_end(locked);
    if (locked) {
        char ch[16], msg[20];
        shell_channel_text(ch, sizeof(ch));
        snprintf(msg, sizeof(msg), "LOCK %s", ch);
        shell_toast(msg, C_ACCENT, 2500);
        shell_chirp_lock();
    }
}

/* -------------------------------------------------------------- the hunt */
/* The video carrier on the tuned channel, as the proximity beeper reads it (dB from the
 * receiver's power and gain), a reading per INFO packet (about a frame each), a hunt's signal. */
static bool s_hunt;
static uint32_t s_huntInfoMs;

static void hunt_what(char *o, size_t n) { shell_channel_text(o, n); }

static bool hunt_sample(int *dbm)
{
    if (!shell_have_info || shell_info_ms == s_huntInfoMs) return false;
    s_huntInfoMs = shell_info_ms;
    if (shell_info[LINK_INFO_FLAGS] & LINK_F_SCANNING) return false;
    float power = (float)shell_info[LINK_INFO_POWER];
    if (power < 1.0f) return false;
    float level = (62.0f - (float)shell_info[LINK_INFO_GAIN]) + 10.0f * log10f(power / 2.0f);
    int v = (int)lroundf(level - 100.0f);
    *dbm = v >= 0 ? -1 : v < -127 ? -127 : v;
    return true;
}

static const fox_src_t k_hunt_src = { "FPV", hunt_what, hunt_sample };

static void redraw_live(void);
static void hunt_back(void)
{
    s_hunt = false;
    bars_invalidate();
    redraw_live();
}

static void hunt_open(void)
{
    if (s_sweeping || s_sweep_wanted || s_hopping || s_hop_wanted) {   /* the hunt holds the channel */
        shell_link_command(LINK_CMD_SCAN_STOP, 0);
        s_sweeping = s_sweep_wanted = s_hopping = s_hop_wanted = false;
    }
    s_hunt = true;
    s_huntInfoMs = shell_info_ms;
    fox_hunt_open_src(&k_hunt_src, hunt_back);
}

/* C5 co-scan: the C5 runs FPV only while this app is open (c5_coscan.cpp). */
static bool s_open;
// Source the entire camera image before Recon draws its sidebars and buttons.
bool video_glass_frame(uint8_t *fb) {
    if (!s_open || s_hunt || s_view!=VIEW_LIVE || !shell_fb || !shell_last_frame_ms ||
        millis()-shell_last_frame_ms>700 || !(shell_info[LINK_INFO_FLAGS]&LINK_F_VIDEO)) return false;
    static const uint8_t dither[16]={0,8,2,10,12,4,14,6,3,11,1,9,15,7,13,5};
    memset(fb,0,1024);
    for (int y=0;y<64;++y) {
        const uint16_t *row=shell_fb+((2*y+1)*IMG_H/128)*IMG_W;
        for (int x=0;x<128;++x) {
            const int c=(2*x+1)*IMG_W/256;
            int g=((__builtin_bswap16(row[c])>>5)&63)+((__builtin_bswap16(row[c+IMG_W])>>5)&63);
            if (g>4+8*dither[(y%4)*4+x%4]) fb[y/8*128+x]|=1u<<(y%8);
        }
    }
    return true;
}
bool video_app_open(void) { return s_open; }

static void video_enter(void)
{
    s_locks = {};
    if (!shell_have_info || millis()-shell_info_ms>750) {
        shell_have_info=false;
        s_frames_drawn=s_frames_at_status=0;
        s_pending_steps=0;
    }
    if (!s_open) s_hopOnOpen = true;
    s_open = true;
    s_view = VIEW_LIVE;
    s_map_return_at = 0;
    s_card_shown = false;
    redraw_live();
}

static void video_exit(void)
{
    if (s_hunt) {                               /* the hunt is this app's: it ends as the app closes */
        s_hunt = false;
        fox_hunt_close();
    }
    s_open = false;
    /* Settle the receiver on the tuned channel: a scan left running would
     * keep hopping while another app is on screen. */
    if (s_sweeping || s_sweep_wanted || s_hopping || s_hop_wanted)
        shell_link_command(LINK_CMD_SCAN_STOP, 0);
    s_sweeping = s_sweep_wanted = s_hopping = s_hop_wanted = false;
}

static void video_tick(void)
{
    uint32_t now = millis();
    if (s_hop_wanted && now-s_hop_wanted_ms>ASK_GIVE_UP_MS) {
        s_hop_wanted=false;
        shell_toast("HOP TIMED OUT",C_TITLE,1000);
    }
    if (s_hunt) {                               /* the hunt's views, its readings from the INFO packets */
        if (fox_hunt_active()) {
            fox_hunt_service();
            fox_hunt_tick();
            return;
        }
        hunt_back();
    }

    /* A completed frame waits in the shared buffer: show it. */
    if (shell_frame_fresh() && s_view == VIEW_LIVE) draw_frame();

    /* Receiver state changes: sweep cells, hop banner, lock chirp. Every INFO in turn: a pass
     * can bring several, and a survey's channels or a lock would be missed. */
    while (shell_info_fresh()) video_on_info();

    /* Back to the picture a moment after a sweep found video. */
    if (s_view == VIEW_MAP && s_map_return_at && age_ms(now, s_map_return_at) >= 0) view_live();

    if (s_pending_steps != 0 && now - s_t_step >= 60) {
        s_hopOnOpen = s_hop_wanted = false;
        int step = s_pending_steps > 8 ? 8 : s_pending_steps < -8 ? -8 : s_pending_steps;
        shell_link_command(LINK_CMD_CHANNEL_STEP, (uint8_t)(int8_t)step);
        s_pending_steps -= step;
        s_t_step = now;
    }

    /* NO SIGNAL card: when frames stop, and again when the channel or the
     * power changes (at most a few times a second). */
    static uint32_t t_card;
    static int card_power = -1;
    if (s_view == VIEW_LIVE && age_ms(now, shell_last_frame_ms) >= VIDEO_GONE_MS && age_ms(now, t_card) >= 250) {
        int ch = shell_have_info ? shell_info[LINK_INFO_CHANNEL] : -1;
        int pw = shell_have_info ? shell_info[LINK_INFO_POWER] : -1;
        if (!s_card_shown || ch != s_card_channel || pw != card_power) {
            draw_no_signal_card();
            card_power = pw;
            t_card = now;
        }
    }

    if (now - s_t_status >= 1000 && s_view == VIEW_LIVE) draw_status();
}

static bool video_touch(touch_event_t ev, int x, int y)
{
    if (s_hunt) return fox_hunt_touch(ev, x, y);
    if (s_view == VIEW_LIVE) {
        /* Taps on the picture do nothing: a stray touch must never move the
         * receiver off the drone. Channels change with a swipe. */
        if (ev == TOUCH_TAP) {
            if (x < PIC_X && y >= HUNT_Y - 4) {   /* HUNT: while video is locked; the bar's rows under it are its */
                if (video_now(millis())) hunt_open();
                else shell_toast("HUNT: LOCK ON VIDEO FIRST", C_TITLE, 1500);
                return true;
            }
            if (x >= PIC_X && x < PIC_R && (s_hopping || s_hop_wanted)) hop_toggle();   /* tap stops a hop where it is */
        } else if (ev == TOUCH_SWIPE_LEFT) {
            s_pending_steps -= 1;
        } else if (ev == TOUCH_SWIPE_RIGHT) {
            s_pending_steps += 1;
        } else if (ev == TOUCH_HOLD) {
            if (x >= PIC_X && x < PIC_R) hop_toggle();
            else if (x < PIC_X) shell_set_flipped(!shell_flipped());
            else smoothing_toggle();
            s_t_status = 0;                         /* the status bar catches up at once */
        } else {
            return false;
        }
        return true;
    }
    s_map_touched = true;
    s_map_return_at = 0;
    if (ev == TOUCH_TAP) map_tap(x, y);
    else if (ev == TOUCH_HOLD) view_live();
    else return false;
    return true;
}

static bool video_button(int btn, bool long_press)
{
    if (s_hunt) return long_press ? true : fox_hunt_button(btn);
    if (s_view == VIEW_LIVE) {
        if (btn == 0) {
            if (long_press) view_map(true);
            else s_pending_steps += 1;
        } else {
            if (long_press) {
                shell_set_proximity(!shell_proximity());
                shell_toast(shell_proximity() ? "BEEPER ON" : "BEEPER OFF", C_CYAN, 1500);
            } else {
                mode_next();
            }
        }
        return true;
    }
    if (btn == 0 && !long_press) {
        s_map_touched = true;
        sweep_start();
    } else {
        view_live();
    }
    return true;
}

/* FPV keeps its own controls: a held button is its own (the channel map, the beeper),
 * as a hold on the screen is (hop, flip, smoothing) */
/* Back one level: the hunt as it goes back (fox_hunt.h); the channel map to the picture. The picture
 * is FPV's top. */
static bool video_back(void)
{
    if (s_hunt) return fox_hunt_back();
    if (s_view == VIEW_LIVE) return false;
    view_live();
    return true;
}

const App k_app_video = { "FPV", video_enter, video_exit, video_tick, video_touch, video_button, true, false, NULL, video_back };
