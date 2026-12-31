/**
 * ui_kit.h - the Recon's one look, shared by the home screen and every app:
 * blocks (navy fill, 1-2 px frame), large titles, simple line icons, page
 * dots, edge arrows. Plus the overlays (toast, Bluetooth PIN box) the shell
 * composites into every write to the panel, so nothing an app draws ever
 * paints over them and they never flicker.
 *
 * Block states:  NORMAL  1 px dark frame, white ink
 *                SEL     2 px accent frame (the highlighted block)
 *                LIVE    green tint, 2 px green frame (running / live)
 *                ARMED   2 px yellow frame (waiting for the confirming tap)
 *                ALERT   red tint, 2 px red frame
 *                OFF     1 px dark frame, dim ink
 *
 * Status in a block is steady: it changes colour when the state changes,
 * nothing blinks. Draw into a canvas, then blit once (no clear-then-draw).
 */
#pragma once

#include "shell.h"

/* ------------------------------------------------------------- colours */
#define UI_NAVY       rgb565_swapped(6, 10, 22)
#define UI_NAVY2      rgb565_swapped(10, 14, 28)
extern uint16_t ui_live_px;                /* a live block's background: a dark tint of the theme's accent */
extern uint16_t ui_bright_px;              /* the brighter of the theme's two colours: the page dots */
#define C_BRIGHT ((uint16_t)ui_bright_px)
#define UI_NAVY_ALERT rgb565_swapped(46, 15, 31)
#define UI_ORANGE     rgb565_swapped(255, 140, 0)

enum { UI_NORMAL, UI_SEL, UI_LIVE, UI_ARMED, UI_ALERT, UI_OFF };

/* -------------------------------------------------------------- themes */
/* Twelve themes of two colours (ui_theme.cpp; shell.h: C_CYAN / C_ACCENT and
 * C_TITLE), picked in SETTINGS > DISPLAY > THEME, by holding the bottom button
 * on the main menu or with the console verb `theme`, kept in NVS. Theme 1 is
 * the phone app's cyan and white. */
#define UI_THEMES 12
int ui_theme(void);                       /* 0 .. UI_THEMES - 1 */
const char *ui_theme_name(int i);
void ui_theme_load(void);                 /* at boot, before anything is drawn */
bool ui_theme_set(int i);                 /* use it and keep it (the caller redraws) */
int ui_theme_next(void);                  /* the next one (after the last, the first), kept, the screen
                                             drawn in it: the bottom button held on the main menu */
rgb_t ui_theme_accent_rgb(void);          /* the theme's two colours as rgb_t, to mix or shade */
rgb_t ui_theme_title_rgb(void);
/* The theme as a heat scale of 256 steps, for a picture of strength (SDR's waterfall, ROTOR MIC's,
 * TALK's channel): black at 0, the noise a dark accent, then the accent, the title colour, and
 * white at 255. Made again when the theme changes; NULL only without memory. */
const uint16_t *ui_heat(void);
/* True while `theme` draws the screen again (shell_redraw): an app whose
 * enter() starts over (SETTINGS opens at the top) draws itself as it is. */
bool ui_theme_redrawing(void);

/* -------------------------------------------------------------- canvas */
typedef struct { uint16_t *px; int w, h; } ui_canvas_t;

void uc_fill(ui_canvas_t *c, int x, int y, int w, int h, uint16_t col);
void uc_frame(ui_canvas_t *c, int x, int y, int w, int h, int t, uint16_t col);
void uc_line(ui_canvas_t *c, int x0, int y0, int x1, int y1, int t, uint16_t col);   /* t x t pen */
void uc_ring(ui_canvas_t *c, int cx, int cy, int r_out, int r_in, uint16_t col);     /* r_in < 0: disc */
void uc_text(ui_canvas_t *c, int x, int y, const char *t, int s, uint16_t col);
void uc_text_c(ui_canvas_t *c, int x, int w, int y, const char *t, int s, uint16_t col);   /* centred in x..x+w */
void uc_text_r(ui_canvas_t *c, int xr, int y, const char *t, int s, uint16_t col);         /* ends at xr */
void uc_text_w(ui_canvas_t *c, int x, int y, const char *t, int s, uint16_t col, int maxw); /* cut to maxw */

