/* pluto_core.h - a PlutoSDR on the Recon's USB-C: its radio spoken to over USB, and a burst of its samples
 * made a spectrum (SDR.md "The Pluto"). Header-only, C and C++, nothing beyond the C library, so the host
 * tests (test/host/pluto_core_test.cpp, against a made-up Pluto) and the probe on a computer
 * (tools/pluto_probe) run the very code the Recon runs.
 *
 * Nothing of ours runs on the Pluto. Its own firmware offers the radio over USB through Analog Devices' iiod,
 * the daemon their desktop programs use, and this speaks that daemon's text protocol. Written from iiod's
 * grammar, operations and USB daemon (libiio v0.25: parser.y, ops.c, usbd.c); no code of theirs is in here.
 *
 *   the interface  class 2, subclass 0, protocol 0, named IIO: bulk endpoints in pairs, IN then OUT, a pair
 *                  a pipe. Vendor requests to it: RESET_PIPES, then OPEN_PIPE 0, start pipe 0 afresh. Any
 *                  request the daemon answers with an error ends its USB side until the Pluto restarts, so
 *                  only pipe 0 is ever asked for.
 *   a command      one line, one OUT transfer that ends in a short packet. The daemon takes a transfer as a
 *                  line, so a line must never be whole packets long: its CR is dropped then.
 *   an answer      a number on a line (negative: an errno), each piece its own transfer. What the daemon
 *                  writes is never followed by an empty packet, so nothing is ever asked for past it.
 *   READ <what>              <length>, then the value and a newline
 *   WRITE <what> <length>    the value alone in the next OUT transfer, then the length or an errno
 *   OPEN <device> <samples> <mask> | CLOSE <device> | SET <device> BUFFERS_COUNT <n>
 *   READBUF <device> <bytes> <bytes>, the channel mask once, the samples; again while more was asked for
 *
 * Bursts: with one kernel buffer a READBUF queues it again and waits for a fresh capture, so after a retune
 * the samples are always of the new tuning. Only the one caught as the buffer was opened is older: it is
 * thrown away there. A burst of 1024 samples is 4 KB, about 4 ms of a 12 Mbit/s port.
 *
 * Receive only: the transmitter's calibrations are stopped first, then its oscillator is switched off and its
 * attenuator set to the most, before anything else is set. Nothing in here can send a sample.
 */
#pragma once

#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PLT_VID        0x0456u      /* Analog Devices */
#define PLT_PID        0xB673u      /* ADALM-PLUTO, and what copies it */
#define PLT_PID_DFU    0xB674u      /* its boot loader waiting for an update: no radio there */

#define PLT_PHY        "ad9361-phy"
#define PLT_CAP        "cf-ad9361-lpc"

#define PLT_REQ_RESET  0u           /* the daemon's vendor requests (bmRequestType 0x41, wIndex the interface) */
#define PLT_REQ_OPEN   1u
#define PLT_REQ_CLOSE  2u

#ifndef PLT_N_MAX
#define PLT_N_MAX      2048         /* samples a burst at most */
#endif
#define PLT_N_MIN      256
#ifndef PLT_RX
#define PLT_RX         256          /* bytes kept past the line asked for: whole packets (a computer's are 512) */
#endif
#define PLT_LINE_MAX   112          /* a command's line */

#define PLT_MS         1500u        /* an answer */
#define PLT_SET_MS     5000u        /* a setting that calibrates (the rate, the filter) */
#define PLT_CTRL_MS    4000u        /* a pipe opened: the daemon first waits for its old thread to end */
#define PLT_DEV_MS     1000u        /* the daemon's own wait for samples (TIMEOUT) */

/* What went wrong. Anything from -1 to -999 is the daemon's own errno. */
enum {
    PLT_GONE = -1001,               /* unplugged */
    PLT_TIMEOUT = -1002,            /* nothing came */
    PLT_XFER = -1003,               /* a USB transfer failed */
    PLT_PROTO = -1004,              /* an answer that makes no sense: the two are out of step */
    PLT_SHORT = -1005,              /* fewer samples than asked for */
    PLT_NORADIO = -1006,            /* iiod answers, and has no AD936x */
};

/* An error in a few words, for a screen or a console line. */
static inline const char *plt_why(int r, char *o, size_t cap)
{
    const char *w = r >= 0              ? "fine"
                    : r == PLT_GONE     ? "unplugged"
                    : r == PLT_TIMEOUT  ? "no answer"
                    : r == PLT_XFER     ? "USB error"
                    : r == PLT_PROTO    ? "out of step"
                    : r == PLT_SHORT    ? "samples missing"
                    : r == PLT_NORADIO  ? "no AD936x radio in it"
                    : r == -19 || r == -6 || r == -2 ? "not in this firmware"
                    : r == -16          ? "busy: another program has it"
                    : r == -110         ? "no samples from the radio"
                                        : NULL;
    if (w) snprintf(o, cap, "%s", w);
    else snprintf(o, cap, "error %d", r);
    return o;
}

