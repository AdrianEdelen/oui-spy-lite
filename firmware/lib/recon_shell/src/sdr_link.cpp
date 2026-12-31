/**
 * sdr_link.cpp - the Recon's SDR, the S3's side: ESP-SDR on its C5, or a PlutoSDR on the display's
 * USB-C. See sdr_link.h and SDR.md.
 */
#include <Arduino.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "c5_ota.h"
#include "ms_time.h"
#include "link_ota.h"
#include "link_proto.h"
#include "map_tiles.h"
#include "pluto_link.h"
#include "rb_ble.h"
#include "sdr_bands.h"
#include "sdr_client.h"
#include "sdr_ident.h"
#include "sdr_link.h"

bool otaStaging();                          /* mesh_ota.cpp: a firmware upload on the console now */
#include "sdr_proto.h"
#include "shell.h"
#include "ui_kit.h"
#include "usb_host_link.h"
#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console */

#define SDR_BAUD          2000000u   /* ESP-SDR's UART (CONFIG_ESP_SDR_UART_BAUD) */
#define LINE_MS           66u        /* a display line about 15 times a second */
#define LINE_FAST_MS      20u        /* while the view scrolls: the newest frames at once */
#define WF_FAST_MS        40u        /* and the waterfall 25 rows a second, so it fills behind the scroll */
#define SWEEP_STEP_MHZ    40u        /* the C5's step in a sweep: the middle of an 80 MS/s capture, where its filter is flat */
#define SWEEP_FRAMES      4          /* frames taken at each step */
#define SWEEP_BINS        1024       /* the stitched line */
#define SWEEP_GAIN        50         /* with the AGC chosen, a sweep holds this gain: one level across its steps */
#define SWEEP_GAIN_PL     40         /* the same on the Pluto, dB */
#define SWEEP_STEP_MS     600u       /* a step that brought nothing this long is skipped */
#define SWEEP_ID_STEPS    33         /* a sweep's identifiers, one a step: the whole 5 GHz range is 32 steps */
#define LIVE_HOLD_MS      5000u      /* a mark stays this long after the identifier last named it (2 s windows) */
#define CONSOLE_HOLD_MS   30000u     /* `sdr on`: kept this long by any sdr verb */
#define LOOK_MS           3000u      /* the C5's slots: its answer to a query */
#define LOOK_ASK_MS       500u       /* asked again this often: an answer can be lost (the C5 busy, FPV leaving) */
#define BOOT_WAIT_MS      500u       /* the C5 restarts 300 ms after answering BOOT */
#define BOOT_MAX_MS       6000u      /* BOOT unanswered this long (c5_ota.cpp asks 8 times): ESP-SDR looked for anyway */
#define SLOTS_SETTLE_MS   400u       /* a status this old has its third slot's packet (it follows the first) */
#define SLOTS_KNOWN_MS    40000u     /* the C5's last status this recent (c5_ota.cpp asks every 30 s): BOOT at once */
#define FIND_FAST_MS      3000u      /* SYNC every 50 ms this long once ESP-SDR is looked for (sdr_client.c) */
#define OPEN_SHOWN_MS     2000u      /* a session's first line not on the screen this long: its open said without */
#define LEAVE_MS          16000u
#define LEAVE_TRIES       3          /* a failed way out of ESP-SDR is tried again this often */
#define LEAVE_FIND_MS     3000u      /* ...looking for ESP-SDR this long each time */
#define BACK_MS           6000u      /* the C5 restarting into its own image: the co-scan waits */
#define BACK_WATCH_MS     2500u      /* the same on the way to FPV (a watch, or FPV asked for): its scanner is up by then */
#define PROBE_SILENT_MS   15000u     /* no link packet this long: is the C5 stuck in ESP-SDR? */
#define PROBE_EVERY_MS    30000u
#define PROBE_FIND_MS     1500u
#define STATUS_EVERY_MS   5000u
#define STATUS_MOVE_MS    1000u      /* a new frequency (a scroll, a drag) goes to the phone this often at most */
#define STATUS_MIN_MS     250u       /* and no state line closer than this to the last (every line is on Bluetooth too) */
#define FPV_FOUND_PASSES  3          /* an FPV find is let go this many passes after its mark went (sdr_marks.h) */
#define FPV_KEEP_MS       60000u     /* a session started this soon after a watch keeps the finds from before it */
#define IO_RD             4096       /* the link's task reads at most this a pass */
#define BLE_COLS          128
#define C5_SLOT_MAX       0x300000u
#ifndef SDR_CARD_ROOT
#define SDR_CARD_ROOT     "/sd"      /* the card's mount point (map_tiles.cpp) */
#endif
#define CARD_ESPSDR       SDR_CARD_ROOT "/c5/espsdr-c5.bin"
#define CARD_C5VRX        SDR_CARD_ROOT "/c5/reconvrx-c5.bin"
#define NVS_NS            "sdr"

/* ------------------------------------------------------------------ state, in PSRAM
 * Two sides, under s_mx (below): the link's task (io_task) reads ESP-SDR, runs the client and
 * adds the frames up at the tuning they came at (with the Pluto as the source its own task does,
 * pluto_link.cpp); the shell's loop makes the picture from what was added up (the lines, the
 * waterfall, the marks, the phone's lines) and is the only one that touches the picture, so the
 * screen reads it whole between two of the loop's own steps. */
struct Sdr {
    /* the link's task's */
    sdr_client_t c;
    uint8_t rx[SDR_RX_BUF_MIN + 64];
    uint8_t rf[SDR_BINS_MAX];               /* the newest frame, RF order */
    uint32_t acc[SDR_BINS_MAX], wacc[SDR_BINS_MAX], bacc[SDR_BINS_MAX];   /* line, waterfall, phone */
    uint16_t accN, waccN, baccN;
    uint8_t pacc[SDR_BINS_MAX];             /* each bin's strongest since the last line: the peak hold's */
    uint32_t fpsCount;
    unsigned an, alo;                       /* the tuning the frames added up came at: bins, LO, ... */
    uint32_t afs;
    bool adet;
    uint32_t tuneSeq;                       /* +1 when it changes: the loop moves the picture along */
    /* a sweep's pass so far, per stitched bin the strongest, the frames over the floor, the frames;
     * and the last whole pass, handed to the loop when it ends (s_sw.passSeq) */
    uint8_t swMax[SWEEP_BINS], swHit[SWEEP_BINS], swCnt[SWEEP_BINS];
    uint8_t pMax[SWEEP_BINS], pHit[SWEEP_BINS], pCnt[SWEEP_BINS];
    /* the loop's: the picture */
    uint8_t tmp[SDR_BINS_MAX];
    uint8_t line[SDR_BINS_MAX], peak[SDR_BINS_MAX];
    uint8_t wf[SDR_WF_ROWS][SDR_COLS];
    uint8_t wfFl[SDR_WF_ROWS];              /* each row's floor as it came: its colours never change after */
    uint16_t wfRef;                         /* the rows' floor, smoothed (x 256): neighbouring rows match */
    int wfHead, wfCount;
    unsigned n;                             /* bins in the arrays */
    uint32_t fs;                            /* the stream they come from */
    unsigned lo;
    bool det;                               /* max detector */
    bool haveLine;
    uint32_t lineSeq, lineMs, wfMs, bleMs, bleSeq;
    uint8_t floorS;
    uint32_t fpsMs, tuneSeen, stepSeen, passSeen;
    unsigned fps;
    /* the marks (sdr_marks.h): what the identifier (sdr_ident.h) named: the live view's own, and a
     * sweep's, one a step. The link's task feeds them the frames, the loop asks what they hold. */
    sdr_ident_t *id;
    uint32_t idPeekMs;                       /* the live view's FPV check between its windows */
    sdr_ident_t *swId[SWEEP_ID_STEPS];
    sdr_marks_t marks;
    sdr_mark_t cur[SDR_MARKS_MAX];
    int ncur;
};
static Sdr *S;

/* ------------------------------------------------------------------ the two sides
 * The link's task reads the C5 while ESP-SDR has it, and turns the protocol round at once: a
 * sweep's step (four frames, the stop, FREQ, SPEC) and a scroll's retune no longer wait for the
 * shell's loop, which spends 30 to 45 ms of each pass sending a redraw to the panel (and more on
 * a card write or a full console). Measured on a Recon: a 5 GHz pass of 18 steps took 2.5 s
 * through the loop, about 1 s this way (each step: the C5's retune 30 ms, its first frame 6 ms,
 * four frames at 2 Mbaud). Everything of the SDR's is under s_mx (recursive): the task holds it
 * while it handles what it read, the loop at each entry from outside (sdr_tick, the console, the
 * screen's calls). Neither holds it while waiting for anything. */
static SemaphoreHandle_t s_mx;
struct Lock {
    const SemaphoreHandle_t m = s_mx;       /* what it took: the first call of all makes it (load) */
    Lock() { if (m) xSemaphoreTakeRecursive(m, portMAX_DELAY); }
    ~Lock() { if (m) xSemaphoreGiveRecursive(m); }
};
static void mx_init(void)
{
    if (!s_mx) s_mx = xSemaphoreCreateRecursiveMutex();
}

static void *ps_alloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }
static void ps_free(void *p) { heap_caps_free(p); }

