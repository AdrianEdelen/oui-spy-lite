#pragma once
/**
 * midi_keys_core.h - the touch keyboard and the drum pads of the SENSORS screen's KEYS and PADS pages
 * (app_sensors.cpp, M5Stack's MIDI units): where each key and pad is, what is under a finger, and what the
 * one or two fingers hold from pass to pass. In plain C so the host tests drive it
 * (test/host/midi_core_test.cpp).
 *
 * A key sounds as the finger lands, not as it lifts, so the first report of a touch counts, and two kinds of
 * it do not: one at the very place the last touch ended (the controller's registers keep it), and one near an
 * edge (the finger still landing: it may be the key beside it). Those wait for the next report (MK_SURE_MS).
 * A key held stays held until the finger is clearly off it (MK_SLACK); a finger that slides on to the next
 * one plays that.
 */
#include <stdbool.h>
#include <stdint.h>

#include "midi_core.h"

typedef struct {
    int16_t x, y, w, h;
} mk_rect_t;

/* ------------------------------------------------------------------ where they are */
/* The keyboard: an octave and the C over it, eight white keys and five black ones, numbered in semitones from
 * the C on its left. The panel's whole width, from under the row of buttons down to where the bottom bar
 * starts (147). */
#define MK_KEYS     13
#define MK_KEYS_X   5
#define MK_KEYS_Y   55
#define MK_KEYS_H   92
#define MK_WHITE_W  39          /* from one white key to the next, the gap between them (MK_GAP) in it */
#define MK_GAP      2
#define MK_BLACK_W  27
#define MK_BLACK_H  55

/* The white keys left of semitone i (a black key lies over the edge between the two beside it). */
static inline int mk_whites(int i)
{
    static const int8_t k[MK_KEYS] = { 0, 1, 1, 2, 2, 3, 4, 4, 5, 5, 6, 6, 7 };
    return k[i];
}

static inline mk_rect_t mk_key(int i)
{
    mk_rect_t r;
    const int at = MK_KEYS_X + mk_whites(i) * MK_WHITE_W;
    const bool black = midi_black(i);
    r.x = (int16_t)(black ? at - MK_GAP / 2 - MK_BLACK_W / 2 : at);
    r.y = MK_KEYS_Y;
    r.w = black ? MK_BLACK_W : MK_WHITE_W - MK_GAP;
    r.h = black ? MK_BLACK_H : MK_KEYS_H;
    return r;
}

/* The pads: four to a row, two rows; at their right there is room for a column of buttons. */
#define MK_PADS_X   4
#define MK_PADS_Y   21
#define MK_PAD_W    62          /* "COWBELL" in it */
#define MK_PAD_H    61
#define MK_PAD_GAP  4
static inline mk_rect_t mk_pad(int i)
{
    mk_rect_t r;
    r.x = (int16_t)(MK_PADS_X + (i % 4) * (MK_PAD_W + MK_PAD_GAP));
    r.y = (int16_t)(MK_PADS_Y + (i / 4) * (MK_PAD_H + MK_PAD_GAP));
    r.w = MK_PAD_W;
    r.h = MK_PAD_H;
    return r;
}

static inline bool mk_in(mk_rect_t r, int x, int y, int slack)
{
    return x >= r.x - slack && x < r.x + r.w + slack && y >= r.y - slack && y < r.y + r.h + slack;
}

/* The key at x, y: the black ones lie over the white ones, the gap between two white keys is the left one's,
 * past either end is the last key, and so is the bottom bar under them. -1: above them. */
static inline int mk_key_at(int x, int y)
{
    if (y < MK_KEYS_Y) return -1;
    for (int i = 0; i < MK_KEYS; i++)
        if (midi_black(i) && mk_in(mk_key(i), x, y, 0)) return i;
    int w = x < MK_KEYS_X ? 0 : (x - MK_KEYS_X) / MK_WHITE_W;
    if (w > 7) w = 7;
    for (int i = 0; i < MK_KEYS; i++)
        if (!midi_black(i) && mk_whites(i) == w) return i;
    return -1;
}

/* The pad at x, y; the gap between two is shared. -1: past them. */
static inline int mk_pad_at(int x, int y)
{
    for (int i = 0; i < MIDI_PADS; i++)
        if (mk_in(mk_pad(i), x, y, MK_PAD_GAP / 2)) return i;
    return -1;
}

/* ------------------------------------------------------------------ the fingers */
#define MK_SLACK    4           /* px: a finger this far off the key it holds still holds it */
#define MK_SURE_MS  24          /* the next report has come by then (one every 20 ms) */

