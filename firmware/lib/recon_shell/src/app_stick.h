/**
 * app_stick.h - the phone app given to a car's radio that runs Android itself (what it does there: car_mode.h).
 *
 * For a while the Recon is a write-protected USB stick with one file on it, the app, off its own microSD card
 * (app_stick_core.h): plugged into the radio, opened there with its file manager, installed. No computer, no internet,
 * no account.
 *
 * The port is the one the Recon is flashed and talked to through. It is the stick's from START until the next restart
 * and no longer: every start gives it back to the console first thing (app_stick_boot), whatever ended the stick: a
 * button, its own time, a crash, the watchdog. And BOOT held at a reset gets the chip's own loader whatever runs here.
 *
 * Left out, all of it, unless built with RB_APP_STICK (unified/platformio.ini: pio run -e recon_stick).
 */
#pragma once

#ifndef RB_APP_STICK
#define RB_APP_STICK 0
#endif

#if RB_APP_STICK

#include <Arduino.h>

bool app_stick_boot(void);                 /* first thing in setup: the port back to the console; true: this start is the stick's */
void app_stick_run(void) __attribute__((noreturn));   /* the stick, instead of the shell: over with a restart */

/* The running Recon, all of it on the shell's loop. */
bool app_stick_console(const String &verb, const String &rest);   /* appstick [go] */
void app_stick_go(void);                   /* START: the card let go of, and the restart into the stick */
const char *app_stick_not_now(bool line);  /* why that has to wait (line: for the console), "" it need not */

/* The app file on the card: looked for when the page opens (look) and when another card has come. */
typedef struct {
    int is;                                /* AS_PLUG: there it is; AS_LOOK: not looked yet; else why there is none */
    const char *name;
    uint32_t size;
} app_stick_card_t;
void app_stick_card(app_stick_card_t *o, bool look);

/* The screens (app_stick_page.cpp). */
extern const struct ui_menu_t k_mcar;      /* SETTINGS > CAR APP */
void app_stick_draw(int st, unsigned pct, uint32_t size);   /* while it is a stick: AS_*, how much of the file has gone */

#endif