static bool alloc(void)
{
    mx_init();
    if (S) return true;
    S = (Sdr *)heap_caps_calloc(1, sizeof(Sdr), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    /* the live view's identifier: up to 2048 bins' +-22 MHz (1126 bins), 2 s of frames */
    if (S) S->id = sdr_ident_new(1200, 700, ps_alloc, ps_free);
    return S != nullptr;
}

/* A sweep step's identifier, made when the step first brings frames: its middle 40 MHz at up to
 * 1024 bins, 40 frames (sdr_ident's sweep window is 32). None when PSRAM runs short: that step's
 * signals then go unnamed, never misnamed. */
static sdr_ident_t *sweep_ident(int w)
{
    if (!S || w < 0 || w >= SWEEP_ID_STEPS) return nullptr;
    if (!S->swId[w] && heap_caps_get_free_size(MALLOC_CAP_SPIRAM) > 1500000u) S->swId[w] = sdr_ident_new(560, 40, ps_alloc, ps_free);
    return S->swId[w];
}

static void sweep_idents_free(void)
{
    if (!S) return;
    for (int w = 0; w < SWEEP_ID_STEPS; ++w) {
        sdr_ident_free(S->swId[w], ps_free);
        S->swId[w] = nullptr;
    }
}

/* settings */
static bool s_loaded;
static uint8_t s_src = SDR_SRC_C5;          /* the receiver (sdr_src_t) */
static sdr_recv_t s_pl = k_sdr_pluto;       /* what the Pluto covers: as one is sold until it has said */
static int s_band, s_ch;
static unsigned s_manual = 2442;
static int s_gain = -1, s_plGain = -1;      /* the C5's index, the Pluto's dB; -1 its own AGC */
static bool s_detMax = true, s_hold = true;
static uint8_t s_hop = 8;                   /* the FPV scan's frames a step (sdr hop): 4 fast, 8 normal, 16 slow */
static uint8_t s_rate = 0;
static uint16_t s_bins = 1024;
static unsigned s_bw;                       /* 0: the widest (ESP-SDR's default) */
static int s_wfSpeed = 10;
static bool s_usb;
static int s_streamHz;
static uint32_t s_saveAt;

/* the session */
static uint8_t s_by;
static uint32_t s_wantedSince;              /* when it was last asked for from none: the C5's contest with FPV */
static bool s_yielded;                      /* the last session ended because FPV was asked for after it */
static bool s_quiet;                        /* the console verb is the screen's own: no OK line, no state line at once */
static uint32_t s_consoleUntil;
static sdr_phase_t s_phase = SDRP_OFF;
static uint32_t s_phaseMs;
static bool s_waitForC5, s_recovered;

static char s_err[80];
static int s_slot = -1;                     /* ESP-SDR's slot, -1 none or not known */
static int s_runSlot = -1, s_scanSlot = -1, s_vrxSlot = -1;
static bool s_installEsp, s_cfgDirty, s_wasOn, s_blind;   /* blind: the C5 said nothing when asked */
static uint32_t s_probeMs, s_statusMs, s_vrxAskMs;
static uint8_t s_leaveTries;                 /* the way out of ESP-SDR tried again (SDRP_LEAVE) */
static uint32_t s_fastUntil;                /* the screen is scrolling: lines and rows come faster */
/* Watching FPV from the SDR (sdr watch <ch>, the screen's picture-in-picture): the SDR gives the C5
 * back, the co-scan runs C5VRX for it, and it is tuned to that channel (held, no hunting) once it
 * reports. The receiver's channel index is link_proto.h's: R A B E F L, 1 to 8 each. */
static bool s_watch;
static int s_watchIdx = -1;
static char s_watchName[4];
static uint32_t s_watchMs, s_watchSentMs;
static uint32_t s_drawUs, s_pushUs;        /* the screen's last redraw: drawing, then sending it to the panel */
static char s_shownState[40];
static unsigned s_shownMhz;

static void sweep_set(int band);            /* a sweep band picked or left (below) */

/* The receiver in use, what it covers. */
static void load(void);
static const sdr_recv_t *rcv(void) { return s_src == SDR_SRC_PLUTO ? &s_pl : &k_sdr_c5; }
int sdr_source(void) { load(); return s_src; }
const sdr_recv_t *sdr_receiver(void) { load(); return rcv(); }

/* Where a session starts: 2.4 GHz Wi-Fi (channel 6, 2437 MHz) at 80 MHz, which holds the whole
 * band, never what was saved last time (the 5.8 FPV scan came back as the SDR's start). One
 * that starts again within a minute of the last (its page opened again, the app back in front)
 * carries on where that one was. */
#define SDR_START_MHZ  2437u
#define SDR_RESUME_MS  60000u
static bool warmScreen;
static bool cellMode, cellPending, cellIdle;
static uint32_t cellSent;
static uint32_t s_endedAt;                  /* when the last session ended; 0: none since boot */
static sdrc_open_t s_open;                  /* this session's open (sdrc_open_text), said once */
static bool s_openSaid;
static bool s_mapBoot;                      /* ESP-SDR booted from the C5's last status, not yet found */
static bool s_placedOff;                    /* a place picked with the SDR off (a band, a channel, a
                                             * frequency): the next session starts there instead */

/* ------------------------------------------------------------------ settings */
static void load(void)
{
    mx_init();
    if (s_loaded) return;
    s_loaded = true;
    Preferences p;
    if (!p.begin(NVS_NS, true)) return;
#if RB_PLUTO_DIRECT_ONLY
    s_src = SDR_SRC_C5;  // Host USB belongs to the phone or desktop, including after upgrading.
#else
    s_src = p.getUChar("src", SDR_SRC_C5) == SDR_SRC_PLUTO ? SDR_SRC_PLUTO : SDR_SRC_C5;
#endif
    s_band = p.getInt("band", 0);
    s_ch = p.getInt("ch", 0);
    s_manual = sdr_recv_clamp(rcv(), p.getUInt("mhz", 2442));   /* kept from before the measured ranges: inside them */
    s_gain = p.getInt("gain", -1);
    s_plGain = p.getInt("plgain", -1);
    s_hold = p.getBool("hold", true);
    s_wfSpeed = p.getInt("wf", 10);
    s_hop = p.getUChar("hop", 8);
    p.end();
    if (s_hop < 2 || s_hop > 32) s_hop = 8;
    if (!sdr_recv_band(rcv(), s_band)) s_band = 0;
    if (s_ch < 0 || s_ch > sdr_band_at(s_band)->nch) s_ch = 0;
    unsigned mhz, rate, bins;
    if (sdr_band_tune(s_band, s_ch, &mhz, &rate, &bins)) {
        s_rate = (uint8_t)sdr_recv_code(rcv(), rate);
        s_bins = (uint16_t)bins;
    }
    s_detMax = sdr_band_at(s_band)->det != 0;
    sweep_set(s_band);
}

static void save_soon(void) { s_saveAt = ms_stamp(millis()); }

static void save_now(void)
{
    s_saveAt = 0;
    Preferences p;
    if (!p.begin(NVS_NS, false)) return;
    p.putInt("band", s_band);
    p.putInt("ch", s_ch);
    p.putUInt("mhz", s_manual);
    p.putInt("gain", s_gain);
    p.putBool("hold", s_hold);
    p.putInt("wf", s_wfSpeed);
    p.putUChar("hop", s_hop);
    /* the Pluto's: in there only once there was one */
    if (p.getUChar("src", SDR_SRC_C5) != s_src) p.putUChar("src", s_src);
    if (p.getInt("plgain", -1) != s_plGain) p.putInt("plgain", s_plGain);
    p.end();
}

int sdr_band(void) { load(); return s_band; }
int sdr_chan(void) { load(); return s_ch; }

unsigned sdr_mhz(void)
{
    load();
    if (s_band == sdr_band_manual()) return s_manual;
    unsigned mhz, rate, bins;
    if (!s_ch && sdr_band_is_sweep(s_band)) return sdr_recv_mhz(rcv(), s_band);
    return sdr_band_tune(s_band, s_ch, &mhz, &rate, &bins) ? mhz : s_manual;
}

/* What the frames added up to, dropped (the link's task's, or the loop's under s_mx). */
static void acc_clear(void)
{
    if (!S) return;
    memset(S->acc, 0, sizeof(S->acc));
    memset(S->wacc, 0, sizeof(S->wacc));
    memset(S->bacc, 0, sizeof(S->bacc));
    memset(S->pacc, 0, sizeof(S->pacc));
    S->accN = S->waccN = S->baccN = 0;
}

/* The picture, empty (the loop's). */
static void picture_clear(void)
{
    if (!S) return;
    memset(S->peak, 0, sizeof(S->peak));
    memset(S->wf, 0, sizeof(S->wf));
    S->wfHead = S->wfCount = 0;
    S->wfRef = 0;
    S->haveLine = false;
    S->lineSeq++;
    sdr_marks_reset(&S->marks);
    S->ncur = 0;
}

/* Both, and the next frame's tuning taken as new whatever it is. */
static void clear_spectrum(void)
{
    if (!S) return;
    acc_clear();
    picture_clear();
    S->an = 0;
    S->tuneSeq++;
}

static void changed(void)
{
    s_cfgDirty = true;
    save_soon();
}

static void retuned(void)
{
    unsigned mhz, rate, bins;
    if (sdr_band_tune(s_band, s_ch, &mhz, &rate, &bins)) {
        s_rate = (uint8_t)sdr_recv_code(rcv(), rate);
        s_bins = (uint16_t)bins;
    }
    if (S) memset(S->peak, 0, sizeof(S->peak));
    changed();
}

void sdr_set_band(int band)
{
    Lock g;
    load();
    if (!sdr_recv_band(rcv(), band)) return;
    if (!s_by) s_placedOff = true;
    s_band = band;
    s_ch = 0;
    s_detMax = sdr_band_at(band)->det != 0;
    sweep_set(band);
    if (band == sdr_band_manual()) s_manual = sdr_band_at(band)->mhz;
    retuned();
}

void sdr_set_chan(int ch)
{
    Lock g;
    load();
    const sdr_band_t *b = sdr_band_at(s_band);
    if (!b || ch < 0 || ch > b->nch) return;
    if (!s_by) s_placedOff = true;
    s_ch = ch;
    retuned();
}

void sdr_step(int dir)
{
    Lock g;
    load();
    const sdr_band_t *b = sdr_band_at(s_band);
    if (s_band == sdr_band_manual() || !b->nch) {
        unsigned step = sdr_span_hz() >= 40000000u ? 10 : sdr_span_hz() >= 20000000u ? 5 : 1;
        unsigned from = s_band == sdr_band_manual() ? s_manual : sdr_mhz();   /* a band without channels: from its view */
        sdr_tune((unsigned)lround(sdr_recv_from_axis(rcv(), sdr_recv_axis(rcv(), from) + dir * (double)step)));
        return;
    }
    int ch = s_ch + dir;
    if (ch < 0) ch = b->nch;
    if (ch > b->nch) ch = 0;
    sdr_set_chan(ch);
}

void sdr_tune(unsigned mhz)
{
    Lock g;
    load();
    if (!mhz || mhz > 6000) return;
    if (!s_by) s_placedOff = true;
    mhz = sdr_recv_clamp(rcv(), mhz);                /* only where the receiver really hears (sdr_bands.h) */
    bool was = s_band == sdr_band_manual();
    s_band = sdr_band_manual();
    s_ch = 0;
    s_manual = mhz;
    sweep_set(s_band);                               /* tuning by hand ends a sweep */
    if (!was && S) memset(S->peak, 0, sizeof(S->peak));
    changed();
}

uint8_t sdr_rate(void) { load(); return s_rate; }
void sdr_set_rate(uint8_t code)
{
    Lock g;
    if (code >= SDR_CODES) return;
    s_rate = (uint8_t)sdr_recv_code(rcv(), code);
    changed();
}
uint16_t sdr_bins(void) { load(); return s_bins; }
void sdr_set_bins(uint16_t n)
{
    Lock g;
    if (n < 256 || n > 2048 || (n & (n - 1))) return;
    s_bins = n;
    changed();
}
int sdr_gain(void)
{
    load();
    return s_src == SDR_SRC_PLUTO ? s_plGain : s_gain;
}
void sdr_set_gain(int g)
{
    Lock lk;
    load();
    int mx = sdr_gain_max();
    (s_src == SDR_SRC_PLUTO ? s_plGain : s_gain) = g < 0 ? -1 : g > mx ? mx : g;
    changed();
}
int sdr_gain_max(void)
{
    if (s_src == SDR_SRC_PLUTO) {                    /* where it is tuned: 73 dB low down, 62 above 4 GHz */
        pluto_info_t i;
        pluto_info(&i);
        return i.known && i.g_max > 0 ? i.g_max : 71;
    }
    return S && S->c.limits.gain_max > 0 ? S->c.limits.gain_max : 84;
}
bool sdr_det_max(void) { load(); return s_detMax; }
void sdr_set_det(bool max)
{
    Lock g;
    s_detMax = max;
    changed();
}
bool sdr_hold(void) { load(); return s_hold; }
void sdr_set_hold(bool on)
{
    Lock g;
    s_hold = on;
    if (!on && S) memset(S->peak, 0, sizeof(S->peak));
    save_soon();
}
void sdr_hold_clear(void)
{
    Lock g;
    if (S) memset(S->peak, 0, sizeof(S->peak));
}
bool sdr_usb(void) { return s_usb; }
void sdr_set_usb(bool on)
{
    Lock g;
    s_usb = on;
}
int sdr_wf_speed(void) { load(); return s_wfSpeed; }
void sdr_set_wf_speed(int rows)
{
    Lock g;
    s_wfSpeed = rows < 2 ? 2 : rows > 30 ? 30 : rows;
    save_soon();
}

/* ------------------------------------------------------------------ sweeps
 * A sweep band (SDR.md "Sweeps"): the C5 steps across lo..hi SWEEP_STEP_MHZ at a time; the middle of
 * each 80 MS/s capture (the analog filter's flat part, the LO's own spike left out) goes into one
 * stitched line of SWEEP_BINS. The Pluto the same, the middle 40 MHz of its 56 (less on a unit with a
 * narrower filter). Each pass makes the line, a waterfall row, the marks (with each bin's share of
 * frames over the floor) and a phone line. */
static struct {
    bool on, ready;
    unsigned lo, hi, step;                  /* MHz; step: the LOs' spacing (40, or 20 for the FPV scan) */
    unsigned span, take;                    /* each step's capture, and how much of its middle is taken */
    uint8_t frames;                         /* taken at each step: 4, or the FPV scan's hop (sdr hop, 8 unless set) */
    bool fpv;                               /* the FPV scan: only FPV marked */
    int nwin, win;
    uint8_t got;
    uint32_t winMs, passMs, passLen;
    uint32_t stepSeq, passSeq;              /* +1 a step, +1 a pass: the loop shows each at once */
} s_sw;

/* The FPV scan's finds (sdr_fpv_finds): each transmitter newly marked on a channel counts once
 * (sdr_marks.h sdr_fpv_found), the loop's only. Another band starts them over, and so does a new
 * session, unless a watch just ended: back from watching R3, R3 is no new find. */
static sdr_fpv_found_t s_fpvFound;
static uint32_t s_fpvPass, s_fpvFinds, s_fpvKeepMs;
static sdr_mark_t s_fpvLast;

/* The last step's may reach past the range's end: then it is the end. */
static unsigned sweep_center(int w)
{
    const unsigned c = s_sw.lo + s_sw.take / 2 + (unsigned)w * s_sw.step, hi = rcv()->hi;
    return c > hi ? hi : c;
}

/* A sweep's FFT size: the fewest bins that still give each of the stitched line's bins one of its
 * own (at 80 MS/s a bin is 80 MHz / bins wide, a stitched bin span / SWEEP_BINS), so no detail is
 * lost and each step's four frames cross the 2 Mbaud link in as little time as they can (256 bins
 * 288 bytes a frame, 1024 bins 1056): 256 for the 5 GHz and whole-range sweeps, 512 for the 5.8
 * FPV scan and n41, 1024 for the narrow cell sweeps. (The Pluto's bursts over the USB: the same.) */
static uint16_t sweep_bins(void)
{
    const unsigned span = s_sw.hi > s_sw.lo ? s_sw.hi - s_sw.lo : 1;
    const unsigned need = (unsigned)(s_sw.span * SWEEP_BINS + span - 1) / span;
    return need <= 256 ? 256 : need <= 512 ? 512 : 1024;
}

/* The band picked: a sweep (start it from its first step) or not. */
static void sweep_set(int band)
{
    const sdr_band_t *b = sdr_band_at(band);
    unsigned lo, hi, span, take;
    s_sw.on = sdr_recv_sweep(rcv(), band, &lo, &hi, &span, &take);
    s_sw.ready = false;
    sweep_idents_free();                     /* another range: its steps start over */
    sdr_fpv_found_reset(&s_fpvFound);        /* and its finds */
    if (!s_sw.on) return;
    s_sw.lo = lo;
    s_sw.hi = hi;
    s_sw.span = span;
    s_sw.take = take;
    s_sw.step = b->step ? b->step : take;
    s_sw.fpv = b->fpv != 0;
    s_sw.frames = s_sw.fpv ? s_hop : SWEEP_FRAMES;
    /* steps from lo + 20 until one reaches hi: each takes its LO's middle 40 MHz */
    s_sw.nwin = hi - lo <= take ? 1 : (int)((hi - lo - take + s_sw.step - 1) / s_sw.step) + 1;
    s_sw.win = 0;
    s_sw.got = 0;
    s_sw.passLen = 0;
}

bool sdr_sweeping(void) { return s_sw.on; }
unsigned sdr_sweep_at_mhz(void) { return s_sw.on && s_sw.ready ? sweep_center(s_sw.win) : 0; }
bool sdr_fpv_scan(void) { return s_sw.on && s_sw.fpv; }
uint32_t sdr_fpv_finds(sdr_mark_t *last)
{
    if (last) *last = s_fpvLast;
    return s_fpvFinds;
}
unsigned sdr_hop(void) { return s_hop; }
bool sdr_sweep_step(unsigned *lo_mhz, unsigned *hi_mhz)
{
    if (!s_sw.on || !s_sw.ready) return false;
    unsigned c = sweep_center(s_sw.win);
    if (lo_mhz) *lo_mhz = c - s_sw.take / 2;
    if (hi_mhz) *hi_mhz = c + s_sw.take / 2;
    return true;
}
uint32_t sdr_sweep_pass_ms(void) { return s_sw.on ? s_sw.passLen : 0; }

/* The C5's settings now. */
static sdrc_cfg_t cfg_now(void)
{
    sdrc_cfg_t k;
    k.mhz = sdr_mhz();
    k.gain = s_gain;
    k.bw = s_bw;
    k.rate = s_rate;
    k.bins = s_bins;
    k.det = s_detMax ? 1 : 0;
    if (s_sw.on) {                                   /* a sweep: its step's tuning, one gain across the steps */
        k.mhz = sweep_center(s_sw.win);
        k.gain = s_gain >= 0 ? s_gain : SWEEP_GAIN;
        k.rate = 0;
        k.bins = sweep_bins();
        k.det = sdr_band_at(s_band) && sdr_band_at(s_band)->det ? 1 : 0;   /* the band's: the FPV scans' mean */
        k.bw = 0;
    }
    return k;
}

/* ------------------------------------------------------------------ the link */
/* Bytes the shell's loop read itself (before the link's task has it, or without one). */
static void sink(const uint8_t *p, int n)
{
    Lock g;
    if (S && n > 0) sdrc_feed(&S->c, p, (size_t)n, millis());
}

static void link_write(void *ctx, const uint8_t *p, size_t n)
{
    (void)ctx;
    shell_link_raw(p, (int)n);
}

/* The picture at another span, FFT size or detector: empty, at that tuning (the loop's). */
static void picture_reset(unsigned n, uint32_t fs, unsigned lo, bool det)
{
    picture_clear();
    S->n = n;
    S->fs = fs;
    S->lo = lo;
    S->det = det;
}

/* k bins over: k > 0 when the view moved up (the old content goes left), fill the side left bare */
static void slide(uint8_t *a, unsigned n, int k, uint8_t fill)
{
    if (k > 0) {
        memmove(a, a + k, n - (unsigned)k);
        memset(a + n - (unsigned)k, fill, (size_t)k);
    } else if (k < 0) {
        k = -k;
        memmove(a + k, a, n - (unsigned)k);
        memset(a, fill, (size_t)k);
    }
}

/* A retune that only moved the centre (a scroll, the same span and FFT): the waterfall, the peak
 * hold and the last line slide over by the step instead of starting again, so the picture
 * scrolls with the frequency. A jump wider than the span (across the gap between the ranges)
 * starts again. The loop's; the frames of the new tuning are added up apart already. */
static void picture_slide(unsigned lo)
{
    Sdr *s = S;
    double d = ((double)lo - (double)s->lo) * 1e6;          /* Hz the view moved up */
    s->lo = lo;
    if (!s->fs || !s->n) return;
    int dc = (int)lround(d / s->fs * SDR_COLS), db = (int)lround(d / s->fs * s->n);
    if (abs(dc) >= SDR_COLS || abs(db) >= (int)s->n) {
        picture_clear();
        return;
    }
    for (int r = 0; r < SDR_WF_ROWS; ++r) slide(s->wf[r], SDR_COLS, dc, 0);
    slide(s->peak, s->n, db, 0);
    slide(s->line, s->n, db, s->floorS);
    s->lineSeq++;
}

/* The frames now come at another tuning (the link's task): what was added up at the old one is
 * dropped, and the loop moves the picture along when it next looks (spectra_tick). */
static void acc_tune(unsigned n, uint32_t fs, unsigned lo, bool det)
{
    acc_clear();
    S->an = n;
    S->afs = fs;
    S->alo = lo;
    S->adet = det;
    S->tuneSeq++;
}

static void send_phone_line(bool part = false);

/* A sweep starts on its stitched view: the band's whole range, its centre, a fresh pass (the link's
 * task, at the sweep's first frame). */
static void sweep_begin(uint32_t now)
{
    memset(S->swMax, 0, sizeof(S->swMax));
    memset(S->swHit, 0, sizeof(S->swHit));
    memset(S->swCnt, 0, sizeof(S->swCnt));
    acc_tune(SWEEP_BINS, (s_sw.hi - s_sw.lo) * 1000000u, (s_sw.lo + s_sw.hi) / 2, sdr_band_at(s_band) && sdr_band_at(s_band)->det);
    s_sw.ready = true;
    s_sw.win = 0;
    s_sw.got = 0;
    s_sw.winMs = s_sw.passMs = now;
}

/* How long a sweep's mark stays after its step's identifier last named it: a step decides once
 * in 8 passes. */
static uint32_t sweep_hold(void)
{
    const uint32_t h = s_sw.passLen * 20u;
    return h > 8000u ? h : 8000u;
}

/* A pass is done (the loop, from the pass the link's task handed over): the stitched line, its
 * floor, the peak hold, a waterfall row, the marks and a phone line. A bin no step reached (the
 * LO's spike) reads as the floor. */
static void sweep_finish(uint32_t now)
{
    Sdr *s = S;
    for (unsigned j = 0; j < SWEEP_BINS; ++j) {
        s->line[j] = s->pCnt[j] ? s->pMax[j] : s->floorS;
    }
    uint8_t fl = sdr_percentile(s->line, SWEEP_BINS, 20);
    s->floorS = s->floorS ? (uint8_t)((s->floorS + fl) / 2) : fl;
    if (s_hold)
        for (unsigned j = 0; j < SWEEP_BINS; ++j)
            if (s->line[j] > s->peak[j]) s->peak[j] = s->line[j];
    sdr_fold(s->line, SWEEP_BINS, s->wf[s->wfHead], SDR_COLS, true);
    s->wfFl[s->wfHead] = s->floorS;             /* a pass's floor (already the mean of two passes) */
    s->wfHead = (s->wfHead + 1) % SDR_WF_ROWS;
    if (s->wfCount < SDR_WF_ROWS) s->wfCount++;
    /* the marks: each step's identifier with a window full decides (32 frames), FPV from its first pass */
    for (int w = 0; w < s_sw.nwin && w < SWEEP_ID_STEPS; ++w) {
        sdr_ident_t *sid = s->swId[w];
        if (!sid) continue;
        sdr_mark_t got[SDR_MARKS_MAX];
        /* a step's window full: everything it heard; before that, FPV from this pass's frames on */
        const int k = sdr_ident_due(sid, now) ? sdr_ident_eval(sid, got, SDR_MARKS_MAX) : sdr_ident_fpv_now(sid, got, SDR_MARKS_MAX);
        if (k > 0) sdr_marks_ingest(&s->marks, got, k, now);
    }
    s->ncur = sdr_marks_current(&s->marks, now, sweep_hold(), s->cur, SDR_MARKS_MAX);
    if (s_sw.fpv) {                                  /* the FPV scan: FPV only, never the Wi-Fi under it */
        int k = 0;
        for (int i = 0; i < s->ncur; ++i)
            if (s->cur[i].k == SDR_MARK_FPV) s->cur[k++] = s->cur[i];
        s->ncur = k;
        /* a transmitter on a channel it had not found: the lights and the motor say so (feedback.cpp) */
        sdr_mark_t nw;
        const int f = sdr_fpv_found(&s_fpvFound, s->cur, s->ncur, ++s_fpvPass, FPV_FOUND_PASSES, &nw);
        if (f > 0) {
            s_fpvFinds += (uint32_t)f;
            s_fpvLast = nw;
            Serial.printf("[SDR] FPV found: %s %u MHz, %u dB over the floor%s\n", nw.l, (unsigned)nw.mhz, (unsigned)nw.db,
                          f > 1 ? " (and more)" : "");
        }
    }
    s->haveLine = true;
    s->lineSeq++;
    if (s_streamHz > 0 && Serial && (!rb_ble_connected() || rb_ble_room() >= 1024)) send_phone_line();
}

/* The loop, every pass of a sweep: a step done goes into the line at once (the trace runs across
 * the screen as the C5 steps, the bins of this pass over the last pass's), a pass done makes the
 * whole of it. */
static void sweep_show(uint32_t now)
{
    Sdr *s = S;
    if (s->passSeen != s_sw.passSeq) {
        s->passSeen = s_sw.passSeq;
        s->stepSeen = s_sw.stepSeq;
        sweep_finish(now);
        return;
    }
    if (s->stepSeen != s_sw.stepSeq && s->n == SWEEP_BINS) {
        s->stepSeen = s_sw.stepSeq;
        for (unsigned j = 0; j < SWEEP_BINS; ++j)
            if (s->swCnt[j]) s->line[j] = s->swMax[j];
        s->haveLine = true;
        s->lineSeq++;
        /* the phone sees the pass fill in too, at the rate it asked for: a line marked part (its
         * trace, not a waterfall row); the pass's own line still comes when it ends */
        if (s_streamHz > 0 && now - s->bleMs >= 1000u / (unsigned)s_streamHz && Serial &&
            (!rb_ble_connected() || rb_ble_room() >= 1024)) {
            s->bleMs = now;
            send_phone_line(true);
        }
    }
}

/* The next step, and its tuning sent (the link's task). At the last step the pass is handed to
 * the loop whole and the next one starts empty. */
static void sweep_next(uint32_t now)
{
    s_sw.got = 0;
    s_sw.stepSeq++;
    if (++s_sw.win >= s_sw.nwin) {
        memcpy(S->pMax, S->swMax, sizeof(S->pMax));
        memcpy(S->pHit, S->swHit, sizeof(S->pHit));
        memcpy(S->pCnt, S->swCnt, sizeof(S->pCnt));
        memset(S->swMax, 0, sizeof(S->swMax));
        memset(S->swHit, 0, sizeof(S->swHit));
        memset(S->swCnt, 0, sizeof(S->swCnt));
        s_sw.passLen = now - s_sw.passMs;
        s_sw.passMs = now;
        s_sw.passSeq++;
        s_sw.win = 0;
    }
    s_sw.winMs = now;
    s_cfgDirty = true;
}

/* A step's spectrum (n bins, RF order, round the step's LO): its middle into the stitched bins. */
static void sweep_add(const uint8_t *rf, unsigned n, uint32_t now)
{
    Sdr *s = S;
    const unsigned want = sweep_center(s_sw.win);
    const double fs = s_sw.span, bw = fs / n, span = (double)(s_sw.hi - s_sw.lo);
    /* the LO's own spike, left out: the C5's is wide, the Pluto's was taken out with its burst's mean */
    const double spike = s_src == SDR_SRC_PLUTO ? 1.5 * bw : 0.4;
    const int over = s->floorS ? s->floorS + 16 : 256;
    const unsigned k0 = (unsigned)((fs - s_sw.take) / 2 / bw), k1 = n - k0;
    for (unsigned k = k0; k < k1; ++k) {
        double mhz = want - fs / 2 + (k + 0.5) * bw;
        if (mhz < s_sw.lo || mhz >= s_sw.hi || fabs(mhz - want) < spike) continue;
        unsigned j = (unsigned)((mhz - s_sw.lo) / span * SWEEP_BINS);
        if (j >= SWEEP_BINS) continue;
        uint8_t v = rf[k];
        if (v > s->swMax[j]) s->swMax[j] = v;
        if (v >= over && s->swHit[j] < 255) s->swHit[j]++;
        if (s->swCnt[j] < 255) s->swCnt[j]++;
    }
    s->fpsCount++;
    if (++s_sw.got >= s_sw.frames) sweep_next(now);
}

/* A frame during a sweep. Frames from the step before (still coming while the C5 retunes) are left
 * out. */
static void sweep_frame(const sdr_frame_t *f, const sdr_spec_start_t *st)
{
    Sdr *s = S;
    uint32_t now = millis();
    if (!s_sw.ready) sweep_begin(now);
    const unsigned want = sweep_center(s_sw.win);
    if (st->mhz != want || st->rate_hz != 80000000u || !f->bins) return;
    const unsigned n = f->bins;
    sdr_rf_order(f->power, n, true, s->rf);
    if (sdr_ident_t *sid = sweep_ident(s_sw.win)) {
        sdr_ident_view(sid, want, st->rate_hz / 1e6, n, SWEEP_STEP_MHZ / 2.0, true);
        sdr_ident_frame(sid, s->rf, now);
    }
    sweep_add(s->rf, n, now);
}

static void add_up(const uint8_t *rf, unsigned n, bool mx);

static void on_frame(void *ctx, const sdr_frame_t *f, const sdr_spec_start_t *st)
{
    (void)ctx;
    Sdr *s = S;
    if (s_src != SDR_SRC_C5) return;                        /* on its way back: the picture is the Pluto's */
    if (s_sw.on) {
        sweep_frame(f, st);
        return;
    }
    unsigned n = f->bins;
    bool mx = (f->flags & 1) != 0;
    if (n != s->an || st->rate_hz != s->afs || mx != s->adet || st->mhz != s->alo) acc_tune(n, st->rate_hz, st->mhz, mx);
    sdr_rf_order(f->power, n, true, s->rf);
    if (s->id) {                                            /* the live view's identifier: its flat middle */
        const double fs = st->rate_hz / 1e6;
        sdr_ident_view(s->id, st->mhz, fs, n, fs >= 80.0 ? 22.0 : fs * 0.45, false);
        sdr_ident_frame(s->id, s->rf, millis());
    }
    add_up(s->rf, n, mx);
}

/* A spectrum (RF order) into the sums the loop takes its lines from. */
static void add_up(const uint8_t *rf, unsigned n, bool mx)
{
    Sdr *s = S;
    for (unsigned i = 0; i < n; ++i) {
        uint8_t v = rf[i];
        if (v > s->pacc[i]) s->pacc[i] = v;
        if (mx) {
            if (v > s->acc[i]) s->acc[i] = v;
            if (v > s->wacc[i]) s->wacc[i] = v;
            if (v > s->bacc[i]) s->bacc[i] = v;
        } else {
            s->acc[i] += v;
            s->wacc[i] += v;
            s->bacc[i] += v;
        }
    }
    s->accN++;
    s->waccN++;
    s->baccN++;
    s->fpsCount++;
}

/* acc (count k) into out, the bins' mean or max; acc cleared */
static void take(uint32_t *acc, uint16_t *k, uint8_t *out)
{
    unsigned n = S->an;                              /* the frames' own tuning (the picture follows it first) */
    if (S->adet || *k <= 1) {
        for (unsigned i = 0; i < n; ++i) out[i] = (uint8_t)(acc[i] > 255 ? 255 : acc[i]);
    } else {
        for (unsigned i = 0; i < n; ++i) out[i] = (uint8_t)(acc[i] / *k);
    }
    memset(acc, 0, n * sizeof(uint32_t));
    *k = 0;
}

static void set_phase(sdr_phase_t p)
{
    s_phase = p;
    s_phaseMs = millis();
}

/* ------------------------------------------------------------------ the link's task
 * Runs while ESP-SDR has the link (io_start .. io_stop): reads what came (at once, never waiting for
 * a buffer to fill), hands it to the client, and turns the protocol round (sdrc_tick, a sweep's next
 * step, new settings). s_ioEpoch changes at every hand-over of the link: bytes read before one are
 * dropped, whoever they were for. */
static TaskHandle_t s_io;
static volatile bool s_ioOn;
static volatile uint32_t s_ioEpoch;
static uint32_t s_batSeen, s_batMs;              /* the client's BAT lines taken (sdr_bat_take), when the last came */

// Keep display traffic out of receiver negotiation, retunes and stop commands.
// At most one short FX line every 5 ms. Never mix two frames.
static uint8_t glassTx[1024], glassTxSeq;
static unsigned glassPart=32;
static uint32_t glassWriteMs;
static void glass_io_tick(uint32_t now) {
    if (!S || s_phase!=SDRP_RUN || S->c.st!=SDRC_STREAM) { glassPart=32; return; }
    if (glassPart>=32 || now-glassWriteMs<5) return;
    char line[80];
    uint8_t data[34]={glassTxSeq,(uint8_t)glassPart};
    memcpy(data+2,glassTx+32*glassPart,32);
    size_t n=sdr_fx_line('G',data,sizeof data,line,sizeof line);
    if (n && sdrc_fx(&S->c,line,n)) ++glassPart;
    glassWriteMs=now;
}

static void io_tick(uint32_t now)
{
    const sdr_phase_t p = s_phase;
    if (!S || (p != SDRP_FIND && p != SDRP_RUN && p != SDRP_USB && p != SDRP_LEAVE && p != SDRP_PROBE)) return;
    if (s_cfgDirty && s_src == SDR_SRC_C5 && (p == SDRP_FIND || p == SDRP_RUN || p == SDRP_USB)) {
        s_cfgDirty = false;
        sdrc_cfg_t k = cfg_now();
        sdrc_config(&S->c, &k);
    }
    if (!cellMode && p == SDRP_RUN && s_src == SDR_SRC_C5 && s_sw.on && s_sw.ready && now - s_sw.winMs > SWEEP_STEP_MS) sweep_next(now);   /* a step that brings nothing */
    sdrc_tick(&S->c, now);
    glass_io_tick(now);
}

static void io_task(void *)
{
    uint8_t *buf = (uint8_t *)heap_caps_malloc(IO_RD, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    for (;;) {
        if (!s_ioOn || !buf) {
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100));
            continue;
        }
        const uint32_t ep = s_ioEpoch;
        const int n = shell_link_read(buf, IO_RD, 2);
        Lock g;
        if (!s_ioOn || ep != s_ioEpoch || !S) continue;
        const uint32_t now = millis();
        if (n > 0) sdrc_feed(&S->c, buf, (size_t)n, now);
        io_tick(now);
    }
}

