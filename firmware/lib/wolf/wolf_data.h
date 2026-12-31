/**
 * wolf_data.h - Wolfenstein 3D's eight files (the free first episode, *.WL1), read and unpacked. Plain C, the files
 * through the caller. Tested on the host (test/host/wolf).
 *
 *   VSWAP      walls and figures, and the recorded sounds, in pages of 4 KB at most: read once, kept as they are
 *   VGAGRAPH   pictures, letters, texts, the demos, each packed by itself (Huffman): unpacked as they are asked for
 *   GAMEMAPS   the ten levels, packed twice (Carmack, then runs of the same)
 *   AUDIOT     effects for the PC's speaker and its sound card, and the music (wolf_snd.h)
 *   VGAHEAD, VGADICT, MAPHEAD, AUDIOHED   where each piece of those begins, and how it is packed
 *
 * How each is packed: ID_CA, ID_PM. Wolfenstein 3D, (C) 1992 Id Software, Inc.; Wolf4SDL (C) 2007-2011 Moritz "Ripper"
 * Kroll; Intenseflow (C) 2010-2026 Fabian Greffrath. GPL, version 2 or any later one (LICENSE).
 *
 * The files are somebody else's: every number in them is looked at before it is used.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

enum { WOLF_VSWAP, WOLF_VGAGRAPH, WOLF_GAMEMAPS, WOLF_AUDIOT, WOLF_VGAHEAD, WOLF_VGADICT, WOLF_MAPHEAD, WOLF_AUDIOHED, WOLF_FILES };
extern const char *const wolf_file[WOLF_FILES];         /* "VSWAP.WL1" ... */

#define WOLF_CHUNKS     156             /* in VGAGRAPH; their numbers: wolf_gfx.h */
#define WOLF_MAPS       10
#define WOLF_AUDIO      288             /* in AUDIOT: 3 x 87 effects, 27 pieces of music */

typedef struct wolf_io {
    void *ctx;
    void *(*mem)(void *ctx, size_t n);                  /* NULL: there is none left */
    void (*mem_free)(void *ctx, void *p);
    uint32_t (*size)(void *ctx, int file);              /* 0: it is not there */
    bool (*read)(void *ctx, int file, uint32_t off, void *to, uint32_t n);
} wolf_io_t;

typedef struct {
    wolf_io_t io;
    uint8_t *swap;                      /* VSWAP.WL1 as it is */
    uint32_t swapSize;
    uint16_t pages, sprites, sounds;    /* how many, the first figure's, the first sound's */
    uint32_t chunk[WOLF_CHUNKS + 1];    /* where each begins in VGAGRAPH */
    uint16_t node[256][2];              /* VGADICT */
    uint16_t pic[148][2];               /* each picture's width and height, from chunk 3 on */
    uint16_t pics;
    uint32_t audio[WOLF_AUDIO + 1];
    uint16_t rlew;
    uint32_t map[WOLF_MAPS][3];         /* where its planes are: plane 0, plane 1; their lengths */
    char name[WOLF_MAPS][16];
} wolf_data_t;

enum { WOLF_DATA_OK, WOLF_DATA_GONE, WOLF_DATA_READ, WOLF_DATA_NOT, WOLF_DATA_MEMORY };

/* Is it the free episode, all of it? Reads the small files; which: the file that is wrong. */
int wolf_data_open(wolf_data_t *d, const wolf_io_t *io, int *which);
/* Walls, figures and sounds into memory (743 KB). */
int wolf_data_swap(wolf_data_t *d);
void wolf_data_close(wolf_data_t *d);

/* A page of VSWAP and its length; NULL: there is none. */
const uint8_t *wolf_page(const wolf_data_t *d, int page, int *len);
/* A wall: 64 x 64, post by post. */
static inline const uint8_t *wolf_wall(const wolf_data_t *d, int page) { return wolf_page(d, page, NULL); }
/* A chunk of VGAGRAPH, unpacked, from the host's memory (the caller gives it back); *n: its length. NULL: not there, or no room. */
uint8_t *wolf_chunk(wolf_data_t *d, int chunk, uint32_t *n);
/* A level's two planes, 64 x 64 each. */
int wolf_map(wolf_data_t *d, int map, uint16_t *walls, uint16_t *things);

#ifdef __cplusplus
}
#endif