/* The largest size <= smax (down to 1) at which t is at most maxw wide. */
int ui_fit(const char *t, int maxw, int smax);

/* Text in a box: the largest size <= smax at which t, wrapped at spaces,
 * fits w x h; centred. A word longer than a line (a MAC, an address, a
 * path) breaks after a ':' '.' '-' '/' or '_' and stays whole. At size 1
 * whatever does not fit is cut. */
void ui_text_box(ui_canvas_t *c, int x, int y, int w, int h, const char *t, int smax, uint16_t col);

/* t wrapped at size s into at most max lines of w px, with ui_text_box's
 * breaks; the line count, 0 when it does not fit. */
#define UI_WRAP_LEN 48
int ui_wrap(const char *t, int s, int w, char lines[][UI_WRAP_LEN], int max);

/* The panel's own corners are rounded (about UI_PANEL_R px): nothing that
 * matters goes in the corner squares. Text in a header row keeps UI_SAFE_X
 * from the sides; a block in a screen corner is rounded along the panel's
 * curve (ui_block does it), every other block gets UI_RADIUS corners. */
#define UI_PANEL_R 20
#define UI_SAFE_X  14
#define UI_RADIUS  4

/* Round the corners of the rectangle x,y,w,h on c: r_tl.. per corner (0 =
 * square); pixels outside the arc become bg, a t px band along it frame, the
 * rest fill. Canvas coordinates. */
void uc_round(ui_canvas_t *c, int x, int y, int w, int h, const int r[4], int t, uint16_t fill, uint16_t frame,
              uint16_t bg);
/* The corner radii for a rectangle at screen position sx,sy (w x h): UI_RADIUS,
 * or larger where it sits in a corner of the panel, so it follows the curve. */
void ui_corner_radii(int sx, int sy, int w, int h, int r[4]);
/* A picture's area (a map, a waterfall, a plot, a camera's picture), its corners rounded as a
 * block's are: cut on the arc (UI_RADIUS, or the panel's curve where it sits in a corner of the
 * panel), what is inside kept. Draw what is inside first. No outline: the theme's colour goes round
 * buttons, never round a map, a picture or a list. */
void ui_area_round(ui_canvas_t *c, int x, int y, int w, int h);
/* The same with a t px frame along its edge: a plot's, dim (C_DARK), or one with something to say
 * (an alarm's red). */
void ui_area_frame(ui_canvas_t *c, int x, int y, int w, int h, int t, uint16_t frame);

/* A block: fill and frame for a state; ui_ink is that state's text colour. */
void ui_block(ui_canvas_t *c, int x, int y, int w, int h, int state);
uint16_t ui_ink(int state);
uint16_t ui_block_bg(int state);

/* A tile: a block with a label at the top and a value under it, or (value
 * NULL) the label alone as a centred title. */
void ui_tile(ui_canvas_t *c, int x, int y, int w, int h, int state, const char *label, uint16_t lcol,
             const char *value, uint16_t vcol);

/* A menu's button (ui_menu.h), framed as the main menu's tiles (a 1 px accent
 * frame; UI_SEL 2 px in the title colour, UI_LIVE lit, UI_ARMED yellow, UI_OFF
 * a read-out's dim frame): the label at the top in one or two lines of size 2,
 * the value under it as large as fits (size 3 when it fits on one line); with
 * no value ("" or NULL) the label alone, in the middle. Nothing is cut: a
 * label that will not go in two lines steps down a size. */
void ui_button(ui_canvas_t *c, int x, int y, int w, int h, int state, const char *label, uint16_t lcol,
               const char *value, uint16_t vcol);
/* Just a button's block (its frame and fill for the state), to draw a button's own content in. */
void ui_button_block(ui_canvas_t *c, int x, int y, int w, int h, int state);

/* A chevron (dir: 0 left, 1 right, 2 up, 3 down) centred on cx, cy. */
void ui_chevron(ui_canvas_t *c, int cx, int cy, int dir, int size, uint16_t col);

