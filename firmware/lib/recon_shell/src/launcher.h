/**
 * launcher.h - the home screen (launcher.cpp) and what it needs from the
 * shell and from the BLUE app.
 */
#pragma once

#include "shell.h"

/* Geometry: pages of 3 x 2 tiles (2 x 2 wide ones on the main menu) above the bottom bar
 * (ui_bar.h: what the Recon has, the page dots, the battery), which every screen has. */
#define LT_COLS   3
#define LT_ROWS   2
#define LT_PER    (LT_COLS * LT_ROWS)
#define LT_EDGE   4                           /* side margin, at least (no arrow strips: paging is by swipe / USR2);
                                                 the tiles are centred, so the 3 x 2 pages get 5 */
#define LT_W      100
#define LT_H      70
#define LT_GX     5
#define LT_GY     4
#define LT_Y0     3
#define LT_BOTTOM (LT_Y0 + LT_ROWS * LT_H + (LT_ROWS - 1) * LT_GY)   /* 147: the bottom bar's top (UI_BAR_Y) */

/* launcher_hit() answers */
#define LT_HIT_NONE  (-1)
#define LT_HIT_PREV  (-2)
#define LT_HIT_NEXT  (-3)

void launcher_show(void);                    /* back home: the section and page left, full redraw */
void launcher_main(void);                    /* the next launcher_show() opens the main menu */
void launcher_input(touch_event_t te, int x, int y, button_event_t et, button_event_t eb);   /* top, bottom */
bool launcher_at_main(void);                 /* on the main menu (not in a section) */
bool launcher_up(void);                      /* a section back to its parent; false on the main menu */
void launcher_tick(uint32_t now);            /* status line, confirm timeout */
int  launcher_hit(int x, int y);             /* tile slot 0..5 or LT_HIT_* */
int  launcher_pages(void);
void launcher_set_page(int page);            /* redraws */

/* shell.cpp: open app i of the registry. */
enum class LaunchTone { Normal, Silent };
void shell_launch(int i, LaunchTone tone = LaunchTone::Normal);

/* app_dash.cpp: open the dashboard on one view (the order of its views). */
enum { DV_OVERVIEW, DV_ALERTS, DV_DEVICES, DV_FLEET, DV_DRONES, DV_MAP };
void dash_open(int view);
/* `mapperf [reset]` (map_tiles.cpp's console): the MAP's frames since the last reset, what each
 * took (the tiles, the wardriven devices, the drones, the rest, the push), the longest wait for one
 * while a finger moves the map, the tiles' card reads and decodes, and the shell loop's passes. */
void dash_map_perf(bool reset);
/* The MAP's view put by hand at zoom z on world pixel wx, wy (`mapgo`, testing from USB). */
void dash_map_goto(int z, double wx, double wy);
/* n made-up devices about the MAP's middle, as far as 8 zoom-15 tiles each way (`mapfill`, testing
 * from USB; map_session_test_fill); 0 takes them away. Returns how many it put down. */
int dash_map_testfill(int n);
/* The MAP as if this Recon drove mps m/s on course crs from the view's middle, a fix a second, for
 * FOLLOW's timing (`mapdrive`, testing from USB): the map alone, three minutes at most; 0 ends it. The
 * GPS, the wardrive and the logs keep the real fix. */
void dash_map_drive(float mps, float crs);
/* app_dash.cpp: its FLEET as a page of another module (MESH, app_mesh.cpp): drawn under that
 * module's name with its page dots (npages, this one idx); touch, buttons and tick from it while
 * the page shows; false: the module's own (a swipe left / right, the top button). */
void dash_embed_open(const char *app, int npages, int idx);
void dash_embed_close(void);
bool dash_embed_touch(touch_event_t ev, int x, int y);
bool dash_embed_button(int btn);
void dash_embed_tick(void);
bool dash_embed_back(void);                  /* back one level (App.back): a card it has open closes; else false */
void dash_embed_redraw(void);                /* all of it again, its card kept (a theme, the keyboard) */
/* The MAP as a page of a module (WARDRIVE): dash_embed_touch / _button / _tick / _close as for
 * FLEET; a sideways swipe on it, or a pull down from its top, is the module's, read once with
 * dash_embed_swipe. */
