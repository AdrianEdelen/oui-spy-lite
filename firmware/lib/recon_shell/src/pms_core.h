#pragma once
/**
 * pms_core.h - M5Stack's PM2.5 air quality unit on the Recon's Grove port: a Plantower PMSA003 on the
 * port's serial side (the C5's sky-spy-c5/src/grove.cpp hears it through grove_uart.cpp). In plain C so
 * the host tests drive it (test/host/grove_bus_test.cpp).
 *
 * The sensor talks 9600 baud 8N1 and, as it powers up (its active mode), sends a frame about every
 * second without being asked (Plantower's PMSA003 datasheet, the frame as M5Stack's PM2.5 library reads
 * it): 32 bytes, every number big-endian:
 *    0  0x42 0x4D        its start
 *    2  28               the length that follows (13 numbers and the check)
 *    4  PM1.0, PM2.5, PM10 in ug/m3, "CF=1" (a factory standard particle)
 *   10  PM1.0, PM2.5, PM10 in ug/m3, the air as it is (what the US AQI and the app use)
 *   16  particles over 0.3, 0.5, 1.0, 2.5, 5.0 and 10 um in 0.1 L of air
 *   28  reserved (its version and an error code)
 *   30  the check: the sum of bytes 0-29
 * The fan and laser want 5 V: the port's red pin gives 3.3 V, so the unit is powered on its own (as the
 * radar kit and the UnitV2 are), three wires to the Recon (GND, yellow, white).
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define PMS_LEN 32

typedef struct {
    uint16_t cf[3];     /* PM1.0, PM2.5, PM10, CF=1, ug/m3 */
    uint16_t pm[3];     /* ... the air as it is, ug/m3 */
    uint16_t n[6];      /* particles over 0.3, 0.5, 1.0, 2.5, 5.0, 10 um in 0.1 L */
} pms_t;

typedef struct {
    uint8_t b[PMS_LEN];
    uint8_t n;          /* bytes of the frame so far */
    uint32_t good, bad; /* frames whole and checked; frames with a bad check or length */
} pms_rx_t;

static inline void pms_init(pms_rx_t *r) { memset(r, 0, sizeof *r); }

/* One byte heard. 1 with a frame whole and good in *out, else 0. A wrong start byte, length or check
 * starts it over (a byte that could begin a frame is kept as its start). */
static inline int pms_byte(pms_rx_t *r, uint8_t c, pms_t *out)
{
    if (r->n == 0 && c != 0x42) return 0;
    if (r->n == 1 && c != 0x4D) {
        r->n = c == 0x42 ? 1 : 0;
        return 0;
    }
    r->b[r->n++] = c;
    if (r->n == 4 && (r->b[2] != 0 || r->b[3] != PMS_LEN - 4)) {
        r->bad++;
        r->n = 0;
        return 0;
    }
    if (r->n < PMS_LEN) return 0;
    r->n = 0;
    uint16_t sum = 0;
    for (int i = 0; i < PMS_LEN - 2; i++) sum = (uint16_t)(sum + r->b[i]);
    if (sum != (uint16_t)(r->b[30] << 8 | r->b[31])) {
        r->bad++;
        return 0;
    }
    for (int i = 0; i < 3; i++) {
        out->cf[i] = (uint16_t)(r->b[4 + 2 * i] << 8 | r->b[5 + 2 * i]);
        out->pm[i] = (uint16_t)(r->b[10 + 2 * i] << 8 | r->b[11 + 2 * i]);
    }
    for (int i = 0; i < 6; i++) out->n[i] = (uint16_t)(r->b[16 + 2 * i] << 8 | r->b[17 + 2 * i]);
    r->good++;
    return 1;
}

/* A frame as the sensor would send it (the host tests' unit). */
static inline void pms_frame(const pms_t *v, uint8_t out[PMS_LEN])
{
    memset(out, 0, PMS_LEN);
    out[0] = 0x42;
    out[1] = 0x4D;
    out[3] = PMS_LEN - 4;
    for (int i = 0; i < 3; i++) {
        out[4 + 2 * i] = (uint8_t)(v->cf[i] >> 8);
        out[5 + 2 * i] = (uint8_t)v->cf[i];
        out[10 + 2 * i] = (uint8_t)(v->pm[i] >> 8);
        out[11 + 2 * i] = (uint8_t)v->pm[i];
    }
    for (int i = 0; i < 6; i++) {
        out[16 + 2 * i] = (uint8_t)(v->n[i] >> 8);
        out[17 + 2 * i] = (uint8_t)v->n[i];
    }
    uint16_t sum = 0;
    for (int i = 0; i < PMS_LEN - 2; i++) sum = (uint16_t)(sum + out[i]);
    out[30] = (uint8_t)(sum >> 8);
    out[31] = (uint8_t)sum;
}

/* The US EPA's band for a PM2.5 reading (ug/m3, its 2024 breakpoints): 0 good, 1 moderate, 2 unhealthy
 * for sensitive groups, 3 unhealthy, 4 very unhealthy, 5 hazardous. The screen and the app name it. */
static inline int pms_band(float pm25)
{
    if (pm25 < 9.05f) return 0;
    if (pm25 < 35.45f) return 1;
    if (pm25 < 55.45f) return 2;
    if (pm25 < 125.45f) return 3;
    if (pm25 < 225.45f) return 4;
    return 5;
}
