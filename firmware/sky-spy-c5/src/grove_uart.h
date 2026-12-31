#pragma once
/**
 * grove_uart.h - a serial unit on the Recon's Grove port (J2: yellow GPIO8, white GPIO9), the C5's
 * side: M5Stack's Unit C6L running Meshtastic's serial module in TEXTMSG mode, or any 8N1 unit whose
 * TX rests high. The C5's UARTs are taken (the link to the display, the GPS), so its RMT does the
 * port: one TX and one RX channel, timed by the hardware (lib/recon_shell/src/grove_uart_core.h has
 * the bytes, the rate, the lines; test/host/grove_uart_test.cpp tries them).
 *
 * grove.cpp looks for one before anything else on the port: a line a driver holds high (a TX
 * resting) is a serial unit's, and the port is then never opened as I2C (its clock would reach the
 * unit's RX as bytes, and a Meshtastic node sends what it hears to the mesh).
 *
 * MIDI goes the same way (midi_core.h, 31250 baud): M5Stack's Unit MIDI is a serial unit like any
 * other, and its Unit Synth one that only listens, told by its wiring (grove_uart_synth).
 */
#include <stdbool.h>
#include <stdint.h>

#include "grove_uart_core.h"

/* The line a serial unit's TX holds high (grove_uart_core.h gu_probe: driven against the C5's weak
 * drive, and held up against its pull-down): rx_a (yellow) if it is, else rx_b (white) if that one
 * is, else -1. Only rx_a is touched when it is the one: a unit's RX (the other line) never sees the
 * test. seen[2]: what each line showed, for the console. */
int grove_uart_probe(int rx_a, int rx_b, gu_seen_t seen[2]);

/* M5Stack's Unit Synth there: it only listens, so its wiring tells it (grove_uart_core.h gu_synth). Asked
 * after grove_uart_probe has found no serial unit. *seen: what the lines showed. Both are let go after. */
bool grove_uart_synth(int y, int w, gu_synth_t *seen);
/* Nothing on a line: it goes where the C5 pulls it. Left pulled up. */
bool grove_uart_floats(int pin);

/* The port as a serial unit's: RX on rx, TX on tx, at baud (0: the default, 38400). */
bool grove_uart_open(int rx, int tx, uint32_t baud);
/* The port as one that only listens: TX on tx alone. od: open drain, for a unit that pulls the line up
 * itself; the C5's pull-down is on it then, so a unit pulled out leaves it low (grove_uart_tx_high). */
bool grove_uart_open_tx(int tx, uint32_t baud, bool od);
bool grove_uart_tx_high(void);
void grove_uart_close(void);
bool grove_uart_is_open(void);    /* with an RX */
/* A unit the Recon was told of (PORT MODE), after grove_uart_open: its rate is not looked for, and the
 * port stays open while it is out (grove_uart_tick is true all along). grove_uart_out: it is out now. */
void grove_uart_stay(void);
bool grove_uart_out(void);
uint32_t grove_uart_baud(void);
void grove_uart_set_baud(uint32_t baud);   /* one of grove_uart_core.h's rates: the unit is known to talk at it (a UnitV2, 115200) */
bool grove_uart_mesh(void);       /* a Meshtastic node's lines ("Name: text") heard */

/* Every pass while open: the lines heard go to line() (text alone: UTF-8, no control
 * characters, the line end gone). Returns false when the unit is gone: its TX low for GU_GONE_MS
 * (the C5 pulls the line down), or, quiet for GU_QUIET_MS, the line no longer driven (an I2C unit
 * put in its place; grove_uart_core.h gu_here). */
typedef void (*grove_uart_line_fn)(const char *line, int n);
bool grove_uart_tick(uint32_t now, grove_uart_line_fn line);

/* Every byte heard whole (its stop bit high), as it comes, to fn as well (NULL: none): units that
 * send frames rather than lines of text (M5Stack's PM2.5 unit, pms_core.h; the ASR unit, asr_core.h). */
typedef void (*grove_uart_byte_fn)(uint8_t b);
void grove_uart_bytes(grove_uart_byte_fn fn);

/* A message out: at most GU_SEND_MAX bytes, sent as they are (no line end), GU_GAP_MS after the
 * one before. One waits at a time; false when one already waits or the port is not open. */
bool grove_uart_send(const uint8_t *p, int n, uint8_t id);
/* Bytes out in order, at once, with nothing between them and no answer (MIDI): all of them, or none when
 * there is no room (STREAM bytes wait at most) or the port is not open. */
bool grove_uart_stream(const uint8_t *p, int n);
bool grove_uart_quiet(void);              /* nothing going out and nothing waiting to */
void grove_uart_drain(uint32_t ms);       /* what waits goes out now: back once it has, or after ms */
void grove_uart_send_tick(uint32_t now);  /* sending only: a port with nothing to hear */
/* A message has gone: its length (and *id), once; 0 when none has gone since. */
int grove_uart_sent(uint8_t *id);
