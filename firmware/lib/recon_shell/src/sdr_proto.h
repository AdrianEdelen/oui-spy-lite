#pragma once
/**
 * sdr_proto.h - the Recon's side of ESP-SDR's serial protocol: the byte stream parser, the
 * replies, the commands, and the spectrum's frequency order. SDR.md has the design.
 *
 * Written from ESP-SDR's documents (https://github.com/ESPARGOS/esp-sdr, docs/protocol.md and
 * docs/spectrum.md); no ESP-SDR code is in here. ESP-SDR (GPL-3.0-or-later) runs as its own
 * image on the C5, and the S3 only speaks to it:
 *
 *   one ASCII command per line, exactly one reply line each (errors start "ERR"),
 *   DATA <samples> <crc32-hex> <us>   then ceil(samples * bits * 2 / 8) bytes (CAP16 / CAP20),
 *   SPEC <bins> <rate_hz> <pairs> <MHz>  then binary records until a stop byte from the host:
 *     SPC1  28-byte header, <bins> power codes in natural FFT order, CRC32 of all before it
 *     SPS1  36-byte statistics body, CRC32
 *     SPECEND <12 decimal fields>\n
 *   CRC32 is zlib's; integers little-endian.
 *
 * The Recon's own ESP-SDR (firmware/esp-sdr-c5, patch 0002: FX BAT START in CAPS) also takes FX lines,
 * the lights' looks, quietly (no reply; a stream goes on), and once it has had one sends an
 * unsolicited BAT {json} line every 2 s, between replies or between a stream's records. The
 * parser hands a BAT line on as a LINE wherever it comes, and it never answers a command: what the
 * command expects (a stream, a payload) still waits for its reply.
 *
 * Plain C, no allocation, nothing from the Arduino core: the S3 gives the parser a buffer in
 * PSRAM, the host tests (test/host/sdr_proto_test.cpp) run it against a simulated ESP-SDR.
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SDR_BINS_MAX    2048u
#define SDR_FRAME_HDR   28u
#define SDR_FRAME_MAX   (SDR_FRAME_HDR + SDR_BINS_MAX + 4u)
#define SDR_STATS_LEN   40u
#define SDR_LINE_MAX    1024u   /* longest reply kept: the C5's SPECINFO is about 560 bytes */
#define SDR_BAT_LINE_MAX 128u   /* longest BAT line (the Recon's ESP-SDR) taken inside a stream */
#define SDR_RX_BUF_MIN  (SDR_FRAME_MAX + 16u)
#define SDR_RATES       10u     /* rate codes 0..9 (docs/protocol.md) */

/* zlib's CRC-32, continued from crc (0 to start). */
uint32_t sdr_crc32(uint32_t crc, const uint8_t *p, size_t n);

/* Sample rate of a rate code in Hz (80, 40, 20, 10, 8, 4, 16, 32, 10.667, 6.4 MS/s), 0 if none. */
uint32_t sdr_rate_hz(unsigned code);

/* ---------------------------------------------------------------- the byte stream */

typedef enum {
    SDR_EV_LINE,        /* a reply line, no newline (CR dropped) */
    SDR_EV_FRAME,       /* an SPC1 frame whose CRC and shape are good */
    SDR_EV_STATS,       /* an SPS1 record whose CRC is good */
    SDR_EV_END,         /* the SPECEND line that closes a stream */
    SDR_EV_DATA,        /* a DATA payload, complete, CRC good */
    SDR_EV_BAD,         /* a frame, record or payload that failed its CRC (or shape): dropped */
} sdr_ev_type_t;

typedef struct {
    uint32_t seq;           /* frame sequence */
    uint64_t first;         /* first sample index */
    uint32_t span;          /* samples spanned */
    uint16_t ffts;          /* completed FFTs in it */
    uint8_t flags;          /* bit 0 max detector, 1 skipped, 2 prior output drop, 3 snapshot gaps */
    uint8_t gain;           /* gain metadata of the first I/Q word */
    uint16_t drops;         /* cumulative frame drops (saturating) */
    uint16_t bins;          /* 1 << log2 */
    uint8_t step;           /* codes per dB (2) */
    const uint8_t *power;   /* bins codes, natural FFT order: 20 log10(power) x step, 0..255 */
} sdr_frame_t;

