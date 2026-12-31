#pragma once
/**
 * sdr_ident.h - what a signal on the SDR is, from its own behaviour in the C5's snapshot spectra
 * (SDR.md "Identification").
 *
 * ESP-SDR's frames are single FFTs: 1024 samples, 12.8 us of signal at 80 MS/s, a few hundred a
 * second. A snapshot shows what is on the air at that instant, so the frames together show how
 * each signal behaves: whether it ever stops, how much of its width it lights at once, how steady
 * its power is, whether it wanders or sits still. Each system has its own behaviour, and each
 * channel of each system in view is tested against it:
 *
 *   FPV   analog FM video: a constant-envelope carrier that never stops; each snapshot a narrow
 *         peak that wanders with the picture; its power the same frame to frame.
 *   WIFI  OFDM bursts out of silence: in one snapshot the whole channel lit at once (13 MHz or
 *         wider), and the channel empty between bursts. Its channel is named only from a burst
 *         bounded by quiet spectrum on both sides (a 20 MHz burst, not a piece of a 40/80 MHz one).
 *   BLE   advertising channels 37/38/39: short narrow bursts, 15 dB denser than their
 *         surroundings at that moment, centred on the channel, under 2 MHz wide at -20 dB
 *         (802.15.4, Zigbee and Thread, is about 3 MHz there).
 *   CELL  3 MHz or wider in the cellular downlink bands, which nothing else uses.
 *
 * A label is given only when all of a system's signature holds; anything else stays unlabelled.
 * A signal named FPV owns its 24 MHz: no Wi-Fi label is given over it. The C5's own mirror image
 * of a strong signal (on the far side of its LO, 30 to 45 dB down) is never named.
 *
 * Plain C, no allocation after sdr_ident_new: the live view keeps one, a sweep one per step.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "sdr_marks.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SDR_ID_SUBS     96      /* sub-bands across the usable window (0.5 or 1 MHz each) */
#define SDR_ID_FPV      16      /* FPV channels in view */
#define SDR_ID_WIFI     8       /* Wi-Fi 20 MHz channels voted for in a window */
#define SDR_ID_BLE      2       /* advertising channels in view */
#define SDR_ID_PLAIN    48      /* unbounded Wi-Fi bursts kept a window (their extents) */
#define SDR_ID_SIDE     200     /* bins either side of a BLE channel kept (+-6 MHz at 78 kHz a bin) */
#define SDR_ID_HIST     64

typedef struct {
    uint16_t mhz;
    char name[6];
    int a, b;                   /* its sub-bands [a, b) */
    unsigned nbins;
    unsigned pres, run, longest;
    bool prev;
    float prev_db;
    uint16_t jit[SDR_ID_HIST];  /* frame to frame change of its energy, 0.1 dB a step */
    uint16_t conc[SDR_ID_HIST]; /* its snapshots' concentration, 1/64 a step */
    unsigned nj, nc;
    float ps1, ps2;             /* where each snapshot's peak sits (MHz): its sum and sum of squares, so how
                                 * far it wanders (an FM video carrier's swings with the picture; a fixed
                                 * line, the board's own clock harmonic, never moves) */
} sdr_id_fpv_t;

typedef struct {
    uint16_t mhz;
    uint8_t ch;
    int c0, c1, s0, s1;         /* bins: the core (+-0.8 MHz), the side (+-6 MHz) */
    unsigned ev, runs, shortr, run;
    float spec[SDR_ID_SIDE];
    uint16_t snr[SDR_ID_HIST];  /* the core's peak over the noise in a burst, 1 dB a step */
} sdr_id_ble_t;

typedef struct {
    unsigned maxbins;           /* usable bins it was made for */
    /* the view */
    unsigned n;                 /* bins a frame */
    int i0, i1;                 /* its usable bins [i0, i1): the buffers below are indexed from i0 */
    double c, lo, bw;           /* MHz: the LO, the frame's low edge, a bin */
    double half;                /* the usable half-width */
    double sub_mhz;
    double fpv_half;            /* an FPV channel's band: +-12 MHz, +-10 in a sweep */
    bool sweep;                 /* frames a few at a time (a sweep's step): no burst lengths */
    /* scale and noise, from the window before */
    bool ready;
    uint8_t floor;
    float lut[256];
    float mu, sd;
    /* the window */
    uint32_t t0;
    unsigned frames, cap;       /* frames in it, at most */
    float *s1, *s2;             /* each bin: the sum of its power, of its square */
    uint32_t *cs;               /* each bin: the sum of its codes */
    uint64_t (*mask)[2];        /* each frame: which sub-bands were lit */
    float *lin;                 /* this frame (or, at the end of a window, each bin's mean) */
    uint8_t *mx;                /* each bin's strongest code in the window */
    float *tmp;                 /* scratch, a window's end */
    uint32_t t1;                /* the last frame's time */
    unsigned nsub;
    uint8_t scount[SDR_ID_SUBS];
    int16_t sa[SDR_ID_SUBS], sb[SDR_ID_SUBS];
    bool sdc[SDR_ID_SUBS];
    float sthr[SDR_ID_SUBS];
    float e[SDR_ID_SUBS];
    unsigned nfpv, nwifi, nble, nplain, plain_all;
    sdr_id_fpv_t fpv[SDR_ID_FPV];
    struct { uint16_t mhz; char name[6]; uint16_t votes; } wifi[SDR_ID_WIFI];
    float plo[SDR_ID_PLAIN], phi[SDR_ID_PLAIN];
    sdr_id_ble_t ble[SDR_ID_BLE];
} sdr_ident_t;

/* An identifier for up to max_bins usable bins (the frame's bins within the usable window) and
 * max_frames frames a window, its buffers from the given allocator; NULL on failure. */
sdr_ident_t *sdr_ident_new(unsigned max_bins, unsigned max_frames, void *(*alloc)(size_t), void (*release)(void *));
void sdr_ident_free(sdr_ident_t *t, void (*release)(void *));

/* The view the frames will be from: the LO (MHz), the sample rate (MHz), bins a frame, the
 * usable half-width around the LO (MHz). A sweep's step: frames a few at a time. A new view starts
 * over (noise and window); the same view keeps going. */
void sdr_ident_view(sdr_ident_t *t, double lo_mhz, double fs_mhz, unsigned n, double half_mhz, bool sweep);

/* One frame: n codes (2 a dB) in RF order, low to high. */
void sdr_ident_frame(sdr_ident_t *t, const uint8_t *rf, uint32_t now_ms);

/* A window is full: 2 s of frames in the live view, 32 frames for a sweep's step, or the buffer full
 * (the first window of a view, which only measures the noise: 0.5 s, 16 frames). */
bool sdr_ident_due(const sdr_ident_t *t, uint32_t now_ms);

/* What the window held: up to max marks (SDR_MARK_*: k, mhz, l, db, w). The window starts over
 * and the next one is measured against this one's noise. */
int sdr_ident_eval(sdr_ident_t *t, sdr_mark_t *out, int max);
/* FPV now, from the window's frames so far (nothing reset): a transmitter is named within half a
 * second in the live view and from one pass of a sweep, before the window's other kinds decide.
 * The same FPV signature as the window's. Returns the FPV marks put in out. */
int sdr_ident_fpv_now(sdr_ident_t *t, sdr_mark_t *out, int max);

#ifdef __cplusplus
}
#endif