/* ------------------------------------------------------------------ the USB side */
typedef struct {
    uint8_t intf;                   /* the interface */
    uint8_t in, out;                /* pipe 0's endpoints */
    uint8_t pipes;                  /* pairs it has */
    uint16_t mps;                   /* their packets: 64, or 512 at high speed */
} plt_usb_t;

/* The daemon's interface in a configuration descriptor's bytes, as the device sent them. False when there is
 * none, or it is cut short before its first pair of endpoints. */
static inline bool plt_find_iio(const uint8_t *d, size_t len, plt_usb_t *u)
{
    memset(u, 0, sizeof *u);
    int nin = 0, nout = 0;
    bool here = false;
    for (size_t i = 0; i + 2 <= len;) {
        const uint8_t l = d[i], t = d[i + 1];
        if (l < 2 || i + l > len) break;
        if (t == 4 && l >= 9) {                                  /* an interface */
            if (nin && nout) break;                              /* it had its endpoints: done */
            here = d[i + 3] == 0 && d[i + 5] == 2 && d[i + 6] == 0 && d[i + 7] == 0;
            u->intf = d[i + 2];
            nin = nout = 0;
        } else if (t == 5 && l >= 7 && here && (d[i + 3] & 3) == 2) {   /* a bulk endpoint */
            if (d[i + 2] & 0x80) {
                if (!nin++) {
                    u->in = d[i + 2];
                    u->mps = (uint16_t)((d[i + 4] | d[i + 5] << 8) & 0x7FF);
                }
            } else if (!nout++) {
                u->out = d[i + 2];
            }
        }
        i += l;
    }
    u->pipes = (uint8_t)(nin < nout ? nin : nout);
    return u->pipes > 0 && u->mps >= 8;
}

/* The transfers, as the board (or the test, or the probe) does them. Each returns the bytes moved, or a
 * PLT_ error; one at a time, from one task. After PLT_TIMEOUT or PLT_XFER the transfer is over (cancelled)
 * and the next may start. */
typedef struct {
    void *ctx;
    int (*out)(void *ctx, const uint8_t *p, int n, uint32_t ms);    /* one OUT transfer */
    int (*in)(void *ctx, uint8_t *p, int n, uint32_t ms);           /* one IN transfer, n whole packets: done at n
                                                                     * bytes or at a short packet */
    int (*ctrl)(void *ctx, uint8_t req, uint16_t value, uint32_t ms);   /* a vendor request, no data */
    int mps;                        /* the packets' size */
    int in_max;                     /* the largest IN transfer, whole packets */
} plt_io_t;

/* ------------------------------------------------------------------ the radio */
typedef struct {
    int64_t lo;                     /* Hz */
    uint32_t fs;                    /* samples a second */
    int16_t gain;                   /* dB; -1 the radio's own gain control */
    uint16_t n;                     /* samples a burst */
} plt_cfg_t;

typedef struct {
    plt_io_t io;
    uint8_t rx[PLT_RX];             /* packets read past the line asked for */
    int rn, rp;
    int16_t *iq;                    /* a burst: the caller's, PLT_N_MAX * 4 + a packet bytes */
    const char *at;                 /* the step that failed last, for a console line */
    /* what the unit said */
    char version[24];               /* iiod's */
    int64_t lo_min, lo_max;
    int64_t fs_min, fs_max;
    int64_t bw_max;                 /* the widest its analog filter really goes: written, then read back */
    int16_t g_min, g_max;           /* dB, in the part of its range it is tuned to */
    bool txoff;                     /* it said its transmitter's oscillator is off */
    /* as it is set now (0, or -2 for the gain: not yet) */
    int64_t lo;
    uint32_t fs;
    uint32_t bw;                    /* its analog filter: the rate's, up to bw_max */
    int16_t gain;
    uint16_t n;                     /* samples of the open buffer; 0: none open */
    bool streaming;  /* Continuous audio needs multiple kernel buffers. */
    bool old;                       /* it still holds what it caught as it was opened */
    uint32_t bursts, cmds;
} plt_t;

/* ------------------------------------------------------------------ lines, numbers, values */
/* One packet more into rx. */
static inline int plt_fill(plt_t *p, uint32_t ms)
{
    if (p->rp >= p->rn) p->rp = p->rn = 0;
    if (p->rn + p->io.mps > PLT_RX) {
        memmove(p->rx, p->rx + p->rp, (size_t)(p->rn - p->rp));
        p->rn -= p->rp;
        p->rp = 0;
        if (p->rn + p->io.mps > PLT_RX) return PLT_PROTO;        /* no line is that long */
    }
    const int n = p->io.in(p->io.ctx, p->rx + p->rn, p->io.mps, ms);
    if (n > 0) p->rn += n;
    return n;
}

