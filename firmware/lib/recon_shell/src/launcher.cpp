#include "fpv_lock.h"
/**
 * launcher.cpp - the home screen: the main menu, and the tile pages it opens.
 *
 * After boot: the MAIN menu, one screen of four big tiles:
 *   LIVE      everything at a glance (app_live.cpp)
 *   MODULES   5.8G FPV, MAP, DETECTOR, FOXHUNT, SKY SPY, WARDRIVE, PCAP (every radio: the old
 *             CAPTURE, PCAP and BLE SNIFF in one), AXEOFF
 *             (a mode this image does not carry is left out)
 *   MESH      the mesh app (status, nodes), FLEET and SETTINGS (SETTINGS >
 *             MESH). The relay-only mode (MESH NODE) is not a tile.
 *   SETTINGS  the deep menu (app_settings.cpp): WI-FI, GPS, LOGS, MESH,
 *             PHONE, DISPLAY, SOUND, MODES, DEVICE, RESET, ABOUT
 * MODULES, MESH, SETTINGS and LOGS open pages of 3 x 2 touch tiles. Main
 * menu tiles are always drawn plain, with no line under the title, so
 * nothing looks picked at boot; LIVE says what runs.
 * One accent (the theme's) for every frame and icon. A running tile gets a
 * 2 px frame and a white line under its title; red only for a fresh alert.
 *
 * Back: a double tap anywhere (any screen) or both buttons: the main menu.
 * Swipe down, USR1 long, or swipe right on the first page: one level up
 * (LOGS to SETTINGS, GAMES to its page of MODULES, a section to the main menu). Leaving a module comes
 * back to its page.
 *
 * Paging: swipe left / right. Dots under the tiles show the page.
 * Buttons: USR1 short = open the highlighted (cyan) tile, USR2 short =
 * highlight the next tile (rolls onto the next page), USR2 long = next page.
 *
 * Nothing is redrawn without a reason: a page change redraws the tiles and
 * the dots (no clear, so no flash), a highlight change the two tiles
 * involved, a tile whose state changed (checked twice a second).
 */
#include "launcher.h"
#include "ms_time.h"

#include <Preferences.h>
#include <stdio.h>
#include <string.h>

#include "apps.h"
#include "freedriver.h"
#include "rb_dash.h"
#include "rb_mesh.h"
#include "rb_wardrive.h"
#include "icon_fpv.h"
#include "icon_eye.h"
#include "icon_jar.h"
#include "icon_axe.h"
#include "icon_bear.h"
#include "icon_car.h"
#include "icon_hawk.h"
#include "icon_motion.h"
#include "icon_spider.h"
#include "icon_squirrel.h"
#include "icon_raccoon.h"
#include "icon_skull.h"
#include "icon_pin.h"
#include "icon_owl.h"
#include "icon_chip.h"
#include "icon_yagis.h"
#include "icon_prop.h"
#include "icon_skull_big.h"
#include "icon_gamepad.h"
#if defined(RB_DOOM) && RB_DOOM
#include "icon_doom.h"
#if defined(RB_WOLF) && RB_WOLF
#include "icon_wolf.h"
#endif
#if defined(RB_QUAKE) && RB_QUAKE
#include "icon_quake.h"
#endif
#endif
#include "offensive.h"
#include "sd_log.h"
#include "rb_mcp.h"
#include "rb_ble.h"
#include "rb_gps.h"
#include "c5_coscan.h"
#include "sdr_link.h"
#include "rb_capture.h"
#include "ui_bar.h"
#include "ui_kit.h"

/* What a tile is: an app, a view of the dashboard, a Unified Blue mode, or
 * (on the main menu) a section. */
enum { T_NONE, T_APP, T_DASH, T_MODE, T_STATS, T_WD, T_SEC, T_PLUTO };
extern bool plutoAvailable();
extern const char *cardputerLink();
extern void plutoOpen();
typedef struct { uint8_t kind; int8_t idx; } entry_t;

/* The sections: the main menu, and the tile pages it opens. */
enum { SEC_MAIN, SEC_MODULES, SEC_SETTINGS, SEC_LOGS, SEC_GAMES };   /* MESH is one module now (app_mesh.cpp), no page of tiles */
static const entry_t k_main[] = {
    { T_APP, APP_IDX_live }, { T_SEC, SEC_MODULES }, { T_APP, APP_IDX_mesh }, { T_APP, APP_IDX_settings },
};
static const entry_t k_settings[] = { { T_APP, APP_IDX_settings }, { T_SEC, SEC_LOGS }, { T_APP, APP_IDX_about } };
/* GAMES, a tile in MODULES, in this order: a game's app goes here, not in k_modules. An image with none has no tile. */
static const entry_t k_games[] = {
#if defined(RB_DOOM) && RB_DOOM
    { T_APP, APP_IDX_doom },          /* DOOM (app_doom.cpp) */
#endif
#if defined(RB_WOLF) && RB_WOLF
    { T_APP, APP_IDX_wolf },          /* Wolfenstein 3D (the same) */
#endif
#if defined(RB_QUAKE) && RB_QUAKE
    { T_APP, APP_IDX_quake },         /* Quake 2 (the same) */
#endif
    { T_NONE, 0 },                    /* the end */
};
#define GAMES ((int)(sizeof k_games / sizeof k_games[0]) - 1)
/* Where back goes from a section: LOGS sits under SETTINGS, GAMES in MODULES, the rest under the main menu. */
static int sec_parent(int sec) { return sec == SEC_LOGS ? SEC_SETTINGS : sec == SEC_GAMES ? SEC_MODULES : SEC_MAIN; }
static const entry_t k_logs[] = {
    { T_DASH, DV_ALERTS }, { T_DASH, DV_DEVICES }, { T_DASH, DV_DRONES }, { T_STATS, 0 },
};
#define NA(a) ((int)(sizeof(a) / sizeof(a[0])))

/* MODULES, in this order: the firmware and the tools. A mode
 * this image does not carry is left out (id: its registry id). */
static const struct { uint8_t kind; int8_t idx; const char *id; } k_modules[] = {
    { T_APP, APP_IDX_video, NULL },   { T_DASH, DV_MAP, NULL },          { T_MODE, 0, "detector" },
    { T_MODE, 0, "foxhunter" },        { T_MODE, 0, "skyspy" },            { T_WD, 0, NULL },
    { T_APP, APP_IDX_capture, NULL }, { T_APP, APP_IDX_sdr, NULL },       { T_APP, APP_IDX_mic, NULL },
    { T_APP, APP_IDX_sensors, NULL },
    { T_MODE, 0, "axeoff" },
    { T_APP, APP_IDX_siggen, NULL },  /* after the rest: no tile before it moves */
    { T_APP, APP_IDX_talk, NULL },    /* TALK: after SIGGEN, for the same reason */
    { T_APP, APP_IDX_presence, NULL },   /* PRESENCE: the mesh's radars (app_presence.cpp), after TALK */
    { T_APP, APP_IDX_flashlight, NULL }, /* FLASHLIGHT: the back light (app_flashlight.cpp), after PRESENCE */
    { T_APP, APP_IDX_freedriver, NULL },   /* FREEDRIVER: open networks that reach the internet (app_freedriver.cpp), after FLASHLIGHT */
    { T_SEC, SEC_GAMES, NULL },       /* GAMES: k_games' tiles, after FREEDRIVER */
    { T_APP, APP_IDX_ai, NULL },
    { T_APP, APP_IDX_cell, NULL },
    { T_APP, APP_IDX_cardputer, NULL },
    { T_PLUTO, 0, NULL },
    { T_APP, APP_IDX_offensive, NULL },   /* last, once SETTINGS > CODE has unlocked it (app_offensive.cpp) */
};

