#pragma once
/**
 * blue_live.h - a firmware's live list on the Recon's screen (blue_live.cpp):
 * what it captures, scrolling in as it arrives, newest first.
 *
 *   PCAP        every Wi-Fi / 802.15.4 frame: time, channel, type, RSSI,
 *               length, source and SSID (or destination)
 *   BLE SNIFF   every advert: time, PDU, RSSI, length, address, name
 *   DETECTOR    each hit (this node's and the mesh's): filter, RSSI, node
 *   FLOCK-YOU   the same, Flock-You's hits only
 *   AXEOFF      the same, Axon devices only (by Axon's own identifiers, det_kind.h)
 *               none of the three lists FOXHUNTER's target reports (DASH has every hit)
 *   SKY SPY     each drone, its Remote ID fields updating in place; MAP in its
 *               header (the list's or a drone's) puts the live drones on the
 *               map, one at a time (skyspy_map.h)
 *   WARDRIVE    each device the wardriver reports (a page of every list
 *               while it is on; the only page on MESH NODE)
 * A running firmware's screen opens on this list, from the header down to
 * the bottom edge (rows with no boxes, six on screen); its controls (START /
 * STOP, C5, SETUP) are one step back: USR2 or a drag right. There USR2 or
 * a tap on the block at the top comes back here, USR1 is START / STOP.
 * Drag up / down to scroll (the list holds still while scrolled away from
 * the top, new rows count up in the header; drag back to the top for live),
 * tap a row for all of it (a tap or a drag right goes back), drag left for
 * the WARDRIVE page, right to go back. USR1 pages down (back to the top
 * after the last), USR2 goes back.
 */
#include <stddef.h>
#include <stdint.h>

#include "shell.h"

bool blue_live_has(const char *id);           /* this firmware has a live list */
void blue_live_open(const char *id, const char *title, void (*back)(void));
bool blue_live_active(void);
void blue_live_redraw(void);                  /* the list or row that is open, drawn again (a new theme) */
void blue_live_close(void);
void blue_live_tick(void);
bool blue_live_touch(touch_event_t ev, int x, int y);
bool blue_live_button(int btn);
/* Back one level (the bottom button twice, App.back): a card on SKY SPY's map to the map, the map to
 * the list, a detail to the list, the list to the firmware's own screen (its back). False while it
 * is not open. */
bool blue_live_back(void);

/* Whether firmware `id`'s screen lists this hit from the DASH ring (DETECTOR, FLOCK-YOU,
 * AXEOFF; true for the others): its list and the hit count on its screen agree. */
struct DashDet;
bool blue_live_det_shows(const char *id, const DashDet &d);

/* The newest row, for the firmware's own screen: two lines; false while
 * there is nothing yet. */
bool blue_live_peek(const char *id, char *l1, size_t n1, uint16_t *c1, char *l2, size_t n2, uint16_t *c2);