/* The next line, without its end; its length, or an error. Longer than cap: cut. */
static inline int plt_line(plt_t *p, char *o, int cap, uint32_t ms)
{
    int none = 0;
    for (int i = p->rp;;) {
        for (; i < p->rn; ++i) {
            if (p->rx[i] != '\n') continue;
            int l = i - p->rp, k = l < cap - 1 ? l : cap - 1;
            memcpy(o, p->rx + p->rp, (size_t)k);
            o[k] = '\0';
            p->rp = i + 1;
            return l;
        }
        const int done = i - p->rp;                              /* looked at already: rx may move */
        const int n = plt_fill(p, ms);
        if (n < 0) return n;
        if (!n && ++none > 8) return PLT_PROTO;                  /* empty packets for ever */
        i = p->rp + done;
    }
}

/* The next line as a whole number; 0, or an error (PLT_PROTO: it was no number). */
static inline int plt_int(plt_t *p, long *v, uint32_t ms)
{
    char t[40];
    const int l = plt_line(p, t, sizeof t, ms);
    if (l < 0) return l;
    char *e;
    *v = strtol(t, &e, 10);
    while (*e == ' ' || *e == '\r') ++e;
    return e == t || *e || l >= (int)sizeof t ? PLT_PROTO : 0;
}

/* An answer that is one number: it as it is (an errno is negative), or an error. */
static inline int plt_answer(plt_t *p, uint32_t ms)
{
    long v;
    const int r = plt_int(p, &v, ms);
    if (r < 0) return r;
    return v < 0 ? (v > -1000 ? (int)v : PLT_PROTO) : v > 0x7FFFFFFF ? 0x7FFFFFFF : (int)v;
}

/* n bytes of what comes next into o (NULL: dropped). o has room for n and a packet: a transfer is whole
 * packets, and what would come after the n goes back in front of the next line. */
static inline int plt_take(plt_t *p, uint8_t *o, int n, uint32_t ms)
{
    int got = 0, none = 0;
    while (got < n) {
        int k = p->rn - p->rp;
        if (k > 0) {
            if (k > n - got) k = n - got;
            if (o) memcpy(o + got, p->rx + p->rp, (size_t)k);
            p->rp += k;
            got += k;
            continue;
        }
        if (!o) {
            k = plt_fill(p, ms);
        } else {
            int ask = (n - got + p->io.mps - 1) / p->io.mps * p->io.mps;
            if (ask > p->io.in_max) ask = p->io.in_max;
            k = p->io.in(p->io.ctx, o + got, ask, ms);
            if (k > n - got) {
                p->rp = 0;
                p->rn = k - (n - got);
                memcpy(p->rx, o + n, (size_t)p->rn);
                k = n - got;
            }
            if (k > 0) got += k;
        }
        if (k < 0) return k;
        if (k) none = 0;
        else if (++none > 8) return PLT_PROTO;
    }
    return n;
}

/* A command's line on its way. What was left unread belongs to nothing any more. */
static inline int plt_cmd(plt_t *p, const char *fmt, ...)
{
    char b[PLT_LINE_MAX + 2];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(b, PLT_LINE_MAX, fmt, ap);
    va_end(ap);
    if (n <= 0 || n >= PLT_LINE_MAX) return PLT_PROTO;
    if ((n + 2) % p->io.mps) b[n++] = '\r';                      /* never whole packets: see the top */
    b[n++] = '\n';
    p->rn = p->rp = 0;
    p->cmds++;
    const int r = p->io.out(p->io.ctx, (const uint8_t *)b, n, PLT_MS);
    return r < 0 ? r : r == n ? 0 : PLT_XFER;
}

/* An attribute's value as text, its end trimmed: its length, or an error. what: "<device> <attribute>" or
 * "<device> INPUT|OUTPUT <channel> <attribute>", one space between words. */
static inline int plt_read(plt_t *p, const char *what, char *o, int cap)
{
    int r = plt_cmd(p, "READ %s", what);
    o[0] = '\0';
    if (r < 0 || (r = plt_answer(p, PLT_MS)) < 0) return r;
    const int len = r;
    if (len > 65536) return PLT_PROTO;
    int got = 0;
    while (got < len + 1) {                                      /* the value and its newline */
        uint8_t c;
        if (p->rp >= p->rn) {
            r = plt_fill(p, PLT_MS);
            if (r < 0) return r;
            if (!r) return PLT_PROTO;
        }
        c = p->rx[p->rp++];
        if (got < len && got < cap - 1) o[got] = (char)c;
        got++;
    }
    int k = len < cap - 1 ? len : cap - 1;
    while (k > 0 && (!o[k - 1] || o[k - 1] == '\n' || o[k - 1] == '\r' || o[k - 1] == ' ')) --k;
    o[k] = '\0';
    return k;
}

