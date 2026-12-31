/* usb_host_link.h - the display's USB-C with the Recon as its host (usb_host_link.cpp): a mesh detect, or a
 * PlutoSDR for the SDR. */
#pragma once

#include <Arduino.h>
#include <stdbool.h>
#include <stdint.h>

#include "pluto_core.h"

typedef enum {
    UHP_OFF,                        /* the console's: nothing asked for the port */
    UHP_PC,                         /* asked for, and a computer is on it: it keeps the port until it goes */
    UHP_WAIT,                       /* asked for, taken in a moment */
    UHP_NONE,                       /* the Recon is the host, and nothing has answered yet: nothing plugged in, no
                                     * power on it, or a Pluto still starting (they look the same from here) */
    UHP_PLUTO,
    UHP_DFU,                        /* a Pluto waiting for an update (its button held as it got power) */
    UHP_NODE,                       /* a mesh detect */
    UHP_OTHER,                      /* something this Recon has no use for */
    UHP_FAIL,                       /* the host library would not start, or no RAM for what is plugged in */
} usblink_port_t;

void usblink_tick(void);                                           /* every pass of the loop (app_blue.cpp) */
bool usblink_console(const String &verb, const String &rest);      /* `usblink` */
usblink_port_t usblink_port(void);

/* The SDR wants the port for a Pluto, or is done with it (then the port goes back to the console by itself once
 * nothing is plugged in). Done only after its task has made its last transfer. */
void usblink_pluto_want(bool on);
/* The Pluto's transfers, for one task, while one is plugged in. They are that Pluto's alone: once it is pulled they
 * answer PLT_GONE for good, and the next one's have to be asked for. */
bool usblink_pluto(plt_io_t *io);