enum { DASH_SW_NONE, DASH_SW_LEFT, DASH_SW_RIGHT, DASH_SW_DOWN, DASH_SW_LAST };
void dash_embed_map(const char *app, int npages, int idx);
int dash_embed_swipe(void);
/* The MAP as a page of a module with a layer of its own over it (FOXHUNTER's hunt, fox_map.cpp),
 * no page dots: as dash_embed_map, and FIT frames the layer's places (not the fleet's), the
 * wardrive dots stay off, the header's right-hand side is the layer's (status), and the strip's
 * last block is the layer's `last` (OPT otherwise), a tap on it read with dash_embed_swipe as
 * DASH_SW_LAST. The layer draws over the tiles, the drones and the nodes and under this Recon's
 * own mark, at the map's own pace (a frame for each pixel this Recon's mark moves, 40 to 250 ms apart,
 * else every second). */
typedef struct {
    int (*frame)(double *lat, double *lon, int max);   /* the places FIT frames, how many (max at most) */
    void (*draw)(void);                                 /* with dash_map_*, while it runs */
    void (*status)(char *out, size_t n, uint16_t *col); /* the header's right-hand side */
    const char *last;                                   /* the strip's last block, NULL OPT */
    /* SKY SPY's drones (skyspy_map.cpp) and FREEDRIVER's networks (freedriver_map.cpp) set these;
     * FOXHUNTER's hunt leaves them 0. */
    bool (*tap)(int x, int y, const char *drone);       /* a tap on the map (not the strip), the drone whose mark or
                                                           pilot it hit (its own address) or NULL: true, the layer's */
    void (*over)(void);                                 /* drawn over all the map draws (its words, the scale bar, the
                                                           credit): the layer's band and buttons */
    int top, bottom;                                    /* px of the map's top and foot those cover: what FIT frames,
                                                           and a drone the map is on, go in the rest */
} dash_layer_t;
void dash_embed_map_layer(const char *app, const dash_layer_t *layer);
/* The same on drone `mac` (its own address): centred on it and following it as it moves (FIT frames
 * the layer's places round it), at the zoom put by hand once +, - or a pinch puts one; a drag, FIT
 * or ME lets it go. dash_map_focus puts the map on another (framed again; NULL or "": on none). */
void dash_embed_map_drone(const char *app, const dash_layer_t *layer, const char *mac);
void dash_map_focus(const char *mac);
const char *dash_map_focused(void);                     /* the drone the map is on, "" none */
/* For a layer's draw only: a place on the screen (pixels, unclipped, not rounded), metres a pixel
 * at a latitude, and the map's drawing, clipped to the map: a line (thick: 2 px), a filled disc, a
 * ring of any radius, a block, text outlined in black (size 2; never over the header). */
void dash_map_xy(double lat, double lon, double *x, double *y);
double dash_map_mpp(double lat);
void dash_map_rect(int *x, int *y, int *w, int *h);   /* the map's own part of the screen */
void dash_map_line(int x0, int y0, int x1, int y1, uint16_t c, bool dashed, bool thick);
void dash_map_disc(int cx, int cy, int r, uint16_t c);
void dash_map_ring(int cx, int cy, int r, uint16_t c, bool dashed);
void dash_map_fill(int x, int y, int w, int h, uint16_t c);
void dash_map_text(int x, int y, const char *s, uint16_t c);

/* app_blue.cpp: Unified Blue's modes, for the launcher's tiles. */
int  blue_mode_count(void);
const char *blue_mode_name(int i);
const char *blue_mode_id(int i);              /* "detector", "skyspy", ... */
int  blue_mode_running(void);                /* registry index, -1 = none */
int  blue_mode_on_screen(void);              /* the firmware whose screen BLUE shows (or last showed), -1 none */
void blue_mode_switch(int i);
void blue_open(int i);                     /* open firmware i's own screen */                /* start i (stop it if it runs): saves and reboots */