/* An attribute set: 0, or an error. */
static inline int plt_write(plt_t *p, const char *what, const char *val, uint32_t ms)
{
    const int n = (int)strlen(val);
    if (n < 1 || n >= p->io.mps) return PLT_PROTO;               /* one short packet */
    int r = plt_cmd(p, "WRITE %s %d", what, n);
    if (r < 0) return r;
    r = p->io.out(p->io.ctx, (const uint8_t *)val, n, PLT_MS);
    if (r < 0) return r;
    if (r != n) return PLT_XFER;
    r = plt_answer(p, ms);
    return r < 0 ? r : r == n ? 0 : PLT_PROTO;
}

/* A whole number as text (printf's 64-bit numbers are not in every C library). */
static inline const char *plt_i64(char o[24], int64_t v)
{
    char t[24];
    int k = 0, j = 0;
    uint64_t u = v < 0 ? (uint64_t)(-(v + 1)) + 1u : (uint64_t)v;
    do t[k++] = (char)('0' + u % 10); while ((u /= 10) != 0);
    if (v < 0) o[j++] = '-';
    while (k) o[j++] = t[--k];
    o[j] = '\0';
    return o;
}

static inline int plt_write_i(plt_t *p, const char *what, int64_t v, uint32_t ms)
{
    char t[24];
    return plt_write(p, what, plt_i64(t, v), ms);
}

/* A value that starts with a number ("71.000000 dB", "2400000000"); -22 when it starts with none (the answer
 * itself was whole: the two are still in step). */
static inline int plt_read_num(plt_t *p, const char *what, double *v)
{
    char t[48], *e;
    const int r = plt_read(p, what, t, sizeof t);
    if (r < 0) return r;
    *v = strtod(t, &e);
    return e == t ? -22 : 0;
}

/* The ends of an "available" attribute: "[min step max]", or a list. */
static inline bool plt_range(const char *s, double *lo, double *hi)
{
    double v[3] = { 0, 0, 0 }, mn = 0, mx = 0;
    int n = 0;
    while (*s == ' ') ++s;
    const bool span = *s == '[';
    if (span) ++s;
    for (;;) {
        char *e;
        const double x = strtod(s, &e);
        if (e == s) break;
        if (n < 3) v[n] = x;
        if (!n || x < mn) mn = x;
        if (!n || x > mx) mx = x;
        n++;
        s = e;
    }
    if (span ? n != 3 : n < 1) return false;
    *lo = span ? v[0] : mn;
    *hi = span ? v[2] : mx;
    return *hi >= *lo;
}

static inline int plt_read_range(plt_t *p, const char *what, double *lo, double *hi)
{
    char t[128];
    const int r = plt_read(p, what, t, sizeof t);
    if (r < 0) return r;
    return plt_range(t, lo, hi) ? 0 : -22;
}

/* ------------------------------------------------------------------ starting */
static inline void plt_init(plt_t *p, const plt_io_t *io, int16_t *iq)
{
    memset(p, 0, sizeof *p);
    p->io = *io;
    p->iq = iq;
    p->gain = -2;
    p->at = "";
}

/* Pipe 0 afresh and the daemon's version: where a lost step (a timeout, an answer that makes no sense)
 * starts over too. Whatever buffer was open belonged to the pipe's old thread. */
static inline int plt_connect(plt_t *p)
{
    int r = PLT_TIMEOUT;
    p->n = 0;
    p->at = "the daemon";
    for (int k = 0; k < 3; ++k) {
        p->rn = p->rp = 0;
        r = p->io.ctrl(p->io.ctx, PLT_REQ_RESET, 0, PLT_CTRL_MS);
        if (r >= 0) r = p->io.ctrl(p->io.ctx, PLT_REQ_OPEN, 0, PLT_CTRL_MS);
        if (r < 0) return r;                                     /* a request is never asked twice: it may still run */
        r = plt_cmd(p, "VERSION");
        if (r >= 0) r = plt_line(p, p->version, sizeof p->version, PLT_MS);
        if (r >= 0) {
            for (int l = (int)strlen(p->version); l > 0 && p->version[l - 1] <= ' ';) p->version[--l] = '\0';
            unsigned a, b;
            r = sscanf(p->version, "%u.%u", &a, &b) == 2 ? 0 : PLT_PROTO;
        }
        if (r >= 0 && (r = plt_cmd(p, "TIMEOUT %u", (unsigned)PLT_DEV_MS)) >= 0) r = plt_answer(p, PLT_MS);
        if (r >= 0) return 0;
        if (r == PLT_GONE) return r;
    }
    return r;
}

