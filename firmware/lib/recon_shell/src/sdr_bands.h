#pragma once
/**
 * sdr_bands.h - the SDR's band and channel presets (SDR.md): Wi-Fi 2.4 channels, Bluetooth LE, 5 GHz UNII-1,
 * 2A, 2C, 3 and 4, the bottom of Wi-Fi 6E, the 5.8 GHz FPV bands R A B E F L and their channels,
 * ELRS 2.4, DJI 2.4 and 5.8, the cellular bands, the 4.9 GHz public-safety band, the whole of
 * each range as a sweep, and manual tuning. A band has its own view (channel 0, ALL: the whole band at a wide
 * span) and its channels (1 .. n, each at a narrower span). And the SDR's two receivers, the C5 and a
 * PlutoSDR: what each tunes, the spans it shows, the bands it has. Plain C, in flash.
 */
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    const char *name;       /* "6", "R1", "LO" */
    uint16_t mhz;
} sdr_chan_t;

typedef struct {
    const char *id;         /* console / phone: "wifi24" */
    const char *name;       /* screen: "WI-FI 2.4" */
    uint16_t mhz;           /* the band's view: centre ... */
    uint8_t rate;           /* ... rate code (0 = 80 MS/s) ... */
    uint16_t bins;          /* ... and FFT size */
    uint8_t det;            /* detector the band wants: 1 max (bursts, hopping), 0 mean */
    uint8_t ch_rate;        /* a channel's rate code */
    uint16_t ch_bins;
    const sdr_chan_t *ch;   /* its channels, NULL for none */
    uint8_t nch;
    uint16_t lo, hi;        /* a sweep (SDR.md "Sweeps"): the range it covers 40 MHz a step; 0 0 seen at once */
    uint8_t step;           /* a sweep's step, MHz (0: 40). The FPV scan steps 20: its steps overlap, so every
                             * FPV channel is within 10 MHz of a step's LO and is identified there */
    uint8_t fpv;            /* the FPV scan: only FPV is marked on it (no Wi-Fi, BLE or cell clutter), and its
                             * hop speed (frames a step) is the user's (sdr hop) */
    uint8_t only;           /* 0: either receiver's; SDR_ONLY_C5 or SDR_ONLY_PLUTO: that one's */
} sdr_band_t;

#define SDR_ONLY_C5    1
#define SDR_ONLY_PLUTO 2

#define SDR_BAND_MANUAL_ID "manual"

int sdr_band_count(void);
const sdr_band_t *sdr_band_at(int i);       /* NULL past the end */
int sdr_band_find(const char *id);          /* by id (or its number), -1 if none */
int sdr_band_manual(void);                  /* the MANUAL band's index */

/* Where channel ch (0 = the band view) of band b tunes, and its rate code and bins. */
bool sdr_band_tune(int b, int ch, unsigned *mhz, unsigned *rate, unsigned *bins);
/* A sweep band: the C5 steps across lo..hi and the steps are stitched into one line. */
bool sdr_band_is_sweep(int b);
/* The name of channel ch of band b: "ALL" for the view. */
const char *sdr_band_ch_name(int b, int ch);
/* The channel named `name` (case-insensitive: "6", "r1", "all"), -1 if none. */
int sdr_band_ch_find(int b, const char *name);

/* What the Recon's C5 really receives (SDR.md "Coverage"), measured on a Recon on 2026-11-14.
 * The markers were the board's own clock harmonics (the C5's 48 MHz and the S3's 40 MHz
 * crystals leak into the C5's antenna at exact frequencies across both bands): a harmonic in
 * view sits on its own bin, and stays on that frequency as the C5 is retuned, only where the C5
 * really tunes and receives. Two paths: 2.4 GHz, the oscillator from 2091 to 2715 MHz (the view
 * clean from 2095), and 5 GHz, from 4729 MHz to ESP-SDR's limit of 6000 (shown to 5946, where
 * the last strong harmonic leaves the view; ESP-SDR's own work runs the C5 at 6000).
 * ESP-SDR accepts 100 to 6000 MHz, but below 2091 the C5's oscillator does not go where it is
 * told (the picture is another frequency's, under the wrong label) and from 2716 to 4728
 * nothing comes in, so the SDR is never tuned there. */
#define SDR_RX_24_LO 2095u
#define SDR_RX_24_HI 2715u
#define SDR_RX_5_LO  4730u
#define SDR_RX_5_HI  6000u