static int mode_index(const char *id)
{
    for (int i = 0; i < blue_mode_count(); ++i)
        if (!strcmp(blue_mode_id(i), id)) return i;
    return -1;
}

/* The i-th MODULES entry this image has; false past the end. */
static bool module_at(int i, entry_t *e)
{
    for (auto &m : k_modules) {
        if (m.kind==T_APP && m.idx==APP_IDX_cardputer && !cardputerLink()) continue;
        if (m.kind == T_PLUTO && !plutoAvailable()) continue;
        int idx = m.idx;
        if (m.kind == T_MODE && (idx = mode_index(m.id)) < 0) continue;
        if (m.kind == T_SEC && m.idx == SEC_GAMES && !GAMES) continue;
        if (m.kind == T_APP && m.idx == APP_IDX_ai && !rb_mcp_on()) continue;   /* AI: only while MCP is on */
        if (m.kind == T_APP && m.idx == APP_IDX_offensive && !offensive_unlocked()) continue;   /* only once unlocked */
        if (i-- == 0) {
            *e = { m.kind, (int8_t)idx };
            return true;
        }
    }
    return false;
}

static int module_count(void)
{
    entry_t e;
    int n = 0;
    while (module_at(n, &e)) n++;
    return n;
}

/* The main menu: 2 x 2 wide tiles in the same rows as the pages' 3 x 2, the gap between
 * the columns the same as between the rows, the same margin either side (154 + 4 + 154,
 * 4 px each side: the two top corners then follow the panel's curve alike). */
#define MM_COLS 2
#define MM_GX   LT_GY
#define MM_W    ((LCD_W - 2 * LT_EDGE - MM_GX) / 2)    /* 154 */

#define ARM_MS 4000                /* an armed mode tile waits this long */

static int s_sec = SEC_MAIN;       /* where the launcher is: the main menu or a section */
static int s_page;                 /* page in the section */
static int s_fromPage;             /* MODULES' page with the GAMES tile that was opened: back goes there */
static int s_sel = -1;             /* highlighted slot on this page; -1 none until a button is used */
static int s_armed = -1;           /* mode waiting for its confirming tap */
static uint32_t s_armed_ms;
static uint32_t s_status_ms;

/* ------------------------------------------------------------ pages */
static bool at_main(void) { return s_sec == SEC_MAIN; }
static int cols(void) { return at_main() ? MM_COLS : LT_COLS; }
static int per_page(void) { return cols() * LT_ROWS; }
static int tile_w(void) { return at_main() ? MM_W : LT_W; }
static int gap_x(void) { return at_main() ? MM_GX : LT_GX; }
/* The tiles centred across the screen: the same margin left and right (4 px on the main
 * menu, 5 on the 3 x 2 pages). */
static int x0(void) { return (LCD_W - cols() * tile_w() - (cols() - 1) * gap_x()) / 2; }

static int tile_count(void)
{
    switch (s_sec) {
    case SEC_MAIN: return NA(k_main);
    case SEC_MODULES: return module_count();
    case SEC_SETTINGS: return NA(k_settings);
    case SEC_GAMES: return GAMES;
    default: return NA(k_logs);
    }
}

int launcher_pages(void) { return (tile_count() + per_page() - 1) / per_page(); }

/* What sits in a slot: kind, and the app, view, mode or section index. */
static int slot_kind(int page, int slot, int *idx)
{
    if (slot < 0 || slot >= per_page() || page < 0) return T_NONE;
    int i = page * per_page() + slot;
    if (i >= tile_count()) return T_NONE;
    entry_t e;
    switch (s_sec) {
    case SEC_MAIN: e = k_main[i]; break;
    case SEC_MODULES:
        if (!module_at(i, &e)) return T_NONE;
        break;
    case SEC_SETTINGS: e = k_settings[i]; break;
    case SEC_GAMES: e = k_games[i]; break;
    default: e = k_logs[i]; break;
    }
    *idx = e.idx;
    return e.kind;
}

static void slot_rect(int slot, int *x, int *y)
{
    *x = x0() + (slot % cols()) * (tile_w() + gap_x());
    *y = LT_Y0 + (slot / cols()) * (LT_H + LT_GY);
}

/* Forgiving: anywhere on the screen counts, a gap or the bottom goes to the
 * nearest tile, the edge strips are arrows only when there is a page that way. */
int launcher_hit(int x, int y)
{
    /* No tap paging: the touch never reports closer than ~11 px to the
     * curved edges, so the arrow strips caught taps meant for the outer
     * tiles and turned the page instead. Swipe or USR to page. */
    int col = (x - x0() + gap_x() / 2) / (tile_w() + gap_x());
    if (col < 0) col = 0;
    if (col >= cols()) col = cols() - 1;
    int row = y < LT_Y0 + LT_H + LT_GY / 2 ? 0 : 1;
    int slot = row * cols() + col, idx;
    return slot_kind(s_page, slot, &idx) != T_NONE ? slot : LT_HIT_NONE;
}

/* ------------------------------------------------- drawing primitives */
/* ui_kit's canvas, under the short names this file grew up with. */
typedef ui_canvas_t canvas_t;
#define c_fill  uc_fill
#define c_line  uc_line
#define c_ring  uc_ring
static void c_frame(canvas_t *c, int t, uint16_t col) { uc_frame(c, 0, 0, c->w, c->h, t, col); }
static void c_text_c(canvas_t *c, int y, const char *t, int s, uint16_t col) { uc_text_c(c, 0, c->w, y, t, s, col); }

/* ---------------------------------------------------------------- icons */
enum {
    I_NONE, I_VIDEO, I_STATS, I_MESH, I_BLE, I_SETTINGS, I_ABOUT, I_ALERT, I_DEVICES, I_DRONE, I_FLEET,
    I_MAP, I_DETECT, I_FOX, I_WAVE, I_SHIELD, I_WD, I_GRID, I_PULSE, I_SKULL, I_EAGLE, I_JAR, I_SENSOR, I_CHIP,
    I_SDR, I_CARDPUTER, I_PLUTO, I_CELL,
    I_ROTOR,
    I_OFFENSIVE,
    I_SIGGEN,
    I_TALK,
    I_PRESENCE,
    I_TORCH,
    I_FREEDRIVER,
    I_DOOM,
    I_WOLF,
    I_QUAKE,
    I_GAMES,
};

static int mode_icon(const char *id)
{
    static const struct { const char *id; int icon; } k[] = {
        { "detector", I_DETECT }, { "foxhunter", I_FOX }, { "pcap", I_WAVE },
        { "skyspy", I_EAGLE },    { "blesniff", I_BLE },  { "axeoff", I_SHIELD },    { "mesh", I_MESH },
    };
    for (auto &e : k)
        if (!strcmp(id, e.id)) return e.icon;
    return I_BLE;
}

