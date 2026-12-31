#pragma once
/**
 * mic.h - the display board's microphone (mic.cpp): a PDM MEMS mic on the Seeed XIAO 1.47" Touch
 * Display, its clock on D0 (GPIO1) and its data on D1 (GPIO2), its own pins (the I2S pads D11-D13
 * are the C5's link and the buzzer, not the mic). Seeed's schematic names it a Zilltek ZTS6131
 * (-26 dBFS, 64 dB SNR, 120 dB SPL overload); its datasheet, and so its clock range, is not out.
 * Read by I2S0's PDM receiver at 32 kHz, a 2.048 MHz PDM clock (64 times the rate): comparable PDM
 * microphones top out at or under the 3.072 MHz that 48 kHz takes (Knowles SPH0641 2.475 MHz in
 * its standard mode, ST MP34DT05-A 3.25 MHz), and on the Recon the floor at 32 kHz measured lower
 * than at 48. 16 kHz of audio holds every rotor's blade-pass (about 140 to 2000 Hz) and its
 * harmonics. 16 bits, in a task of its own on core 1 (the driver's interrupt with it, away from
 * Bluetooth on core 0), only while something wants it: the ROTOR MIC module (app_mic.cpp), `mic on`,
 * the phone's live view, or TALK (talk.cpp, which takes every read through mic_set_tap; with TALK
 * the only one wanting it, the FFT, the waterfall and the rotor mark are not made).
 *
 * What it keeps (in PSRAM, read from any task without locks):
 *   the waterfall   rows of MIC_BINS codes (mic_dsp.h: half-dB steps), each the max of the FFTs
 *                   (MIC_FFT_N samples every MIC_HOP) in about MIC_ROW_MS, with the floor each row
 *                   came with, the newest MIC_RING_ROWS of them
 *   the scope       the newest MIC_SCOPE_N samples, DC taken out
 *   the level       RMS and peak of the newest hop, dBFS, and whether the input clips: what a
 *                   detector needs to hold back (a clipped or a windy input says nothing)
 *   a rotor         the comb of a possible rotor in the rows (mic_rotor.h), marked by the screen
 *
 * Console (mic_console): `mic` answers one MIC {...} line with the state and the levels, never
 * on its own (every console line also goes to the phone over Bluetooth); `mic on|off` captures
 * without the screen; `mic live <s> [<span Hz>]` streams the waterfall and the waveform to the
 * phone app's ROTOR MIC view for the next s seconds (MICW lines, mic_live_service; `mic live 0`
 * stops it); `mic fmt 0|1|2` and `mic rate <hz>` change how the I2S receiver is set up
 * until the next reboot (testing: 0 is the Arduino I2S library's PDM mono, stereo then the clock
 * set to mono, as Seeed's microphone examples run; 1 left only, 2 right only; all three read the
 * same on the Recon). The MIC line also says what the screen's redraw costs (ui: canvas us, push
 * us, the loop's longest pass in ms) and the task's (dsp: us a read), and the noise density over
 * 1-6 kHz (nd, dBFS/Hz: the same at any rate).
 */
#include <stdbool.h>
#include <stdint.h>

#include "mic_dsp.h"
#include "mic_rotor.h"

#define MIC_PIN_CLK   1                      /* D0  PDM_CLK */
#define MIC_PIN_DATA  2                      /* D1  MIC_DATA */
#define MIC_RATE      32000                  /* 15.6 Hz bins, 16 kHz of audio */
#define MIC_HOP       1024                   /* samples between FFTs: 32 ms */
#define MIC_ROW_MS    64                     /* a waterfall row: two FFTs at 32 kHz, 15.6 rows a second */
#define MIC_RING_ROWS 128                    /* about 8 s of rows */
#define MIC_SCOPE_N   4096

typedef enum { MIC_OFF, MIC_STARTING, MIC_RUN, MIC_FAIL } mic_state_t;

/* Who wants the microphone on (each its own bit, so the screen and the console do not undo
 * each other). */
enum { MIC_BY_SCREEN = 1, MIC_BY_CONSOLE = 2, MIC_BY_PHONE = 4, MIC_BY_TALK = 8, MIC_BY_KEY = 16 };
void mic_want(int who, bool on);

/* Every read (MIC_HOP samples at mic_rate(), the DC taken out) to fn, in the microphone's task,
 * once the first 200 ms after a start have gone: TALK's voice (talk.cpp). Quick, and never blocking
 * (the next read is 32 ms away). NULL: none. */
typedef void (*mic_tap_t)(const int16_t *pcm, int n, uint32_t rate);
void mic_set_tap(mic_tap_t fn);
/* A second tap of its own, the same way (the sound key's receiver, skey_link.cpp, while its TAKE screen
 * listens): every read after TALK's. With only the taps wanting the microphone (MIC_BY_TALK, MIC_BY_KEY)
 * the FFT, the waterfall and the scope are not made. NULL: none. */
void mic_set_key_tap(mic_tap_t fn);

mic_state_t mic_state(void);
const char *mic_error(void);                 /* why it is MIC_FAIL */
uint32_t mic_rate(void);
float mic_bin_hz(void);                      /* rate / MIC_FFT_N */

/* Rows written since it started: the newest is mic_rows() - 1. mic_row gives row r's codes and
 * the floor it came with, NULL once it has gone round the ring (or not written yet). */
uint32_t mic_rows(void);
const uint8_t *mic_row(uint32_t r, uint8_t *floor);
/* Restarted (a new session, the rate changed): the waterfall starts over. */
uint32_t mic_session(void);

/* Hold: the waterfall and the scope stop where they are (the screen's pause); the levels go on. */
void mic_hold(bool on);
bool mic_held(void);

/* The newest n samples (n <= MIC_SCOPE_N) into out; how many there were. */
int mic_scope(int16_t *out, int n);

float mic_level_db(void);                    /* RMS of the newest hop, dBFS */
float mic_peak_level_db(void);               /* its peak, dBFS */
/* Running, and the raw samples have not changed for a second: the receiver hears nothing at all
 * (a quiet room still moves them). */
bool mic_stuck(void);
/* A sample at full scale in the last half second (mic_clips: how many reads had one since it
 * started): too loud to read, the PCM is cut off. */
bool mic_clipping(void);
uint32_t mic_clips(void);
/* A possible rotor (mic_rotor.h): a comb of harmonics over one blade-pass frequency that has held
 * for about 1.5 s, kept 3 s after; the screen draws it red, as the SDR marks FPV. While paused it
 * stays as it was. False (out->on false) when there is none. */
bool mic_rotor_now(mic_rotor_mark_t *out);

/* The phone's live view (`mic live`): sends its MICW lines; from the shell's service tick. */
void mic_live_service(void);

#ifdef __cplusplus
#include <Arduino.h>
bool mic_console(const String &verb, const String &rest);
#endif
