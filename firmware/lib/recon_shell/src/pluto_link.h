/* pluto_link.h - the SDR's second receiver: a PlutoSDR on the display's USB-C (SDR.md "The Pluto"). The port is
 * usb_host_link.cpp's, the talk with the Pluto and the maths pluto_core.h's; here is the task that takes one burst
 * after another while the SDR wants them, and hands each one's spectrum to the SDR service (sdr_link.cpp). */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "pluto_core.h"

typedef enum {
    PLS_OFF,                        /* not wanted */
    PLS_PORT,                       /* no Pluto on the port: usblink_port() says what is */
    PLS_START,                      /* there, being set up (or a moment without a spectrum) */
    PLS_RUN,                        /* spectra come */
    PLS_FAIL,                       /* there, and none come: pluto_error(). It goes on being tried */
} pluto_state_t;

/* What the SDR service gives the task; both are called in it. */
typedef struct {
    void (*cfg)(plt_cfg_t *c);      /* before each burst: how the radio is to be set */
    /* a spectrum: n power codes (2 a dB), the lowest frequency first, fs wide round lo. top: the strongest
     * sample, 2047 the converter's end */
    void (*frame)(const uint8_t *code, unsigned n, int64_t lo, uint32_t fs, int top);
} pluto_use_t;

/* What the unit said of itself. */
typedef struct {
    bool known;                     /* one has started since power-up */
    bool txoff;                     /* it confirmed that its transmitter's oscillator is off */
    char iiod[24];
    unsigned lo, hi;                /* what it tunes, MHz */
    uint32_t fs_max, bw_max;
    int g_min, g_max;               /* dB, where it is tuned now */
} pluto_info_t;

typedef struct {
    uint32_t spectra, errors, plugs;
    uint32_t burst_us, fft_us;      /* the last one's: getting it, its spectrum */
    uint32_t stack;                 /* bytes of the task's stack never used */
} pluto_stats_t;

/* All of these are the loop's. */
void pluto_want(const pluto_use_t *use);    /* the port asked for and spectra wanted; NULL: done */
void pluto_tick(void);                      /* every pass */
pluto_state_t pluto_state(void);
const char *pluto_error(void);              /* "" none */
void pluto_info(pluto_info_t *o);
void pluto_stats(pluto_stats_t *o);