static int entry_icon(int kind, int idx)
{
    if (kind == T_SEC) return idx == SEC_MODULES ? I_GRID : idx == SEC_SETTINGS ? I_SETTINGS : idx == SEC_GAMES ? I_GAMES : I_ALERT;
    if (kind == T_STATS) return I_STATS;
    if (kind == T_WD) return I_WD;
    if (kind == T_MODE) return mode_icon(blue_mode_id(idx));
    if (kind == T_DASH) {
        switch (idx) {
            case DV_ALERTS: return I_ALERT;
            case DV_DEVICES: return I_DEVICES;
            case DV_DRONES: return I_DRONE;
            case DV_FLEET: return I_FLEET;
            case DV_MAP: return I_MAP;
        }
        return I_STATS;
    }
    if (idx == APP_IDX_video) return I_VIDEO;
    if (idx == APP_IDX_live) return I_PULSE;
    if (idx == APP_IDX_capture) return I_JAR;
    if (idx == APP_IDX_sensors) return I_SENSOR;
    if (idx == APP_IDX_cardputer) return I_CARDPUTER;
    if (idx == APP_IDX_cell) return I_CELL;
    if (idx == APP_IDX_sdr) return I_SDR;
    if (idx == APP_IDX_mic) return I_ROTOR;
    if (idx == APP_IDX_ai) return I_CHIP;
    if (idx == APP_IDX_offensive) return I_OFFENSIVE;
    if (idx == APP_IDX_siggen) return I_SIGGEN;
    if (idx == APP_IDX_talk) return I_TALK;
    if (idx == APP_IDX_presence) return I_PRESENCE;
    if (idx == APP_IDX_flashlight) return I_TORCH;
    if (idx == APP_IDX_freedriver) return I_FREEDRIVER;
#if defined(RB_DOOM) && RB_DOOM
    if (idx == APP_IDX_doom) return I_DOOM;
#endif
#if defined(RB_WOLF) && RB_WOLF
    if (idx == APP_IDX_wolf) return I_WOLF;
#endif
#if defined(RB_QUAKE) && RB_QUAKE
    if (idx == APP_IDX_quake) return I_QUAKE;
#endif
    if (idx == APP_IDX_mesh) return I_SKULL;    /* the main menu's MESH: the module, its fleet in it */
    if (idx == APP_IDX_settings) return I_SETTINGS;
    if (idx == APP_IDX_about) return I_ABOUT;
    return I_BLE;
}

/* A 4-bit alpha mask (sw x sh, art/make_icons.py stores them large and cropped to the
 * ink) scaled to fit bw x bh with its shape kept, area-averaged so its edges stay smooth,
 * centred on cx and in rows y0 .. y0 + bh - 1, tinted col over bg (RGB565, panel order). */
static void icon_fit(canvas_t *c, const uint8_t *m, int sw, int sh, int cx, int y0, int bw, int bh, uint16_t col,
                     uint16_t bg)
{
    if (sw < 1 || sh < 1 || bw < 1 || bh < 1) return;
    float k = (float)bw / sw < (float)bh / sh ? (float)bw / sw : (float)bh / sh;
    if (k > 1.0f) k = 1.0f;                  /* never above the stored size: no blocky upscale */
    int tw = (int)(sw * k + 0.5f), th = (int)(sh * k + 0.5f);
    if (tw < 1 || th < 1) return;
    float fx = (float)sw / tw, fy = (float)sh / th;   /* source pixels per drawn pixel (>= 1) */
    auto un = [](uint16_t v) { return (uint16_t)(v >> 8 | v << 8); };
    uint16_t f = un(col), b = un(bg);
    int fr = f >> 11, fg = f >> 5 & 63, fb = f & 31, br = b >> 11, bgg = b >> 5 & 63, bb = b & 31;
    int x0 = cx - tw / 2, ty0 = y0 + (bh - th) / 2;
    for (int y = 0; y < th; ++y) {
        float sy0 = y * fy, sy1 = sy0 + fy;
        for (int x = 0; x < tw; ++x) {
            float sx0 = x * fx, sx1 = sx0 + fx, acc = 0;
            for (int yy = (int)sy0; yy < sh && yy < sy1; ++yy) {
                float wy = (sy1 < yy + 1 ? sy1 : yy + 1) - (sy0 > yy ? sy0 : yy);
                for (int xx = (int)sx0; xx < sw && xx < sx1; ++xx) {
                    float wx = (sx1 < xx + 1 ? sx1 : xx + 1) - (sx0 > xx ? sx0 : xx);
                    acc += wx * wy * m[yy * sw + xx];
                }
            }
            int a = (int)(acc / (fx * fy) * 16.0f / 15.0f + 0.5f);   /* 0..16 */
            int px = x0 + x, py = ty0 + y;
            if (a <= 0 || px < 0 || py < 0 || px >= c->w || py >= c->h) continue;
            if (a > 16) a = 16;
            uint16_t v = (uint16_t)(((br + (fr - br) * a / 16) << 11) | ((bgg + (fg - bgg) * a / 16) << 5) | (bb + (fb - bb) * a / 16));
            c->px[py * c->w + px] = un(v);
        }
    }
}

/* An icon in the box bw x bh whose top row is y0, centred on cx: the board's art fills the
 * box top to bottom (or side to side, whichever it meets first); a drawn icon (about
 * 30 x 24, 2 px strokes) sits in the box's middle. */
