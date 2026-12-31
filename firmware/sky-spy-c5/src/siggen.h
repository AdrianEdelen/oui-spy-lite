#pragma once
/**
 * siggen.h - SIGGEN, the scanner's test mode: the C5 as a test signal generator (siggen_core.h
 * says what it may send), the RF side. main.cpp runs the mode: the link, the keep-alive, the lines.
 */
#include <stdbool.h>

#include "link_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The test mode only runs from a fresh start: the scanner keeps the wish in RTC memory and
 * restarts (siggen_keep), the next start takes it (siggen_take: once, and only after a restart
 * the firmware asked for, so a crash, a watchdog or a power cut is the scanner again). */
void siggen_keep(const link_siggen_t *w);
bool siggen_take(link_siggen_t *w);

/* The scanner's start (never the test mode's): the RF test library's frame buffers, about 40 KB
 * only the test mode touches, lent to the heap. */
void siggen_lend_ram(void);

/* Espressif's RF test library: up once (before anything else has the radio), then a wish sent,
 * stopped, sent again. siggen_rf_start: NULL sending, else why not ("busy": the last test did not
 * end; restart into the new wish instead). */
void siggen_rf_init(void);
const char *siggen_rf_start(const link_siggen_t *w);
bool siggen_rf_stop(void);                   /* false: a packet test did not end (restart instead) */
bool siggen_rf_on(void);
/* What the library got for the last wish: the carrier's channel offset (0 for the rest), the
 * power number (backoff in 0.25 dB, BT packets' level) and the carrier's longest tone call
 * (microseconds: a waveform's retunes), for the SIGGEN line and the C5's USB. */
void siggen_rf_numbers(int *offset, int *power, int *retune_us);

#ifdef __cplusplus
}
#endif
