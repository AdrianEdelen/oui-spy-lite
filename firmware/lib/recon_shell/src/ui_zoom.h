/**
 * ui_zoom.h - zoom a list on the Recon's screen with the buttons (ui_zoom.cpp):
 * the one implementation every list of rows uses (WARDRIVE, LIVE, DASH's
 * lists, a firmware's live list, PCAP, AI); the map takes the same steps.
 *
 * A list has a zoom level. Level 0 is the list as it always was, and the
 * furthest out it goes; each step in is the next text size (2, 3, 4) and
 * taller rows, so fewer of them on the screen. Holding the top button steps
 * it in, the bottom one out: a step as the hold starts and one every
 * BTN_REPEAT_MS while it is held (shell.cpp), the first row on the screen
 * staying first. Pinching no longer zooms a list (UZ_PINCH_STEPS: it came
 * in by accident on this small glass); the map keeps its own pinch.
 *
 * A touch that had two fingers is never a tap or a swipe (shell.h), and a
 * list does not scroll with it either: while ui_zoom_poll says UZ_PINCH the
 * list leaves its own drag alone. Each list keeps its level in a ui_zoom_t
 * of its own (static: for the session).
 */
#pragma once

#include "shell.h"

#define UZ_LEVELS  3                  /* 0 (as it always was), 1, 2 */
#define UZ_STEP_PX 40                 /* the fingers' distance change for one step (about 4 mm) */
#define UZ_PINCH_STEPS 0              /* 1: two fingers step a list too (they did, until the buttons) */

typedef struct {
    int8_t level;                     /* 0 .. UZ_LEVELS - 1 */
} ui_zoom_t;

enum { UZ_NONE, UZ_PINCH, UZ_STEP };

/* Every tick while a list is on screen. UZ_NONE: nothing for the list, it
 * does what it always does. UZ_PINCH: two fingers are on it, or were in this
 * touch: no scroll, no swipe (a drag the list began is dropped, not ended).
 * UZ_STEP: a held button stepped the level, lay the list out and draw it
 * again. *ay (may be NULL) is the row to keep in view, on y: 0 for a button,
 * the list's first row. z NULL (a detail, a card): nothing steps, two fingers
 * are still no scroll and no swipe. */
int ui_zoom_poll(ui_zoom_t *z, int *ay);

/* The buttons' steps (shell.cpp): a hold asks for +1 (in) or -1 (out) before
 * the app's tick; ui_zoom_poll takes it for a list, a view with a zoom of its
 * own (the map) with ui_zoom_take (+1, -1, or 0 for none); after the tick
 * the shell drops one nobody took (ui_zoom_clear). */
void ui_zoom_request(int dir);
int ui_zoom_take(void);
void ui_zoom_clear(void);

/* A list's rows at its level, from its level-0 rows: s0 its text size,
 * row_h0 a row's height, lines the lines of text in a row, list_h the
 * height the rows have. A step makes each line 5 px taller (the next text
 * size) and puts 2 px more between a row's lines; the room above, below
 * and between rows stays as it was. fill: rows stretched to share the
 * whole height (blocks that should end where the list does), the lines
 * centred in them. */
typedef struct {
    int level;                        /* the list's level (a list's own tables per level) */
    int s;                            /* text size: s0, one more a step */
    int row_h;                        /* a row (whole rows: list_h / row_h of them) */
    int rows;                         /* rows on the screen, at least 1 */
    int pitch;                        /* line k + 1 starts this much lower than at level 0, over line k */
    int pad;                          /* fill: added above the first line */
} uz_rows_t;
uz_rows_t uz_rows(const ui_zoom_t *z, int s0, int row_h0, int lines, int list_h, bool fill);

/* Where line k of a row starts: y0 at level 0, below the lines above it
 * once they grew. */
static inline int uz_line_y(const uz_rows_t *m, int y0, int k) { return y0 + m->pad + k * m->pitch; }

/* Characters of size s in w px: where a label is cut (as uc_text_w cuts). */
static inline int uz_chars(int w, int s) { return w < 0 ? 0 : (w + s) / (4 * s); }

/* After a step, a scrolling list's first row: the row that was under the
 * fingers (ay; the list's rows start at list_y, h0 px each before, h1 now)
 * stays in view, as near where it was as the new rows allow. A list at its
 * top (where it streams) stays at the top. n rows in all, rows1 on screen. */
int uz_top(int top, int ay, int list_y, int h0, int h1, int rows1, int n);

/* The same for a list paged by its screenful (DASH): the page of the new
 * size that holds the row that was under the fingers. */
int uz_page_top(int top, int ay, int list_y, int h0, int rows0, int rows1, int n);