static void icon_draw(canvas_t *c, int icon, int cx, int y0, int bw, int bh, uint16_t col, uint16_t bg)
{
    int cy = y0 + bh / 2;
    /* the board's art (art/make_icons.py) in place of the drawn icons */
    static const struct { int icon; const uint8_t *m; int w, h; } art[] = {
        { I_SETTINGS, k_icon_bear, ICON_BEAR_W, ICON_BEAR_H },           /* SETTINGS */
        { I_DETECT, k_icon_spider, ICON_SPIDER_W, ICON_SPIDER_H },       /* DETECTOR: it feels the web */
        { I_EAGLE, k_icon_hawk, ICON_HAWK_W, ICON_HAWK_H },              /* SKY SPY: the eagle */
        { I_FOX, k_icon_raccoon, ICON_RACCOON_W, ICON_RACCOON_H },       /* FOXHUNT: the raccoon sniffs it out */
        { I_WD, k_icon_squirrel, ICON_SQUIRREL_W, ICON_SQUIRREL_H },     /* WARDRIVE: gathers it all */
        { I_SHIELD, k_icon_axe, ICON_AXE_W, ICON_AXE_H },                /* AXEOFF */
        { I_OFFENSIVE, k_icon_skull_big, ICON_SKULL_BIG_W, ICON_SKULL_BIG_H },   /* OFFENSIVE: the mushroom skull, big */
        { I_SDR, k_icon_yagis, ICON_YAGIS_W, ICON_YAGIS_H },             /* SDR: two of the board's yagis in an X, meeting in the middle */
        { I_ROTOR, k_icon_prop, ICON_PROP_W, ICON_PROP_H },              /* ROTOR MIC: a drone's prop */
        { I_PRESENCE, k_icon_motion, ICON_MOTION_W, ICON_MOTION_H },     /* PRESENCE: a motion tracker's screen, the radars being motion sensors */
        { I_FREEDRIVER, k_icon_car, ICON_CAR_W, ICON_CAR_H },            /* FREEDRIVER: the car, the same one the app's maps have */
        { I_GAMES, k_icon_gamepad, ICON_GAMEPAD_W, ICON_GAMEPAD_H },     /* GAMES: a gamepad */
#if defined(RB_DOOM) && RB_DOOM
        { I_DOOM, k_icon_doom, ICON_DOOM_W, ICON_DOOM_H },               /* DOOM: its logo, the upper half cut out */
#endif
#if defined(RB_WOLF) && RB_WOLF
        { I_WOLF, k_icon_wolf, ICON_WOLF_W, ICON_WOLF_H },               /* Wolfenstein 3D: the game's own sign, on two lines */
#endif
#if defined(RB_QUAKE) && RB_QUAKE
        { I_QUAKE, k_icon_quake, ICON_QUAKE_W, ICON_QUAKE_H },           /* Quake 2: the sign, and a 2 cut the same way */
#endif
    };
    for (auto &a : art)
        if (a.icon == icon) { icon_fit(c, a.m, a.w, a.h, cx, y0, bw, bh, col, bg); return; }
    switch (icon) {
    case I_VIDEO:                               /* the FPV board's silkscreen drone */
        icon_fit(c, k_icon_fpv, ICON_FPV_W, ICON_FPV_H, cx, y0, bw, bh, col, bg);
        break;
    case I_CELL: {
        for (int r : {8, 13}) c_ring(c, cx, cy-4, r, 2, col);
        c_fill(c, cx-6, cy-18, 13, 29, bg);
        c_ring(c, cx, cy-4, 3, -1, col);
        for (int d : {-1, 1}) c_line(c, cx, cy-4, cx+d*7, cy+13, 2, col);
        c_line(c, cx-4, cy+7, cx+4, cy+7, 2, col);
        break;
    }
    case I_CARDPUTER:
        c_fill(c,cx-18,cy-13,37,27,col);
        c_fill(c,cx-16,cy-11,33,23,bg);
        c_fill(c,cx-13,cy-9,20,8,col);
        c_fill(c,cx+10,cy-8,4,5,col);
        for (int y=1;y<10;y+=4) for (int x=-13;x<=13;x+=5) c_fill(c,cx+x,cy+y,3,2,col);
        break;
    case I_PLUTO: {
        c_ring(c,cx,cy,10,2,col);
        c_line(c,cx-17,cy+7,cx+17,cy-7,2,col);
        c_ring(c,cx+12,cy-10,3,-1,col);
        break;
    }
    case I_STATS: {                             /* bar chart */
        static const int k_h[4] = { 8, 15, 11, 20 };
        for (int i = 0; i < 4; ++i) c_fill(c, cx - 14 + i * 8, cy + 10 - k_h[i], 5, k_h[i], col);
        c_fill(c, cx - 16, cy + 11, 32, 2, col);
        break;
    }
    case I_MESH: {                              /* three linked nodes */
        int ax = cx, ay = cy - 9, bx = cx - 13, by = cy + 8, dx = cx + 13, dy = cy + 8;
        c_line(c, ax, ay, bx, by, 2, col);
        c_line(c, bx, by, dx, dy, 2, col);
        c_line(c, dx, dy, ax, ay, 2, col);
        c_ring(c, ax, ay, 4, -1, col);
        c_ring(c, bx, by, 4, -1, col);
        c_ring(c, dx, dy, 4, -1, col);
        break;
    }
    case I_BLE:                                 /* the Bluetooth rune */
        c_line(c, cx - 1, cy - 11, cx - 1, cy + 11, 2, col);
        c_line(c, cx - 1, cy - 11, cx + 6, cy - 5, 2, col);
        c_line(c, cx + 6, cy - 5, cx - 8, cy + 6, 2, col);
        c_line(c, cx - 1, cy + 11, cx + 6, cy + 5, 2, col);
        c_line(c, cx + 6, cy + 5, cx - 8, cy - 6, 2, col);
        break;
    case I_SETTINGS: {                          /* three sliders */
        static const int k_k[3] = { -6, 6, -1 };
        for (int i = 0; i < 3; ++i) {
            int y = cy - 8 + i * 8;
            c_fill(c, cx - 14, y - 1, 28, 2, col);
            c_fill(c, cx + k_k[i] - 3, y - 4, 7, 8, bg);
            c_fill(c, cx + k_k[i] - 2, y - 3, 5, 6, col);
        }
        break;
    }
    case I_ABOUT:                               /* (i) */
        c_ring(c, cx, cy, 11, 9, col);
        c_fill(c, cx - 1, cy - 6, 3, 3, col);
        c_fill(c, cx - 1, cy - 1, 3, 8, col);
        break;
    case I_ALERT:                               /* a warning triangle */
        c_line(c, cx, cy - 11, cx - 13, cy + 10, 2, col);
        c_line(c, cx, cy - 11, cx + 13, cy + 10, 2, col);
        c_line(c, cx - 13, cy + 10, cx + 13, cy + 10, 2, col);
        c_fill(c, cx - 1, cy - 4, 3, 8, col);
        c_fill(c, cx - 1, cy + 6, 3, 2, col);
        break;
    case I_DEVICES:                             /* a phone, heard */
        c_ring(c, cx + 2, cy, 8, 6, col);
        c_ring(c, cx + 2, cy, 14, 12, col);
        c_fill(c, cx - 14, cy - 15, 15, 30, bg);            /* only the arcs' right halves */
        c_line(c, cx - 12, cy - 11, cx - 3, cy - 11, 2, col);
        c_line(c, cx - 12, cy + 11, cx - 3, cy + 11, 2, col);
        c_line(c, cx - 12, cy - 11, cx - 12, cy + 11, 2, col);
        c_line(c, cx - 3, cy - 11, cx - 3, cy + 11, 2, col);
        c_fill(c, cx - 8, cy + 6, 3, 2, col);
        break;
    case I_DRONE:                               /* a quad: X arms, four rotors */
        c_line(c, cx - 9, cy - 7, cx + 9, cy + 7, 2, col);
        c_line(c, cx - 9, cy + 7, cx + 9, cy - 7, 2, col);
        c_ring(c, cx - 10, cy - 8, 4, 2, col);
        c_ring(c, cx + 10, cy - 8, 4, 2, col);
        c_ring(c, cx - 10, cy + 8, 4, 2, col);
        c_ring(c, cx + 10, cy + 8, 4, 2, col);
        c_fill(c, cx - 2, cy - 2, 5, 5, col);
        break;
    case I_FLEET:                               /* a roster: dots and rows */
        for (int i = 0; i < 3; ++i) {
            int y = cy - 8 + i * 8;
            c_ring(c, cx - 11, y, 2, -1, col);
            c_fill(c, cx - 6, y - 1, 20, 2, col);
        }
        break;
    case I_WD:                                  /* a car's signal: Wi-Fi arcs over a pin */
        c_ring(c, cx, cy + 6, 3, -1, col);
        c_ring(c, cx, cy + 6, 10, 8, col);
        c_ring(c, cx, cy + 6, 17, 15, col);
        c_fill(c, cx - 18, cy + 7, 36, 12, bg);     /* only the upper halves */
        c_ring(c, cx, cy + 6, 3, -1, col);
        break;
    case I_MAP:                                 /* a map pin, solid like the board's animals */
        icon_fit(c, k_icon_pin, ICON_PIN_W, ICON_PIN_H, cx, y0, bw, bh, col, bg);
        break;
    case I_DETECT:                              /* a source and its waves (inside the 24 px band) */
        c_ring(c, cx - 7, cy, 3, -1, col);
        c_ring(c, cx - 7, cy, 8, 6, col);
        c_ring(c, cx - 7, cy, 13, 11, col);
        c_fill(c, cx - 22, cy - 14, 15, 28, bg);
        c_ring(c, cx - 7, cy, 3, -1, col);
        break;
    case I_SKULL:                               /* the mesh: the board's mushroom skull, no antenna */
        icon_fit(c, k_icon_skull, ICON_SKULL_W, ICON_SKULL_H, cx, y0, bw, bh, col, bg);
        break;
    case I_SENSOR:                              /* SENSORS: the app's owl */
        icon_fit(c, k_icon_owl, ICON_OWL_W, ICON_OWL_H, cx, y0, bw, bh, col, bg);
        break;
    case I_CHIP:                                /* AI: a chip, solid like the rest */
        icon_fit(c, k_icon_chip, ICON_CHIP_W, ICON_CHIP_H, cx, y0, bw, bh, col, bg);
        break;
    case I_JAR:                                 /* PCAP: the board's mason jar, packets caught */
        icon_fit(c, k_icon_jar, ICON_JAR_W, ICON_JAR_H, cx, y0, bw, bh, col, bg);
        break;
    case I_GRID:                                /* the modules: the board's eye with the slash */
        icon_fit(c, k_icon_eye, ICON_EYE_W, ICON_EYE_H, cx, y0, bw, bh, col, bg);
        break;
    case I_PULSE: {                             /* a heartbeat trace: live */
        static const int k_x[7] = { -15, -7, -4, 0, 4, 7, 15 }, k_y[7] = { 2, 2, -10, 10, -4, 2, 2 };
        for (int k = 0; k < 6; ++k) c_line(c, cx + k_x[k], cy + k_y[k], cx + k_x[k + 1], cy + k_y[k + 1], 2, col);
        break;
    }
    case I_FOX:                                 /* a crosshair */
        c_ring(c, cx, cy, 9, 7, col);
        c_line(c, cx, cy - 13, cx, cy - 4, 2, col);
        c_line(c, cx, cy + 4, cx, cy + 13, 2, col);
        c_line(c, cx - 13, cy, cx - 4, cy, 2, col);
        c_line(c, cx + 4, cy, cx + 13, cy, 2, col);
        break;
    case I_WAVE: {                              /* captured packets: a trace */
        static const int k_y[8] = { 0, -9, 7, -4, 10, -11, 3, 0 };
        for (int i = 0; i < 7; ++i) c_line(c, cx - 14 + i * 4, cy + k_y[i], cx - 10 + i * 4, cy + k_y[i + 1], 2, col);
        c_fill(c, cx - 15, cy + 12, 30, 2, col);
        break;
    }
    case I_SHIELD:                              /* a shield */
        c_line(c, cx - 10, cy - 10, cx + 10, cy - 10, 2, col);
        c_line(c, cx - 10, cy - 10, cx - 10, cy + 1, 2, col);
        c_line(c, cx + 10, cy - 10, cx + 10, cy + 1, 2, col);
        c_line(c, cx - 10, cy + 1, cx, cy + 11, 2, col);
        c_line(c, cx + 10, cy + 1, cx, cy + 11, 2, col);
        c_line(c, cx, cy - 6, cx, cy + 6, 2, col);
        break;
    case I_TALK:                                /* TALK: a walkie-talkie, its antenna up, a word going out */
        c_line(c, cx - 7, cy - 7, cx + 7, cy - 7, 2, col);         /* the body */
        c_line(c, cx - 7, cy + 13, cx + 7, cy + 13, 2, col);
        c_line(c, cx - 7, cy - 7, cx - 7, cy + 13, 2, col);
        c_line(c, cx + 7, cy - 7, cx + 7, cy + 13, 2, col);
        c_line(c, cx - 3, cy - 7, cx - 3, cy - 15, 2, col);        /* the antenna */
        for (int i = 0; i < 3; ++i) c_fill(c, cx - 3, cy - 2 + i * 4, 7, 2, col);   /* the grille */
        c_fill(c, cx - 10, cy - 3, 2, 7, col);                     /* the talk button on its side */
        c_line(c, cx + 2, cy - 13, cx + 6, cy - 16, 2, col);       /* the word going out */
        c_line(c, cx + 3, cy - 10, cx + 10, cy - 14, 2, col);
        break;
    case I_TORCH:                               /* FLASHLIGHT: a torch held up, its beam going out */
        c_line(c, cx - 8, cy - 5, cx + 8, cy - 5, 2, col);         /* the head, wide at the lens */
        c_line(c, cx - 8, cy - 5, cx - 4, cy + 1, 2, col);
        c_line(c, cx + 8, cy - 5, cx + 4, cy + 1, 2, col);
        c_line(c, cx - 4, cy + 1, cx - 4, cy + 15, 2, col);        /* the handle */
        c_line(c, cx + 4, cy + 1, cx + 4, cy + 15, 2, col);
        c_line(c, cx - 4, cy + 15, cx + 4, cy + 15, 2, col);
        c_fill(c, cx - 1, cy + 5, 3, 4, col);                      /* its switch */
        c_line(c, cx, cy - 9, cx, cy - 15, 2, col);                /* the beam */
        c_line(c, cx - 6, cy - 9, cx - 11, cy - 14, 2, col);
        c_line(c, cx + 6, cy - 9, cx + 11, cy - 14, 2, col);
        break;
    case I_SIGGEN: {                            /* SIGGEN: two clean periods of a sine, made */
        static const int8_t k_y[31] = { 0, -3, -6, -8, -8, -7, -5, -2, 2, 5, 7, 8, 8, 6, 3, 0,
                                        -3, -6, -8, -8, -7, -5, -2, 2, 5, 7, 8, 8, 6, 3, 0 };
        for (int i = 0; i < 30; ++i) c_line(c, cx - 15 + i, cy - 2 + k_y[i], cx - 14 + i, cy - 2 + k_y[i + 1], 2, col);
        c_fill(c, cx - 15, cy + 10, 31, 2, col);
        break;
    }
    }
}

