#pragma once
/**
 * sdr_client.h - a session with ESP-SDR once the S3 has handed it the board link (sdr_link.cpp):
 * find it (SYNC, discarding whatever came before the echo), learn what it offers (INFO, CAPS,
 * LIMITS?, SPECINFO?, START?), set the receiver (FREQ, BANDWIDTH, GAIN), run spectra (SPEC), stop them
 * (one byte, then SPECEND) whenever a setting changes, and end: RELEASE (a computer on the
 * C5's USB may take the receiver) or REBOOT (the C5 restarts into its own image).
 *
 * One command at a time, its reply read before the next (docs/protocol.md). Plain C over
 * sdr_proto: the host tests drive it against a simulated ESP-SDR. The struct is about 2 KB:
 * the S3 keeps it in PSRAM.
 *
 * The Recon's own ESP-SDR (firmware/esp-sdr-c5, patch 0002) says FX BAT START in CAPS: it takes the
 * lights' FX lines between any two lines of the session, a stream running or not, and answers
 * none (sdrc_fx); once it has had one it sends a BAT line every 2 s, which is never a reply (kept
 * in bat, bat_seq +1 each). START? (the hello's last step when CAPS says START) answers how long
 * each step of its own start took (kept in start).
 *
 * How long the session took to open: the t_* stamps (millis() when each first happened since
 * sdrc_begin) and sdrc_open_text, the one line the S3 prints a session with its own steps before
 * the client's (sdrc_open_t). The C5 coming up into ESP-SDR is found sooner with fast_ms: SYNC
 * every 50 ms that long from sdrc_begin, then every 300 ms.
 */
#include "sdr_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    unsigned mhz;           /* FREQ, whole MHz */
    int gain;               /* -1 the receiver's AGC (GAIN HARDWARE), else GAIN MANUAL <gain> */
    unsigned bw;            /* BANDWIDTH MHz, 0 the widest */
    uint8_t rate;           /* rate code */
    uint16_t bins;          /* FFT size */
    uint8_t det;            /* 0 mean, 1 max */
} sdrc_cfg_t;

typedef enum {
    SDRC_OFF,               /* not started */
    SDRC_SYNC,              /* SYNC <nonce> until it is echoed */
    SDRC_HELLO,             /* INFO, CAPS, LIMITS?, SPECINFO?, START? */
    SDRC_SETUP,             /* FREQ, BANDWIDTH, GAIN as needed */
    SDRC_STARTING,          /* SPEC sent */
    SDRC_STREAM,            /* spectra coming */
    SDRC_STOPPING,          /* stop byte sent, waiting for SPECEND */
    SDRC_IDLE,              /* found and set, no stream wanted */
    SDRC_RELEASING,
    SDRC_RELEASED,          /* RELEASE answered: the S3 keeps quiet */
    SDRC_REBOOTING,
    SDRC_GONE,              /* REBOOT answered (or sent twice): the C5 is restarting */
    SDRC_FAILED,
} sdrc_state_t;

typedef void (*sdrc_write_t)(void *ctx, const uint8_t *p, size_t n);
typedef void (*sdrc_frame_t)(void *ctx, const sdr_frame_t *f, const sdr_spec_start_t *stream);

typedef struct {
    sdr_rx_t rx;
    sdrc_state_t st;
    sdrc_cfg_t want, have;
    bool have_ok;           /* `have` is what the receiver runs */
    bool run;               /* spectra wanted */
    char goal;              /* 0, 'R' release, 'B' reboot */
    uint32_t nonce, sent_ms, begin_ms, last_frame_ms;
    uint32_t find_ms;       /* how long SYNC may go unanswered (15 s; a quick check sets less) */
    uint32_t fast_ms;       /* SYNC every 50 ms this long from sdrc_begin (the C5 coming up), 0 never */
    uint8_t step, tries;
    char cmd[40];           /* the command waiting for its reply */
    /* what it offers */
    sdr_info_t info;
    bool caps_cell, caps_celm, cell_ready;
    char cell_sib[55];
    int cell_mib;
    unsigned cell_khz;
    int cell_trim, cell_pci, cell_pss, cell_sss;
    bool caps_reboot, caps_gain, caps_limits, caps_spec;
    bool caps_fx;           /* FX: the Recon's own ESP-SDR, which drives its LEDs and sends BAT lines */
    bool caps_start;        /* START: it says how long its own start took (START?) */
    char start[112];        /* that answer's steps ("main 295 nvs 9 ..."), "" none */
    sdr_limits_t limits;
    sdr_specinfo_t spec;
    /* the stream */
    sdr_spec_start_t stream;
    sdr_specend_t end;
    uint32_t frames, bad, lost, resyncs, busy;
    bool usb_busy;          /* ERR busy: a client on the C5's USB holds the receiver */
    char bat[96];           /* the last BAT line's JSON (after "BAT "), "" none since sdrc_begin */
    uint32_t bat_seq, bat_ms;   /* +1 a BAT line; when the last came */
    char err[64];           /* the last thing that went wrong, "" none */
    /* the open: when each first happened since sdrc_begin (millis, 0 not yet) */
    uint32_t t_begin;       /* sdrc_begin */
    uint32_t t_found;       /* a SYNC echoed */
    uint32_t t_hello;       /* INFO .. START? answered */
    uint32_t t_spec;        /* SPEC sent (after FREQ, BANDWIDTH, GAIN) */
    uint32_t t_stream;      /* its header */
    uint32_t t_frame;       /* its first frame */
    uint16_t syncs;         /* SYNCs sent since sdrc_begin */
    sdrc_write_t write;
    sdrc_frame_t frame;
    void *ctx;
} sdr_client_t;

