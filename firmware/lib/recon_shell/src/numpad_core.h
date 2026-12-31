#pragma once
/**
 * numpad_core.h - the number pad (ui_pages.h ui_numpad_open): where its keys are and what a tap
 * does to the number. A frequency (SDR > FREQ), or any number the Recon asks for, is typed on it,
 * never on the full keyboard.
 *
 * A phone's pad on the right of the screen, above the bottom bar: 1 2 3 / 4 5 6 / 7 8 9 / DEL 0 OK,
 * keys of 62 x 36. On the left the title and the number, large, with CANCEL under them in the pad's
 * bottom row. A tap anywhere on the pad's side goes to the nearest key; on the left only CANCEL
 * takes one.
 *
 * The number it opens with (the frequency tuned now) shows picked: the first digit typed takes its
 * place, so a new one is typed straight in; DEL takes its last digit off and keeps the rest, to
 * change the end of it. OK gives what is typed (the number it opened with, if nothing was), CANCEL
 * gives it back untouched.
 *
 * Plain C, no hardware: host-tested (test/host/numpad_test.cpp).
 */
#include <stdbool.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NP_SCREEN_W 320                          /* LCD_W */
#define NP_BODY_H   147                          /* UI_BODY_H: the bottom bar from here down */
#define NP_COLS     3
#define NP_ROWS     4
#define NP_KEY_W    62
#define NP_KEY_H    36
#define NP_X        (NP_SCREEN_W - NP_COLS * NP_KEY_W)   /* 134: the pad's left edge; left of it the number */
#define NP_Y        (NP_BODY_H - NP_ROWS * NP_KEY_H)     /* 3: the rows end at the bottom bar */
#define NP_LAST_Y   (NP_Y + (NP_ROWS - 1) * NP_KEY_H)    /* 111: the bottom row (DEL 0 OK, and CANCEL) */
#define NP_MAX      12                           /* the most digits it takes */

/* Keys: the digits as themselves, then these. */
enum { NP_K_NONE = -1, NP_K_DEL = 10, NP_K_OK = 11, NP_K_CANCEL = 12 };

/* What a key did. */
enum { NP_R_NONE, NP_R_TYPED, NP_R_OK, NP_R_CANCEL };

typedef struct {
    char text[NP_MAX + 1];
    int max;
    bool fresh;        /* the number it opened with, untouched: a digit replaces it */
} np_t;

/* The key at row r, column c of the pad (r 0 .. 3, c 0 .. 2). */
static inline int np_key_rc(int r, int c)
{
    if (r < NP_ROWS - 1) return r * NP_COLS + c + 1;              /* 1 .. 9 */
    return c == 0 ? NP_K_DEL : c == 1 ? 0 : NP_K_OK;
}

/* Where key k is drawn: its cell (the block inside it leaves a pixel each side). False for a key not
 * on the pad (CANCEL: np_cancel_rect). */
static inline bool np_key_rect(int k, int *x, int *y)
{
    for (int r = 0; r < NP_ROWS; ++r)
        for (int c = 0; c < NP_COLS; ++c)
            if (np_key_rc(r, c) == k) {
                *x = NP_X + c * NP_KEY_W;
                *y = NP_Y + r * NP_KEY_H;
                return true;
            }
    return false;
}

/* CANCEL's cell: the left side's width, in the bottom row. */
static inline void np_cancel_rect(int *x, int *y, int *w, int *h)
{
    *x = 0;
    *y = NP_LAST_Y;
    *w = NP_X;
    *h = NP_KEY_H;
}

/* The key a tap at x, y lands on: on the pad's side the nearest one, on the left CANCEL in the
 * bottom row and nothing above it; nothing on the bottom bar or off the screen. */
static inline int np_key_at(int x, int y)
{
    if (x < 0 || y < 0 || x >= NP_SCREEN_W || y >= NP_BODY_H) return NP_K_NONE;
    if (x < NP_X) return y >= NP_LAST_Y ? NP_K_CANCEL : NP_K_NONE;
    int c = (x - NP_X) / NP_KEY_W, r = (y - NP_Y) / NP_KEY_H;
    if (y < NP_Y) r = 0;
    if (c > NP_COLS - 1) c = NP_COLS - 1;
    if (r > NP_ROWS - 1) r = NP_ROWS - 1;
    return np_key_rc(r, c);
}

/* Opens on `initial`'s digits (anything else in it left out), at most `max` of them (1 .. NP_MAX). */
static inline void np_open(np_t *p, const char *initial, int max)
{
    int n = 0;
    p->max = max < 1 ? 1 : max > NP_MAX ? NP_MAX : max;
    for (const char *s = initial; s && *s && n < p->max; ++s)
        if (*s >= '0' && *s <= '9') p->text[n++] = *s;
    p->text[n] = 0;
    p->fresh = n > 0;
}

/* Key k pressed. */
static inline int np_press(np_t *p, int k)
{
    int n = (int)strlen(p->text);
    if (k >= 0 && k <= 9) {
        if (p->fresh) n = 0;                                        /* the picked number goes */
        else if (n >= p->max) return NP_R_NONE;                    /* full: nothing */
        p->text[n] = (char)('0' + k);
        p->text[n + 1] = 0;
        p->fresh = false;
        return NP_R_TYPED;
    }
    if (k == NP_K_DEL) {
        if (!n) return NP_R_NONE;
        p->text[n - 1] = 0;
        p->fresh = false;
        return NP_R_TYPED;
    }
    if (k == NP_K_OK) return NP_R_OK;
    if (k == NP_K_CANCEL) return NP_R_CANCEL;
    return NP_R_NONE;
}

#ifdef __cplusplus
}
#endif
