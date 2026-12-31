/**
 * temp_unit.cpp - Fahrenheit or Celsius on the Recon's screen (temp_unit.h): kept in NVS
 * (recon-ui/tempF, Fahrenheit until one is picked), `tempunit [f|c]` on the console.
 */
#include "temp_unit.h"

#include <Arduino.h>
#include <Preferences.h>

#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console: the phone sees every change */

static int8_t s_f = -1;        /* -1: not read from NVS yet */

bool temp_f(void)
{
    if (s_f < 0) {
        s_f = 1;
        Preferences p;
        if (p.begin("recon-ui", true)) {
            s_f = p.getBool("tempF", true) ? 1 : 0;
            p.end();
        }
    }
    return s_f == 1;
}

static void say(void) { Serial.printf("OK tempunit %s\n", temp_f() ? "F" : "C"); }

void temp_set_f(bool f)
{
    if (temp_f() != f) {
        s_f = f ? 1 : 0;
        Preferences p;
        if (p.begin("recon-ui", false)) {
            p.putBool("tempF", f);
            p.end();
        }
    }
    say();
}

/* tempunit [f|c]: OK tempunit F|C (the SENSORS screen up draws itself again in it) */
bool temp_console(const String &verb, const String &rest)
{
    if (verb != "tempunit") return false;
    String r = rest;
    r.trim();
    r.toLowerCase();
    if (!r.length()) say();
    else if (r == "f" || r == "fahrenheit") temp_set_f(true);
    else if (r == "c" || r == "celsius") temp_set_f(false);
    else Serial.println("ERR usage: tempunit [f|c]");
    return true;
}
