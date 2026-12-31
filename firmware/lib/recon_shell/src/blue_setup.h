#pragma once
/**
 * blue_setup.h - a firmware's SETUP pages on the Recon's screen (in place of
 * its web page): DETECTOR, PCAP, BLE SNIFF. blue_setup.cpp. FOXHUNTER has its
 * own screen (fox_hunt.h).
 */
#include <stddef.h>
#include <stdint.h>

#include "shell.h"

bool blue_setup_has(const char *id);          /* this firmware has SETUP pages */
bool blue_setup_ready(const char *id);        /* ... and it is the one running */
/* Opens them over the app's screen; back() redraws the firmware's screen
 * when the user leaves (BACK tile, USR2). */
void blue_setup_open(const char *id, const char *title, void (*back)(void));
bool blue_setup_active(void);
void blue_setup_redraw(void);                 /* the page that is open, drawn again (a new theme) */
void blue_setup_close(void);                  /* the app is leaving */
void blue_setup_tick(void);
bool blue_setup_touch(touch_event_t ev, int x, int y);
bool blue_setup_button(int btn);
bool blue_setup_back(void);                   /* back one level (App.back): as BACK; false while shut */
/* The SETUP tile's value: the filter count, the session. */
void blue_setup_summary(const char *id, char *out, size_t n, uint16_t *col);
