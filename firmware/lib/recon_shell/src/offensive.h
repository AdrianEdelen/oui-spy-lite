/**
 * offensive.h - OFFENSIVE, the page of tiles behind a code, and SETTINGS > CODE, the pad that
 * unlocks it (app_offensive.cpp).
 */
#pragma once

#include "shell.h"

/* The code has been entered (kept in NVS): MODULES ends with the OFFENSIVE tile. */
bool offensive_unlocked(void);

/* SETTINGS > CODE: three keys take the screen. While it is up SETTINGS hands it its touches
 * (but the swipe right that goes back) and its tick; it draws itself on its first tick, after
 * the menu has drawn itself for the row that opened it. */
void code_pad_open(void);
bool code_pad_active(void);
void code_pad_close(void);                    /* back to the menu, or the app is leaving: nothing drawn */
void code_pad_draw(void);                     /* all of it again (a new theme) */
bool code_pad_touch(touch_event_t ev, int x, int y);
void code_pad_tick(void);
