/**
 * mic_rotor.h - a possible rotor in the ROTOR MIC module's waterfall rows (mic.cpp feeds it every row,
 * app_mic.cpp draws the mark, as the SDR marks FPV): a comb of harmonics over one fundamental,
 * the blade-pass frequency (rpm / 60 x blades: a DJI Mini, Air or Mavic about 150-350 Hz, a big
 * quad lower, a 5" FPV quad cruising up to about 800 Hz), standing out for about 1.5 s. Plain
 * C, host-tested (test/host/mic_rotor_test.cpp): made-up drones, fans, hum, engines, speech,
 * music and beeps, and real drone, helicopter and background recordings.
 *
 * It says ROTOR?, never "drone": fans, motors and a helicopter are harmonic and steady too. What
 * it does not mark: mains hum (a comb on exact multiples of 50 or 60 Hz that never moves), a comb
 * whose real fundamental is under 90 Hz (engines, hum: the odd halves are there too), speech and
 * music (their pitch glides, their level swells with syllables and notes), beeps (too short),
 * wind and noise (no comb); and it learns nothing from a row while the input clips.
 *
 * How: the last three rows averaged (noise evens out, a rotor's lines stay); the tonal peaks, each
 * at least 3 dB over the mean of its two sides (a line on a slope counts); for every fundamental a
 * peak could be (the peak, or its half, third ... sixth), its comb scored: the harmonics found gain
 * their rise, the low ones missing cost; the best comb with four or more harmonics, two of them
 * among the first four,
 * is this row's; when its odd harmonics are faint beside its even ones the comb at twice it is
 * (the octave below a rotor). A track follows it while it stays within 8 %, and is marked once it
 * held in 18 of the last 24 rows (about 1.5 s), never strayed more than 20 % from where it held
 * on average (a rotor's pitch stays put or drifts as the drone speeds up or slows; a voice's glides
 * away) and kept its level
 * within 8 dB in the rows themselves (a rotor's level drifts as it comes and goes; a talker's
 * swells with every syllable even on one pitch, a tune's with every note). The mark stays
 * MIC_ROTOR_HOLD_MS after it last held.
 *
 * Measured (test/host/mic_rotor_test.cpp, and the CC0 Drone Detection Dataset's 90 outdoor clips,
 * Svanstrom et al., Halmstad University): every made-up quad from 150 to 650 Hz and down to -80
 * dBFS, a quad coming closer and a fan marked in 1.2 s; never the hum, the engine, 16 made-up
 * talkers (6 monotone), a melody, held chords, beeps or a quiet room; of the real clips 20 of 30
 * drones, 18 of them within their first 5 s (the rest have no comb that stands out of the wind and
 * the distance), 5 of 30 helicopters (rotors too) and 1 of 30 backgrounds (an engine at a fixed
 * 155 Hz: ROTOR? is honest); real speech (four macOS voices) never. Played through a desk
 * loudspeaker at the Recon (its response measured with pink noise: 20 dB more bass, the room's
 * noise under it) 18 of 30 drones, 15 in 5 s, and 2 of 30 backgrounds.
 * Tuned 2026-11-25 on those clips: 3 dB peaks against the mean of their sides, four harmonics, the
 * track 8 %, the wander 20 % (was 5 dB against the higher side, three, 5 %, 8 %: 15 of 30 drones,
 * 13 in 5 s, 13 through the loudspeaker, no background).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MIC_ROTOR_F0_MIN   90.0f      /* the blade-pass frequencies looked for, Hz */
#define MIC_ROTOR_F0_MAX   800.0f
#define MIC_ROTOR_F_HI     6000.0f    /* harmonics looked for up to here */
#define MIC_ROTOR_HARM     16         /* at most this many harmonics checked */
#ifndef MIC_ROTOR_ROWS
#define MIC_ROTOR_ROWS     24         /* the rows a mark is decided over: about 1.5 s of 64 ms rows */
#endif
#ifndef MIC_ROTOR_NEED
#define MIC_ROTOR_NEED     18         /* of them with the comb */
#endif
#define MIC_ROTOR_HOLD_MS  3000       /* a mark stays this long after its comb last held */
#define MIC_ROTOR_BINS_MAX 512        /* bins kept from each row: 6 kHz needs 384 at 15.6 Hz */
#define MIC_ROTOR_AVG      3          /* rows averaged for each look */
#ifndef MIC_ROTOR_WANDER
#define MIC_ROTOR_WANDER   0.20f      /* a marked comb stays within 20 % of its mean over the rows */
#endif
#ifndef MIC_ROTOR_STEADY
#define MIC_ROTOR_STEADY   16         /* and its level within this (codes: 8 dB), 10th to 90th percentile */
#endif

/* One spectrum's best comb. */
typedef struct {
    float f0;                         /* its fundamental, Hz, refined from every harmonic found */
    int matched;                      /* harmonics found */
    int low;                          /* of the first four */
    float rise;                       /* their mean rise over their sides, dB */
    float score;
    float odd, even;                  /* the rise (codes) of the odd and the even harmonics found */
    uint32_t hmask;                   /* bit h-1: harmonic h found */
} mic_comb_t;

/* What the screen marks. */
typedef struct {
    bool on;
    float hz;                         /* the blade-pass frequency */
    uint32_t hmask;                   /* the harmonics found the last time it held (bit h-1) */
    float rise;                       /* dB */
    uint32_t since_ms, last_ms;       /* marked since; last held */
} mic_rotor_mark_t;

typedef struct {
    uint8_t rows[MIC_ROTOR_AVG][MIC_ROTOR_BINS_MAX];
    int nrows, ri, nbins;
    float bin_hz;
    float f0;                         /* the track (0: none) */
    uint8_t hit[MIC_ROTOR_ROWS];
    float hz[MIC_ROTOR_ROWS];         /* the comb's f0 in the rows it held */
    float lv[MIC_ROTOR_ROWS];         /* and its level then, in that row alone (codes) */
    int pos;
    bool marked, hum;
    float spread;                     /* the held rows' level spread (codes), as last worked out */
    uint32_t since_ms, last_ms;
    mic_comb_t comb;                  /* the last comb that held */
} mic_rotor_t;

void mic_rotor_init(mic_rotor_t *r);

/* One waterfall row (codes as in mic_dsp.h: half-dB steps from -140 dBFS) at now_ms. abstain:
 * the row says nothing (the input clipped): it is left out. */
void mic_rotor_row(mic_rotor_t *r, const uint8_t *codes, int bins, float bin_hz, uint32_t now_ms, bool abstain);

/* The mark as of now_ms; false (and out->on false) when there is none. */
bool mic_rotor_mark(const mic_rotor_t *r, uint32_t now_ms, mic_rotor_mark_t *out);

/* One spectrum's best comb (the tests use it alone). near > 0: a comb within 5 % of near is taken
 * before a better one elsewhere (the track keeps its rotor). */
bool mic_rotor_comb(const uint8_t *codes, int nbins, float bin_hz, float near, mic_comb_t *out);

#ifdef __cplusplus
}
#endif
