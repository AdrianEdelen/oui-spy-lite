/**
 * mic_dsp.h - the ROTOR MIC module's signal processing (mic.cpp captures, app_mic.cpp draws): plain C,
 * no hardware, tested on the host (test/host/mic_dsp_test.cpp).
 *
 *   a DC blocker            the PDM microphone's offset and rumble out (about 15 Hz at 48 kHz)
 *   a 2048-point real FFT   a 1024-point complex FFT and the split, a periodic Hann window
 *   codes                   power per bin as code = 2 * (dBFS + 140), 0..255: half-dB steps,
 *                           -140 dBFS at 0, a full-scale sine centred in its bin 0 dBFS (280)
 *                           clamped to 255 (-12.5 dBFS); the SDR's waterfall codes are half-dB too
 *   the floor               a low percentile of a row's codes: what the room's noise is
 *   the peak                the strongest bin in a range, refined between bins (a parabola)
 *   folding                 bins to the screen's columns for a span, each column its bins' max
 *   the scope's trigger     a rising zero crossing, armed below -hysteresis, so a steady tone
 *                           (a rotor's hum) stands still on the screen
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MIC_FFT_N 2048                       /* the window, samples (42.7 ms at 48 kHz) */
#define MIC_BINS  (MIC_FFT_N / 2)            /* 0 .. just under half the rate, 23.4 Hz apart at 48 kHz */
#define MIC_CODE_DB0 140                     /* code 0 is -140 dBFS */

/* ------------------------------------------------------------ DC blocker */
typedef struct {
    float r;                                 /* the pole: 0.998 is about 15 Hz at 48 kHz */
    float x1, y1;
} mic_dc_t;

void mic_dc_init(mic_dc_t *d, float r);
/* y = x - x1 + r * y1, rounded and held to int16; in and out may be the same buffer. */
void mic_dc_run(mic_dc_t *d, const int16_t *in, int16_t *out, int n);

/* ------------------------------------------------------------ the FFT */
/* Its tables and work space, from alloc (PSRAM on the Recon): about 30 KB. */
typedef struct {
    float *win;                              /* MIC_FFT_N: periodic Hann */
    float *cs, *sn;                          /* MIC_BINS / 2: the complex FFT's twiddles */
    float *scs, *ssn;                        /* MIC_BINS: the split's */
    uint16_t *rev;                           /* MIC_BINS: bit reversal */
    float *z;                                /* 2 * MIC_BINS: re, im interleaved */
} mic_fft_t;

bool mic_fft_init(mic_fft_t *f, void *(*alloc)(size_t bytes));

/* Power per bin of MIC_FFT_N samples (any int16, DC already out), MIC_BINS of them, in dBFS:
 * a sine of amplitude A (1 = full scale) centred in bin k reads 20 log10(A) there. */
void mic_fft_db(mic_fft_t *f, const int16_t *x, float *db);

/* The same as codes (mic_code). */
void mic_fft_codes(mic_fft_t *f, const int16_t *x, uint8_t *codes);

static inline uint8_t mic_code(float db)
{
    float c = 2.0f * (db + MIC_CODE_DB0);
    if (!(c > 0.0f)) return 0;               /* NaN too */
    if (c >= 255.0f) return 255;
    return (uint8_t)(c + 0.5f);
}
static inline float mic_code_db(int code) { return code * 0.5f - MIC_CODE_DB0; }

/* ------------------------------------------------------------ a row's floor and peak */
/* The pct-th percentile (0..100) of codes[lo .. hi-1]. */
uint8_t mic_floor(const uint8_t *codes, int lo, int hi, int pct);

/* The strongest of codes[lo .. hi-1] (lo >= 1, hi <= n - 1 so it has neighbours): its code, and
 * where it is in bins (fractional, a parabola through it and its neighbours). -1 if lo >= hi. */
int mic_peak(const uint8_t *codes, int lo, int hi, float *bin);

/* ------------------------------------------------------------ folding */
/* bins (bin k centred on k * bin_hz) to ncols columns (at most MIC_FOLD_MAX) covering 0 ..
 * span_hz: each column the max of the bins centred in it, so a line is one column wide, or the
 * bin under its middle when columns are narrower than bins. */
#define MIC_FOLD_MAX 512
void mic_fold(const uint8_t *codes, int bins, float bin_hz, float span_hz, uint8_t *cols, int ncols);

/* The same in two steps, for a screen that folds row after row at one span: the bins each column
 * takes (k0[c] .. k1[c], k0 -1 past the last bin), worked out once, then each row folded by it. */
void mic_fold_map(int bins, float bin_hz, float span_hz, int ncols, int16_t *k0, int16_t *k1);
void mic_fold_mapped(const uint8_t *codes, const int16_t *k0, const int16_t *k1, uint8_t *cols, int ncols);

/* The column (0 .. ncols-1) a frequency falls in, -1 outside 0 .. span_hz. */
int mic_hz_col(float hz, float span_hz, int ncols);

/* ------------------------------------------------------------ the scope */
/* Where a scope window of `want` samples starts in s[0 .. n-1]: the latest rising zero crossing
 * (s[t-1] < 0 <= s[t]) that leaves `want` samples after it, armed by a sample under -hyst since
 * the last crossing, so noise around zero does not trigger; n - want when there is none. */
int mic_trigger(const int16_t *s, int n, int want, int hyst);

/* min and max of each of ncols equal slices of s[0 .. n-1] (n >= ncols), each with the next
 * slice's first sample too, so the columns drawn as lines join up. */
void mic_scope_cols(const int16_t *s, int n, int ncols, int16_t *mn, int16_t *mx);

/* RMS and peak of s[0 .. n-1] in dBFS (a full-scale sine reads 0 for both: AES17), -140 for
 * silence. */
float mic_rms_db(const int16_t *s, int n);
float mic_peak_db(const int16_t *s, int n);

#ifdef __cplusplus
}
#endif
