/**
 * hdg.cpp - see hdg.h.
 *
 * A pass costs a millis() compare; once a second it reads the IMU's heading and north (a few
 * variables each), formats one short line and hands it to the console in one write, which never
 * waits on USB or the phone (rb_out.h).
 */
#include "hdg.h"

#include <Arduino.h>

#include "fox_sweep.h"
#include "hdg_core.h"
#include "imu.h"
#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console */

#define HDG_EVERY_MS 1000UL    /* the line by itself: about once a second */

void hdg_print(void)
{
    if (!imu_ok()) return;
    float off = 0;
    uint32_t age = 0;
    const char *how = NULL;
    int north = fsw_north(&off, &age, &how) ? hdg_north_kind(how) : HDG_NORTH_NONE;
    char b[HDG_LINE_MAX + 1];                     /* the line, and its line end */
    size_t n = hdg_format(b, HDG_LINE_MAX, imu_heading(), north, off, age, imu_still());
    if (!n) return;
    b[n++] = '\n';
    Serial.write((const uint8_t *)b, n);          /* one write: the phone gets the line whole or not at all */
}

void hdg_tick(void)
{
    static uint32_t s_at;
    if (!imu_ok()) return;
    uint32_t now = millis();
    if (now - s_at < HDG_EVERY_MS) return;
    s_at = now;
    if (Serial) hdg_print();                      /* someone listens: USB open, or a paired phone */
}