/* ESP-SDR has the link: the task reads it (the shell's loop stops reading it). Without the task
 * (no memory for its stack) the loop goes on reading it into sink(), as before there was one. */
static void io_start(void)
{
    if (!s_io && xTaskCreatePinnedToCore(io_task, "sdr_io", 4096, nullptr, 3, &s_io, 1) != pdPASS) s_io = nullptr;
    s_ioEpoch++;
    if (!s_io) return;
    s_ioOn = true;
    shell_link_self_read(true);
    xTaskNotifyGive(s_io);
}

static void io_stop(void)
{
    s_ioOn = false;
    s_ioEpoch++;
    shell_link_self_read(false);
}

static void undivert(void)
{
    io_stop();
    if (shell_link_diverted()) shell_link_divert(nullptr, 0);
}

static void fail(const char *why)
{
    snprintf(s_err, sizeof(s_err), "%s", why && *why ? why : "failed");
    undivert();
    set_phase(SDRP_FAIL);
    Serial.printf("[SDR] %s\n", s_err);
}

/* No picture yet; a sweep starts its pass again at its first frame. */
static void start_afresh(void)
{
    clear_spectrum();
    if (S) S->n = 0;
    s_sw.ready = false;
}

/* The link handed to ESP-SDR at its baud rate; the client looks for it. */
static void find(uint32_t now, uint32_t find_ms, bool run)
{
    io_stop();
    c5OtaBootCancel();                               /* ESP-SDR does not speak the link's protocol: no more BOOT */
    shell_link_divert(sink, SDR_BAUD);
    sdrc_init(&S->c, S->rx, sizeof(S->rx), link_write, on_frame, nullptr);
    s_batSeen = 0;                                   /* the new client counts its BAT lines from 0 */
    s_batMs = 0;
    sdrc_cfg_t k = cfg_now();
    sdrc_config(&S->c, &k);
    sdrc_run(&S->c, run && !cellMode);
    sdrc_begin(&S->c, now);
    S->c.find_ms = find_ms;
    S->c.fast_ms = run ? FIND_FAST_MS : 0;           /* the C5 coming up into ESP-SDR: found at once */
    s_cfgDirty = false;
    if (s_src == SDR_SRC_C5) start_afresh();         /* (else the C5 is on its way back, the picture the Pluto's) */
    io_start();
}