/* ---------------------------------------------------------------- tiles */
/* Title layout in a box maxw x bh: size 3 or 2, on one line or split at
 * the last space onto two; 0 = only size 1 fits. */
static int title_lines(const char *t, int s, int maxw, int bh, char *l1, char *l2, size_t n)
{
    if (shell_text_w(t, s) <= maxw && 5 * s <= bh) return 1;
    const char *sp = strrchr(t, ' ');
    if (!sp || 12 * s > bh) return 0;
    snprintf(l1, n, "%.*s", (int)(sp - t), t);
    snprintf(l2, n, "%s", sp + 1);
    return shell_text_w(l1, s) <= maxw && shell_text_w(l2, s) <= maxw ? 2 : 0;
}

static int title_size(const char *t, int bh)
{
    char l1[24], l2[24];
    for (int s = 3; s >= 2; --s)
        if (title_lines(t, s, tile_w() - 8, bh, l1, l2, sizeof(l1))) return s;
    return 1;
}

/* The title at size s at most (smaller if it does not fit), centred in
 * y0..y0+bh. */
static void title_draw(canvas_t *c, int y0, int bh, const char *t, int s, uint16_t col)
{
    char l1[24], l2[24];
    for (; s >= 2; --s) {
        int n = title_lines(t, s, tile_w() - 8, bh, l1, l2, sizeof(l1));
        if (n == 1) {
            c_text_c(c, y0 + (bh - 5 * s) / 2, t, s, col);
            return;
        }
        if (n == 2) {
            int y = y0 + (bh - 12 * s) / 2;
            c_text_c(c, y, l1, s, col);
            c_text_c(c, y + 7 * s, l2, s, col);
            return;
        }
    }
    c_text_c(c, y0 + (bh - 5) / 2, t, 1, col);
}

