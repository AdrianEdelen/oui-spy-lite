/**
 * ui_menu.h - menus as pages of big buttons (SETTINGS, and the menus of
 * PCAP, SDR and WARDRIVE): each level a grid of buttons, swiped a page at a
 * time. The screen is small and touched with a finger, so nothing in a menu
 * is a thin list row.
 *
 * A row is a ui_mrow_t (label, value, action) and, for a submenu, `sub`. A
 * menu lists its rows, or embeds a ui_row_t array (`flat`, the old pages'
 * rows as they are), or makes its rows on the fly (`dyn`: map layers, SDR
 * bands; ui_menu_index() tells the action which row it was).
 *
 * A page holds 6 buttons, 3 x 2 of 100 x 61, or for a menu with `per` 8,
 * 8 buttons, 4 x 2 of 75 x 61 (short labels only), above the bottom bar. A button shows its label
 * (one or two lines) and under it its value; with no value, the label alone
 * in the middle. A button that only reads out (no action, no submenu) has a
 * dim label; a switch that is on (ON, UP, AUTO, SHOWN ...) is lit. A long
 * value (a MAC, an address) breaks after a ':' '.' '-' or '/' and stays
 * whole.
 *
 * Tap a button to run it or open its submenu. One that asks first
 * (ui_confirm) turns yellow, TAP AGAIN, for 3 s. Swipe left / right for the
 * next / previous page (the dots in the bottom bar say which); back: a swipe
 * right on the first page, or a tap on the header. Buttons: USR2 highlights
 * the next button (onto the next page), USR1 presses it; nothing is
 * highlighted until a button is used. Values are checked twice a second and
 * only a button whose text changed is drawn and sent again.
 * Colours: the theme's accent for frames, dots and lit values, its title
 * colour for labels, white values, flat (no glow).
 */
#pragma once

#include "shell.h"
#include "ui_pages.h"

struct ui_menu_t;

/* A button's look when its words alone do not say it (a menu made on the fly sets it per row):
 * AUTO by the value (a switch that is on is lit), LIT the one picked, ALERT red (SIGGEN on the
 * air), WAIT yellow (on its way). */
enum { UI_MARK_AUTO = 0, UI_MARK_LIT, UI_MARK_ALERT, UI_MARK_WAIT };

typedef struct {
    const char *label;
    void (*value)(char *out, size_t n);   /* may be NULL */
    void (*action)(void);                 /* may be NULL */
    const struct ui_menu_t *sub;          /* a submenu (the action, if any, runs first) */
    uint8_t mark;                         /* UI_MARK_*; left out: AUTO */
} ui_mrow_t;

/* Called from a row's value function while it writes its value: that value in colour c (a read-out
 * that is a state, like the GPS's: amber while searching, lime with a fix). */
void ui_menu_value_color(uint16_t c);

typedef struct ui_menu_t {
    const char *title;
    const ui_mrow_t *rows;
    int count;
    const ui_row_t *flat;                 /* or: rows of a ui_row_t array */
    int nflat;
    bool (*dyn)(int i, ui_mrow_t *out);   /* or: row i made on the fly, false past the end */
    void (*on_open)(void);                /* called each time it opens */
    const char *empty;                    /* shown when it has no rows */
    uint8_t per;                          /* buttons a page: 8 (4 x 2), else 6 (3 x 2) */
    /* The root's: drawn over the header at every level, after the plain one (SIGGEN's ON AIR);
     * depth 0 is the root shown. ui_menu_header() draws it again on its own. */
    void (*chrome)(ui_canvas_t *c, int depth);
} ui_menu_t;

#define UI_MENU_SLOTS 8                    /* the most a page holds */

void ui_menu_open(const ui_menu_t *root);  /* the app's enter: the root, first page */
void ui_menu_push(const ui_menu_t *m);     /* into a submenu (from an action) */
void ui_menu_back(void);                   /* one level up (at the root: nothing) */
void ui_menu_draw(void);
void ui_menu_header(void);                 /* the header alone, drawn and sent again (its chrome changed) */
void ui_menu_tick(void);
bool ui_menu_touch(touch_event_t ev, int x, int y);
bool ui_menu_button(int btn);
int  ui_menu_index(void);                  /* the row an action runs for */
void ui_menu_show_row(int i);              /* from an on_open: open on the page that holds row i */
int  ui_menu_depth(void);                  /* 0 = the root shown */
int  ui_menu_page(void);                   /* the page shown of this level */
int  ui_menu_pages(void);                  /* pages of this level */
int  ui_menu_per(void);                    /* buttons a page of this level (6 or 8) */
/* Button k of this level's page (0 .. ui_menu_per() - 1): where it is drawn; a tap goes to
 * the nearest one. */
void ui_menu_slot_rect(int k, int *x, int *y, int *w, int *h);