/* ------------------------------------------- full screen + common chrome */
/* One full-screen canvas (PSRAM) shared by the apps: draw, then push. */
ui_canvas_t *ui_screen(void);
void ui_push(int x, int y, int w, int h);       /* that part of ui_screen() to the panel */
/* All of it: a whole new screen, so the bottom bar's page dots go unless this screen set them
 * (ui_bar_dots) since the last whole one. */
void ui_push_all(void);
/* The same whole new screen, but only what differs from what the panel shows goes out
 * (shell_lcd_blit_changed): the next frame of a screen that moves in part (the map). */
void ui_push_changed(void);

/* App header: app name (the accent) and page name (the title colour), size
 * 2, and an optional right-hand status in its own colour. */
#define UI_HDR_H 18
void ui_header(ui_canvas_t *c, const char *app, const char *page, const char *right, uint16_t rcol);

/* Page dots: the bottom bar's (ui_bar_dots, ui_bar.h), never in a screen's own drawing. */

/* The 3 x 2 tile grid under an app header: 100 x 61 tiles, ending where the bottom bar starts. */
#define UI_EDGE  4                                       /* side margin; no arrow strips */
#define UI_TW    100
#define UI_TH    61
#define UI_GX    5
#define UI_GY    4
#define UI_GX0   UI_EDGE
#define UI_GY0   (UI_HDR_H + 3)
#define UI_GBOT  (UI_GY0 + 2 * UI_TH + UI_GY)              /* 147: the bottom bar's top (UI_BAR_Y) */
#define UI_HIT_NONE (-1)
#define UI_HIT_PREV (-2)
#define UI_HIT_NEXT (-3)
void ui_grid_rect(int slot, int *x, int *y);
int  ui_grid_hit(int x, int y);                    /* slot 0..5, UI_HIT_PREV/NEXT (edges), UI_HIT_NONE */
void ui_arrows(ui_canvas_t *c, int y0, int h, bool left, bool right);

/* ------------------------------------------------------------ overlays */
/* Drawn over everything, composited into every panel write. Begin returns
 * a w x h buffer to draw the overlay into; show puts it on screen (or
 * updates it), hide takes it away (what is under it comes back). */
enum { UI_OV_BAR, UI_OV_TOAST, UI_OV_PIN, UI_OV_COUNT };   /* in this order, each over the one before (the bar: ui_bar.h) */
uint16_t *ui_overlay_begin(int id, int x, int y, int w, int h);
void ui_overlay_show(int id);
void ui_overlay_hide(int id);
bool ui_overlay_shown(int id);
/* For the shell's draw path: does a rectangle touch a shown overlay, and
 * the overlay pixels of screen row y, x0..x0+w-1, into dst. */
bool ui_overlay_hits(int x, int y, int w, int h);
void ui_overlay_compose(int x0, int y, int w, uint16_t *dst);

/* Toast: a block at the bottom of the screen, drawn once (an overlay). */
void ui_toast(const char *text, uint16_t color, uint32_t ms);
void ui_toast_tick(uint32_t now);                  /* takes it away when its time is up */
void ui_toast_again(void);                         /* one that is up: its whole time from now (raised behind the boot clip) */

/* The Bluetooth PIN: a big box in the middle of the screen, over any app.
 * Redrawn only when the PIN or the seconds left change. Away: the bottom
 * button twice (shell_back) takes the box off and nothing else; that PIN
 * is not shown again (its pairing goes on), the next pairing's is.
 * UI_PIN_OWN: the phone wants the owner's own PIN (ble_pin_core.h): the box
 * says to type it, never what it is. */
#define UI_PIN_OWN 1000000UL                       /* (no PIN: one more than the highest) */
void ui_pin_box(uint32_t pin, unsigned secs_left);
void ui_pin_box_hide(void);
void ui_pin_box_away(void);

/* shell.cpp: send that part of the screen to the panel again, from the
 * shell's copy of it, with the overlays on top. */
void shell_lcd_repaint(int x, int y, int w, int h);
