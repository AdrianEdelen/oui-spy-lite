/**
 * quake_port.h - Quake 2 (the free demo: its three levels, and matches on them) run on a task of its own for the Recon,
 * as its DOOM and its Wolfenstein 3D are: what it needs of the board goes through the same host (doom_host_t,
 * doom/doom_port.h).
 *
 *   quake_file_check   is the card's pak0.pak the demo's, all of it there? DOOM_WAD_*.
 *   quake_port_run     one game, from start to finish: it loads, plays, saves on the way out, gives back everything it
 *                      took, returns. It draws and waits through the host's calls only, all on the caller's task.
 *
 * Quake 2 wants 16 MB; the Recon has about 4 to spare while everything else runs on. So all that is only ever read, the
 * models, their skins, the walls, the level's light and corners, lies in the spare slot of the flash and is used there
 * (quake_shelf.c, doom_host_t.slot): laid out from the card the first time, which takes a minute.
 *
 * Quake 2, (C) 1997-2001 Id Software, Inc.; the port for the ESP32-S3 it comes from: Quake2-ESP32S3, (C) its authors
 * (README.md). GPL, version 2 or any later one (LICENSE).
 */
#pragma once
#include "doom_port.h"

#ifdef __cplusplus
extern "C" {
#endif

int quake_file_check(doom_host_t *h, char *name, size_t namelen);
int quake_port_run(doom_host_t *h);

#ifdef __cplusplus
}
#endif
