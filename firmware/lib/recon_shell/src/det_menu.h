/**
 * det_menu.h - DETECTOR's menu on the Recon's screen: what it watches for.
 *
 * Opened from MENU on the detections list (blue_live.cpp), from the block a list with nothing
 * in it shows, and from WATCH FOR on the firmware's own screen (app_blue.cpp). A ui_menu grid
 * (ui_menu.h): page 1 the eight presets that are surveillance and tracking gear, one tap each
 * (ON lit, OFF dim); page 2 VEHICLES, ALL ON, ALL OFF (asks first), BEEP, the filters that are
 * no preset's when there are any (two taps take them out) and BACK TO THE LIST. Back: a tap on
 * the header, a swipe right on page 1, or that button.
 *
 * The presets are the Detector's own (rb_modectl.h, the names `det preset <name>` and the
 * phone's Detect tab use), so the screen, the console and the app always agree.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "shell.h"

bool det_menu_has(const char *id);          /* this firmware has the menu ("detector") */
void det_menu_open(void (*back)(void));     /* its first page; back() runs when it closes */
bool det_menu_active(void);
void det_menu_close(void);                  /* the app leaves or the firmware stops: shut, no back() */
void det_menu_redraw(void);                 /* all of it again (a new theme) */
void det_menu_tick(void);
bool det_menu_touch(touch_event_t ev, int x, int y);
bool det_menu_button(int btn);
bool det_menu_back(void);                   /* back one level (App.back): it closes; false while shut */

/* What the Detector watches for, as the screen names it: the presets on, in the menu's order,
 * and the filters that are no preset's. Pointers to constant names; 0 when it is not running. */
int det_watch_names(const char **out, int max, int *others);
/* For the WATCH FOR tile on the firmware's screen: "8 PRESETS", "NOTHING". */
void det_watch_summary(char *o, size_t n, uint16_t *col);