/* The radio's gain range here: its gain table changes with the frequency (at 1.3 and 4 GHz). */
static inline int plt_gain_range(plt_t *p)
{
    double lo, hi;
    const int r = plt_read_range(p, PLT_PHY " INPUT voltage0 hardwaregain_available", &lo, &hi);
    if (r >= 0) {
        p->g_min = (int16_t)(lo < 0 ? 0 : lo);
        p->g_max = (int16_t)hi;
    } else if (r > PLT_GONE) {                                   /* an older firmware: the AD936x's own */
        p->g_min = 0;
        p->g_max = 71;
        return 0;
    }
    return r;
}

#define PLT_TRY(step, call)                                                                                            \
    do {                                                                                                               \
        p->at = (step);                                                                                                \
        if ((r = (call)) < 0) return r;                                                                                \
    } while (0)
/* a setting this firmware may not have: only a lost connection stops us */
#define PLT_MAY(step, call)                                                                                            \
    do {                                                                                                               \
        p->at = (step);                                                                                                \
        if ((r = (call)) < 0 && r <= PLT_GONE) return r;                                                               \
    } while (0)

/* A Pluto just plugged in (or one that lost step): the daemon found, what the unit covers, its transmitter
 * off. Nothing is received yet: plt_apply starts that. */
static inline int plt_start(plt_t *p)
{
    int r;
    double lo, hi, v;
    if ((r = plt_connect(p)) < 0) return r;
    p->lo = p->fs = p->bw = 0;
    p->gain = -2;
    p->txoff = false;
    /* both devices are there: a WRITE to one that is not would leave its value to be read as a command */
    p->at = "the radio";
    r = plt_read_range(p, PLT_PHY " OUTPUT altvoltage0 frequency_available", &lo, &hi);
    if (r == -19 || r == -6) return PLT_NORADIO;
    if (r <= PLT_GONE) return r;
    if (r < 0) {                                                 /* it does not say: the AD9363's own range */
        PLT_TRY("the radio", plt_read_num(p, PLT_PHY " OUTPUT altvoltage0 frequency", &v));
        lo = 325e6;
        hi = 3800e6;
    }
    p->lo_min = (int64_t)lo;
    p->lo_max = (int64_t)hi;
    p->at = "its samples";
    r = plt_read_num(p, PLT_CAP " INPUT voltage0 sampling_frequency", &v);
    if (r == -19 || r == -6) return PLT_NORADIO;
    if (r <= PLT_GONE) return r;
    /* the transmitter: no calibration that would switch it on, then its oscillator off, then the most
     * attenuation there is */
    PLT_MAY("its transmitter", plt_write(p, PLT_PHY " calib_mode", "manual_tx_quad", PLT_SET_MS));
    PLT_MAY("its transmitter", plt_write(p, PLT_PHY " OUTPUT altvoltage1 powerdown", "1", PLT_SET_MS));
    PLT_MAY("its transmitter", plt_write(p, PLT_PHY " OUTPUT voltage0 hardwaregain", "-89.75", PLT_SET_MS));
    p->at = "its transmitter";
    r = plt_read_num(p, PLT_PHY " OUTPUT altvoltage1 powerdown", &v);
    if (r <= PLT_GONE) return r;
    p->txoff = r >= 0 && v == 1;
    /* a filter a former program left on would bound the rates, and cannot go off below 2.1 MS/s: a rate any
     * setting takes first */
    PLT_MAY("its rate", plt_write_i(p, PLT_PHY " INPUT voltage0 sampling_frequency", 4000000, PLT_SET_MS));
    PLT_MAY("its filter", plt_write(p, PLT_PHY " in_out_voltage_filter_fir_en", "0", PLT_SET_MS));
    PLT_MAY("its filter", plt_write(p, PLT_PHY " INPUT voltage0 filter_fir_en", "0", PLT_SET_MS));
    PLT_MAY("its filter", plt_write(p, PLT_PHY " OUTPUT voltage0 filter_fir_en", "0", PLT_SET_MS));
    r = plt_read_range(p, PLT_PHY " INPUT voltage0 sampling_frequency_available", &lo, &hi);
    if (r <= PLT_GONE) return r;
    p->fs_min = r < 0 || lo < 2083334 ? 2083334 : (int64_t)lo;   /* without the FIR */
    p->fs_max = r < 0 ? 61440000 : (int64_t)hi;
    /* its analog filter: 56 MHz, or 20 on a unit that is an AD9363 to its driver, which takes a wider one
     * without a word and sets 20 */
    PLT_MAY("its bandwidth", plt_write_i(p, PLT_PHY " INPUT voltage0 rf_bandwidth", 56000000, PLT_SET_MS));
    PLT_TRY("its bandwidth", plt_read_num(p, PLT_PHY " INPUT voltage0 rf_bandwidth", &v));
    p->bw_max = (int64_t)v;
    if (p->bw_max < 1000000) p->bw_max = 20000000;
    PLT_TRY("its gain", plt_gain_range(p));
    p->at = "";
    return 0;
}

