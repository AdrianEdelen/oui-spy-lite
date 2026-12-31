/**
 * voice_net.h - makes a voice readable out of the Recon's beeper (piezo_voice_core.c has it in its path). Plain C, no
 * hardware, tested on the host (test/host/voice_net_test.cpp).
 *
 * The beeper gives next to nothing under 2.3 kHz and is loudest about 4.1; all the swing there is is the pin's, on and
 * off. What a listener makes the words out of has to get through that. No fixed filter does it well (searched for:
 * piezo_voice_core.h), so:
 *
 *   the net      125 times a second it looks at how loud 24 bands of the voice are, 16 ms ahead too, and moves 16 others
 *                up or down: a small one that remembers what it heard (a GRU of VNET_HID, 8 bits a weight). It can do
 *                nothing but that: the voice stays the talker's own. Its numbers (voice_net_data.h) were learned from
 *                sentences through TALK's own sender, the beeper's sound as another Recon's microphone hears it through
 *                the air, and that room's noise, so that the words are told apart best (tools/voice_net)
 *   the cut      what goes past the pin's ends is cut, and what that took off is put back where the beeper can say it,
 *                between 2 and 10 kHz, twice over. So the cut's own sound ends up where the beeper is deaf. Only the
 *                peaks cost anything: one sample in twenty
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VNET_HOP    128              /* 8 ms at 16 kHz */
#define VNET_N      (2 * VNET_HOP)
#define VNET_BLOCK  64               /* what goes in and comes out at a time: 4 ms */
#define VNET_BANDS  24
#ifndef VNET_HID
#define VNET_HID    96
#endif
#define VNET_ROW    32               /* VNET_BANDS, and nothing after them: sixteen weights are weighed at a time */
#define VNET_GAINS  16
#define VNET_AHEAD  2                /* hops it sees ahead */
#define VNET_LATE   ((VNET_AHEAD + 2) * VNET_HOP - VNET_BLOCK)       /* samples from in to out: 28 ms */
#define VNET_BINS   (VNET_N / 2 + 1)

#define VNET_XONE   32               /* 1 of what it hears, */
#define VNET_HONE   127              /* ... of what it remembers, in 8 bits (the rows' scales take it into account) */

/* What it learned: 8 bits a weight, each row of them with its own scale. [3]: how much of what it remembers counts for
 * the new, how much of it stays, the new. (Rows of sixteens from its start on: it has to begin at one.) */
typedef struct {
    float at[VNET_GAINS], g0[VNET_GAINS];            /* the gains' places, Hz; with nothing heard, dB */
    float xs[3][VNET_HID], hs[3][VNET_HID], b[4][VNET_HID];
    float os[VNET_GAINS], ob[VNET_GAINS];
    int8_t x[3][VNET_HID][VNET_ROW];
    int8_t h[3][VNET_HID][VNET_HID];
    int8_t o[VNET_GAINS][VNET_HID];
} vnet_num_t;

typedef struct {
    vnet_num_t *num;                 /* in `room`: a copy (read all through every 8 ms, and the flash is slow) */
    uint8_t room[sizeof(vnet_num_t) + 15];
    /* made once */
    float win[VNET_N];
    float turn[VNET_HOP];            /* cos, sin by turns: of the transform of VNET_HOP, */
    float split[VNET_HOP + 2];       /* ... and of taking two halves apart */
    float tri[VNET_BINS];            /* how much of a bin is for `band`, the rest is for the one under it */
    float norm[VNET_BANDS];
    float part[VNET_BINS];           /* how far it is from `gain` to the next one, */
    float under[VNET_BINS];          /* ... and dB under the first one */
    int8_t band[VNET_BINS], gain[VNET_BINS];
    float sig[257];                  /* 1 / (1 + e^-x), -8 .. 8 */
    /* the voice */
    float in[VNET_N];                /* the last two hops, the newest last */
    float over[VNET_HOP];            /* what the last hop adds to the next */
    float out[VNET_HOP];
    float spec[VNET_AHEAD + 1][2 * VNET_BINS];       /* the last spectra, the one at `at` the newest */
    float h[VNET_HID];
    int at, fill;
} vnet_t;

void vnet_init(vnet_t *v);
/* What comes next does not come after what went before. all: nor is it the same talker. */
void vnet_over(vnet_t *v, bool all);
/* VNET_BLOCK samples (full scale 1; speech at 0.09 RMS, as TALK levels it), and as many that went in VNET_LATE ago, for
 * the pin: they go well past 1. Every second call does the work. */
void vnet_run(vnet_t *v, const float *in, float *out);

/* ------------------------------------------------------------ the cut (48 kHz) */
#define VCUT_TAPS   95
#define VCUT_TURNS  2
#define VCUT_MOST   192              /* samples at a time, at the most */
#define VCUT_LATE   (VCUT_TURNS * (VCUT_TAPS / 2))
typedef struct {
    float band[VCUT_TAPS];
    float tail[VCUT_TURNS][VCUT_TAPS - 1];
    float work[VCUT_MOST + VCUT_TAPS - 1];
    uint32_t peaks;                  /* samples cut, ever */
} vcut_t;
void vcut_init(vcut_t *c);
void vcut_over(vcut_t *c);
/* n samples to as many between -1 and 1, VCUT_LATE later. */
void vcut_run(vcut_t *c, float *x, int n);

#ifdef __cplusplus
}
#endif
