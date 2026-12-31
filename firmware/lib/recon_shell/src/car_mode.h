/**
 * car_mode.h - CAR MODE: the Recon on the USB of a car's radio that runs Android itself. Off until it is switched on,
 * here (SETTINGS > CAR MODE) or in the phone app on that radio (Settings > Car): the two keep it the same
 * (`carmode on|off`, answered and said with `OK carmode on|off`).
 *
 * On, the app on the radio shows its car screen, and opens by itself with the ignition (car_mode_core.h). Off, the
 * Recon does nothing of this, and its port is never touched.
 */
#pragma once

#include <Arduino.h>

bool car_mode(void);                       /* NVS recon-ui/carmode */
void car_mode_set(bool on);                /* kept, and said to the app */
bool car_mode_console(const String &verb, const String &rest);   /* carmode [on|off] */
void car_mode_boot(void);                  /* early in setup: the port is plugged in, whatever the last session was at */
void car_mode_tick(void);                  /* every pass of the shell's loop */

/* The console's pull-up on the port's D+ line. Off: to the host the Recon is unplugged. */
void car_usb_line(bool on);