/* What a slot shows: title, the title box (y, height), its live line, and
 * its state (lit in the accent while running or live, red for a fresh alert). */
enum { ST_PLAIN, ST_LIVE, ST_ALERT };

typedef struct {
    int kind, idx, icon, state;
    const char *title;
    char label[20];
    int ty, th;
} tile_info_t;

static const char *mode_title(int i)
{
    static const struct { const char *id, *t; } k[] = {
        { "detector", "DETECTOR" }, { "foxhunter", "FOXHUNT" }, { "pcap", "PCAP" },
        { "skyspy", "SKY SPY" },    { "blesniff", "BLE SNIFF" }, { "axeoff", "AXEOFF" },  { "mesh", "RELAY" },
    };
    const char *id = blue_mode_id(i);
    for (auto &e : k)
        if (!strcmp(id, e.id)) return e.t;
    return blue_mode_name(i);
}

static bool video_live(uint32_t now)
{
    const uint8_t f=shell_info[LINK_INFO_FLAGS];
    return shell_have_info && (int32_t)(now-shell_info_ms)<1500 &&
           fpv_synced(f & LINK_F_VIDEO,f & LINK_F_SCANNING,
                      shell_info[LINK_INFO_ROWS],shell_info[LINK_INFO_ERROR]);
}

static tile_info_t tile_info(int slot)
{
    tile_info_t ti = {};
    ti.kind = slot_kind(s_page, slot, &ti.idx);
    if (ti.kind == T_NONE) return ti;
    ti.icon = entry_icon(ti.kind, ti.idx);
    uint32_t now = millis();
    switch (ti.kind) {
    case T_PLUTO:
        ti.icon=I_PLUTO;
        ti.title="PLUTO";
        ti.state=ST_LIVE;
        snprintf(ti.label,sizeof ti.label,"RX");
        break;
    case T_SEC:
        if (ti.idx == SEC_MODULES) {             /* lit while a mode, the wardrive or the video runs */
            ti.title = "MODULES";
            int m = blue_mode_running();
            if (m >= 0) snprintf(ti.label, sizeof(ti.label), "%s", mode_title(m));
            else if (wdOn()) snprintf(ti.label, sizeof(ti.label), "WARDRIVE");
            else if (video_live(now)) snprintf(ti.label, sizeof(ti.label), "FPV");
            if (ti.label[0]) ti.state = ST_LIVE;
        } else if (ti.idx == SEC_SETTINGS) {
            ti.title = "SETTINGS";
        } else if (ti.idx == SEC_GAMES) {
            ti.title = "GAMES";
        } else {                                 /* red for a fresh alert or a drone up */
            ti.title = "LOGS";
            const DashDet *al = dash_last_alert();
            int dr = dash_drones_live();
            if (dr) {
                ti.state = ST_ALERT;
                snprintf(ti.label, sizeof(ti.label), "%d DRONE%s", dr, dr == 1 ? "" : "S");
            } else if (al && now - al->ms < 60000) {
                ti.state = ST_ALERT;
                snprintf(ti.label, sizeof(ti.label), "NEW ALERT");
            }
        }
        break;
    case T_WD:                                   /* on: lit, devices so far */
        ti.title = "WARDRIVE";
        ti.state = wdOn() ? ST_LIVE : ST_PLAIN;
        if (wdOn()) snprintf(ti.label, sizeof(ti.label), "%lu SEEN",
                             (unsigned long)(wdWifiCount() + wdBleCount() + wdZbCount()));
        else snprintf(ti.label, sizeof(ti.label), "OFF");
        break;
    case T_APP:
        ti.title = k_app_meta[ti.idx].title;
        if (ti.idx==APP_IDX_cardputer) {
            const char *link=cardputerLink();
            ti.state=ST_LIVE;
            snprintf(ti.label,sizeof ti.label,"%s",link?link:"");
            break;
        }
        if (ti.idx == APP_IDX_offensive) ti.title = "";   /* the skull alone */
#if defined(RB_DOOM) && RB_DOOM
        if (ti.idx == APP_IDX_doom) ti.title = "";        /* the logo says it */
#endif
#if defined(RB_WOLF) && RB_WOLF
        if (ti.idx == APP_IDX_wolf) ti.title = "";
#endif
#if defined(RB_QUAKE) && RB_QUAKE
        if (ti.idx == APP_IDX_quake) ti.title = "";
#endif
        if (ti.idx == APP_IDX_capture && rb_cap_on()) {
            ti.state = ST_LIVE;
            snprintf(ti.label, sizeof(ti.label), "ON");
        }
        if (ti.idx == APP_IDX_freedriver && freedriver_on()) {   /* its CHECK goes on with its screen closed */
            ti.state = ST_LIVE;
            snprintf(ti.label, sizeof(ti.label), "ON");
        }
        if (ti.idx == APP_IDX_sdr && sdr_live()) {   /* the phone's SDR view holds the C5 (or the Pluto) */
            ti.state = ST_LIVE;
            snprintf(ti.label, sizeof(ti.label), "%u MHZ", sdr_center_mhz());
        }
        if (ti.idx == APP_IDX_video) {
            ti.title = "5.8G FPV";
            bool v = video_live(now);
            ti.state = v ? ST_LIVE : ST_PLAIN;
            if (v) shell_channel_text(ti.label, sizeof(ti.label));
            else snprintf(ti.label, sizeof(ti.label), (int32_t)(now - shell_last_good_ms) < 1500 ? "NO SIGNAL" : "NO C5 LINK");
        } else if (ti.idx == APP_IDX_mesh) {
            RbMeshState st = rbmesh_state();
            if (st == RBM_UP) {
                RbMeshStats ms;
                rbmesh_stats(ms);
                snprintf(ti.label, sizeof(ti.label), "%s CH%u %uP", rbmesh_home() ? "HOME" : "RMT", rbmesh_channel(), ms.peers);
                ti.state = ms.peers ? ST_LIVE : ST_PLAIN;
            } else {
                snprintf(ti.label, sizeof(ti.label), "%s", rbmesh_state_word());
            }
        }
        break;
    case T_STATS:
        ti.title = "STATS";
        snprintf(ti.label, sizeof(ti.label), "24 HOURS");
        break;
    case T_DASH:
        switch (ti.idx) {
        case DV_ALERTS: {
            ti.title = "ALERTS";
            unsigned long n = dash_dets_24h();
            const DashDet *al = dash_last_alert();
            if (al && now - al->ms < 60000) ti.state = ST_ALERT;
            if (n) snprintf(ti.label, sizeof(ti.label), "%lu TODAY", n);
            else snprintf(ti.label, sizeof(ti.label), "NONE YET");
            break;
        }
        case DV_DEVICES: {
            ti.title = "DEVICES";
            DashDev *d[DASH_DEVS];
            int live = dash_devs(d, true);
            snprintf(ti.label, sizeof(ti.label), "%d LIVE", live);
            if (live) ti.state = ST_LIVE;
            break;
        }
        case DV_DRONES: {
            ti.title = "DRONES";
            int live = dash_drones_live();
            snprintf(ti.label, sizeof(ti.label), "%d LIVE", live);
            if (live) ti.state = ST_ALERT;
            break;
        }
        case DV_FLEET: {
            ti.title = "FLEET";
            DashNode *nodes[DASH_NODES];
            int nn = dash_nodes(nodes), up = 0;
            for (int i = 0; i < nn; ++i)
                if (dash_node_up(*nodes[i])) up++;
            snprintf(ti.label, sizeof(ti.label), "%d/%d UP", up, nn);
            if (up) ti.state = ST_LIVE;
            break;
        }
        case DV_MAP: {
            ti.title = "MAP";
            DashNode *nodes[DASH_NODES];
            int nn = dash_nodes(nodes), gps = 0;
            for (int i = 0; i < nn; ++i)
                if (nodes[i]->hasPos) gps++;
            snprintf(ti.label, sizeof(ti.label), "%d ON GPS", gps + dash_drones_live());
            if (gps + dash_drones_live()) ti.state = ST_LIVE;
            break;
        }
        }
        break;
    case T_MODE: {
        ti.title = mode_title(ti.idx);
        bool run = ti.idx == blue_mode_running();
        ti.state = run ? ST_LIVE : ST_PLAIN;
        snprintf(ti.label, sizeof(ti.label), run ? "RUNNING" : "OFF");
        break;
    }
    }
    ti.ty = 33;
    ti.th = 21;
    return ti;
}

