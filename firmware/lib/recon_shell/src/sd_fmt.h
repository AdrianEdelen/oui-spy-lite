/**
 * sd_fmt.h - the microSD card formatted on the Recon itself. Any card (a new one is exFAT, one from a Mac has a
 * GUID map, one cut off half way has nothing) becomes what MAP, the captures and the logs read: one FAT32
 * partition (sd_fmt_core.h).
 *
 * A small task of its own writes, 8 KB at a time with the SPI bus free between two, so every screen goes on
 * meanwhile. Everything with files on the card is closed first and goes on after the new mount (map_sd_take).
 * Where it is: SETTINGS > MAPS > FORMAT CARD, SETTINGS > LOGS > CARD, and the MAP when the card is not FAT32.
 *
 * Console:
 *   sdfmt       what card is in and what is on it: SDFMT {...}, OK sdfmt: ... (ERR: no card)
 *   sdfmt yes   formats it, everything on it goes: SDFMT {"state":"formatting",...} at once and every second,
 *               then OK sdfmt: ... or ERR sdfmt: <why>
 */
#pragma once

#include <Arduino.h>

#include "sd_fmt_core.h"

typedef struct {
    bool known;                 /* the slot has been looked at */
    bool in;                    /* a card is in */
    uint32_t id;                /* which one (its serial number and size, hashed) */
    uint64_t bytes;             /* its size */
    bool mounted;               /* in use, `used` bytes on it (usedKnown: when the card says) */
    bool usedKnown;
    uint64_t used;
    int on;                     /* SF_ON_*: what is on it */
    const char *busy;           /* why it cannot be formatted now ("CAPTURE RUNNING"), "" it can */
    bool running;
    unsigned pct;
    uint32_t left_s;            /* 0: too early to say */
    int last;                   /* how the last one since power-up ended: SF_E_*, -1 none yet */
    uint32_t last_s;            /* and how long it took */
} sdfmt_info_t;

void sdfmt_info(sdfmt_info_t *o);          /* from memory */
void sdfmt_watch(void);                    /* a page shows it: called while open, the slot is looked at every 2 s */
bool sdfmt_open(void);                     /* that page is on the screen */
void sdfmt_slot(void);                     /* the same looks for another page that is about the card (SETTINGS > CAR APP) */
const char *sdfmt_busy(bool line);         /* why nobody else is to touch the card now (line: for the console), "" it is free */
void sdfmt_tick(void);                     /* the shell loop, every pass */
bool sdfmt_console(const String &verb, const String &rest);   /* true = handled */

struct ui_menu_t;
extern const struct ui_menu_t k_msdfmt;    /* the page (sd_fmt_page.cpp) */