typedef struct {
    bool pads;                  /* the pads, not the keys */
    uint32_t gen;               /* shell_touches': it counts the fingers landing and lifting */
    int8_t held[2];             /* what is held, -1 none; never the same twice */
    bool waiting;               /* a finger landed where the next report says whether it is so */
    uint32_t waitAt;
    int16_t lastX, lastY;       /* the last report seen, whichever touch's it was */
} mk_touch_t;

/* Nothing held (the caller lets go of what was: t->held). */
static inline void mk_clear(mk_touch_t *t, bool pads)
{
    t->pads = pads;
    t->held[0] = t->held[1] = -1;
    t->waiting = false;
}

static inline int mk_at(const mk_touch_t *t, int x, int y) { return t->pads ? mk_pad_at(x, y) : mk_key_at(x, y); }

/* Key i within MK_SLACK of x, y. */
static inline bool mk_near(const mk_touch_t *t, int i, int x, int y)
{
    for (int dy = -MK_SLACK; dy <= MK_SLACK; dy += MK_SLACK)
        for (int dx = -MK_SLACK; dx <= MK_SLACK; dx += MK_SLACK)
            if (mk_at(t, x + dx, y + dy) == i) return true;
    return false;
}

/* Another key than the one at x, y within MK_SLACK of it. */
static inline bool mk_edge(const mk_touch_t *t, int x, int y)
{
    const int i = mk_at(t, x, y);
    for (int dy = -MK_SLACK; dy <= MK_SLACK; dy += MK_SLACK)
        for (int dx = -MK_SLACK; dx <= MK_SLACK; dx += MK_SLACK) {
            const int j = mk_at(t, x + dx, y + dy);
            if (j >= 0 && j != i) return true;
        }
    return false;
}

/* One pass: n fingers (0-2) at x[], y[], and gen, as shell_touches gave them. What was struck is in on[], what
 * was let go in off[] (two of each at most), *non and *noff of them; the same key can be in both, let go first
 * (lifted and struck again between two passes). t->held is what is held from here on. */
static inline void mk_step(mk_touch_t *t, uint32_t now, int n, const int x[2], const int y[2], uint32_t gen, int on[2], int *non,
                           int off[2], int *noff)
{
    const uint32_t moved = gen - t->gen;       /* fingers landed or lifted since the last pass */
    const bool again = n == 1 && moved >= 2;   /* ... this one both: a new touch, though a finger was down then too */
    const bool landing = moved != 0 || t->waiting;
    const bool sure = t->waiting && !moved && (uint32_t)(now - t->waitAt) >= MK_SURE_MS;
    int8_t next[2] = { -1, -1 };
    int k[2] = { -1, -1 };
    bool kept[2] = { false, false }, wait = false;
    *non = *noff = 0;
    if (n > 2) n = 2;
    /* what is held stays so under the finger on it, else under one that has only just left it */
    for (int near = 0; near < 2 && !again; near++)
        for (int f = 0; f < n; f++)
            for (int h = 0; h < 2 && k[f] < 0; h++) {
                const int was = t->held[h];
                if (was < 0 || kept[h] || !(near ? mk_near(t, was, x[f], y[f]) : mk_at(t, x[f], y[f]) == was)) continue;
                k[f] = was;
                kept[h] = true;
            }
    for (int f = 0; f < n; f++) {
        if (k[f] < 0) {                        /* a landing, or a finger slid on to another key */
            k[f] = mk_at(t, x[f], y[f]);
            if (k[f] >= 0 && landing && !sure && (mk_edge(t, x[f], y[f]) || (x[f] == t->lastX && y[f] == t->lastY))) {
                wait = true;
                k[f] = -1;
            }
        }
        if (k[f] >= 0 && next[0] != k[f]) next[next[0] < 0 ? 0 : 1] = (int8_t)k[f];
    }
    for (int h = 0; h < 2; h++) {
        const int was = t->held[h], is = next[h];
        if (was >= 0 && (again || (was != next[0] && was != next[1]))) off[(*noff)++] = was;
        if (is >= 0 && (again || (is != t->held[0] && is != t->held[1]))) on[(*non)++] = is;
    }
    t->held[0] = next[0];
    t->held[1] = next[1];
    if (wait && (!t->waiting || moved)) t->waitAt = now;
    t->waiting = wait;
    if (n > 0) {
        t->lastX = (int16_t)x[0];
        t->lastY = (int16_t)y[0];
    }
    t->gen = gen;
}
