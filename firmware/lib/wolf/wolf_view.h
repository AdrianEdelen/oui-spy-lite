/**
 * wolf_view.h - what Wolfenstein 3D looks like: the level as a man sees it, the status bar, and the game's own pictures
 * and letters, all drawn into a sheet of 320 pixels a row, a byte each, in the game's 256 colours (wolf_pal). Plain C.
 *
 * WL_DRAW, WL_SCALE, ID_VH. Wolfenstein 3D, (C) 1992 Id Software, Inc.; Wolf4SDL (C) 2007-2011 Moritz "Ripper" Kroll;
 * Intenseflow (C) 2010-2026 Fabian Greffrath. GPL, version 2 or any later one (LICENSE).
 *
 * The other players in a match look like the SS man, each in his own colour: the free file has no better body, and
 * theirs is the only one that walks, stands, shoots and falls.
 */
#pragma once
#include "wolf_data.h"
#include "wolf_sim.h"
#ifdef __cplusplus
extern "C" {
#endif

#define WOLF_W 320

/* Pieces of VGAGRAPH, unpacked as they are first asked for, and kept. */
typedef struct {
    wolf_data_t *d;
    uint8_t *at[WOLF_CHUNKS];
    bool failed;                        /* one could not be read, or there was no memory */
} wolf_art_t;

typedef struct { uint8_t *at; int tall; } wolf_sheet_t;         /* WOLF_W a row */

void wolf_art_free(wolf_art_t *a);
/* A picture, row by row, and how big it is; NULL: it is not there. */
const uint8_t *wolf_pic(wolf_art_t *a, int chunk, int *wide, int *tall);
/* ... onto the sheet, x, y its upper left corner; what lies outside is left out. clear: this colour is see-through (-1: none). */
void wolf_put(wolf_art_t *a, const wolf_sheet_t *s, int chunk, int x, int y, int clear);
void wolf_fill(const wolf_sheet_t *s, int x, int y, int wide, int tall, uint8_t colour);

/* Letters: font 1 (small) or 2; the width of a line of them. */
int wolf_text_wide(wolf_art_t *a, int font, const char *text);
int wolf_text_tall(wolf_art_t *a, int font);
int wolf_text(wolf_art_t *a, const wolf_sheet_t *s, int font, int x, int y, uint8_t colour, const char *text);     /* returns where it ends */

/* Are all the figures what they say they are? Once, after wolf_data_swap: the rest takes them as they come. */
bool wolf_figures_ok(const wolf_data_t *d);
/* What man `me` sees: s->tall rows of it (even). posts, spots: from his last step, or wolf_look's. sign: "DEMO" over it. */
void wolf_view(const wolf_t *w, const wolf_data_t *d, int me, const wolf_spots_t *spots, const wolf_post_t posts[WOLF_WIDE], const wolf_sheet_t *s, bool sign);

/* One figure by itself (its number among them), cx its middle, half as wide and tall, its feet at the sheet's foot.
 * seat: 0 .. 3 the SS man in that player's colour, -1 as he is. */
void wolf_figure(const wolf_data_t *d, int n, int cx, int half, int seat, const wolf_sheet_t *s);

/* The game's status bar under it: rows 4 .. 36 of its 40, the blue of it with nothing cut off. */
#define WOLF_BAR_TALL 33
typedef struct { int32_t score; int16_t floor, lives, health, ammo, keys; uint8_t weapon, face; } wolf_bar_t;     /* face: its chunk */
void wolf_bar(wolf_art_t *a, const wolf_sheet_t *s, int y, const wolf_bar_t *b);
int wolf_face(const wolf_man_t *m);

#ifdef __cplusplus
}
#endif
