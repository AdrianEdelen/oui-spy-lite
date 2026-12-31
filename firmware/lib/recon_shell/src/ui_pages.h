/**
 * ui_pages.h - paged settings screens and an on-screen keyboard for apps.
 *
 * A pager is a series of pages, each a title and up to UI_ROWS rows. A page
 * is laid out like the home screen: a 3 x 2 grid of tiles (ui_kit.h), one
 * per row, the label at the top of the tile and the value large under it
 * (a row with no value is a button: its label is the tile's title). Swipe
 * left / right, tap the edge arrows or press USR1 to change page; tap a
 * tile to run its action. Values are checked once a second and a tile is
 * drawn again only when its value changed. A page can draw itself instead
 * (custom != NULL): it draws the grid area of ui_screen(), the pager sends
 * it.
 *
 * Confirmation: an action that calls ui_confirm() and gets false leaves its
 * tile armed (yellow, TAP AGAIN) for 3 s, like the home screen's mode tiles.
 *
 * The keyboard takes over the screen until OK or CANCEL; while it is open
 * the app hands it every touch (ui_kb_active / ui_kb_touch).
 */
#pragma once

#include "shell.h"
#include "ui_kit.h"

#define UI_ROWS   6

typedef struct {
    const char *label;
    void (*value)(char *out, size_t n);   /* may be NULL */
    void (*action)(void);                 /* may be NULL: an info row */
} ui_row_t;

typedef struct {
    const char *title;
    const ui_row_t *rows;
    int count;
    void (*custom)(void);                 /* draws the grid area of ui_screen() instead of rows */
} ui_page_t;

typedef struct {
    const char *app;                      /* "SETTINGS" */
    const ui_page_t *pages;
    int count;
    int page;
} ui_pager_t;

void ui_pager_draw(ui_pager_t *p);
void ui_pager_refresh(ui_pager_t *p);     /* values only, cheap */
bool ui_pager_touch(ui_pager_t *p, touch_event_t ev, int x, int y);
bool ui_pager_button(ui_pager_t *p, int btn);
void ui_pager_tick(ui_pager_t *p);        /* once a second refresh */

/* A row action that only fires on the second tap within 3 s. */
bool ui_confirm(const char *what);
const char *ui_confirm_pending(void);     /* what waits for its second tap, or NULL */
void ui_confirm_cancel(void);

/* ------------------------------------------------------------- keyboard */
typedef void (*ui_kb_done_t)(const char *text, bool ok);
void ui_kb_open(const char *title, const char *initial, int maxlen, ui_kb_done_t done);
bool ui_kb_active(void);
void ui_kb_redraw(void);                  /* all of it again (a new theme) */
bool ui_kb_touch(touch_event_t ev, int x, int y);
void ui_kb_abort(void);                   /* the app is leaving: close, no callback */
void ui_kb_cancel(void);                  /* back (the bottom button twice): as its CANCEL, or the key card's */

/* A number (a frequency, ...) is typed on the number pad (numpad_core.h), never on the full
 * keyboard: a phone's pad, 1 2 3 / 4 5 6 / 7 8 9 / DEL 0 OK, with CANCEL, in the keyboard's place
 * (ui_kb_active / ui_kb_touch / ui_kb_redraw / ui_kb_abort / ui_kb_cancel work on it, so every app
 * that hosts the keyboard hosts it). The title goes over the number in two lines of size 2 at most,
 * 114 px wide (the range it takes: "MHZ 2095-2715, 4730-6000"); `initial`'s digits show picked, the
 * first digit typed taking their place; at most maxdigits (NP_MAX) digits. done(digits, ok) on OK
 * or CANCEL. */
void ui_numpad_open(const char *title, const char *initial, int maxdigits, ui_kb_done_t done);

/* A key to read, in the keyboard's place (ui_kb_active / ui_kb_touch / ui_kb_redraw / ui_kb_abort
 * work on it, so every app that hosts the keyboard hosts it): the title, the key large, a line to
 * three of its '-' groups, CANCEL and okLabel under it. done(key, ok) when one is tapped. */
void ui_key_card(const char *title, const char *key, const char *okLabel, ui_kb_done_t done);