/* ------------------------------------------------------------------ bursts */
/* What the open buffer holds next into p->iq: 0, or an error. */
static inline int plt_readbuf(plt_t *p)
{
    const int want = p->n * 4;
    int got = 0, r;
    if (!want) return -9;
    p->at = "samples";
    if ((r = plt_cmd(p, "READBUF " PLT_CAP " %d", want)) < 0) return r;
    while (got < want) {
        const int v = plt_answer(p, PLT_MS + PLT_DEV_MS);
        if (v == -9) p->n = 0;                                   /* it has none open: opened again by plt_apply */
        if (v < 0) return v;
        if (!v) return PLT_SHORT;
        if (v > want - got) return PLT_PROTO;
        if (!got) {
            char m[40];
            if ((r = plt_line(p, m, sizeof m, PLT_MS)) < 0) return r;
            for (int i = 0; i < r; ++i)
                if (!strchr("0123456789abcdefABCDEF", m[i])) return PLT_PROTO;
            if (r != 8) return PLT_PROTO;
        }
        if ((r = plt_take(p, (uint8_t *)p->iq + got, v, PLT_MS)) < 0) return r;
        got += v;
    }
    return 0;
}

/* One burst into p->iq, of the radio as it is set now: 0, or an error. */
static inline int plt_burst(plt_t *p)
{
    int r;
    if (p->old) {                                                /* caught as it opened: thrown away (see the top) */
        if ((r = plt_readbuf(p)) < 0) return r;
        p->old = false;
    }
    if ((r = plt_readbuf(p)) < 0) return r;
    p->bursts++;
    return 0;
}

static inline int plt_close(plt_t *p)
{
    if (!p->n) return 0;
    p->n = 0;
    p->at = "its buffer";
    int r = plt_cmd(p, "CLOSE " PLT_CAP);
    if (r >= 0) r = plt_answer(p, PLT_MS);
    return r <= PLT_GONE ? r : 0;
}

static inline int plt_open(plt_t *p, uint16_t n)
{
    int r;
    /* one kernel buffer (see the top); iiod may say 0 and have it busy, and an old one has no such command */
    PLT_TRY("its buffer", plt_cmd(p, "SET " PLT_CAP " BUFFERS_COUNT %d",p->streaming?4:1));
    PLT_MAY("its buffer", plt_answer(p, PLT_MS));
    PLT_TRY("its buffer", plt_cmd(p, "OPEN " PLT_CAP " %u 00000003", (unsigned)n));
    PLT_TRY("its buffer", plt_answer(p, PLT_MS + PLT_DEV_MS));
    p->n = n;
    p->old = true;
    return 0;
}

/* which of its three gain tables a frequency is in */
static inline int plt_gain_band(int64_t lo) { return lo <= 1300000000LL ? 0 : lo <= 4000000000LL ? 1 : 2; }

/* A rate the unit can do, with the analog filter as wide as it: what plt_apply would set for fs. */
static inline uint32_t plt_rate_fit(const plt_t *p, uint32_t fs)
{
    if (p->fs_max && (int64_t)fs > p->fs_max) fs = (uint32_t)p->fs_max;
    if (p->fs_min && (int64_t)fs < p->fs_min) fs = (uint32_t)p->fs_min;
    return fs;
}

static inline int64_t plt_lo_fit(const plt_t *p, int64_t lo)
{
    return p->lo_max && lo > p->lo_max ? p->lo_max : lo < p->lo_min ? p->lo_min : lo;
}

/* The radio as asked for: what is already so is left alone (a scroll sends one command). 0, or an error; what
 * did not get set is tried again by the next call. */
