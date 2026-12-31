/**
 * wolf_port.h - Wolfenstein 3D (the free first episode) run on a task of its own for the Recon, the way its DOOM is:
 * what the game needs of the board, what it is fed, how it sounds and what happens in it go through the same host
 * (doom_host_t, doom/doom_port.h), so whoever can run the one can run the other.
 *
 *   wolf_files_check   are the game's eight files there, and are they the free episode's? DOOM_WAD_*.
 *   wolf_port_run      one game, from start to finish: it loads, plays, saves on the way out, gives back everything it
 *                      took, returns. It draws and waits through the host's calls only, all on the caller's task.
 *
 * THE PICTURE is 320 x 147, over the Recon's own bar:
 *   in play          114 rows of the level (nothing squeezed: less floor and ceiling than a PC showed), and under it the
 *                    game's status bar, every number of it as it was. Change View: the level over all 147, health and
 *                    ammo over it.
 *   whole pictures   the title, the credits: their 200 rows squeezed into 147, each the mean of the rows it covers.
 *   pages to read    at their own size, rolled up.
 *   menus, scores, the tally   their letters and pictures at their own size, laid out anew.
 *
 * It starts as Wolfenstein 3D does: the PC-13 page while it loads, the title, and its main menu. The game as it was left
 * is Load Game's first line. The controls are DOOM's on the Recon (doom_ctl.h): tilt walks and turns, USR1 opens,
 * held it steps sideways, USR2 fires, a swipe takes another weapon; USR1 or a finger held for two seconds goes back to
 * the menu, for four out of the game, saved; USR2 held for two asks whether to leave.
 *
 * Between two to four Recons, which the game never had: New Game has Deathmatch and Co-op under its episode.
 *
 * Wolfenstein 3D, (C) 1992 Id Software, Inc.; Wolf4SDL (C) 2007-2011 Moritz "Ripper" Kroll; Intenseflow (C) 2010-2026
 * Fabian Greffrath. GPL, version 2 or any later one (LICENSE).
 */
#pragma once
#include "doom_port.h"

#ifdef __cplusplus
extern "C" {
#endif

/* name: what is there ("WOLFENSTEIN 3D"), or the file that is missing or is not the free game's. Takes h->mem. */
int wolf_files_check(doom_host_t *h, char *name, size_t namelen);
int wolf_port_run(doom_host_t *h);

#ifdef __cplusplus
}
#endif
