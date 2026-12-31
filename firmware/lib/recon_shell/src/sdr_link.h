#pragma once
/**
 * sdr_link.h - the Recon's SDR, the S3's side (SDR.md): ESP-SDR on its C5, or a PlutoSDR on the
 * display's USB-C.
 *
 * The session: the C5 booted into ESP-SDR from the slot that holds it (LINK_OTA_BOOT, as
 * `c5boot`), the board link handed to sdr_client at ESP-SDR's 2 Mbaud (shell_link_divert), the
 * spectra kept for the screen (app_sdr.cpp) and sent to the phone (SDRS lines), and on the way
 * out REBOOT: the C5's bootloader rolls the never-confirmed ESP-SDR back to the image that
 * booted it. While a session holds the C5 the co-scan leaves it alone (c5_coscan.cpp calls
 * sdr_tick() first and returns while sdr_owns_c5()).
 *
 * The source (`sdr source`) is the C5 or the Pluto. With the Pluto a session never touches the C5,
 * which scans on: pluto_link.cpp's task sets the Pluto and hands each burst's spectrum in here, into
 * the same picture, sweeps and phone lines. Its signals are not named (sdr_ident.h knows ESP-SDR's
 * frames only): no marks, no WATCH, no HUNT, no FPV scan.
 *
 * Everything sizable is in PSRAM (one block, allocated on first use). While ESP-SDR has the link a
 * task of its own (sdr_io) reads it and turns the protocol round, so a retune never waits for the
 * screen's redraw; the picture is made on the shell's loop (sdr_link.cpp, "the two sides").
 *
 * Console (`sdr ...`, from USB or the phone; each answers OK/ERR and an SDR {...} line):
 *   sdr                       the state: SDR {...}
 *   sdr on [secs] | off       hold a session for the console (30 s, kept by any sdr verb)
 *   sdr source c5|pluto       the receiver; sdr pluto: what the Pluto said of itself (SDRPLUTO {...})
 *   sdr band <id|n>           a band's view; sdr bands lists the receiver's (SDRBAND {...})
 *   sdr ch <name|n|+|->       a channel of the band (0 / all: the band's view)
 *   sdr freq <MHz> | step <+-MHz>   manual tuning; goto <MHz> [<MS/s>]: the same, the span too
 *   sdr rate <code|MS/s> | bins <n> | det max|mean | bw auto|open|<MHz>
 *   sdr gain auto|<index>|+|-   (the Pluto's: dB)
 *   sdr hold on|off|clear     peak hold
 *   sdr stream <Hz>|off       SDRS spectra for the phone, 1-10 a second (needs a session)
 *   sdr usb on|off            hand the receiver to a computer on the C5's USB (RELEASE)
 *   sdr install | fpv         ESP-SDR / C5VRX from the card (/c5/...) into the C5's spare slot
 *   sdr reboot                send a C5 that runs ESP-SDR back to its own image
 *   sdr retry                 after a failure (or ESP-SDR missing): look again
 */
#include <stddef.h>
#include <stdint.h>

#include <WString.h>

#include "sdr_bands.h"
#include "sdr_marks.h"

/* Who holds a session. */
enum { SDR_BY_SCREEN = 1, SDR_BY_CONSOLE = 2 };
void sdr_want(int who, bool on);

/* The receiver (sdr_src_t, sdr_bands.h), kept in NVS, and what it covers. Changed, the SDR stays where
 * it is if the other one hears that too, else it goes to its start (2437 MHz). */
int sdr_source(void);
bool sdr_cell_begin(void);
bool sdr_cell_idle(bool allow);
void sdr_cell_end(void);
// 1 completed, 0 waiting, -1 firmware too old, -2 response lost
int sdr_cell_poll(unsigned khz,int trim,int *pci,int *pss,int *sss,int *mib,char sib[55]);
void sdr_set_source(int src);
const sdr_recv_t *sdr_receiver(void);
/* The SDR runs, for the menu's tile: it has the C5, or the Pluto's spectra come. */
bool sdr_live(void);