static inline int plt_apply(plt_t *p, const plt_cfg_t *c)
{
    int r;
    const uint32_t fs = plt_rate_fit(p, c->fs);
    const int64_t lo = plt_lo_fit(p, c->lo);
    const uint16_t n = c->n < PLT_N_MIN ? PLT_N_MIN : c->n > PLT_N_MAX ? PLT_N_MAX : c->n;
    if (fs != p->fs) {
        if ((r = plt_close(p)) < 0) return r;                    /* the rate and the samples' path go together */
        p->fs = 0;
        PLT_TRY("its rate", plt_write_i(p, PLT_PHY " INPUT voltage0 sampling_frequency", fs, PLT_SET_MS));
        /* the FPGA's own divide by 8 may still be on from a former program */
        PLT_MAY("its rate", plt_write_i(p, PLT_CAP " INPUT voltage0 sampling_frequency", fs, PLT_SET_MS));
        const int64_t bw = p->bw_max && (int64_t)fs > p->bw_max ? p->bw_max : (int64_t)fs;
        PLT_TRY("its bandwidth", plt_write_i(p, PLT_PHY " INPUT voltage0 rf_bandwidth", bw, PLT_SET_MS));
        p->bw = (uint32_t)bw;
        p->fs = fs;
    }
    bool regain = false;
    if (lo != p->lo) {
        const bool table = !p->lo || plt_gain_band(lo) != plt_gain_band(p->lo);
        p->lo = 0;
        PLT_TRY("its frequency", plt_write_i(p, PLT_PHY " OUTPUT altvoltage0 frequency", lo, PLT_SET_MS));
        if (table) {
            PLT_TRY("its gain", plt_gain_range(p));
            regain = p->gain >= 0;                               /* another table: the same index is another gain */
        }
        p->lo = lo;
    }
    if (c->gain != p->gain || regain) {
        const bool was = p->gain >= 0;
        p->gain = -2;
        if (c->gain < 0) {
            PLT_TRY("its gain", plt_write(p, PLT_PHY " INPUT voltage0 gain_control_mode", "slow_attack", PLT_SET_MS));
        } else {
            if (!was) PLT_TRY("its gain", plt_write(p, PLT_PHY " INPUT voltage0 gain_control_mode", "manual", PLT_SET_MS));
            int g = c->gain < p->g_min ? p->g_min : c->gain > p->g_max ? p->g_max : c->gain;
            PLT_TRY("its gain", plt_write_i(p, PLT_PHY " INPUT voltage0 hardwaregain", g, PLT_SET_MS));
        }
        p->gain = c->gain < 0 ? -1 : c->gain;
    }
    if (n != p->n) {
        if ((r = plt_close(p)) < 0) return r;
        if ((r = plt_open(p, n)) < 0) return r;
    }
    p->at = "";
    return 0;
}

/* The end of a session: the buffer closed, so the radio's samples stop. Its transmitter stays off. */
static inline void plt_stop(plt_t *p) { plt_close(p); }

/* ------------------------------------------------------------------ a session
 * One turn after another for as long as a Pluto is wanted and plugged in: started when it has to be, set as
 * asked for, one burst. An error the two are still in step after (the daemon refused a setting, samples
 * missing) is tried again; one they are not (nothing came, an answer that makes no sense) starts the Pluto
 * over, as plugging it in again would. */
typedef struct {
    plt_t p;
    bool up;                        /* started */
    uint8_t fails, starts;          /* errors, starts in a row without a burst between them */
} plt_run_t;

#define PLT_FAILS      5            /* errors in step, one after the other: started over */

/* 0: a new burst is in r->p.iq. Else the error, and *wait how long to leave it alone (ms). PLT_GONE: it was
 * unplugged; the next turn is another Pluto's. */
static inline int plt_turn(plt_run_t *r, const plt_cfg_t *c, uint32_t *wait)
{
    int e = 0;
    *wait = 0;
    if (!r->up) {
        e = plt_start(&r->p);
        if (e >= 0) r->up = true;
        else if (e != PLT_GONE && r->starts < 255) r->starts++;
    }
    if (e >= 0) e = plt_apply(&r->p, c);
    if (e >= 0) e = plt_burst(&r->p);
    if (e >= 0) {
        r->fails = r->starts = 0;
        return 0;
    }
    if (e == PLT_GONE) {
        r->up = false;
        r->fails = r->starts = 0;
        return e;
    }
    const bool lost = e == PLT_TIMEOUT || e == PLT_XFER || e == PLT_PROTO;
    if (r->up) {
        if (lost || ++r->fails >= PLT_FAILS) {
            r->up = false;
            r->fails = 0;
            if (r->starts < 255) r->starts++;
        }
        *wait = r->starts > 1 ? 1000 : 50;
    } else {
        *wait = r->starts > 1 ? 2000 : 200;                      /* it would not start: not asked in a hurry */
    }
    return e;
}

#undef PLT_TRY
#undef PLT_MAY

/* ------------------------------------------------------------------ a burst's spectrum */
typedef struct {
    int max, n;                     /* tables' room, the size they are made for */
    float *win, *cs, *sn, *z;
    uint16_t *rev;
} plt_fft_t;

static inline bool plt_fft_init(plt_fft_t *f, int max, void *(*alloc)(size_t))
{
    memset(f, 0, sizeof *f);
    f->win = (float *)alloc((size_t)max * sizeof(float));
    f->cs = (float *)alloc((size_t)max / 2 * sizeof(float));
    f->sn = (float *)alloc((size_t)max / 2 * sizeof(float));
    f->z = (float *)alloc((size_t)max * 2 * sizeof(float));
    f->rev = (uint16_t *)alloc((size_t)max * sizeof(uint16_t));
    if (!f->win || !f->cs || !f->sn || !f->z || !f->rev) return false;
    f->max = max;
    return true;
}