/* Inside one of the two ranges (the oscillator, MHz). */
bool sdr_mhz_lockable(unsigned mhz);
/* The range a tuning is in, or the nearest one; true when mhz is inside it. */
bool sdr_rx_range(unsigned mhz, unsigned *lo, unsigned *hi);
/* mhz inside a range as it is; else the nearest edge of the nearest range. */
unsigned sdr_rx_clamp(unsigned mhz);
/* The two ranges as one axis with the gap taken out, for scrolling: up past 2715 MHz goes on at
 * 4730, down past 4730 at 2715, as if they met (2095 .. 3985 on the axis). */
double sdr_rx_axis(double mhz);             /* a frequency's place on the axis (the gap: 2715) */
double sdr_rx_from_axis(double v);          /* and back, clamped to 2095 .. 6000 */

/* ------------------------------------------------------------------ the receivers
 * The SDR listens with the Recon's C5, or with a PlutoSDR on the display's USB-C (SDR.md "The Pluto").
 * The C5 has its two ranges (above) at ESP-SDR's rates. A Pluto has one range from end to end, which
 * the unit itself says (70 to 6000 MHz opened up, 325 to 3800 as some are sold), and spans as wide as
 * its rate and its filter go. Where a receiver is asked for what it does not hear, it goes to the
 * nearest it does. */
typedef enum { SDR_SRC_C5, SDR_SRC_PLUTO, SDR_SRCS } sdr_src_t;
typedef struct {
    uint8_t src;                /* sdr_src_t */
    uint8_t wide;               /* the widest span it shows, MHz */
    uint16_t lo, hi;            /* what it tunes, MHz (the C5's gap is in between) */
} sdr_recv_t;
#define SDR_CODES 6             /* the spans, by rate code: 0 the widest .. 5 */

extern const sdr_recv_t k_sdr_c5;
extern const sdr_recv_t k_sdr_pluto;                        /* one that has not said anything yet */
const char *sdr_src_id(int src);                            /* "c5", "pluto" */
int sdr_src_find(const char *id);                           /* -1: neither */

bool sdr_recv_hears(const sdr_recv_t *r, unsigned mhz);
unsigned sdr_recv_clamp(const sdr_recv_t *r, unsigned mhz);
/* Its frequencies as one axis to scroll along, and its two ends (the C5's: its gap taken out, above). */
double sdr_recv_axis(const sdr_recv_t *r, double mhz);
double sdr_recv_from_axis(const sdr_recv_t *r, double v);
double sdr_recv_axis_lo(const sdr_recv_t *r);
double sdr_recv_axis_hi(const sdr_recv_t *r);
/* A rate code's span, MHz (0: no such code), and the code itself or, where it is wider than this one
 * shows, the next narrower. The C5: 80 40 20 10 8 4; a Pluto: 56 40 20 10 5 3. */
unsigned sdr_recv_span(const sdr_recv_t *r, unsigned code);
unsigned sdr_recv_code(const sdr_recv_t *r, unsigned code);
unsigned sdr_recv_code_near(const sdr_recv_t *r, unsigned mhz);   /* the code with the span nearest to mhz */
/* Its bands: whether band b is one, and its k-th (a Pluto's own first, then those both have, MANUAL
 * last): the band's index, -1 past the end. */
bool sdr_recv_band(const sdr_recv_t *r, int b);
int sdr_recv_band_at(const sdr_recv_t *r, int k);
/* A sweep band on it: the part of lo .. hi it tunes, the span of each step and how much of its middle
 * is taken (where its filter is flat). False: none of it. */
bool sdr_recv_sweep(const sdr_recv_t *r, int b, unsigned *lo, unsigned *hi, unsigned *span, unsigned *take);
/* A band's centre on it, MHz: of a sweep it tunes only a part of, that part's. */
unsigned sdr_recv_mhz(const sdr_recv_t *r, int b);

/* Cellular bands, for the spectrum's ticks and the CELL marks: the bands whose downlinks (a tower's
 * carrier never stops) or TDD frames a receiver here hears, by their 3GPP names (the C5's from B1 up).
 * Where two overlap the narrower is the one named (B30 inside B40). */
typedef struct {
    const char *name;       /* "B1/66", "B30", "B40", "n41", "n79" */
    uint16_t lo, hi;        /* MHz */
} sdr_cell_t;
int sdr_cell_bands(const sdr_cell_t **out);
const sdr_cell_t *sdr_cell_at(double mhz);    /* NULL: in none */

#ifdef __cplusplus
}
#endif