/* The C5 does the SDR or FPV, one at a time; whichever was asked for last has it (c5_coscan.cpp).
 * sdr_wanted: a session wants the C5 (never one on the Pluto). sdr_wanted_since: when it was last asked
 * for. sdr_yield: FPV came after, the session ends for everyone who held it; sdr_yielded: the last one
 * ended that way (the screen says so, a tap takes the C5 back). */
bool sdr_wanted(void);
uint32_t sdr_wanted_since(void);
void sdr_yield(void);
bool sdr_yielded(void);

typedef enum {
    SDRP_OFF,        /* no session */
    SDRP_LOOK,       /* asking the C5 what its slots hold */
    SDRP_NOIMAGE,    /* ESP-SDR is in no slot */
    SDRP_INSTALL,    /* an image going to the C5 */
    SDRP_BOOT,       /* the C5 restarting into ESP-SDR */
    SDRP_FIND,       /* looking for ESP-SDR on the link */
    SDRP_RUN,        /* ESP-SDR found: spectra */
    SDRP_USB,        /* the receiver handed to the C5's USB */
    SDRP_LEAVE,      /* REBOOT on its way */
    SDRP_BACK,       /* the C5 restarting into its own image */
    SDRP_FAIL,
    SDRP_PROBE,      /* no session: checking whether a silent C5 is stuck in ESP-SDR */
    /* the Pluto's (with RUN and FAIL) */
    SDRP_PLUG,       /* none on the USB-C: sdr_phase_text says what is there, sdr_phase_help what to do */
    SDRP_START,      /* being set up (or a moment without spectra) */
} sdr_phase_t;

void sdr_tick(bool allowWarm = false);                        /* every shell loop pass (c5_coscan.cpp) */
bool sdr_owns_c5(void);

/* The C5's lights and battery under the Recon's own ESP-SDR (FX BAT in its CAPS; the upstream
 * build has neither). sdr_lights: a session that can take the lights now; the looks, one-shot
 * lights and level go as FX lines (fx_core.h's payloads; false: not sent). sdr_bat_take: the
 * newest BAT line's JSON not taken yet (the co-scan's meter, on the shell's loop); sdr_bat_live:
 * one came within SDR_BAT_LIVE_MS (the meter needs no hold). */
#define SDR_BAT_LIVE_MS 6500u
bool sdr_lights(void);
/* The lights while the SDR has the C5 but not them (sdr_owns_c5, !sdr_lights): why, for `led`
 * (the C5 switching to ESP-SDR, ESP-SDR starting, the C5 restarting into its own image, ...). */
const char *sdr_dark_why(void);
bool sdr_fx_scene(const uint8_t *p, size_t n);
bool sdr_fx_event(const uint8_t *p, size_t n);
bool sdr_fx_level(uint8_t level);
bool sdr_bat_take(char *out, size_t n);
bool sdr_bat_live(void);
sdr_phase_t sdr_phase(void);                /* the source's */
sdr_phase_t sdr_c5_phase(void);             /* the C5's, whatever the source: it may be on its way back still */
const char *sdr_phase_text(void);           /* for a screen: "BOOTING THE C5" ... */
const char *sdr_phase_help(void);           /* SDRP_PLUG: what to do about it */
const char *sdr_error(void);                /* "" none */
bool sdr_streaming(void);
void sdr_retry(void);                       /* after a failure: look again */

/* The C5's slots and the card. */
int sdr_slot(void);                         /* the slot ESP-SDR is in, -1 none or unknown */
bool sdr_card_has(bool espsdr);             /* /c5/espsdr-c5.bin, else /c5/reconvrx-c5.bin */
bool sdr_install(bool espsdr, char *err, size_t n);
int sdr_install_pct(void);                  /* 0..100, -1 none going */
void sdr_c5vrx_wanted(void);                /* FPV opened, no slot holds C5VRX (c5_coscan.cpp) */