static void back(void)
{
    undivert();
    shell_link_hold_rate(4000);                 /* the C5's restart prints its ROM banner: no reason to change rate */
    if (!s_watch && s_src == SDR_SRC_C5) clear_spectrum();   /* watching FPV: it stays, paused, behind the picture */
    set_phase(SDRP_BACK);
    shell_toast(s_watch ? "C5 TO FPV" : "C5 BACK TO SCANNING", C_ACCENT, 1800);
    Serial.println("[SDR] the C5 is restarting into its own image");
}

/* What the C5's slots hold, from its last STATUS (c5_ota.cpp); age_out: how old it is. */
static bool read_slots(uint32_t newer_than_ms, uint32_t *age_out = nullptr)
{
    char txt[C5_STATUS_MAX];
    uint32_t age;
    if (!c5OtaStatus(txt, sizeof(txt), &age) || age > newer_than_ms) return false;
    if (age_out) *age_out = age;
    JsonDocument doc;
    if (deserializeJson(doc, txt)) return false;
    s_runSlot = doc["run"] | -1;
    s_slot = s_scanSlot = s_vrxSlot = -1;
    for (int i = 0; i < (int)LINK_OTA_SLOTS; ++i) {
        static const char *const k_key[] = { "s0", "s1", "s2" };
        const char *kind = doc[k_key[i]]["kind"] | "";
        const char *app = doc[k_key[i]]["app"] | "";
        if (!strcmp(app, "esp_sdr")) s_slot = i;
        else if (!strcmp(kind, "reconrid")) s_scanSlot = i;
        else if (!strcmp(kind, "reconvrx") || !strcmp(app, "c5vrx3")) s_vrxSlot = i;
    }
    return true;
}

static uint32_t s_lookAskMs;
static bool viaScanner;

/* *t = at, never 0 (0: not happened) */
static void stamp_at(uint32_t *t, uint32_t at) { *t = at ? at : 1u; }

static void look(uint32_t now)
{
    s_err[0] = '\0';
    s_blind = false;
    set_phase(SDRP_LOOK);
    c5OtaQuery();
    s_lookAskMs = now;
    stamp_at(&s_open.look, now);
    s_open.boot = s_open.boot_ok = 0;
}

/* ESP-SDR's slot from the C5's last status (c5_ota.cpp asks the running image every 30 s): BOOT at
 * once, without asking it again and waiting for the answer (0.16-0.32 s of every open). False: no
 * status that recent, or one that names no ESP-SDR; then the C5 is asked (LOOK), and only that fresh
 * answer can say ESP-SDR is not on it. A BOOT from here that fails asks the C5 once (sdr_tick). */
static bool boot_known(uint32_t now)
{
    uint32_t age = 0;
    if (c5OtaBusy() || !read_slots(SLOTS_KNOWN_MS, &age) || s_slot < 0 || s_runSlot == s_slot) return false;
    s_err[0] = '\0';
    s_blind = false;
    s_mapBoot = true;
    Serial.printf("[SDR] ESP-SDR is in C5 slot %d (its status %lu s old): booting it\n", s_slot,
                  (unsigned long)(age / 1000u));
    c5OtaBootAuto((uint8_t)s_slot);
    set_phase(SDRP_BOOT);
    stamp_at(&s_open.map_age, age);
    stamp_at(&s_open.boot, now);
    return true;
}

/* The BOOT from the C5's last status failed (the slot refused it, or no ESP-SDR came after it: the
 * C5 changed since, reflashed over its USB): asked afresh, once. */
static void boot_known_failed(uint32_t now, const char *why)
{
    s_mapBoot = false;
    s_open.again = true;
    Serial.printf("[SDR] %s: asking the C5 afresh\n", why);
    undivert();
    look(now);
}

static void look_tick(uint32_t now)
{
    uint32_t since = now - s_phaseMs, age = 0;
    if (viaScanner) {
        // Wait for the scanner's own STATUS, never reuse the FPV image's map.
        if (read_slots(since,&age) && s_scanSlot>=0 && s_runSlot==s_scanSlot) viaScanner=false;
        else {
            if (since>7500) { viaScanner=false; fail("C5 scanner did not return"); }
            else if (now-s_lookAskMs>350) { c5OtaQuery(); s_lookAskMs=now; }
            return;
        }
    }
    if (read_slots(since, &age)) {
        if (s_slot >= 0) {
            Serial.printf("[SDR] ESP-SDR is in C5 slot %d: booting it\n", s_slot);
            c5OtaBootAuto((uint8_t)s_slot);
            set_phase(SDRP_BOOT);
            stamp_at(&s_open.boot, now);
        } else if (age >= SLOTS_SETTLE_MS) {
            /* not on the C5: said only once its third slot's packet, which comes right after
             * the first, had its chance (in between, the C5 looked as if it had none) */
            set_phase(SDRP_NOIMAGE);
        }
        return;
    }
    if (since <= LOOK_MS && now - s_lookAskMs >= LOOK_ASK_MS) {
        c5OtaQuery();
        s_lookAskMs = now;
    }
    if (since > LOOK_MS) {
        /* no answer from the C5's own image: it may run ESP-SDR already (installed from a
         * computer, or the S3 restarted in a session) */
        find(now, 4000, true);
        set_phase(SDRP_FIND);
        s_blind = true;
    }
}

/* ------------------------------------------------------------------ installing */
static uint8_t *read_card(const char *path, uint32_t *size, char *err, size_t en)
{
    const char *name = strstr(path, "/c5/") ? strstr(path, "/c5/") : path;   /* as it is on the card */
    if (!map_sd_ready()) {
        snprintf(err, en, "no card");
        return nullptr;
    }
    shell_spi_lock();
    struct stat stt;
    bool ok = stat(path, &stt) == 0;
    shell_spi_unlock();
    if (!ok) {
        snprintf(err, en, "%s not on the card", name);
        return nullptr;
    }
    if (stt.st_size < 1024 || stt.st_size > (off_t)C5_SLOT_MAX) {
        snprintf(err, en, "%s: %ld bytes is no C5 image", name, (long)stt.st_size);
        return nullptr;
    }
    uint32_t n = (uint32_t)stt.st_size;
    uint8_t *buf = (uint8_t *)heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) {
        snprintf(err, en, "no memory for %u bytes", (unsigned)n);
        return nullptr;
    }
    uint32_t got = 0;
    shell_spi_lock();
    FILE *f = fopen(path, "rb");
    shell_spi_unlock();
    if (!f) {
        free(buf);
        snprintf(err, en, "cannot open %s", name);
        return nullptr;
    }
    while (got < n) {                            /* a piece at a time: the panel shares the bus */
        uint32_t k = n - got > 16384 ? 16384 : n - got;
        shell_spi_lock();
        size_t r = fread(buf + got, 1, k, f);
        shell_spi_unlock();
        if (r != k) break;
        got += k;
    }
    shell_spi_lock();
    fclose(f);
    shell_spi_unlock();
    if (got != n) {
        free(buf);
        snprintf(err, en, "read error on %s", name);
        return nullptr;
    }
    *size = n;
    return buf;
}

static const char *image_app(const uint8_t *b, uint32_t n)
{
    static char name[33];
    if (n < 112 || b[0] != 0xE9 || (b[32] | b[33] << 8 | b[34] << 16 | (uint32_t)b[35] << 24) != 0xABCD5432u) return "";
    memcpy(name, b + 80, 32);
    name[32] = '\0';
    return name;
}

bool sdr_install(bool espsdr, char *err, size_t en)
{
    Lock g;
    char e[80] = "";
    bool ok = false;
    do {
        if (c5OtaBusy()) { snprintf(e, sizeof e, "a C5 update is going on"); break; }
        if (shell_link_diverted()) { snprintf(e, sizeof e, "the C5 is in SDR now"); break; }
        if (!read_slots(90000)) { snprintf(e, sizeof e, "the C5's slots are not known yet"); break; }
        if (s_runSlot < 0 || s_runSlot != s_scanSlot) {
            snprintf(e, sizeof e, "the C5 must run its scanner (it goes into the other slot)");
            break;
        }
        uint32_t n = 0;
        uint8_t *img = read_card(espsdr ? CARD_ESPSDR : CARD_C5VRX, &n, e, sizeof e);
        if (!img) break;
        const char *app = image_app(img, n);
        if (!c5OtaIsC5Image(img, n) || strcmp(app, espsdr ? "esp_sdr" : "c5vrx3")) {
            snprintf(e, sizeof e, "not %s for the C5 (app '%s')", espsdr ? "ESP-SDR" : "C5VRX", app);
            free(img);
            break;
        }
        link_sha256_t h;
        uint8_t sha[32];
        link_sha256_init(&h);
        link_sha256_update(&h, img, n);
        link_sha256_finish(&h, sha);
        String why;
        if (!c5OtaStart(img, n, sha, why)) {         /* takes img, freed on failure too */
            snprintf(e, sizeof e, "%s", why.c_str());
            break;
        }
        ok = true;
        Serial.printf("[SDR] sending %s (%u bytes) from the card to its own C5 slot\n", espsdr ? "ESP-SDR" : "C5VRX",
                      (unsigned)n);
    } while (0);
    if (!ok) {
        if (err) snprintf(err, en, "%s", e);
        Serial.printf("ERR sdr install: %s\n", e);
        return false;
    }
    if (espsdr) {
        s_installEsp = true;
        s_err[0] = '\0';
        set_phase(SDRP_INSTALL);
    }
    return true;
}

int sdr_install_pct(void)
{
    uint32_t done, size;
    const char *err;
    uint8_t ph = c5OtaPhase(&done, &size, &err);
    if (ph < 1 || ph > 3 || !size) return -1;
    return (int)((uint64_t)done * 100 / size);
}

bool sdr_card_has(bool espsdr)
{
    if (!map_sd_ready()) return false;
    shell_spi_lock();
    struct stat st;
    bool ok = stat(espsdr ? CARD_ESPSDR : CARD_C5VRX, &st) == 0;
    shell_spi_unlock();
    return ok;
}

void sdr_c5vrx_wanted(void)
{
    uint32_t now = millis();
    if (s_vrxAskMs && now - s_vrxAskMs < 60000) return;     /* once a minute at most */
    s_vrxAskMs = ms_stamp(now);
    if (!sdr_card_has(false)) {
        shell_toast("NO FPV IMAGE ON THE C5: SEND RECONVRX-C5.BIN", C_YELLOW, 3500);
        return;
    }
    char e[80];
    if (sdr_install(false, e, sizeof e)) shell_toast("PUTTING FPV BACK ON THE C5", C_CYAN, 3000);
}

static void install_tick(uint32_t now)
{
    uint32_t done, size;
    const char *err;
    uint8_t ph = c5OtaPhase(&done, &size, &err);
    if (ph == 4) {                                  /* the C5 restarts into ESP-SDR now */
        shell_toast("ESP-SDR ON THE C5", C_ACCENT, 1500);
        find(now, 15000, s_by != 0);
        if (!s_by) sdrc_reboot(&S->c);              /* nobody wants it: straight back */
        set_phase(s_by ? SDRP_FIND : SDRP_LEAVE);
    } else if (ph == 5 || ph == 0) {
        fail(err && *err ? err : "the install stopped");
    }
}

