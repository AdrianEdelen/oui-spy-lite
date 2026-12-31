/*
 * cap_del.h - `capdel *` (mode_ctl.cpp): every capture a board keeps, deleted in one command.
 * The card's part is here, with no hardware, so test/host/cap_del_test.cpp runs it on a folder
 * standing in for the card: which files are captures, their names taken in one pass over the
 * folder, then removed a few a shell loop pass (hundreds take a while: the screen and the links
 * keep their passes), what stays and why, and the lines that say so:
 *   CAPDEL {"deleted":n,"left":m}       once a second while card files are left (mode_ctl.cpp)
 *   CAPDEL {"deleted":n,"left":0,"failed":f,"kept":[{"name":"..","why":".."}],"done":true}
 *   OK capdel * <n> deleted[, <k> kept (<name> <why>, ...)][, <f> failed]
 * deleted counts the copies in memory mode_ctl.cpp dropped too; failed, the files the card would
 * not remove (or still held when it went).
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CAPDEL_NAME 40      /* room for a name: a capture's is at most 36 characters */
#define CAPDEL_KEEP 4       /* what can stay: the running capture's file and copy, two sessions */
#define CAPDEL_LINE 480     /* room for the longest line (four kept, the largest counts) */

/* A name capfiles lists and capdel * takes: *.pcap or *.pcapng (any case), 6 to 36 characters. */
bool capdel_is_capture(const char *name);

typedef struct {
    char *names;            /* n names, CAPDEL_NAME bytes each, grown by capdel_add */
    int n, cap, i;          /* i: the next to go */
    int gone, failed, nkept;
    char kept[CAPDEL_KEEP][CAPDEL_NAME];
    const char *why[CAPDEL_KEEP];
} CapDel;

/* The card, to capdel_step: why a file must stay now (NULL: it may go); its removal (0 gone,
 * 1 not there any more, -1 the card refused); the card still in; the time in ms. */
typedef struct {
    const char *(*busy)(const char *name);
    int (*remove)(const char *name);
    bool (*ready)(void);
    uint32_t (*ms)(void);
} CapDelCard;

/* [name] stays, for [why] (a string that lives on); past CAPDEL_KEEP only counted as gone from
 * the list, never deleted. */
void capdel_keep(CapDel *d, const char *name, const char *why);

/* One more name to delete, the list grown with [grow] (realloc's contract); false when it has no
 * room (the rest go at the next capdel *) or the name is no capture's. */
bool capdel_add(CapDel *d, const char *name, void *(*grow)(void *p, size_t n));

/* Removes files for at most [budget_ms]; true when none are left. A card gone: what is left
 * counts as failed. */
bool capdel_step(CapDel *d, const CapDelCard *card, uint32_t budget_ms);

/* The lines, as snprintf: the length the line needs (no newline), [out] always terminated. */
int capdel_progress_line(const CapDel *d, char *out, size_t n);
int capdel_done_line(const CapDel *d, char *out, size_t n);
int capdel_ok_line(const CapDel *d, char *out, size_t n);

#ifdef __cplusplus
}
#endif