typedef struct {
    uint16_t load0, load1;  /* per mille */
    uint16_t coverage;      /* per mille of the samples FFT'd */
    uint16_t mode;
    uint32_t heap, block;
    uint32_t abandoned, dropped;
    uint16_t late, queue;
    uint32_t ffts_per_s;
} sdr_stats_t;

typedef struct {
    sdr_ev_type_t type;
    const char *line;       /* LINE, END: the text (NUL terminated), len bytes */
    size_t len;
    sdr_frame_t frame;      /* FRAME */
    sdr_stats_t stats;      /* STATS */
    const uint8_t *data;    /* DATA: the payload, len bytes; samples and capture time */
    uint32_t samples, capture_us;
    unsigned bits;          /* DATA: 16 or 20 */
    char what;              /* BAD: 'F' frame, 'S' statistics, 'D' data, 'L' lost framing */
} sdr_event_t;

typedef void (*sdr_rx_cb_t)(void *ctx, const sdr_event_t *ev);

enum { SDR_RX_LINES, SDR_RX_STREAM, SDR_RX_DATA, SDR_RX_SKIP };

typedef struct {
    uint8_t *buf;           /* the caller's: lines, a frame, a DATA payload (>= SDR_RX_BUF_MIN) */
    size_t cap, n;
    uint8_t mode;           /* SDR_RX_* */
    uint8_t expect;         /* the reply the next line may open: 0, 'S' a stream, 'D' a payload */
    unsigned data_bits;     /* CAP16 -> 16, CAP20 -> 20 */
    uint16_t bins;          /* the stream's bins (its SPEC line) */
    bool overlong;          /* dropping a line too long for the buffer, up to its newline */
    size_t need;            /* DATA / SKIP: bytes still to come */
    uint32_t data_samples, data_crc, data_us;
    /* counters */
    uint32_t lines, frames, stats, bad_crc, lost, dropped_lines;
} sdr_rx_t;

void sdr_rx_init(sdr_rx_t *rx, uint8_t *buf, size_t cap);
/* Forget everything buffered: back to reading lines (after SYNC, or a C5 restart). */
void sdr_rx_reset(sdr_rx_t *rx);
/* The command just sent opens a stream (SPEC) or a payload (CAP16 bits 16, CAP20 bits 20)
 * if its reply line says so; any other reply (ERR ...) clears this. */
void sdr_rx_expect_stream(sdr_rx_t *rx);
void sdr_rx_expect_data(sdr_rx_t *rx, unsigned bits);
/* Feed received bytes; cb gets every line, frame, record and payload, in order. */
void sdr_rx_feed(sdr_rx_t *rx, const uint8_t *p, size_t n, sdr_rx_cb_t cb, void *ctx);
bool sdr_rx_streaming(const sdr_rx_t *rx);

/* ---------------------------------------------------------------- replies */

typedef struct {
    char family[16];        /* "C5SDR" */
    unsigned proto;         /* 6 */
    char mode[12];          /* "burst" */
    unsigned max_samples;   /* 16380 */
} sdr_info_t;

typedef struct {
    int gain_min, gain_max, gain_step;
    bool bw;                /* a characterized bandwidth range: */
    unsigned bw_min, bw_max, bw_step, bw_default;
    uint32_t rates[SDR_RATES];
    unsigned nrates;
    unsigned bits[4], nbits;
} sdr_limits_t;

#define SDR_PROFILES_MAX 48
typedef struct {
    uint32_t rate_hz;
    uint8_t rate_code;
    uint16_t bins;
    uint8_t stride, units;
    bool continuous;
} sdr_profile_t;