/* One title size for the whole section, every page of it: the largest every tile's title
 * fits. Per page, MODULES' second page took the bigger size and its icons came out smaller
 * than the first page's; now titles and icons are the same size whichever page is up. */
static int page_title_size(void)
{
    int s = 3, keep = s_page;
    for (int pg = 0; pg < launcher_pages(); ++pg) {
        s_page = pg;                               /* tile_info reads the page it is on */
        for (int slot = 0; slot < per_page(); ++slot) {
            tile_info_t ti = tile_info(slot);
            if (ti.kind == T_NONE) continue;
            int f = title_size(ti.title, ti.th);
            if (f < s) s = f;
        }
    }
    s_page = keep;
    return s;
}

static const rgb_t K_RED = { 255, 40, 80 };
/* A tile's rows (tile_draw): */
#define LABEL_Y   (LT_H - 13)   /* the live line, size 2 */
#define TITLE_GAP 4             /* the title ends this far above it */
#define ICON_GAP  5             /* the icon ends this far above the title */
#define ICON_TOP  4             /* the icon starts here, clear of the frame and its rounded corners */
#define ICON_SIDE 8             /* and this far in from either side, at most */
static char s_shown[LT_PER][40];   /* what each slot shows: redrawn only on a change */

static void tile_key(const tile_info_t &ti, int slot, char *k, size_t n)
{
    snprintf(k, n, "%d%d%d%s|%s|%d%d", ti.kind, ti.idx, ti.state, ti.title ? ti.title : "", ti.label,
             slot == s_sel, ti.kind == T_MODE && ti.idx == s_armed);
}

static void tile_draw(int slot)
{
    static uint16_t *buf = shell_px_alloc(MM_W * LT_H);   /* the widest tile */
    const int W = tile_w();
    canvas_t c = { buf, W, LT_H };
    int x, y;
    slot_rect(slot, &x, &y);
    tile_info_t ti = tile_info(slot);
    tile_key(ti, slot, s_shown[slot], sizeof(s_shown[slot]));
    if (ti.kind == T_NONE) {
        shell_lcd_fill(x, y, W, LT_H, C_BLACK);
        return;
    }

    bool live = ti.state == ST_LIVE, alert = ti.state == ST_ALERT;
    bool line = (live || alert) && ti.label[0];   /* the coloured line under the title */
    uint16_t line_col = alert ? C_RED : C_WHITE;
    if (at_main()) live = alert = line = false;   /* the main menu: every tile plain, nothing looks picked */
    bool armed = ti.kind == T_MODE && ti.idx == s_armed;
    bool sel = slot == s_sel;
    /* OFFENSIVE is the one exception: red in every theme, its frame (picked too) and its skull */
    bool red = ti.kind == T_APP && ti.idx == APP_IDX_offensive;
    /* the theme's two colours for every tile (ui_kit.h): the accent for frames
     * and icons, the title colour for titles and the picked tile's frame; state
     * is the line under the title (white while running, red only for a fresh
     * alert) */
    uint16_t bg = rgb(K_NAVY);
    uint16_t accent = red ? C_RED : C_CYAN;
    uint16_t ink = armed ? C_YELLOW : C_TITLE;
    c_fill(&c, 0, 0, W, LT_H, bg);
    /* a crisp accent frame on every tile, 2 px when it says something */
    uint16_t fr = armed ? C_YELLOW : red ? C_RED : sel ? C_TITLE : C_CYAN;
    int ft = sel || armed || live || alert ? 2 : 1;
    c_frame(&c, ft, fr);
    int rad[4];
    ui_corner_radii(x, y, W, LT_H, rad);           /* rounded, and along the panel's curve in a corner */
    uc_round(&c, 0, 0, W, LT_H, rad, ft, bg, fr, C_BLACK);

    /* Rows, bottom up: the live line (LABEL_Y, only when lit), the title just above it, and
     * the icon filling everything above the title, centred both ways. One title size for
     * the page, so every icon on a page is the same height and the rows line up. */
    int ts = page_title_size();
    int title_y = LABEL_Y - TITLE_GAP - 5 * ts;
    int icon_y1 = title_y - ICON_GAP;              /* the icon band: ICON_TOP .. icon_y1 - 1 */
    int icon_h = icon_y1 - ICON_TOP;
    if (!ti.title || !ti.title[0]) icon_h = LT_H - 2 * ICON_TOP;   /* no title (OFFENSIVE): the icon has the whole tile */
    const int side = ti.icon == I_DOOM || ti.icon == I_WOLF || ti.icon == I_QUAKE ? ICON_SIDE / 2 : ICON_SIDE;   /* (the widest logo: nearly the tile's whole width) */
    icon_draw(&c, ti.icon, W / 2, ICON_TOP, W - 2 * side, icon_h, accent, bg);
    title_draw(&c, title_y, 5 * ts, ti.title, ts, ink);

    /* the line under the title only when lit: no dim filler on this small panel */
    const char *label = line ? ti.label : "";
    uint16_t label_col = line_col;
    if (armed) {
        label = live ? "TAP TO STOP" : "TAP TO START";
        label_col = C_YELLOW;
    }
    if (label[0]) {                               /* size 2: size 1 is too small to read on this panel */
        char lb[20];
        strlcpy(lb, label, sizeof(lb));
        while (lb[0] && shell_text_w(lb, 2) > W - 10) lb[strlen(lb) - 1] = 0;
        c_text_c(&c, LABEL_Y, lb, 2, label_col);
    }
    shell_lcd_draw(x, y, W, LT_H, buf);
}

