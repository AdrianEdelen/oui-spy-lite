/**
 * app_doom.h - DOOM, the module (app_doom.cpp), for the shell and the console. Only in a build with RB_DOOM
 * (env recon_doom); lib/doom/README.md says where the game comes from and what its license asks.
 */
#pragma once

#if defined(RB_DOOM) && RB_DOOM
#include <Arduino.h>

/* The shell's loop, every pass, whichever screen is up. A game that was left saves on its own task and
 * takes a moment: once it is done its memory goes back here, and if it could not save, a toast says so.
 * True: DOOM's own QUIT GAME was picked, take the module off the screen. */
bool app_doom_pass(void);
bool app_game_open();
int app_game_display();
bool app_game_map(uint8_t *out);

/* A toast comes up for so long: while DOOM is played, a tap on it asks whether to go where it is from. From any
 * task. */
void app_doom_toast(const char *text, uint32_t ms);

/* The console's `doom`. */
bool doom_console(const String &rest);
#endif