/* ------------------------------------------------------------------ the Pluto
 * pluto_link.cpp's task asks for the settings before each burst and hands its spectrum in; both here,
 * under s_mx, in that task. The session's side of it is the loop's (pl_tick). */
static bool s_plOn;                              /* asked for (pluto_want) */
static bool s_plNoMem;                           /* or it could not be: no memory for the picture */
static int s_plTop;                              /* the newest burst's strongest sample: 2047 the converter's end */

static void pl_cfg(plt_cfg_t *c)
{
    Lock g;
    const uint32_t now = millis();
    if (s_sw.on) {                                   /* a sweep: its step's, one gain across the steps */
        if (s_sw.ready && now - s_sw.winMs > SWEEP_STEP_MS) sweep_next(now);   /* a step that brings nothing */
        c->lo = sweep_center(s_sw.win) * 1000000LL;
        c->fs = s_sw.span * 1000000u;
        c->gain = (int16_t)(s_plGain >= 0 ? s_plGain : SWEEP_GAIN_PL);
        c->n = sweep_bins();
        return;
    }
    c->lo = sdr_mhz() * 1000000LL;
    c->fs = sdr_recv_span(rcv(), s_rate) * 1000000u;
    c->gain = (int16_t)s_plGain;
    c->n = s_bins;
}

static void pl_frame(const uint8_t *rf, unsigned n, int64_t lo, uint32_t fs, int top)
{
    Lock g;
    s_plTop = top;
    if (!S || !s_plOn || s_src != SDR_SRC_PLUTO || n > SDR_BINS_MAX) return;
    const unsigned mhz = (unsigned)(lo / 1000000);
    if (s_sw.on) {
        const uint32_t now = millis();
        if (!s_sw.ready) sweep_begin(now);
        if (mhz == sweep_center(s_sw.win) && fs == s_sw.span * 1000000u) sweep_add(rf, n, now);
        return;
    }
    if (n != S->an || fs != S->afs || s_detMax != S->adet || mhz != S->alo) acc_tune(n, fs, mhz, s_detMax);
    add_up(rf, n, s_detMax);
}

static const pluto_use_t k_plUse = { pl_cfg, pl_frame };

/* The range the unit itself gives, once it has: the SDR moves into it. */
static void pl_learn(void)
{
    pluto_info_t i;
    pluto_info(&i);
    if (!i.known) return;
    uint32_t wide = i.bw_max && i.bw_max < i.fs_max ? i.bw_max : i.fs_max;
    wide /= 1000000u;
    if (wide > 250) wide = 250;
    if (i.lo == s_pl.lo && i.hi == s_pl.hi && wide == s_pl.wide) return;
    s_pl.lo = (uint16_t)i.lo;
    s_pl.hi = (uint16_t)i.hi;
    s_pl.wide = (uint8_t)wide;
    Serial.printf("[SDR] the Pluto hears %u to %u MHz, %u MHz at once\n", i.lo, i.hi, sdr_recv_span(&s_pl, 0));
    const unsigned at = sdr_mhz();
    if (s_band != sdr_band_manual() && sdr_recv_band(&s_pl, s_band)) {
        s_rate = (uint8_t)sdr_recv_code(&s_pl, s_rate);
        sweep_set(s_band);
    } else {
        sdr_tune(at);                                /* the nearest it hears */
        s_rate = (uint8_t)sdr_recv_code(&s_pl, s_rate);
    }
    s_statusMs = 0;
}

static void spectra_tick(uint32_t now);

/* Every pass of the loop. on: a session wants the Pluto. */
static void pl_tick(uint32_t now, bool on)
{
    s_plNoMem = on && !s_plOn && !alloc();
    if (on && !s_plOn && S) {
        s_plOn = true;
        start_afresh();
        pluto_want(&k_plUse);
    } else if (!on && s_plOn) {
        s_plOn = false;
        pluto_want(nullptr);
    }
    pluto_tick();
    if (!s_plOn || pluto_state() != PLS_RUN) return;
    pl_learn();
    spectra_tick(now);
}

/* Where the Pluto is, as a phase: what is on the USB-C, or how far it has got. */
static sdr_phase_t pl_phase(void)
{
    if (!s_by || s_watch) return SDRP_OFF;
    if (s_plNoMem) return SDRP_FAIL;
    switch (pluto_state()) {
    case PLS_RUN: return SDRP_RUN;
    case PLS_FAIL: return SDRP_FAIL;
    case PLS_PORT: break;
    default: return SDRP_START;
    }
    switch (usblink_port()) {
    case UHP_FAIL: return SDRP_FAIL;
    case UHP_PC:
    case UHP_NONE:
    case UHP_DFU:
    case UHP_NODE:
    case UHP_OTHER: return SDRP_PLUG;
    default: return SDRP_START;                      /* taken in a moment */
    }
}

static const char *port_id(void)
{
    static const char *const k[] = { "off", "pc", "wait", "none", "pluto", "dfu", "node", "other", "fail" };
    const unsigned p = (unsigned)usblink_port();
    return p < sizeof(k) / sizeof(k[0]) ? k[p] : "?";
}

/* ------------------------------------------------------------------ console lines */
static const char *phase_id(sdr_phase_t p)
{
    static const char *const k[] = { "off", "look", "noimage", "install", "boot", "find", "run", "usb", "leave", "back", "fail", "probe",
                                     "plug", "start" };
    return (unsigned)p < sizeof(k) / sizeof(k[0]) ? k[p] : "?";
}

static void json_str(char *out, size_t n, const char *in)
{
    size_t j = 0;
    for (size_t i = 0; in[i] && j + 1 < n; ++i) out[j++] = (in[i] == '"' || in[i] == '\\' || (unsigned char)in[i] < 0x20) ? '_' : in[i];
    out[j] = '\0';
}

static void print_status(void)
{
    if (!Serial) return;
    load();
    const sdr_band_t *b = sdr_band_at(s_band);
    const bool pl = s_src == SDR_SRC_PLUTO;
    char err[80];
    json_str(err, sizeof(err), pl ? sdr_error() : s_err[0] ? s_err : (S && S->c.err[0] && s_phase >= SDRP_FIND ? S->c.err : ""));
    /* the Pluto's: what is on the USB-C, the range, the spans it shows (an app without the Pluto reads past them) */
    char own[96] = "";
    if (pl) {
        int k = snprintf(own, sizeof own, ",\"usbc\":\"%s\",\"rx\":[%u,%u],\"sps\":[", port_id(), (unsigned)s_pl.lo, (unsigned)s_pl.hi);
        for (unsigned c = sdr_recv_code(&s_pl, 0); c < SDR_CODES; ++c)
            k += snprintf(own + k, sizeof own - k, "%u%s", sdr_recv_span(&s_pl, c), c + 1 < SDR_CODES ? "," : "]");
    }
#if RB_PLUTO_DIRECT_ONLY
    const char *sources = "\"c5\"";
#else
    const char *sources = "\"c5\",\"pluto\"";
#endif
    Serial.printf("SDR {\"r\":\"%s\",\"srcs\":[%s]%s,\"wch\":\"%s\",\"st\":\"%s\",\"on\":%d,\"by\":%u,\"band\":\"%s\",\"bname\":\"%s\",\"ch\":\"%s\",\"chi\":%d,\"nch\":%u,"
                  "\"f\":%u,\"rc\":%u,\"rate\":%lu,\"bins\":%u,\"gain\":%d,\"gmax\":%d,\"det\":\"%s\",\"hold\":%d,\"bw\":%u,"
                  "\"lock\":%d,\"slot\":%d,\"card\":%d,\"fps\":%u,\"bad\":%lu,\"usb\":%d,\"stream\":%d,\"inst\":%d,\"span\":%lu,\"sw\":%d,"
                  "\"fx\":%d,\"pass\":%lu,\"hop\":%u,\"fpvscan\":%d,\"finds\":%lu,\"dus\":%lu,\"pus\":%lu,\"err\":\"%s\"}\n",
                  sdr_src_id(s_src), sources, own, sdr_watch_name(), s_watch ? "watch" : phase_id(sdr_phase()), s_by ? 1 : 0, (unsigned)s_by, b->id, b->name, sdr_band_ch_name(s_band, s_ch), s_ch,
                  (unsigned)b->nch, sdr_mhz(), (unsigned)s_rate, sdr_recv_span(rcv(), s_rate) * 1000000ul, (unsigned)s_bins, sdr_gain(),
                  sdr_gain_max(), s_detMax ? "max" : "mean", s_hold ? 1 : 0, s_bw, sdr_recv_hears(rcv(), sdr_mhz()) ? 1 : 0, s_slot,
                  map_sd_ready() ? (sdr_card_has(true) ? 2 : 1) : 0, sdr_fps(), (unsigned long)sdr_bad(), s_usb ? 1 : 0,
                  s_streamHz, sdr_install_pct(), (unsigned long)(sdr_span_hz() / 1000000u), s_sw.on ? 1 : 0, S ? S->ncur : 0,
                  (unsigned long)sdr_sweep_pass_ms(), (unsigned)s_hop, sdr_fpv_scan() ? 1 : 0, (unsigned long)s_fpvFinds,
                  (unsigned long)s_drawUs,
                  (unsigned long)s_pushUs, err);
    s_statusMs = millis();
}

/* What the Pluto said of itself, and how it goes (sdr pluto). Never its serial number. */
static void print_pluto(void)
{
    pluto_info_t i;
    pluto_stats_t t;
    pluto_info(&i);
    pluto_stats(&t);
    char ver[32], err[80];
    json_str(ver, sizeof ver, i.iiod);
    json_str(err, sizeof err, pluto_error());
    Serial.printf("SDRPLUTO {\"usbc\":\"%s\",\"known\":%d,\"iiod\":\"%s\",\"txoff\":%d,\"lo\":%u,\"hi\":%u,\"fsmax\":%lu,\"bwmax\":%lu,"
                  "\"gmin\":%d,\"gmax\":%d,\"spectra\":%lu,\"errors\":%lu,\"plugs\":%lu,\"burstus\":%lu,\"fftus\":%lu,\"top\":%d,\"stack\":%lu,\"err\":\"%s\"}\n",
                  port_id(), i.known ? 1 : 0, ver, i.txoff ? 1 : 0, i.lo, i.hi, (unsigned long)i.fs_max, (unsigned long)i.bw_max, i.g_min, i.g_max,
                  (unsigned long)t.spectra, (unsigned long)t.errors, (unsigned long)t.plugs, (unsigned long)t.burst_us,
                  (unsigned long)t.fft_us, s_plTop, (unsigned long)t.stack, err);
}

/* The marks for the phone: ,"fx":[{"k":"fpv","f":5732,"l":"R3","db":24,"w":16},...], or nothing. */
static void marks_json(char *o, size_t n)
{
    o[0] = 0;
    if (!S || S->ncur <= 0 || n < 16) return;
    size_t k = (size_t)snprintf(o, n, ",\"fx\":[");
    for (int i = 0; i < S->ncur && k + 60 < n; ++i) {
        const sdr_mark_t *m = &S->cur[i];
        k += (size_t)snprintf(o + k, n - k, "%s{\"k\":\"%s\",\"f\":%u,\"l\":\"%s\",\"db\":%u,\"w\":%u}", i ? "," : "",
                              sdr_mark_kind_id(m->k), (unsigned)m->mhz, m->l, (unsigned)m->db, (unsigned)m->w);
    }
    snprintf(o + k, n - k, "]");
}

/* The newest phone line: BLE_COLS bins of what came since the last one. */
static void send_phone_line(bool part)
{
    /* a firmware image coming in over the console: the link is its; the spectra (the most of the
     * Bluetooth traffic, ~4 KB a second) wait until it is in, so no fwdata answer is crowded out */
    if (otaStaging()) return;
    uint8_t cols[BLE_COLS];
    if (s_sw.on) {
        sdr_fold(S->line, S->n, cols, BLE_COLS, true);   /* the pass's stitched line */
    } else {
        take(S->bacc, &S->baccN, S->tmp);
        sdr_fold(S->tmp, S->n, cols, BLE_COLS, true);
    }
    char b64[4 * ((BLE_COLS + 2) / 3) + 1];
    sdr_base64(cols, BLE_COLS, b64);
    char fx[SDR_MARKS_MAX * 56 + 16];
    marks_json(fx, sizeof fx);
    /* a sweep: where the scan is now (the LO of the step being taken: the scan line) and how long
     * a pass takes, so the phone can move the line on between lines */
    char sw[64] = "";
    if (s_sw.on)
        snprintf(sw, sizeof sw, ",\"sw\":1%s,\"at\":%u,\"pms\":%lu", part ? ",\"part\":1" : "", sdr_sweep_at_mhz(),
                 (unsigned long)s_sw.passLen);
    Serial.printf("SDRS {\"r\":\"%s\",\"seq\":%lu,\"f\":%u,\"sr\":%lu,\"n\":%u,\"det\":%d,\"fl\":%u,\"d\":\"%s\"%s%s}\n",
                  sdr_src_id(s_src), (unsigned long)++S->bleSeq, S->lo, (unsigned long)S->fs, (unsigned)BLE_COLS, S->det ? 1 : 0,
                  (unsigned)S->floorS, b64, fx, sw);
}

