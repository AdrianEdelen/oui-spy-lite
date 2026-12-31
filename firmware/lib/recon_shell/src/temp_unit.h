#pragma once
/**
 * temp_unit.h - temperatures on the Recon's screen in Fahrenheit (the default) or Celsius.
 *
 * Picked on a thermal camera's screen (SENSORS: the colour strip's button opens its options,
 * FAHRENHEIT or CELSIUS) or with `tempunit [f|c]` on the console (USB or the phone's Bluetooth
 * console); kept in NVS (recon-ui/tempF) and said on every change and every ask:
 *   OK tempunit F    or    OK tempunit C
 * so a linked phone's app shows the same unit. Only what is shown changes: the readings the Recon
 * keeps, logs to the card, sends the app in its SENSOR lines and tells MCP stay in Celsius.
 *
 * temp_in, temp_diff and temp_fmt are plain C arithmetic (test/host/grove_test.cpp runs them);
 * temp_f and temp_set_f are temp_unit.cpp's.
 */
#include <stddef.h>
#include <stdio.h>

bool temp_f(void);              /* Fahrenheit (the default until one is picked) */
void temp_set_f(bool f);        /* kept and said (OK tempunit F|C), the same one again too */

/* Degrees C in the unit (f: Fahrenheit). */
static inline float temp_in(float c, bool f) { return f ? c * 9.0f / 5.0f + 32.0f : c; }
/* A difference of dc degrees C in the unit. */
static inline float temp_diff(float dc, bool f) { return f ? dc * 9.0f / 5.0f : dc; }
/* c (NAN: none) as "72.3 F" or "22.4 C", "--" for none. */
static inline void temp_fmt(float c, bool f, char *out, size_t n)
{
    if (c != c) snprintf(out, n, "--");
    else snprintf(out, n, "%.1f %c", (double)temp_in(c, f), f ? 'F' : 'C');
}

/* The same in the unit picked. */
static inline float temp_show(float c) { return temp_in(c, temp_f()); }
static inline void temp_text(float c, char *out, size_t n) { temp_fmt(c, temp_f(), out, n); }
static inline const char *temp_unit(void) { return temp_f() ? "F" : "C"; }