/* buf: the parser's buffer (>= SDR_RX_BUF_MIN bytes). */
void sdrc_init(sdr_client_t *c, uint8_t *buf, size_t cap, sdrc_write_t write, sdrc_frame_t frame, void *ctx);
/* Find ESP-SDR from scratch: the C5 is (re)starting into it, or the link was just handed over. */
void sdrc_begin(sdr_client_t *c, uint32_t now);
void sdrc_feed(sdr_client_t *c, const uint8_t *p, size_t n, uint32_t now);
void sdrc_tick(sdr_client_t *c, uint32_t now);
/* New settings: sent between streams (a running stream is stopped for them, then restarted). */
void sdrc_config(sdr_client_t *c, const sdrc_cfg_t *cfg);
void sdrc_run(sdr_client_t *c, bool on);
/* Give the receiver up (RELEASE) and keep quiet; sdrc_take() takes it back (SYNC again). */
void sdrc_release(sdr_client_t *c);
void sdrc_take(sdr_client_t *c, uint32_t now);
/* REBOOT: the C5 leaves ESP-SDR (needs `REBOOT` in CAPS; without it the state is FAILED with
 * err "no REBOOT"). */
void sdrc_reboot(sdr_client_t *c);

/* The lights (FX in CAPS): an FX line (sdr_fx_line) may go now, whatever the session is doing; it
 * is answered by nothing and stops no stream. sdrc_fx sends one; false when it may not go. */
bool sdrc_fx_ok(const sdr_client_t *c);
bool sdrc_fx(sdr_client_t *c, const char *line, size_t n);

bool sdrc_found(const sdr_client_t *c);      /* SYNC answered and INFO says ESP-SDR */

/* A session's open, the S3's own steps before the client's (sdr_link.cpp): millis() when each
 * happened, 0 one that did not. */
typedef struct {
    uint32_t start;         /* the session asked for */
    uint32_t map_age;       /* BOOT sent from the C5's last status, this old (ms); 0: from asking it */
    uint32_t look;          /* the C5 asked for its slots (LOOK) */
    uint32_t boot;          /* BOOT sent */
    uint32_t boot_ok;       /* the C5 answered it */
    uint32_t line;          /* the first line made of ESP-SDR's frames */
    uint32_t shown;         /* that line on the screen */
    bool again;             /* the BOOT from the status failed: the C5 asked afresh, booted again */
} sdrc_open_t;

/* The open as one line, each step's ms from the one before it, the steps that did not happen left
 * out, then ESP-SDR's own start when it said it:
 *   open 1441 ms: slots 12 s old, boot 152, C5 up 1062 (12 SYNC), hello 31, setup 118, spec 14,
 *   frame 29, line 12, shown 23; ESP-SDR main 295 nvs 9 wifi 42 phy 309 ... line 36
 * Returns its length ("" and 0 without a start). */
size_t sdrc_open_text(const sdrc_open_t *o, const sdr_client_t *c, char *out, size_t cap);
const char *sdrc_state_name(sdrc_state_t st);
/* A rate code / bins pair ESP-SDR offers over its UART; the nearest offered if not. */
void sdrc_profile_fix(const sdr_client_t *c, uint8_t *rate, uint16_t *bins);

#ifdef __cplusplus
}
#endif