/* ------------------------------------------------------------------ the spectra */
static void spectra_tick(uint32_t now)
{
    Sdr *s = S;
    /* the picture follows the frames: slid along for a scroll's retune, started again for another
     * span, FFT size or detector, or a sweep's stitched view */
    if (s->tuneSeen != s->tuneSeq) {
        s->tuneSeen = s->tuneSeq;
        if (s->an && (s->an != s->n || s->afs != s->fs || s->adet != s->det)) picture_reset(s->an, s->afs, s->alo, s->adet);
        else if (s->an && s->alo != s->lo) picture_slide(s->alo);
    }
    if (!s->n) return;
    if (now - s->fpsMs >= 1000) {
        s->fps = s->fpsCount * 1000 / (now - s->fpsMs);
        s->fpsCount = 0;
        s->fpsMs = now;
    }
    if (s_sw.on) {                                   /* a sweep: its steps and passes (sweep_show) */
        sweep_show(now);
        return;
    }
    if (s->an != s->n) return;                       /* a sweep's frames still: not this picture's */
    const bool fast = ms_ahead(s_fastUntil, now, 5000u);   /* (set 300 ms ahead: ms_time.h) */
    if (s->accN && now - s->lineMs >= (fast ? LINE_FAST_MS : LINE_MS)) {
        s->lineMs = now;
        take(s->acc, &s->accN, s->line);
        if (s_hold)                                  /* the peak hold: each bin's strongest frame */
            for (unsigned i = 0; i < s->n; ++i)
                if (s->pacc[i] > s->peak[i]) s->peak[i] = s->pacc[i];
        memset(s->pacc, 0, s->n);
        /* the noise floor: down at once, up slowly (about 4 dB a second), so a span a signal
         * fills (a busy Wi-Fi channel) is not taken for noise; kept across retunes */
        uint8_t fl = sdr_percentile(s->line, s->n, 20);
        if (!s->floorS || fl <= s->floorS) s->floorS = s->floorS ? (uint8_t)((s->floorS + fl) / 2) : fl;
        else if (s->lineSeq & 1) s->floorS++;
        /* the marks: what the identifier named (it decides every 2 s, from the frames themselves). It was
         * proven on ESP-SDR's frames alone: the Pluto's signals go unnamed */
        if (s_src != SDR_SRC_C5) {
            s->ncur = 0;
        } else if (s->id && sdr_ident_due(s->id, now)) {
            sdr_mark_t got[SDR_MARKS_MAX];
            const int k = sdr_ident_eval(s->id, got, SDR_MARKS_MAX);
            sdr_marks_ingest(&s->marks, got, k, now);
            s->idPeekMs = now;
        } else if (s->id && now - s->idPeekMs >= 250) {
            /* FPV at once: from the window's frames so far, every 250 ms (named within about half a
             * second of a transmitter coming on), the other kinds still waiting for the window */
            s->idPeekMs = now;
            sdr_mark_t got[SDR_MARKS_MAX];
            const int k = sdr_ident_fpv_now(s->id, got, SDR_MARKS_MAX);
            if (k > 0) sdr_marks_ingest(&s->marks, got, k, now);
        }
        if (s_src == SDR_SRC_C5) s->ncur = sdr_marks_current(&s->marks, now, LIVE_HOLD_MS, s->cur, SDR_MARKS_MAX);
        s->haveLine = true;
        s->lineSeq++;
    }
    if (s->waccN && now - s->wfMs >= (fast ? WF_FAST_MS : 1000u / (unsigned)s_wfSpeed)) {
        s->wfMs = now;
        take(s->wacc, &s->waccN, s->tmp);
        sdr_fold(s->tmp, s->n, s->wf[s->wfHead], SDR_COLS, true);
        /* the row keeps the floor it was drawn against (as Gqrx's rows keep their colours): a
         * signal coming in lifts the floor, and that must not recolour the rows already down */
        const int want = s->floorS << 8;
        s->wfRef = s->wfRef ? (uint16_t)(s->wfRef + (want - (int)s->wfRef) / 8) : (uint16_t)want;
        s->wfFl[s->wfHead] = (uint8_t)((s->wfRef + 128) >> 8);
        s->wfHead = (s->wfHead + 1) % SDR_WF_ROWS;
        if (s->wfCount < SDR_WF_ROWS) s->wfCount++;
    }
    if (s_streamHz > 0 && s->baccN && now - s->bleMs >= 1000u / (unsigned)s_streamHz) {
        s->bleMs = now;
        /* only whole lines, and never ahead of the phone's link */
        if (Serial && (!rb_ble_connected() || rb_ble_room() >= 1024)) send_phone_line();
        else take(s->bacc, &s->baccN, s->tmp);
    }
}

bool sdr_columns(uint8_t *spec, uint8_t *peak, int cols)
{
    Lock g;
    if (!S || !S->haveLine || !S->n || cols <= 0) return false;
    sdr_fold(S->line, S->n, spec, (unsigned)cols, true);
    if (peak) sdr_fold(S->peak, S->n, peak, (unsigned)cols, true);
    return true;
}

uint32_t sdr_line_seq(void) { return S ? S->lineSeq : 0; }
int sdr_wf_rows(void) { return S ? S->wfCount : 0; }
const uint8_t *sdr_wf_row(int age)
{
    if (!S || age < 0 || age >= S->wfCount) return nullptr;
    return S->wf[(S->wfHead - 1 - age + 2 * SDR_WF_ROWS) % SDR_WF_ROWS];
}
uint8_t sdr_floor(void) { return S ? S->floorS : 0; }
uint8_t sdr_wf_row_floor(int age)
{
    if (!S || age < 0 || age >= S->wfCount) return 0;
    return S->wfFl[(S->wfHead - 1 - age + 2 * SDR_WF_ROWS) % SDR_WF_ROWS];
}
void sdr_fast(void) { s_fastUntil = millis() + 300; }
void sdr_note_draw_us(uint32_t draw_us, uint32_t push_us)
{
    s_drawUs = draw_us;
    s_pushUs = push_us;
}

/* The session's open, one console line (it goes to the phone too): once a session, never more. */
static void open_say(void)
{
    if (s_openSaid || !S) return;
    s_openSaid = true;
    char line[320];
    if (sdrc_open_text(&s_open, &S->c, line, sizeof line)) Serial.printf("[SDR] %s\n", line);
}

void sdr_note_shown(void)
{
    if (s_openSaid || !s_open.start || s_src != SDR_SRC_C5) return;   /* said already (every redraw calls): no lock */
    Lock g;
    if (s_openSaid || !s_open.start || !S || !S->haveLine || s_phase != SDRP_RUN) return;
    const uint32_t now = millis();
    if (!s_open.line) stamp_at(&s_open.line, now);
    stamp_at(&s_open.shown, now);
    open_say();
}

int sdr_marks_now(const sdr_mark_t **out)
{
    if (out) *out = S ? S->cur : nullptr;
    return S && sdr_phase() == SDRP_RUN ? S->ncur : 0;
}
/* Until the first spectrum is in, where and how wide it will be. */
uint32_t sdr_span_hz(void) { return S && S->n && S->fs ? S->fs : sdr_recv_span(rcv(), sdr_rate()) * 1000000u; }
unsigned sdr_center_mhz(void) { return S && S->n && S->lo ? S->lo : sdr_mhz(); }
unsigned sdr_fps(void) { return S && sdr_phase() == SDRP_RUN ? S->fps : 0; }
uint32_t sdr_bad(void) { return S ? S->c.bad : 0; }
bool sdr_streaming(void) { return S && sdr_phase() == SDRP_RUN && (s_src == SDR_SRC_PLUTO || S->c.st == SDRC_STREAM); }

/* ------------------------------------------------------------------ the session */
void sdr_want(int who, bool on)
{
    Lock g;
    load();
    if (on && cellIdle) {
        cellIdle=cellPending=false;
        if (S) sdrc_run(&S->c,true);
    }
    const uint8_t was = s_by;
    if (on) s_by |= (uint8_t)who;
    else s_by &= (uint8_t)~who;
    warmScreen = !on && who == SDR_BY_SCREEN && was == SDR_BY_SCREEN && s_phase == SDRP_RUN && !s_watch && !s_usb;
    if (was && !s_by) s_endedAt = ms_stamp(millis());
    if (!was && s_by) {
        s_recovered = s_waitForC5 = false;
        s_wantedSince = ms_stamp(millis());
        s_yielded = false;
        if (!s_placedOff && (!s_endedAt || millis() - s_endedAt > SDR_RESUME_MS)) {
            sdr_tune(SDR_START_MHZ);
            sdr_set_rate(0);
            sdr_set_bins(1024);
        }
        s_placedOff = false;
    }
    if (who == SDR_BY_CONSOLE && on && (!(was & SDR_BY_CONSOLE) || (int32_t)(millis() + CONSOLE_HOLD_MS - s_consoleUntil) > 0))
        s_consoleUntil = millis() + CONSOLE_HOLD_MS;
    if (!(s_by & SDR_BY_CONSOLE)) s_streamHz = 0;
}

// Borrow only the existing five-second quick-return interval. Never request
// an SDR boot, renew the interval or send a capture near its deadline.
bool sdr_cell_idle(bool allow)
{
    Lock g;
    const bool idle=allow && S && warmScreen && !cellMode && !s_by && !s_usb &&
        !s_watch && s_phase==SDRP_RUN && s_src==SDR_SRC_C5 && S->c.caps_cell &&
        millis()-s_endedAt<4000;
    if (idle!=cellIdle) {
        cellIdle=idle;
        cellPending=false;
        if (S && !cellMode && s_phase==SDRP_RUN) sdrc_run(&S->c,!idle);
    }
    return idle;
}

bool sdr_cell_begin(void)
{
    Lock g;
    if (s_usb || s_watch || (s_by & SDR_BY_CONSOLE) || s_src != SDR_SRC_C5) return false;
    cellMode=true;
    cellPending=false;
    sdr_want(SDR_BY_SCREEN,true);
    if (S) sdrc_run(&S->c,false);
    return true;
}

void sdr_cell_end(void)
{
    Lock g;
    if (!cellMode) return;
    cellMode=cellPending=false;
    sdr_want(SDR_BY_SCREEN,false);
    warmScreen=false;
    if (S) sdrc_run(&S->c,true);
}

int sdr_cell_poll(unsigned khz,int trim,int *pci,int *pss,int *sss,int *mib,char sib[55])
{
    Lock g;
    if ((!cellMode && !cellIdle) || !S || s_phase!=SDRP_RUN) return 0;
    auto &c=S->c;
    sdrc_run(&c,false);
    if (!c.caps_cell) return -1;
    if (c.st!=SDRC_IDLE) return 0;
    if (cellPending) {
        if (!c.cell_ready && millis()-cellSent<1500) return 0;
        cellPending=false;
        if (!c.cell_ready) return -2;
        if (khz==c.cell_khz && trim==c.cell_trim) {
            *pci=c.cell_pci; *pss=c.cell_pss; *sss=c.cell_sss; *mib=c.cell_mib; strcpy(sib,c.cell_sib);
            c.cell_ready=false;
            return 1;
        }
    }
    char cmd[40];
    int n=snprintf(cmd,sizeof cmd,"%s %u %d\n",c.caps_celm?"CELM":"CELL",khz,trim);
    c.cell_ready=false; c.cell_khz=khz; c.cell_trim=trim;
    cellPending=true; cellSent=millis();
    link_write(nullptr,(const uint8_t*)cmd,n);
    return 0;
}

void sdr_set_source(int src)
{
#if RB_PLUTO_DIRECT_ONLY
    if (src != SDR_SRC_C5) return;
#endif
    Lock g;
    load();
    if (src < 0 || src >= SDR_SRCS || src == s_src) return;
    if (s_watch) sdr_watch_stop();                   /* a watch is the C5's: the SDR goes on, with this one */
    const unsigned at = sdr_mhz();
    s_src = (uint8_t)src;
    if (s_band != sdr_band_manual() && sdr_recv_band(rcv(), s_band)) {
        s_rate = (uint8_t)sdr_recv_code(rcv(), s_rate);
        sweep_set(s_band);                           /* its steps are this one's */
        changed();
    } else if (sdr_recv_hears(rcv(), at)) {
        sdr_tune(at);
        sdr_set_rate(s_rate);
    } else {                                         /* nothing there for this one: where a session starts */
        sdr_tune(SDR_START_MHZ);
        sdr_set_rate(0);
        sdr_set_bins(1024);
    }
    start_afresh();
    if (s_by) s_wantedSince = ms_stamp(millis());          /* the C5 is asked for now: its contest with FPV */
    s_statusMs = 0;
}

bool sdr_live(void) { return s_src == SDR_SRC_PLUTO ? sdr_phase() == SDRP_RUN : sdr_owns_c5(); }
bool sdr_wanted(void) { return s_by != 0 && s_src == SDR_SRC_C5; }
uint32_t sdr_wanted_since(void) { return s_wantedSince; }
bool sdr_yielded(void) { return s_yielded && !s_by; }

void sdr_yield(void)
{
    Lock g;
    if (!sdr_wanted()) return;
    s_by = 0;
    s_endedAt = ms_stamp(millis());
    s_streamHz = 0;
    s_yielded = true;
    s_statusMs = 0;
    Serial.println("[SDR] off: FPV was asked for after the SDR, and the C5 does one at a time");
}

bool sdr_owns_c5(void)
{
    return s_phase != SDRP_OFF && s_phase != SDRP_NOIMAGE && s_phase != SDRP_FAIL;
}

/* ------------------------------------------------------------------ the lights
 * The Recon's own ESP-SDR (firmware/esp-sdr-c5, FX in CAPS) drives the C5's NeoPixels as its other
 * images do: the display's looks (feedback.cpp) go to it as FX lines between the session's own,
 * and once it has had one it sends its battery every 2 s (BAT lines, the co-scan's meter's). An
 * ESP-SDR without FX gets none: its LEDs stay dark, its battery is held as before. */

bool sdr_lights(void)
{
    Lock g;
    const sdr_phase_t p = s_phase;
    if (!S || (p != SDRP_FIND && p != SDRP_RUN && p != SDRP_USB)) return false;
    return shell_link_diverted() && sdrc_fx_ok(&S->c);
}

const char *sdr_dark_why(void)
{
    Lock g;
    const bool nofx = S && sdrc_found(&S->c) && !S->c.caps_fx;
    switch (s_phase) {
    case SDRP_LOOK:
    case SDRP_BOOT:
    case SDRP_INSTALL:
        return "the C5 switching to ESP-SDR";
    case SDRP_FIND:
        return nofx ? "no lights: this ESP-SDR has no FX in its CAPS" : "ESP-SDR starting on the C5";
    case SDRP_RUN:
    case SDRP_USB:
        return nofx ? "no lights: this ESP-SDR has no FX in its CAPS" : "ESP-SDR has the C5";
    case SDRP_LEAVE:
    case SDRP_BACK:
        return "the C5 restarting into its own image";
    case SDRP_PROBE:
        return "checking whether the C5 is still in ESP-SDR";
    default:
        return "ESP-SDR has the C5";
    }
}

static bool fx_out(char kind, const uint8_t *p, size_t n)
{
    char line[80];
    Lock g;
    if (!sdr_lights()) return false;
    size_t len = sdr_fx_line(kind, p, n, line, sizeof line);
    return len && sdrc_fx(&S->c, line, len);
}

bool sdr_glass_frame(const uint8_t *image,uint8_t seq) {
    Lock g;
    if (!S || !s_ioOn || s_phase!=SDRP_RUN || S->c.st!=SDRC_STREAM || glassPart<32 || !sdrc_fx_ok(&S->c)) return false;
    memcpy(glassTx,image,sizeof glassTx);
    glassTxSeq=seq;
    glassPart=0;
    return true;
}

bool sdr_fx_scene(const uint8_t *p, size_t n) { return fx_out('S', p, n); }
bool sdr_fx_event(const uint8_t *p, size_t n) { return fx_out('E', p, n); }

bool sdr_fx_level(uint8_t level)
{
    char line[12];
    Lock g;
    if (level > 3 || !sdr_lights()) return false;
    int len = snprintf(line, sizeof line, "FX L %u\n", (unsigned)level);
    return sdrc_fx(&S->c, line, (size_t)len);
}