/* Settings (each also kept in NVS). */
int sdr_band(void);
int sdr_chan(void);
void sdr_set_band(int band);
void sdr_set_chan(int ch);
void sdr_step(int dir);                     /* next / previous channel; MANUAL: MHz steps */
unsigned sdr_mhz(void);
void sdr_tune(unsigned mhz);                /* MANUAL */
uint8_t sdr_rate(void);
void sdr_set_rate(uint8_t code);
uint16_t sdr_bins(void);
void sdr_set_bins(uint16_t n);
int sdr_gain(void);                         /* -1 AGC; the C5's index, the Pluto's dB (each keeps its own) */
void sdr_set_gain(int g);
int sdr_gain_max(void);
bool sdr_det_max(void);
void sdr_set_det(bool max);
bool sdr_hold(void);
void sdr_set_hold(bool on);
void sdr_hold_clear(void);
bool sdr_usb(void);
void sdr_set_usb(bool on);
int sdr_wf_speed(void);                     /* waterfall rows a second */
void sdr_set_wf_speed(int rows);

/* The running spectrum, for the screen. Columns cover the span in RF order (power codes, 2 a
 * dB); false while there is none. */
#define SDR_COLS   288                      /* the screen's plot */
#define SDR_WF_ROWS 64
bool sdr_columns(uint8_t *spec, uint8_t *peak, int cols);
uint32_t sdr_line_seq(void);                /* +1 a display line (about 15 a second) */
int sdr_wf_rows(void);
const uint8_t *sdr_wf_row(int age);         /* SDR_COLS columns, 0 = newest */
uint8_t sdr_wf_row_floor(int age);          /* the floor that row was drawn against */
uint8_t sdr_floor(void);                    /* the noise floor, smoothed (power code) */
/* The spectrum's marks now (sdr_marks.h): FPV first, then the strongest. */
int sdr_marks_now(const sdr_mark_t **out);
/* The screen is scrolling (call each pass while it is): display lines and waterfall rows come
 * faster for 300 ms, the marks wait. */
void sdr_fast(void);
/* A sweep band is on (SDR.md "Sweeps"); the step being taken (MHz); a pass's length. */
/* Watching FPV (sdr watch <ch>): the SDR lets the C5 go and the co-scan runs C5VRX on that channel
 * ("R3"); the screen shows the picture small over the paused spectrum. */
bool sdr_watch(const char *name);
void sdr_watch_stop(void);
bool sdr_watching(void);
const char *sdr_watch_name(void);
uint32_t sdr_watch_age_ms(void);
void sdr_watch_tick(uint32_t now);             /* c5_coscan.cpp, with C5VRX up */
bool sdr_sweeping(void);
bool sdr_sweep_step(unsigned *lo_mhz, unsigned *hi_mhz);
uint32_t sdr_sweep_pass_ms(void);
unsigned sdr_sweep_at_mhz(void);              /* a sweep: the LO of the step being taken now (the scan line); 0: none */
bool sdr_fpv_scan(void);                      /* the 5.8 FPV scan runs (only FPV marked) */
/* The FPV scan's finds so far: +1 for each transmitter newly marked on a channel (once a channel,
 * however many passes mark it; let go a few passes after its mark went, sdr_marks.h); *last (if not
 * NULL) the newest. The loop's (feedback.cpp: the back light's red flash and two pulses). */
uint32_t sdr_fpv_finds(sdr_mark_t *last);
unsigned sdr_hop(void);                       /* the FPV scan's frames a step: 4 fast, 8 normal, 16 slow */
/* The screen's last redraw: drawing it, then sending it to the panel (the state line's dus, pus). */
void sdr_note_draw_us(uint32_t draw_us, uint32_t push_us);
/* The screen drew the spectrum (app_sdr.cpp): the session's first line on it ends its open, which
 * the console says once a session ("[SDR] open ...", sdrc_open_text). */
void sdr_note_shown(void);
uint32_t sdr_span_hz(void);                 /* the stream's sample rate */
unsigned sdr_center_mhz(void);              /* the stream's LO */
unsigned sdr_fps(void);                     /* spectra a second from the receiver */
uint32_t sdr_bad(void);                     /* frames dropped for their CRC */

bool sdr_console(const String &rest);
/* The screen's own verbs: done as the console's, without an OK line or a state line at once (every
 * console line goes to the phone over Bluetooth too: the state goes at its usual rate). */
bool sdr_console_quiet(const String &rest);
