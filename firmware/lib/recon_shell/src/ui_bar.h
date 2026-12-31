/**
 * ui_bar.h - the bottom bar, the same on every screen (it was the main menu's): what the Recon has
 * on the left (the GPS fix, the phone when the fix is the phone's, the SD card, Bluetooth), the
 * screen's page dots in the middle (or what was just found, rolling in), the battery on the right.
 *
 * It is an overlay (ui_kit.h): composited into every write to the panel, under the toast and the
 * PIN box, so no screen draws it, paints over it or makes it flicker. A screen keeps its own
 * drawing above UI_BAR_Y and hands its page dots over (ui_bar_dots); the shell keeps the rest up
 * to date (ui_bar_tick: each part is drawn again only when what it shows has changed).
 */
#pragma once

#include "shell.h"

/* The bar's strip, UI_BAR_Y .. LCD_H - 1, black but for its row of runes and text (12 px from
 * UI_BAR_ROW, in the strip's middle): a screen's own drawing ends above UI_BAR_Y (rows 0 ..
 * UI_BODY_H - 1), as the main menu's tiles do. No line between the two: the row stands clear. */
#define UI_BAR_Y   147
#define UI_BAR_ROW 154
#define UI_BAR_H   (LCD_H - UI_BAR_Y)
#define UI_BODY_H  UI_BAR_Y

void ui_bar_init(void);                    /* the shell, before the first screen */
/* The page dots in the middle: n pages, cur the one shown (n < 2: none). Drawn at once when they
 * change. They are the screen's that set them: the shell clears them as an app opens, and a whole
 * new screen (ui_push_all) clears them unless it set them since the last whole one, so a screen
 * with pages sets them each time it draws itself whole, before it sends itself. */
void ui_bar_dots(int n, int cur);
void ui_bar_frame(void);                   /* ui_push_all, before its write: a whole screen goes out */
void ui_bar_redraw(void);                  /* all of it again, in the theme's colours */
void ui_bar_tick(uint32_t now);            /* the shell, every pass */
/* What was just found, shown as if it had just been: 1 a drone, 2 a detection, touching no data
 * (`uialert drone|det TEXT`). */
void ui_bar_alert_preview(int kind, const char *text);
/* Shows or hides the bar; the shell shows it as each app opens. No screen hides it (FPV's picture,
 * too, ends above the bar), and the boot clip plays before the bar starts. */
void ui_bar_show(bool on);
bool ui_bar_shown(void);

void ui_bar_exchange(bool *on, int *dots, int *current);
const char *ui_bar_alert_text(int *kind);
#if defined(RB_DOOM) && RB_DOOM
/* What the ticker shows now, for a tap on it in DOOM: 1 a drone, 2 a detection, its name in text (40); 0 nothing. */
int ui_bar_alert(char *text, size_t n);
#endif