bool sdr_bat_take(char *out, size_t n)
{
    Lock g;
    if (!S || !out || !n || S->c.bat_seq == s_batSeen) return false;
    s_batSeen = S->c.bat_seq;
    if (!S->c.bat[0]) return false;
    snprintf(out, n, "%s", S->c.bat);
    s_batMs = ms_stamp(millis());
    return true;
}

bool sdr_bat_live(void)
{
    return s_batMs && millis() - s_batMs < SDR_BAT_LIVE_MS && sdr_owns_c5();
}

bool sdr_watch(const char *name)
{
    Lock g;
    int idx = -1;
    for (int i = 0; i < 48 && name; ++i) {
        char n[3];
        link_channel_name((uint8_t)i, n);
        if (toupper((unsigned char)name[0]) == n[0] && name[1] == n[1] && !name[2]) idx = i;
    }
    if (idx < 0) return false;
    s_watch = true;
    s_watchIdx = idx;
    snprintf(s_watchName, sizeof s_watchName, "%c%c", toupper((unsigned char)name[0]), name[1]);
    s_watchMs = millis();
    s_watchSentMs = 0;
    s_statusMs = 0;
    Serial.printf("[SDR] watching FPV %s: the C5 goes to its FPV receiver\n", s_watchName);
    return true;
}

void sdr_watch_stop(void)
{
    Lock g;
    if (!s_watch) return;
    s_watch = false;
    s_wantedSince = ms_stamp(millis());                  /* the SDR again, as asked for now: the watch's video was its own */
    s_fpvKeepMs = s_wantedSince;                   /* and its FPV scan keeps what it had found */
    s_watchIdx = -1;
    s_statusMs = 0;
    Serial.println("[SDR] watch over");
}

bool sdr_watching(void) { return s_watch; }
const char *sdr_watch_name(void) { return s_watch ? s_watchName : ""; }
uint32_t sdr_watch_age_ms(void) { return s_watch ? millis() - s_watchMs : 0; }

/* With C5VRX up for a watch: its channel set (and held: no hunting back to a scan), again if it
 * reports another. */
void sdr_watch_tick(uint32_t now)
{
    Lock g;
    if (!s_watch || sdr_owns_c5()) return;
    if (!shell_have_info || now - shell_info_ms > 1500) return;
    if (shell_info[LINK_INFO_CHANNEL] == s_watchIdx) return;
    if (now - s_watchSentMs < 800) return;
    shell_link_command(LINK_CMD_HUNT, 0);
    shell_link_command(LINK_CMD_CHANNEL_SET, (uint8_t)s_watchIdx);
    s_watchSentMs = now;
}

sdr_phase_t sdr_phase(void) { return s_src == SDR_SRC_PLUTO ? pl_phase() : s_phase; }
sdr_phase_t sdr_c5_phase(void) { return s_phase; }
const char *sdr_error(void)
{
    if (s_src == SDR_SRC_PLUTO) {                    /* what keeps it from working, not a burst lost on the way */
        if (pl_phase() != SDRP_FAIL) return "";
        return s_plNoMem ? "no memory for the SDR" : usblink_port() == UHP_FAIL ? "the USB port would not start for it" : pluto_error();
    }
    return s_err[0] ? s_err : (S && s_phase >= SDRP_FIND && s_phase <= SDRP_LEAVE ? S->c.err : "");
}
int sdr_slot(void) { return s_slot; }

void sdr_retry(void)
{
    Lock g;
    if (s_phase == SDRP_FAIL || s_phase == SDRP_NOIMAGE) set_phase(SDRP_OFF);
}

/* SDRP_PLUG's words: what is on the USB-C, and what to do about it. */
static const char *plug_text(bool help)
{
    switch (usblink_port()) {
    case UHP_PC: return help ? "UNPLUG IT: THE PLUTO GOES THERE" : "A COMPUTER IS ON THE USB-C";
    case UHP_DFU: return help ? "UNPLUG IT, THEN PLUG IT IN WITHOUT HOLDING ITS BUTTON" : "THE PLUTO WAITS FOR AN UPDATE";
    case UHP_NODE: return help ? "UNPLUG IT, THEN PLUG THE PLUTO IN" : "A MESH DETECT IS ON THE USB-C";
    case UHP_OTHER: return help ? "UNPLUG IT, THEN PLUG THE PLUTO IN" : "NOT A PLUTO ON THE USB-C";
    default: return help ? "DATA PORT (SLAVE) TO THE DISPLAY'S USB-C, A CHARGER TO THE OTHER. READY IN 30 SECONDS" : "NO PLUTO YET";
    }
}

const char *sdr_phase_help(void) { return sdr_phase() == SDRP_PLUG ? plug_text(true) : ""; }

const char *sdr_phase_text(void)
{
    if (s_src == SDR_SRC_PLUTO) {
        switch (sdr_phase()) {
        case SDRP_OFF: return "OFF";
        case SDRP_PLUG: return plug_text(false);
        case SDRP_RUN: return "RECEIVING";
        case SDRP_FAIL: return "THE PLUTO DOES NOT WORK";
        default: return usblink_port() == UHP_PLUTO ? "SETTING UP THE PLUTO" : "LOOKING FOR THE PLUTO";
        }
    }
    switch (s_phase) {
    case SDRP_OFF: return "OFF";
    case SDRP_LOOK: return "ASKING THE C5";
    case SDRP_NOIMAGE: return "ESP-SDR IS NOT ON THE C5";
    case SDRP_INSTALL: return "SENDING ESP-SDR TO THE C5";
    case SDRP_BOOT: return "BOOTING THE C5 INTO ESP-SDR";
    case SDRP_FIND: return S && S->c.usb_busy ? "THE C5'S USB HAS THE RECEIVER" : "LOOKING FOR ESP-SDR";
    case SDRP_RUN: return S && S->c.st == SDRC_STREAM ? "RECEIVING" : "SETTING UP";
    case SDRP_USB: return "RECEIVER ON THE C5'S USB";
    case SDRP_LEAVE: return "GIVING THE C5 BACK";
    case SDRP_BACK: return "C5 RESTARTING";
    case SDRP_FAIL: return "FAILED";
    case SDRP_PROBE: return "CHECKING THE C5";
    default: break;
    }
    return "";
}

static void leave(uint32_t now)
{
    (void)now;
    s_usb = false;
    if (s_src == SDR_SRC_C5) s_streamHz = 0;          /* on the Pluto now, the phone's spectra go on */
    if (!shell_link_diverted()) {
        set_phase(SDRP_OFF);
        return;
    }
    if (S->c.st == SDRC_RELEASED || S->c.st == SDRC_RELEASING) sdrc_take(&S->c, now);
    sdrc_run(&S->c, false);
    sdrc_reboot(&S->c);
    s_leaveTries = 0;
    set_phase(SDRP_LEAVE);
}

static void probe_maybe(uint32_t now)
{
    if (now < 20000 || c5OtaBusy() || shell_link_diverted()) return;
    /* the C5's own silence: shell_last_good_ms would never get there, the rate follower sets it
     * every 6 s of silence to judge the link afresh, and a C5 left in ESP-SDR was never looked for */
    if ((int32_t)(now - shell_link_heard_ms) < (int32_t)PROBE_SILENT_MS) return;
    if (s_probeMs && now - s_probeMs < PROBE_EVERY_MS) return;
    if (!alloc()) return;
    s_probeMs = now;
    memset(&s_open, 0, sizeof(s_open));              /* no open to time: ESP-SDR may run already */
    find(now, PROBE_FIND_MS, false);
    sdrc_reboot(&S->c);
    set_phase(SDRP_PROBE);
}

void sdr_tick(bool allowWarm)
{
    Lock g;
    uint32_t now = millis();
    if (s_saveAt && now - s_saveAt > 3000) save_now();
    if ((s_by & SDR_BY_CONSOLE) && (int32_t)(now - s_consoleUntil) > 0) {
        s_by &= (uint8_t)~SDR_BY_CONSOLE;
        s_streamHz = 0;
        if (!s_by) s_endedAt = ms_stamp(now);
    }
    const bool session = s_by != 0 && !s_watch;
    if (session != s_wasOn) {
        s_wasOn = session;
        s_statusMs = 0;
    }
    pl_tick(now, session && s_src == SDR_SRC_PLUTO);
    // Match the app's five-second quick return. Never defer another C5 user.
    if (!allowWarm || s_by || now - s_endedAt >= 5000 || s_phase != SDRP_RUN) warmScreen = false;
    const bool wanted = (session || warmScreen) && s_src == SDR_SRC_C5;   /* the C5 */
    switch (s_phase) {
    case SDRP_OFF:
        if (wanted) {
            if (!alloc()) {
                fail("no memory for the SDR");
                return;
            }
            if (!(s_fpvKeepMs && now - s_fpvKeepMs < FPV_KEEP_MS)) sdr_fpv_found_reset(&s_fpvFound);
            s_fpvKeepMs = 0;                         /* a new session finds afresh; back from a watch, it keeps them */
            memset(&s_open, 0, sizeof(s_open));
            stamp_at(&s_open.start, now);
            s_openSaid = false;
            s_mapBoot = false;
            viaScanner=false;
            if (!boot_known(now)) look(now);
            break;
        }
        probe_maybe(now);
        break;
    case SDRP_PROBE:
        sdrc_tick(&S->c, now);
        if (S->c.st == SDRC_GONE) {
            Serial.println("[SDR] the C5 was still in ESP-SDR: sent back to its own image");
            back();
        } else if (S->c.st == SDRC_FAILED) {
            if (sdrc_found(&S->c)) {
                snprintf(s_err, sizeof(s_err), "the C5 runs ESP-SDR without REBOOT: power the Recon off and on");
                shell_toast("C5 STUCK IN ESP-SDR: POWER-CYCLE", C_YELLOW, 4000);
            }
            undivert();
            set_phase(SDRP_OFF);
        } else if (wanted && sdrc_found(&S->c) && S->c.st != SDRC_REBOOTING) {
            S->c.goal = 0;                           /* someone wants it after all: keep it */
            sdrc_run(&S->c, !cellMode);
            set_phase(SDRP_FIND);
        }
        break;
    case SDRP_LOOK:
        if (!wanted) set_phase(SDRP_OFF);
        else look_tick(now);
        break;
    case SDRP_NOIMAGE:
        if (!wanted) set_phase(SDRP_OFF);
        break;
    case SDRP_INSTALL:
        install_tick(now);
        break;
    case SDRP_BOOT: {
        /* The C5 confirms the switch (BOOT goes again until it does, c5_ota.cpp) and restarts
         * into ESP-SDR 300 ms later: looked for then. BOOT used to go once, and ESP-SDR was looked
         * for 500 ms later whatever happened: a lost BOOT left the C5 scanning and the SDR
         * "LOOKING FOR ESP-SDR" for 15 s, then FAILED. A slot it refuses: said so. No answer
         * to any BOOT: it may run ESP-SDR already (its answer lost, the repeats then fell on
         * ESP-SDR), so it is looked for anyway. */
        const uint32_t in = now - s_phaseMs;
        /* confirmed since this step began (an older confirmation is seconds old; the slack is
         * the clock read again inside c5OtaBootDoneAge) */
        const bool done = c5OtaBootDoneSlot() == s_slot && c5OtaBootDoneAge() < in + 50;
        if (done && !s_open.boot_ok) stamp_at(&s_open.boot_ok, now - c5OtaBootDoneAge());
        if (done && c5OtaBootDoneAge() < BOOT_WAIT_MS) break;
        if (!done && c5OtaBootPending() >= 0 && in < BOOT_MAX_MS) break;
        if (!done && s_mapBoot && s_runSlot != s_vrxSlot && !strncmp(c5OtaBootError(), "refused", 7)) {
            char why[96];
            snprintf(why, sizeof why, "the C5 %s", c5OtaBootError());
            boot_known_failed(now, why);
            break;
        }
        if (!done && !strncmp(c5OtaBootError(), "refused", 7)) {
            if (s_runSlot>=0 && s_runSlot==s_vrxSlot && s_scanSlot>=0) {
                Serial.println("[SDR] FPV refused the SDR slot, retrying from scanner");
                viaScanner=true;
                c5OtaBootAuto((uint8_t)s_scanSlot);
                look(now);
                break;
            }
            char e[80];
            snprintf(e, sizeof e, "the C5 would not start ESP-SDR: %s", c5OtaBootError());
            fail(e);
            break;
        }
        find(now, 15000, true);
        s_blind = !done;
        set_phase(SDRP_FIND);
        if (!wanted) leave(now);
        break;
    }
    case SDRP_FIND:
    case SDRP_RUN:
    case SDRP_USB:
        if (cellMode) sdrc_run(&S->c,false);
        sdrc_tick(&S->c, now);
        if (!wanted) {
            leave(now);
            break;
        }
        if (S->c.st == SDRC_FAILED) {
            if (s_mapBoot && !sdrc_found(&S->c)) {
                boot_known_failed(now, "no ESP-SDR after booting the slot from the C5's last status");
                break;
            }
            s_waitForC5 = s_blind && !sdrc_found(&S->c);
            fail(s_waitForC5 ? "C5 NOT RESPONDING. WAITING FOR LINK" : S->c.err);
            break;
        }
        if (s_cfgDirty) {
            s_cfgDirty = false;
            sdrc_cfg_t k = cfg_now();
            sdrc_config(&S->c, &k);
        }
        if (s_phase == SDRP_FIND && (S->c.st == SDRC_STREAM || S->c.st == SDRC_IDLE)) {
            s_mapBoot = false;
            set_phase(SDRP_RUN);
            shell_toast("C5 IN SDR MODE", C_CYAN, 1200);
            s_statusMs = 0;
        }
        if (s_phase == SDRP_RUN && s_usb) {
            sdrc_release(&S->c);
            set_phase(SDRP_USB);
            s_statusMs = 0;
        } else if (s_phase == SDRP_USB && !s_usb) {
            sdrc_run(&S->c, true);
            sdrc_take(&S->c, now);
            set_phase(SDRP_FIND);
        }
        if (s_phase == SDRP_RUN) spectra_tick(now);
        break;
    case SDRP_LEAVE:
        sdrc_tick(&S->c, now);
        if (S->c.st == SDRC_GONE) {
            back();
        } else if (S->c.st == SDRC_FAILED || now - s_phaseMs > LEAVE_MS) {
            /* The way out failed (the client gave up as the stream stopped, or an answer was
             * lost) while ESP-SDR may still run. Going OFF then left the C5 in ESP-SDR: the
             * scanner never came back, the wardrive stayed blank, and nothing looked again (a
             * board test caught it, 1 leave in 10). ESP-SDR is looked for afresh and asked again,
             * LEAVE_TRIES times; a fresh look that finds nothing means it restarted after all. */
            const bool found = sdrc_found(&S->c);
            if (s_leaveTries < LEAVE_TRIES && (found || s_leaveTries == 0)) {
                s_leaveTries++;
                Serial.printf("[SDR] leaving ESP-SDR again, try %u (%s)\n", (unsigned)s_leaveTries + 1u,
                              S->c.err[0] ? S->c.err : "no answer");
                find(now, LEAVE_FIND_MS, false);
                sdrc_reboot(&S->c);
                set_phase(SDRP_LEAVE);
                break;
            }
            if (!found) {                        /* not there: it went back to its own image */
                Serial.println("[SDR] no SDR reply, checking for the scanner");
                back();
                break;
            }
            /* it is there and did not restart */
            snprintf(s_err, sizeof(s_err), "%s", S->c.err[0] ? S->c.err : "ESP-SDR did not restart: power the Recon off and on");
            shell_toast("C5 STILL IN ESP-SDR: POWER-CYCLE", C_YELLOW, 4000);
            undivert();
            set_phase(SDRP_OFF);
        }
        break;
    case SDRP_BACK:
        // A valid scanner/FPV packet after undivert proves the restart completed.
        // The timeout is only a fallback for a silent link.
        if ((int32_t)(shell_link_heard_ms - s_phaseMs) > 0 ||
            now - s_phaseMs > (s_watch || s_yielded ? BACK_WATCH_MS : BACK_MS)) {
            set_phase(SDRP_OFF);
            c5OtaQuery();
        }
        break;
    case SDRP_FAIL:
        if (wanted && s_waitForC5 && !s_recovered && !c5OtaBusy() &&
            (int32_t)(shell_link_heard_ms - s_phaseMs) > 0) {
            // A late scanner reply should recover once without another tap.
            s_recovered = true;
            s_waitForC5 = false;
            look(now);
        } else if (!wanted) {
            undivert();
            set_phase(SDRP_OFF);
        }
        break;
    case SDRP_PLUG:                                  /* the Pluto's (pl_phase), never the C5's */
    case SDRP_START:
        break;
    }
    /* the open, once a session: at its first line on the screen (sdr_note_shown), at its first line
     * for a session without the screen, or OPEN_SHOWN_MS after it */
    if (s_phase == SDRP_RUN && S && S->haveLine && s_open.start && !s_openSaid) {
        if (!s_open.line) stamp_at(&s_open.line, now);
        if (!(s_by & SDR_BY_SCREEN) || now - s_open.line >= OPEN_SHOWN_MS) open_say();
    }
    /* the state for the phone: on changes, and every few seconds while a session is on. Every
     * console line goes to the phone over Bluetooth as well, so a retune is no change: it steps
     * the client through STOPPING, SETUP and STARTING back to STREAM (four lines a retune: 30 a
     * second in a sweep, more in a scroll), so in a session those count as the stream; the
     * settings count, and a new frequency goes out at most STATUS_MOVE_MS apart. */
    const bool pl = s_src == SDR_SRC_PLUTO;
    const sdr_phase_t ph = sdr_phase();
    int cst = S && !pl ? (int)S->c.st : 0;
    if (!pl && ph == SDRP_RUN && (cst == SDRC_STOPPING || cst == SDRC_SETUP || cst == SDRC_STARTING)) cst = SDRC_STREAM;
    uint32_t cfg = 2166136261u;
    const uint32_t v[12] = { (uint32_t)s_band, (uint32_t)s_ch, s_rate, s_bins, (uint32_t)(sdr_gain() + 2), s_detMax, s_hold, s_bw,
                             s_sw.on, s_watch, s_src, pl ? (uint32_t)usblink_port() : 0u };
    for (uint32_t x : v) cfg = (cfg ^ x) * 16777619u;
    char st[40];
    snprintf(st, sizeof(st), "%s %d %d %08lx", phase_id(ph), cst, s_usb ? 1 : 0, (unsigned long)cfg);
    const bool moved = sdr_mhz() != s_shownMhz && now - s_statusMs >= STATUS_MOVE_MS;
    const bool changed_st = strcmp(st, s_shownState) && now - s_statusMs >= STATUS_MIN_MS;   /* waits its turn, not lost */
    if (ph != SDRP_PROBE && (changed_st || moved || (session && now - s_statusMs > STATUS_EVERY_MS))) {
        strlcpy(s_shownState, st, sizeof(s_shownState));
        s_shownMhz = sdr_mhz();
        if (session || ph != SDRP_OFF || s_statusMs) print_status();
    }
}