/* The tables for n (a power of two, 8 .. max): a Hann window scaled so that a full-scale carrier reads 0 dB. */
static inline bool plt_fft_size(plt_fft_t *f, int n)
{
    if (n == f->n) return true;
    if (n < 8 || n > f->max || (n & (n - 1))) return false;
    const float w = 6.28318530717958647692f / (float)n, s = 2.0f / ((float)n * 2048.0f);   /* 12-bit samples */
    int lg = 0;
    while (1 << lg < n) ++lg;
    for (int i = 0; i < n; ++i) {
        unsigned r = 0;
        for (int b = 0; b < lg; ++b)
            if (i & (1 << b)) r |= 1u << (lg - 1 - b);
        f->rev[i] = (uint16_t)r;
        f->win[i] = (0.5f - 0.5f * cosf(w * (float)i)) * s;
    }
    for (int k = 0; k < n / 2; ++k) {
        f->cs[k] = cosf(w * (float)k);
        f->sn[k] = -sinf(w * (float)k);
    }
    f->n = n;
    return true;
}

/* In place, radix 2, decimation in time, z in bit-reversed order; the first two stages' twiddles are 1 and -i. */
static inline void plt_fft_run(const plt_fft_t *f)
{
    const int n = f->n;
    float *z = f->z;
    for (int i = 0; i < 2 * n; i += 8) {
        const float ar = z[i] + z[i + 2], ai = z[i + 1] + z[i + 3], br = z[i] - z[i + 2], bi = z[i + 1] - z[i + 3];
        const float cr = z[i + 4] + z[i + 6], ci = z[i + 5] + z[i + 7], dr = z[i + 4] - z[i + 6], di = z[i + 5] - z[i + 7];
        z[i] = ar + cr;
        z[i + 1] = ai + ci;
        z[i + 2] = br + di;
        z[i + 3] = bi - dr;
        z[i + 4] = ar - cr;
        z[i + 5] = ai - ci;
        z[i + 6] = br - di;
        z[i + 7] = bi + dr;
    }
    for (int len = 8; len <= n; len <<= 1) {
        const int half = len >> 1, step = n / len;
        for (int i = 0; i < n; i += len) {
            float *a = z + 2 * i, *b = a + 2 * half;
            for (int j = 0, t = 0; j < half; ++j, t += step, a += 2, b += 2) {
                const float wr = f->cs[t], wi = f->sn[t];
                const float tr = b[0] * wr - b[1] * wi, ti = b[0] * wi + b[1] * wr;
                b[0] = a[0] - tr;
                b[1] = a[1] - ti;
                a[0] += tr;
                a[1] += ti;
            }
        }
    }
}

/* A power's code, 2 a dB as the C5's spectra are: 240 at full scale, 0 at 120 dB under it. The logarithm is a
 * quartic on the number's own bits, exact at both ends of an octave and within 0.0004 dB between them. */
#define PLT_CODE_FS 240
static inline uint8_t plt_code(float p)
{
    union {
        float f;
        uint32_t u;
    } x;
    x.f = p;
    const int e = (int)(x.u >> 23) - 127;
    if (e < -60) return 0;
    x.u = (x.u & 0x7FFFFFu) | 0x3F800000u;                       /* 1 .. 2 */
    const float m = x.f;
    const float l = (float)e - 2.5198293f + (4.0863832f + (-2.1341349f + (0.6497117f - 0.0821307f * m) * m) * m) * m;
    const float c = 6.0205999f * l + (float)PLT_CODE_FS + 0.5f;
    return c <= 0 ? 0 : c >= 255 ? 255 : (uint8_t)c;
}

/* A burst's power codes in RF order: column c of n is at LO - fs/2 + c fs/n. The receiver's own offset (a
 * constant under every sample, seen as a spike on the LO) is taken out first, and with it a carrier exactly
 * on the LO. The strongest sample of either channel comes back: 2047 is the converter's end. */
static inline int plt_spectrum(const plt_fft_t *f, const int16_t *iq, uint8_t *rf)
{
    const int n = f->n;
    int32_t si = 0, sq = 0;
    int top = 0;
    for (int k = 0; k < n; ++k) {
        const int i = iq[2 * k], q = iq[2 * k + 1], ai = i < 0 ? -i : i, aq = q < 0 ? -q : q;
        si += i;
        sq += q;
        if (ai > top) top = ai;
        if (aq > top) top = aq;
    }
    const float mi = (float)si / (float)n, mq = (float)sq / (float)n;
    for (int k = 0; k < n; ++k) {
        float *z = f->z + 2 * f->rev[k];
        z[0] = ((float)iq[2 * k] - mi) * f->win[k];
        z[1] = ((float)iq[2 * k + 1] - mq) * f->win[k];
    }
    plt_fft_run(f);
    for (int c = 0; c < n; ++c) {
        const float *z = f->z + 2 * ((c + n / 2) & (n - 1));
        rf[c] = plt_code(z[0] * z[0] + z[1] * z[1]);
    }
    return top;
}
