#pragma once
/**
 * skyspy_map.h - SKY SPY's drones on the map (skyspy_map.cpp): MAP in SKY SPY's header (its list, or
 * a drone's detail) opens DASH's MAP on a live drone, centred on it and following it, with its path
 * a solid line. A band over the top of the map says which drone (SKY SPY's name for it), how high,
 * how fast, how far from this Recon and how far its pilot is; PREV and NEXT under the map step
 * through the live drones, round the ends. Live is SKY SPY's: heard in the last minute (DASH_LIVE_MS,
 * the "N LIVE" in its header). A drone with no position yet says so in the band, and the map frames
 * the live drones that have one; with none live, the band says NO LIVE DRONES and the map stays
 * where it is, and the first drone heard is put on.
 *
 * On the map: NEXT, USR1 or a swipe left the next drone; PREV the one before; a tap on a drone or
 * its pilot puts the map on it, a tap on the band back on the one it names (after a drag, FIT or
 * ME). BACK (the strip's last block), USR2, a swipe right, a pull down or a tap on the header go
 * back to SKY SPY as it was. +, -, FIT, ME, a drag and a pinch are the map's own (dash_embed_map).
 */
#include "shell.h"

/* Open on drone mac (its own address; NULL: the first live one, as SKY SPY lists them, that has a
 * position); back() when it closes by going back. */
void skyspy_map_open(const char *title, const char *mac, void (*back)(void));
bool skyspy_map_active(void);
void skyspy_map_close(void);                  /* closed with the list (no back()) */
void skyspy_map_tick(void);
bool skyspy_map_touch(touch_event_t ev, int x, int y);
bool skyspy_map_button(int btn);
void skyspy_map_redraw(void);                 /* all of it again (a new theme) */
