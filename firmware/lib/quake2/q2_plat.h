/**
 * q2_plat.h - what the engine (q2/) finds in place of a computer. Every file of it is built with this one first
 * (build_flags.py, -include), so its sources stay as they are: its files, its memory and its prints are the host's
 * (doom_host_t, lib/doom/doom_port.h), through quake_files.c and quake_port.c.
 */
#pragma once

#include <ctype.h>
#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Names that DOOM, Wolfenstein 3D or the Recon has too */
#define H q2_H
#define M_Init q2_M_Init
#define R_DrawSprite q2_R_DrawSprite
#define R_Init q2_R_Init
#define R_InitTextures q2_R_InitTextures
#define R_SetupFrame q2_R_SetupFrame
#define S_Init q2_S_Init
#define S_StartSound q2_S_StartSound
#define V_Init q2_V_Init
#define WritePCXfile q2_WritePCXfile
#define Z_Free q2_Z_Free
#define Z_FreeTags q2_Z_FreeTags
#define Z_Malloc q2_Z_Malloc
#define crosshair q2_crosshair
#define deathmatch q2_deathmatch
#define numnodes q2_numnodes

/* Files: a piece of pak0.pak, or one of the game's own on the card (saves, settings). */
typedef struct q2_file q2_file_t;
q2_file_t *q2_fopen(const char *name, const char *how);
int q2_fclose(q2_file_t *f);
size_t q2_fread(void *to, size_t size, size_t n, q2_file_t *f);
size_t q2_fwrite(const void *from, size_t size, size_t n, q2_file_t *f);
int q2_fseek(q2_file_t *f, long off, int whence);
long q2_ftell(q2_file_t *f);
int q2_remove(const char *name);
int q2_fprintf(q2_file_t *f, const char *fmt, ...);
/* A file of the game's: where it is and how long, -1 not there (quake_files.c). */
int q2_pak_find(const char *name, uint32_t *at);
bool q2_pak_read(uint32_t at, void *to, uint32_t n);

void *q2_malloc(size_t n);
void *q2_calloc(size_t n, size_t m);
void q2_free(void *p);
void *q2_fast(size_t n);                        /* a little of the quick memory inside the chip, NULL: none to spare */
void q2_fast_free(void *p);
char *q2_strdup(const char *s);
int q2_rand(void);
int q2_print(const char *fmt, ...);
void quake_loading(void);

#ifndef Q2_PLAT_ITSELF
#define FILE    q2_file_t
#define fopen   q2_fopen
#define fclose  q2_fclose
#define fread   q2_fread
#define fwrite  q2_fwrite
#define fseek   q2_fseek
#define ftell   q2_ftell
#define fflush(f) ((void)(f))
#define fprintf q2_fprintf
#undef remove
#define remove  q2_remove
#define malloc  q2_malloc
#define calloc  q2_calloc
#define free    q2_free
#undef strdup
#define strdup  q2_strdup
#define rand    q2_rand
#define printf  q2_print
#undef stdout
#undef stderr
#define stdout  NULL
#define stderr  NULL
#endif

/* where a variable or a function is to lie: all of the engine's are in the window (quake_window.ld) */
#define EXT_RAM_BSS
#define IRAM_ATTR
#define DRAM_ATTR

/* What never changes goes to the shelf, the spare slot of the flash, and is used there in place (quake_shelf.c).
 * keep: n bytes as they are, NULL if there is no room: then the caller keeps his own. */
enum { Q2_SHELF_WALK, Q2_SHELF_WALKED, Q2_SHELF_DRAWN };       /* a level's: what is walked on, all of that is there, what is drawn */
void q2_shelf_level(int part);                  /* ... begins: what the last one kept is let go */
const void *q2_shelf_keep(const void *p, int n);
/* A lump of a level, count times `in` bytes at `at` of the file, made into `out` bytes each by fn and laid on the shelf,
 * a piece at a time. *held: no room there, it lies in the arena and is the caller's to free. NULL: no memory. */
typedef void (*q2_part_t)(const void *in, void *out, int first, int count);
void *q2_shelf_lump(FILE *f, int at, int count, int in, int out, q2_part_t fn, int *held);
const void *QG_FindAsset(const char *name, int *size);         /* a model, a skin, a wall that lies there for good */
/* fn for every item from 0 up, on both cores, each taking the next one as it gets to it; part: which of the two it is on. */
void QG_Parallel(void (*fn)(void *arg, int item, int part), void *arg, int items);
/* fn on the other core while this one goes on; here and now if there is none. QG_Parallel and QG_Aside settle it first.
 * false: it is done already. */
bool QG_Aside(void (*fn)(void *arg), void *arg);
void QG_Settle(void);
void Q_MapLoading(void);                        /* another level comes: what the last one needed goes */