/* Redraw the tiles whose live line or state changed (counts, video, mesh). */
static void tiles_refresh(void)
{
    for (int slot = 0; slot < per_page(); ++slot) {
        tile_info_t ti = tile_info(slot);
        char k[sizeof(s_shown[0])];
        tile_key(ti, slot, k, sizeof(k));
        if (strcmp(k, s_shown[slot])) tile_draw(slot);
    }
}

/* Black everywhere around the tiles of this layout: the margins left and right, the gaps
 * between the columns (the main menu's sit elsewhere, so a switch paints them again) and
 * the gap between the rows, edge to edge. An app's screen leaves its pixels there (a
 * header's line, a row's bar) and nothing else paints them: missed, they stayed as dashes
 * up the side of the menu. */
static void gaps_draw(void)
{
    int W = tile_w(), gx = gap_x(), left = x0(), right = left + cols() * W + (cols() - 1) * gx;
    for (int r = 0; r < LT_ROWS; ++r) {
        int y = LT_Y0 + r * (LT_H + LT_GY);
        shell_lcd_fill(0, y, left, LT_H, C_BLACK);
        for (int k = 1; k < cols(); ++k) shell_lcd_fill(left + k * (W + gx) - gx, y, gx, LT_H, C_BLACK);
        shell_lcd_fill(right, y, LCD_W - right, LT_H, C_BLACK);
        if (r) shell_lcd_fill(0, y - LT_GY, LCD_W, LT_GY, C_BLACK);
    }
}

static_assert(LT_BOTTOM == UI_BAR_Y, "the main menu's tiles end where the bottom bar starts");

/* Tiles of the current page (the gaps stay black), and its dots to the bottom bar (ui_bar.h:
 * the row under the tiles is the bar every screen has). */
static void page_draw(void)
{
    for (int slot = 0; slot < per_page(); ++slot) tile_draw(slot);
    ui_bar_dots(launcher_pages(), s_page);   /* the dots say where you are; swipe or USR2 to page */
}

/* The first time the main menu shows (ever: kept in NVS), how to get back to it. */
static void hint_once(void)
{
    static bool done;
    if (done || !at_main()) return;
    done = true;
    Preferences p;
    if (!p.begin("recon-ui", false)) return;
    if (!p.getBool("dtap", false)) {
        shell_toast("DOUBLE TAP: MENU", C_CYAN, 3000);
        p.putBool("dtap", true);
    }
    p.end();
}

/* Back home: the section and page it was left on (a module's own screen
 * comes back to its tile), full redraw. */
void launcher_show(void)
{
    int n = launcher_pages();
    if (s_page >= n) s_page = 0;
    s_sel = -1;                    /* nothing highlighted: the buttons pick one */
    s_armed = -1;
    /* the gaps between the blocks: black, painted only where nothing else
     * goes, so coming home does not flash the whole screen */
    gaps_draw();
    shell_lcd_fill(0, 0, LCD_W, LT_Y0, C_BLACK);
    shell_lcd_fill(0, LT_BOTTOM, LCD_W, LCD_H - LT_BOTTOM, C_BLACK);   /* under the bottom bar */
    page_draw();
    s_status_ms = millis();
    hint_once();
}

void launcher_main(void)
{
    s_sec = SEC_MAIN;
    s_page = 0;
}

/* Into a section (or back to the main menu), its first page or the one given. */
static void section_open(int sec, int page = 0)
{
    s_sec = sec;
    s_page = page;
    s_sel = -1;
    s_armed = -1;
    gaps_draw();
    page_draw();
}

void launcher_set_page(int page)
{
    int n = launcher_pages();
    page = (page % n + n) % n;
    s_armed = -1;
    s_page = page;
    s_sel = -1;
    page_draw();
}

/* ---------------------------------------------------------------- input */
static void select_slot(int slot)
{
    if (slot == s_sel) return;
    int old = s_sel;
    s_sel = slot;
    if (old >= 0) tile_draw(old);
    tile_draw(slot);
}

static void disarm(void)
{
    if (s_armed < 0) return;
    int m = s_armed;
    s_armed = -1;
    (void)m;
    page_draw();
}

/* Open / arm / confirm what is in a slot. */
static void activate(int slot)
{
    int idx;
    int kind = slot_kind(s_page, slot, &idx);
    s_armed = -1;
    if (kind == T_SEC) {
        if (idx == SEC_GAMES) s_fromPage = s_page;
        section_open(idx);
        shell_beep(1600, 30);
    } else if (kind == T_DASH) dash_open(idx);
    else if (kind == T_STATS) dash_open(DV_OVERVIEW);
    else if (kind == T_MODE) blue_open(idx);         /* the firmware's own screen */
    else if (kind == T_PLUTO) plutoOpen();
    else if (kind == T_APP) shell_launch(idx);
    else if (kind == T_WD) shell_launch(APP_IDX_wardrive);   /* its own screen; on / off is in its MENU */
}

static void back_main(void)
{
    if (at_main()) return;
    section_open(sec_parent(s_sec), s_sec == SEC_GAMES ? s_fromPage : 0);
    shell_beep(900, 30);
}

bool launcher_at_main(void) { return at_main(); }

bool launcher_up(void)
{
    if (at_main()) return false;
    back_main();
    return true;
}

/* et / eb: the top and the bottom button (shell.cpp). Their holds and double presses are
 * the shell's; a single press comes here. */
void launcher_input(touch_event_t te, int x, int y, button_event_t et, button_event_t eb)
{
    int pages = launcher_pages();
    if (te == TOUCH_SWIPE_DOWN || te == TOUCH_HOLD) {   /* up a menu: a section back to its parent */
        back_main();
        return;
    }
    if (te == TOUCH_SWIPE_LEFT) {
        if (pages > 1) { launcher_set_page(s_page + 1); shell_beep(1200, 15); }
        return;
    }
    if (te == TOUCH_SWIPE_RIGHT) {                      /* the first page: back to the main menu */
        if (s_page == 0) back_main();
        else { launcher_set_page(s_page - 1); shell_beep(1200, 15); }
        return;
    }
    if (te == TOUCH_TAP) {
        int h = launcher_hit(x, y);
        if (h >= 0) activate(h);
        else disarm();
        return;
    }
    if (et == BTN_SHORT) {
        if (s_sel < 0) select_slot(0);         /* the first press only shows where the buttons are */
        else activate(s_sel);
        return;
    }
    if (eb == BTN_SHORT) {                      /* next tile, then the next page */
        int idx;
        disarm();
        int next = s_sel + 1;
        if (next >= per_page() || slot_kind(s_page, next, &idx) == T_NONE) {
            if (pages > 1) launcher_set_page(s_page + 1);
            else select_slot(0);
        } else {
            select_slot(next);
        }
    }
}

void launcher_tick(uint32_t now)
{
    if (s_armed >= 0 && now - s_armed_ms >= ARM_MS) disarm();
    if (now - s_status_ms >= 500) {                     /* the bottom bar is the shell's (ui_bar.h) */
        static bool hadPluto,hadCard;
        const bool card=cardputerLink()!=nullptr;
        const bool available=plutoAvailable();
        if (s_sec==SEC_MODULES && (hadPluto!=available || hadCard!=card)) launcher_show();
        else tiles_refresh();
        hadPluto=available; hadCard=card;
        s_status_ms = now;
    }
}