typedef struct {
    bool continuous;
    bool uart, usb;         /* transports offered */
    sdr_profile_t p[SDR_PROFILES_MAX];
    unsigned n;
} sdr_specinfo_t;

typedef struct {
    unsigned bins;
    uint32_t rate_hz;
    unsigned pairs;
    unsigned mhz;
} sdr_spec_start_t;

typedef struct {
    unsigned status, detail, units;
    uint64_t pairs, elapsed_us;
    unsigned late_max, work_max, frames, drops, abandoned, ffts, stopped_by_host;
} sdr_specend_t;

typedef struct {
    bool hardware;          /* AGC */
    int code;               /* -1 under AGC */
    int min, max;
} sdr_gain_t;

/* Each returns true when the line is that reply, well formed. */
bool sdr_parse_info(const char *line, sdr_info_t *out);
bool sdr_caps_has(const char *caps_line, const char *flag);
bool sdr_parse_limits(const char *line, sdr_limits_t *out);
bool sdr_parse_specinfo(const char *line, sdr_specinfo_t *out);
bool sdr_parse_spec_start(const char *line, sdr_spec_start_t *out);
bool sdr_parse_specend(const char *line, sdr_specend_t *out);
bool sdr_parse_data(const char *line, uint32_t *samples, uint32_t *crc, uint32_t *us);
bool sdr_parse_gain(const char *line, sdr_gain_t *out);
/* The profile for rate code and bins over the UART, or NULL. */
const sdr_profile_t *sdr_profile(const sdr_specinfo_t *si, unsigned rate_code, unsigned bins);
/* Bytes of a CAP16 / CAP20 payload. */
uint32_t sdr_data_bytes(uint32_t samples, unsigned bits);

/* ---------------------------------------------------------------- spectra */

/* RF order: ESP-SDR's samples put RF above the LO at negative frequency (f_RF = f_LO - f_bb),
 * so column c (0 .. n-1, f_LO - fs/2 + c fs/n) holds natural bin (n/2 - c) mod n. With
 * mirror false, the plain FFT order shifted (bin (c + n/2) mod n) for a receiver that does not
 * conjugate. */
void sdr_rf_order(const uint8_t *natural, unsigned n, bool mirror, uint8_t *out);

/* Fold n bins into cols columns: the max (peaks kept) or the mean of the bins under each
 * column; fewer bins than columns repeat (nearest bin). */
void sdr_fold(const uint8_t *bins, unsigned n, uint8_t *cols, unsigned ncols, bool max);

/* The frequency of column c of n across fs centred on f0 (Hz), and back (-1 off the span). */
double sdr_col_hz(double f0_hz, double fs_hz, unsigned n, double c);
int sdr_hz_col(double f0_hz, double fs_hz, unsigned n, double hz);

/* The level under which `pct` per cent of the bins lie (the noise floor at about 30). */
uint8_t sdr_percentile(const uint8_t *bins, unsigned n, unsigned pct);

/* An unsolicited BAT line (the Recon's ESP-SDR): never a reply. */
bool sdr_is_bat(const char *line);
/* START <step> <ms> ...: the Recon's ESP-SDR's answer to START?, how long each step of its own start
 * took. out: the steps as they came ("main 295 nvs 9 ..."); false (out "") when the line is not
 * that, or holds anything but lower-case names, numbers and spaces. */
bool sdr_parse_start(const char *line, char *out, size_t cap);
/* An FX line for the Recon's ESP-SDR: "FX <kind> <hex of p>\n" (kind 'S' a look, 'E' a one-shot
 * light: fx_core.h's wire payloads). Returns its length, 0 when it does not fit out. */
size_t sdr_fx_line(char kind, const uint8_t *p, size_t n, char *out, size_t cap);

/* base64 of n bytes into out (4 * ceil(n / 3) + 1 bytes); returns the length. */
size_t sdr_base64(const uint8_t *p, size_t n, char *out);

#ifdef __cplusplus
}
#endif