/* ------------------------------------------------------------------ console */
/* The receiver's bands, numbered as listed (the phone asks for one by its id). */
static void print_bands(void)
{
    int i = 0;
    for (int at; (at = sdr_recv_band_at(rcv(), i)) >= 0; ++i) {
        const sdr_band_t *b = sdr_band_at(at);
        char ch[700];
        int k = 0;
        for (int c = 0; c < b->nch && k < (int)sizeof(ch) - 32; ++c)
            k += snprintf(ch + k, sizeof(ch) - k, "%s[\"%s\",%u]", c ? "," : "", b->ch[c].name, b->ch[c].mhz);
        ch[k] = '\0';
        char sw[40] = "";
        unsigned lo, hi, span, take;
        if (sdr_recv_sweep(rcv(), at, &lo, &hi, &span, &take)) snprintf(sw, sizeof sw, ",\"sw\":1,\"lo\":%u,\"hi\":%u", lo, hi);
        Serial.printf("SDRBAND {\"i\":%d,\"id\":\"%s\",\"name\":\"%s\",\"f\":%u,\"rc\":%u,\"ch\":[%s]%s}\n", i, b->id, b->name,
                      sdr_recv_mhz(rcv(), at), (unsigned)b->rate, ch, sw);
    }
    Serial.printf("OK sdr bands %d\n", i);
}

bool sdr_console(const String &rest)
{
    Lock g;
    load();
    String r = rest;
    r.trim();
    int sp = r.indexOf(' ');
    String verb = sp < 0 ? r : r.substring(0, sp), arg = sp < 0 ? String("") : r.substring(sp + 1);
    arg.trim();
    const char *a = arg.c_str();
    if ((s_by & SDR_BY_CONSOLE) && (int32_t)(millis() + CONSOLE_HOLD_MS - s_consoleUntil) > 0)
        s_consoleUntil = millis() + CONSOLE_HOLD_MS;  /* any sdr verb keeps it: 30 s more, never less than asked */
    bool ok = true;
    if (cellMode && verb.length() && verb!="off" && verb!="bands") {
        Serial.println("ERR sdr CELL active");
        return true;
    }
    if (verb == "") {
        print_status();
        return true;
    } else if (verb == "on") {
        int secs = arg.length() ? (int)arg.toInt() : 30;
        sdr_want(SDR_BY_CONSOLE, true);
        s_consoleUntil = millis() + (uint32_t)(secs < 5 ? 5 : secs > 600 ? 600 : secs) * 1000u;
    } else if (verb == "off") {
        sdr_want(SDR_BY_CONSOLE, false);
    } else if (verb == "bands") {
        print_bands();
        return true;
    } else if (verb == "source") {
        const int src = sdr_src_find(a);
#if RB_PLUTO_DIRECT_ONLY
        if (src != SDR_SRC_C5) ok = false;
#else
        if (src < 0) ok = false;
#endif
        else sdr_set_source(src);
    } else if (verb == "pluto") {
        print_pluto();
        return true;
    } else if (verb == "band") {
        int b = sdr_band_find(a);
        if (b < 0 || !sdr_recv_band(rcv(), b)) ok = false;
        else sdr_set_band(b);
    } else if (verb == "ch") {
        if (arg == "+" || arg == "next") sdr_step(1);
        else if (arg == "-" || arg == "prev") sdr_step(-1);
        else {
            int c = sdr_band_ch_find(s_band, a);
            if (c < 0) {
                char *e;
                long n = strtol(a, &e, 10);
                c = *e || !*a ? -1 : (int)n;
            }
            if (c < 0 || c > sdr_band_at(s_band)->nch) ok = false;
            else sdr_set_chan(c);
        }
    } else if (verb == "freq") {
        long m = arg.toInt();                        /* outside what it receives: the nearest it does */
        if (m < (s_src == SDR_SRC_PLUTO ? 1 : 100) || m > 6000) ok = false;
        else sdr_tune((unsigned)m);
    } else if (verb == "hop") {
        /* the FPV scan's hop: frames taken at each step (fast 4, normal 8, slow 16); a slower hop
         * stays longer on each channel, so it names an FPV transmitter in fewer passes */
        long n = arg == "fast" ? 4 : arg == "normal" ? 8 : arg == "slow" ? 16 : arg.toInt();
        if (n < 2 || n > 32) ok = false;
        else {
            s_hop = (uint8_t)n;
            if (s_sw.on && s_sw.fpv) s_sw.frames = s_hop;
            save_soon();
        }
    } else if (verb == "goto") {
        char *e;                                     /* a shortcut's place: free tuning there, as wide as it goes or <MS/s> */
        const long m = strtol(a, &e, 10), v = strtol(e, nullptr, 10);
        if (m < (s_src == SDR_SRC_PLUTO ? 1 : 100) || m > 6000 || v < 0) ok = false;
        else {
            sdr_tune((unsigned)m);
            sdr_set_rate((uint8_t)(v ? sdr_recv_code_near(rcv(), (unsigned)v) : 0));
            sdr_set_bins(1024);
        }
    } else if (verb == "step") {
        long d = arg.toInt();                        /* across the gap between the ranges as if they met */
        if (!d) ok = false;
        else sdr_tune((unsigned)lround(sdr_recv_from_axis(rcv(), sdr_recv_axis(rcv(), sdr_mhz()) + (double)d)));
    } else if (verb == "rate") {
        long v = arg.toInt();
        int code = -1;
        for (int i = 0; i < SDR_CODES; ++i)
            if (v == (long)sdr_recv_span(rcv(), (unsigned)i)) code = i;
        if (code < 0 && s_src == SDR_SRC_PLUTO && v > 0) code = (int)sdr_recv_code_near(rcv(), (unsigned)v);   /* one of the C5's: the nearest */
        if (code < 0 && v >= 0 && v <= 5 && arg.length() == 1) code = (int)v;
        if (code < 0) ok = false;
        else sdr_set_rate((uint8_t)code);
    } else if (verb == "bins") {
        long v = arg.toInt();
        if (v < 256 || v > 2048 || (v & (v - 1))) ok = false;
        else sdr_set_bins((uint16_t)v);
    } else if (verb == "gain") {
        if (arg == "auto" || arg == "agc") sdr_set_gain(-1);
        else if (arg == "+") sdr_set_gain(sdr_gain() < 0 ? sdr_gain_max() / 2 : sdr_gain() + 4);
        else if (arg == "-") sdr_set_gain(sdr_gain() < 0 ? sdr_gain_max() / 2 : sdr_gain() - 4 < 0 ? 0 : sdr_gain() - 4);
        else if (arg.length() && isdigit((unsigned char)a[0])) sdr_set_gain((int)arg.toInt());
        else ok = false;
    } else if (verb == "det") {
        if (arg == "max") sdr_set_det(true);
        else if (arg == "mean" || arg == "avg") sdr_set_det(false);
        else ok = false;
    } else if (verb == "hold") {
        if (arg == "on") sdr_set_hold(true);
        else if (arg == "off") sdr_set_hold(false);
        else if (arg == "clear") sdr_hold_clear();
        else ok = false;
    } else if (verb == "bw") {
        if (arg == "auto" || arg == "open" || arg == "0") s_bw = 0;
        else if (arg.toInt() >= 4 && arg.toInt() <= 80) s_bw = (unsigned)arg.toInt();
        else ok = false;
        if (ok) changed();
    } else if (verb == "watch") {
        if (arg == "off" || arg == "") sdr_watch_stop();
        else ok = sdr_watch(arg.c_str());
    } else if (verb == "stream") {
        long hz = arg == "off" ? 0 : arg.toInt();
        if (hz < 0 || hz > 10) ok = false;
        else {
            if (hz) sdr_want(SDR_BY_CONSOLE, true);
            s_streamHz = (int)hz;
        }
    } else if (verb == "usb") {
        if (arg == "on" && s_src == SDR_SRC_C5) s_usb = true;
        else if (arg == "off") s_usb = false;
        else ok = false;
    } else if (verb == "retry") {
        if (s_src == SDR_SRC_PLUTO) ok = s_by != 0;  /* it is tried again all the time */
        else if (s_phase != SDRP_FAIL && s_phase != SDRP_NOIMAGE) ok = false;
        else sdr_retry();                         /* the session starts over while it is wanted */
    } else if (verb == "install" || verb == "fpv") {
        char e[80];
        if (!sdr_install(verb == "install", e, sizeof e)) return true;   /* ERR printed */
    } else if (verb == "reboot") {
        if (!shell_link_diverted() && s_phase == SDRP_OFF) {
            if (!alloc()) ok = false;
            else {
                find(millis(), 4000, false);
                sdrc_reboot(&S->c);
                set_phase(SDRP_LEAVE);
            }
        } else {
            sdr_want(SDR_BY_SCREEN | SDR_BY_CONSOLE, false);
        }
    } else {
        Serial.println("ERR usage: sdr [on [secs]|off|source c5|pluto|pluto|bands|band <id>|ch <name|+|->|freq <MHz>|goto <MHz> [<MS/s>]|step <MHz>|rate <MS/s>|bins <n>|"
                       "hop fast|normal|slow|<frames>|gain auto|<i>|+|-|det max|mean|hold on|off|clear|bw auto|<MHz>|stream <Hz>|off|usb on|off|install|fpv|reboot]");
        return true;
    }
    if (!ok) {
        Serial.printf("ERR sdr %s %s\n", verb.c_str(), a);
        return true;
    }
    if (s_quiet) return true;                        /* the screen's: its state goes out at the usual rate */
    if (verb == "freq" || verb == "step" || verb == "goto") Serial.printf("OK sdr %s %u\n", verb.c_str(), sdr_mhz());   /* where it went */
    else if (verb == "hop") Serial.printf("OK sdr hop %u\n", (unsigned)s_hop);
    else Serial.printf("OK sdr %s%s%s\n", verb.c_str(), arg.length() ? " " : "", a);
    if (millis() - s_statusMs >= STATUS_MIN_MS) print_status();   /* a fast run of verbs (a scroll): every 250 ms */
    return true;
}

bool sdr_console_quiet(const String &rest)
{
    Lock g;
    s_quiet = true;
    bool r = sdr_console(rest);
    s_quiet = false;
    return r;
}
