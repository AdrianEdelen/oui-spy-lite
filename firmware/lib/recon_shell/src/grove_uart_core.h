#pragma once
/**
 * grove_uart_core.h - a serial unit on the Recon's Grove port, as the C5 talks to it: a Meshtastic
 * node's serial module in TEXTMSG mode (M5Stack's Unit C6L), or any 8N1 unit. The C5's two UARTs
 * are taken (the link to the display, the GPS), so its RMT does the port: it sends runs of one
 * level and hears runs of one level, timed by the hardware whatever the radios are doing. Here, in
 * plain C so the host tests drive it (test/host/grove_uart_test.cpp): a byte as its runs
 * (gu_byte_runs), runs heard as bytes (gu_dec_*), the rate from what is heard (gu_rate_*), bytes as
 * lines (gu_line_*), a Meshtastic line's sender and text (gu_mesh_split), whether a unit is still
 * there (gu_here), whether a line is a serial unit's at all (gu_probe, on pins the C5 or a host
 * test works), and whether M5Stack's Unit Synth is there, which only listens (gu_synth). The C5's side,
 * the RMT channels and the pins: sky-spy-c5/src/grove_uart.cpp.
 *
 * Meshtastic's serial module (TEXTMSG) on the unit: what comes in on its RX goes out to the mesh as
 * one text message once the line has been quiet for its read timeout (1 s on an ESP32-C6) or 233
 * bytes came; a text from the mesh comes out on its TX as "\r\nShortName: text\r\n". So a message
 * goes as its bytes alone (no line end: it would be part of the text), and the next waits until the
 * unit has sent the last (GU_GAP_MS).
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define GU_TICK_HZ       10000000u   /* the RMT's count: a bit at 38400 baud is 260.4 ticks */
#define GU_BAUD_DEFAULT  38400u      /* Meshtastic's serial module's own */
#define GU_LINE_MAX      252         /* a Meshtastic text (233 bytes), its sender (4 characters, 16 bytes at most) and ": "; fits a link packet */
#define GU_RX_MAX        1024        /* a line heard, at most: a UnitV2 camera's JSON (unitv2_core.h) runs to several hundred bytes */
#define GU_SEND_MAX      200         /* one message out: under the module's 233, room for its sender's name */
#define GU_GAP_MS        1500u       /* between two messages out: the module's 1 s read timeout, and some */

/* The rates looked for in what is heard. 31250 is MIDI's, and nothing else's (midi_core.h). */
#define GU_BAUD_MIDI     31250u
static const uint32_t k_gu_bauds[] = { 9600, 19200, GU_BAUD_MIDI, 38400, 57600, 115200 };
#define GU_NBAUDS ((int)(sizeof(k_gu_bauds) / sizeof(k_gu_bauds[0])))

/* How long a level is held before a capture ends, in nanoseconds: past any run in a byte (9 bits), so a
 * byte is never cut. A byte at 9600 baud takes 1 ms; at MIDI's rate 0.32 ms, and there the wait is kept
 * short: a key struck on a keyboard is heard once it is over. */
static inline uint32_t gu_idle_ns(uint32_t baud) { return baud == GU_BAUD_MIDI ? 500000u : 2000000u; }

/* One run: a level held for some ticks. */
typedef struct {
    uint8_t level;
    uint32_t ticks;
} gu_run_t;

/* ------------------------------------------------------------------ sending */
/* One byte's runs, 8N1 (a start bit 0, the data LSB first, a stop bit 1), each edge placed from the
 * byte's start: no rounding adds up along it, and the receiver times every byte from its own start
 * bit. The first run is low (the start bit and any 0 data bits after it), the last high (any 1 data
 * bits and the stop bit). At most 10 runs. */
static inline int gu_byte_runs(uint8_t v, uint32_t baud, gu_run_t out[10])
{
    uint16_t frame = (uint16_t)(((uint16_t)v << 1) | 0x200);   /* bit 0 the start bit, bit 9 the stop bit */
    int k = 0, level = 0;
    uint32_t from = 0;
    for (int b = 1; b <= 10; b++) {
        int l = b < 10 ? (frame >> b) & 1 : -1;               /* -1: past the stop bit, the run ends */
        if (l == level) continue;
        uint32_t at = (uint32_t)(((uint64_t)b * GU_TICK_HZ + baud / 2) / baud);
        out[k].level = (uint8_t)level;
        out[k].ticks = at - from;
        k++;
        from = at;
        level = l;
    }
    return k;
}

/* ------------------------------------------------------------------ hearing */
/* Runs heard, as bytes: a start bit (low) begins a byte, 8 data bits LSB first follow, and a stop
 * bit (high) ends it. A run counts as the bits nearest its length (one at least). A stop bit heard
 * low is a framing error: the byte is dropped and nothing starts again until the line is high. */
enum { GU_IDLE, GU_DATA, GU_WAIT_HIGH };
typedef struct {
    uint32_t bit_x16;   /* ticks a bit, x16 */
    uint8_t state;
    uint8_t nbit;       /* data bits so far */
    uint8_t v;
    uint32_t bytes, bad;
} gu_dec_t;

static inline uint32_t gu_bit_x16(uint32_t baud) { return (uint32_t)(((uint64_t)GU_TICK_HZ * 16 + baud / 2) / baud); }

static inline void gu_dec_init(gu_dec_t *d, uint32_t baud)
{
    memset(d, 0, sizeof(*d));
    d->bit_x16 = gu_bit_x16(baud);
}

/* The line went quiet (high) with a byte under way: its missing bits were 1s, and so was its stop
 * bit (they ran into the rest). Returns 1 with the byte in *out, else 0. */
static inline int gu_dec_end(gu_dec_t *d, uint8_t *out)
{
    int k = 0;
    if (d->state == GU_DATA) {
        if (d->nbit < 8) d->v |= (uint8_t)(0xFFu << d->nbit);
        *out = d->v;
        d->bytes++;
        k = 1;
    }
    d->state = GU_IDLE;
    return k;
}

/* One run in. ticks 0 is the RMT's end of a capture: the line held that level past its idle time
 * (high: resting, which ends a byte under way; low: a break, or the unit gone). Returns 1 with the
 * byte the run ended in *out, else 0: a run ends a byte at most (only a high run ends one, and then
 * the rest of it is the line resting). */
static inline int gu_dec_run(gu_dec_t *d, int level, uint32_t ticks, uint8_t *out)
{
    if (!ticks) {
        if (level) return gu_dec_end(d, out);
        if (d->state != GU_WAIT_HIGH) d->bad++;
        d->state = GU_WAIT_HIGH;
        return 0;
    }
    uint32_t n = (uint32_t)(((uint64_t)ticks * 16 + d->bit_x16 / 2) / d->bit_x16);
    if (n == 0) n = 1;
    while (n) {
        if (d->state == GU_IDLE) {
            if (level) return 0;                               /* the line resting high */
            d->state = GU_DATA;                                /* a start bit */
            d->nbit = 0;
            d->v = 0;
            n--;
            continue;
        }
        if (d->state == GU_WAIT_HIGH) {
            if (level) d->state = GU_IDLE;                     /* high again: resting */
            return 0;
        }
        if (d->nbit < 8) {                                     /* data bits */
            uint32_t take = 8u - d->nbit < n ? 8u - d->nbit : n;
            if (level) d->v |= (uint8_t)(((1u << take) - 1u) << d->nbit);
            d->nbit += (uint8_t)take;
            n -= take;
            continue;
        }
        d->state = level ? GU_IDLE : GU_WAIT_HIGH;             /* the stop bit */
        if (!level) {
            d->bad++;                                          /* heard low: framing */
            return 0;
        }
        *out = d->v;
        d->bytes++;
        return 1;
    }
    return 0;
}

/* The rate a line was sent at, from its shortest run (one bit: any line of text has one). */
typedef struct {
    uint32_t lo;        /* the shortest run, ticks */
    uint32_t n;         /* runs counted */
} gu_rate_t;

static inline void gu_rate_reset(gu_rate_t *r) { r->lo = 0xFFFFFFFFu; r->n = 0; }

/* A run heard: the end of a capture (ticks 0) and glitches under 1 us are not counted. */
static inline void gu_rate_run(gu_rate_t *r, uint32_t ticks)
{
    if (ticks < GU_TICK_HZ / 1000000u) return;
    if (ticks < r->lo) r->lo = ticks;
    r->n++;
}

/* The nearest of k_gu_bauds to a bit of bit_ticks, within 12 %; 0 when none is that near. */
static inline uint32_t gu_baud_near(uint32_t bit_ticks)
{
    uint32_t best = 0, err = 0xFFFFFFFFu;
    for (int i = 0; i < GU_NBAUDS; i++) {
        uint32_t want = GU_TICK_HZ / k_gu_bauds[i];
        uint32_t e = bit_ticks > want ? bit_ticks - want : want - bit_ticks;
        if ((uint64_t)e * 100 <= (uint64_t)want * 12 && e < err) {
            err = e;
            best = k_gu_bauds[i];
        }
    }
    return best;
}

/* The rate the runs so far say, or 0: too few runs to tell (under 8), or noise. */
static inline uint32_t gu_rate_baud(const gu_rate_t *r) { return r->n < 8 ? 0 : gu_baud_near(r->lo); }

/* MIDI, sure enough to go by without a framing error (its bytes heard at 38400 often make none): 8 runs and
 * more, the shortest one bit at 31250 baud within 5 %. No other rate's runs come that near (one bit at 38400
 * is 19 % short of it, two at 57600 and four at 115200 9 % over). */
static inline bool gu_rate_midi(const gu_rate_t *r)
{
    const uint32_t bit = GU_TICK_HZ / GU_BAUD_MIDI;
    return r->n >= 8 && r->lo >= bit - bit / 20 && r->lo <= bit + bit / 20;
}

/* ------------------------------------------------------------------ lines */
typedef struct {
    char buf[GU_RX_MAX + 1];
    int n;
} gu_line_t;

/* One byte in. Returns the length of a line it completed (in l->buf, NUL-ended; read it before the
 * next byte), else 0. A line ends at '\n' or '\r' (the Meshtastic module ends its lines "\r\n",
 * M5Stack's UnitV a bare '\r'); empty lines are none (so "\r\n" ends one line, not two); a line that
 * fills the buffer (GU_RX_MAX) is let out as it is. */
static inline int gu_line_byte(gu_line_t *l, uint8_t c)
{
    bool end = c == '\n' || c == '\r';
    if (!end) l->buf[l->n++] = (char)c;
    if (!end && l->n < GU_RX_MAX) return 0;
    int n = l->n;
    l->buf[n] = 0;
    l->n = 0;
    return n;
}

/* A line longer than a link packet takes, as pieces of at most GU_LINE_MAX bytes each cut between
 * characters (a piece is well-formed UTF-8 when the line is): the length of the piece starting at
 * s (n bytes left of the line), 0 when none are left. */
static inline int gu_text_piece(const char *s, int n)
{
    if (n <= GU_LINE_MAX) return n > 0 ? n : 0;
    int k = GU_LINE_MAX;
    while (k > 0 && ((uint8_t)s[k] & 0xC0) == 0x80) k--;   /* s[k] starts the next piece: never a continuation byte */
    return k ? k : GU_LINE_MAX;
}

/* Text a person would read: UTF-8, well formed, no control characters but a tab. */
static inline bool gu_line_text(const char *s, int n)
{
    const uint8_t *p = (const uint8_t *)s;
    for (int i = 0; i < n;) {
        uint8_t c = p[i];
        if (c < 0x80) {
            if ((c < 0x20 && c != '\t') || c == 0x7F) return false;
            i++;
            continue;
        }
        /* a lead byte and its continuation bytes; C0/C1 (overlong) and F5-FF (past U+10FFFF) never lead */
        int more = (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
        if (more < 0 || c == 0xC0 || c == 0xC1 || c > 0xF4 || i + more >= n) return false;
        for (int k = 1; k <= more; k++)
            if ((p[i + k] & 0xC0) != 0x80) return false;
        i += more + 1;
    }
    return true;
}

/* A Meshtastic serial line, "ShortName: text": the sender (a short name is up to four characters,
 * emoji too, or "???" for a node it has no name for) and where the text starts. False when the line
 * is not of that form (then it is all text). */
static inline bool gu_mesh_split(const char *s, int n, int *from_len, int *text_at)
{
    for (int i = 1; i < n - 1 && i <= 16; i++) {
        if (s[i] == ':' && s[i + 1] == ' ') {
            for (int k = 0; k < i; k++)
                if (s[k] == ':' || (uint8_t)s[k] < 0x20) return false;
            *from_len = i;
            *text_at = i + 2;
            return true;
        }
    }
    return false;
}

/* ------------------------------------------------------------------ still there? */
/* Whether the serial unit is still on the port, from its TX line's level each pass (the C5 pulls the
 * line down while the port is open: low with nothing on it) and from what was heard:
 *   low GU_GONE_MS on end: pulled out (a byte's zeros last a millisecond at most, at 9600 baud; a
 *     Meshtastic node that restarts lets go of its TX for a second);
 *   at MIDI's rate, low with no edge for GU_OUT_MS: pulled out (no MIDI byte is low longer than 0.3 ms).
 *     Sooner, because what is played goes on to the unit, and the next one plugged in could be a node
 *     that puts what it hears on its mesh: by then this one is gone, and nothing is sent to it;
 *   high, nothing heard for GU_QUIET_MS and nothing going out: the C5 looks whether the line is still
 *     driven (GU_LOOK), at most that often. An I2C unit put in the serial unit's place holds the line
 *     up with its pull-up as a resting TX does; only the look tells them apart (grove_uart.cpp: it
 *     takes 4 ms and leaves a driven line as it was).
 * Nothing else ends it: a unit that talks all along is looked at again once it stops. */
#define GU_GONE_MS   1500u
#define GU_OUT_MS    30u
#define GU_QUIET_MS  2000u

enum { GU_HERE = 0, GU_GONE, GU_LOOK };

typedef struct {
    uint32_t lowSince;     /* the line low since (0: high) */
    uint32_t stillSince;   /* ... with no edge on it since */
    bool midi;             /* the unit talks at MIDI's rate (the port says it) */
    uint32_t heardAt;      /* something heard */
    uint32_t lookedAt;     /* looked at whether it is driven (or opened) */
} gu_here_t;

static inline void gu_here_init(gu_here_t *h, uint32_t now)
{
    h->lowSince = h->stillSince = 0;
    h->midi = false;
    h->heardAt = h->lookedAt = now ? now : 1;
}

/* One pass: high, the line's level now; heard, anything came in since the last pass; sending, a
 * message going out. GU_HERE, GU_GONE, or GU_LOOK (the look is counted as done). */
static inline int gu_here(gu_here_t *h, uint32_t now, bool high, bool heard, bool sending)
{
    uint32_t t = now ? now : 1;
    if (heard) h->heardAt = t;
    if (!high) {
        if (!h->stillSince || heard) h->stillSince = t;
        if (!h->lowSince) h->lowSince = t;
        else if (now - h->lowSince >= GU_GONE_MS) return GU_GONE;
        return h->midi && now - h->stillSince >= GU_OUT_MS ? GU_GONE : GU_HERE;
    }
    h->lowSince = h->stillSince = 0;
    if (sending || now - h->heardAt < GU_QUIET_MS || now - h->lookedAt < GU_QUIET_MS) return GU_HERE;
    h->lookedAt = t;
    return GU_LOOK;
}

/* ------------------------------------------------------------------ a serial unit there? */
/* Before anything else touches the port (a serial unit's RX must never hear I2C) each line is looked
 * at for a serial unit's TX, yellow first, and taken only when it passes both tests:
 *
 *   driven (gu_driven): the C5 drives the line low with its weakest drive, holds it GU_LOOK_NS and
 *   reads it, GU_LOOKS times GU_LOOK_US apart; GU_LOOK_MIN of them high. A driver's output (a TX
 *   resting high, or sending its ones) holds the line up against that; a pull-up (an I2C unit's, a
 *   kOhm or more), a line with nothing on it, and noise on one cannot. Between the looks the C5's
 *   pull-up is on, so a unit's RX on the line looked at (a unit with its TX on white has its RX on
 *   yellow) is low a couple of microseconds a look at most, its own pull-up or none: far shorter than
 *   the half bit a UART waits out before it takes a start bit (4.3 us at 115200). It hears nothing.
 *   The drive has to be the GPIO's own. On the C5 a pin made an input keeps its output routed from
 *   the peripheral that had it last (the I2C controller after a scan, the RMT after a serial unit:
 *   IDF's gpio_output_disable only hands its enable to GPIO_ENABLE_REG), so the look turned that
 *   peripheral's idle level, high, onto the line and read it back. Once the port had been scanned as
 *   I2C every look said driven, on an empty port (a serial unit found, gone 1.5 s later under the
 *   C5's pull-down, found again, for good) and on an I2C unit's pull-ups (the unit taken for a
 *   serial one). So the output is taken back first (own), and a look whose drive did not come on
 *   counts as not driven.
 *
 *   held up (gu_held_up): then that line alone with the C5's pull-down (about 45 kOhm) on: GU_DRAIN_US
 *   for what a pull left on it to drain, then high for at least 1/GU_HOLD_FRAC of what is read in
 *   each of GU_HOLD_SLICES slices of GU_SLICE_US. A TX holds it up however it sends (8N1: a stop bit
 *   every 10 bits; zeros back to back at 9600 baud leave a slice high a sixteenth of it at the
 *   least, four times the floor, and 1.6 times it with the sender's clock 4 % slow); a line with
 *   nothing on it falls and stays down, noise on it far too short and too rare to come near the
 *   floor. It holds even if the look went wrong again (it cannot tell a TX from pull-ups: the look
 *   does).
 * The other line (a unit's RX, when the line looked at is its TX) never sees the pull-down. */
#define GU_LOOKS        16      /* looks at a line */
#define GU_LOOK_US      250u    /* ... this far apart */
#define GU_LOOK_MIN     2       /* ... this many high: driven (a unit sending all along rests high between its zeros) */
#define GU_LOOK_NS      300u    /* a look holds the line low this long before it reads it */
#define GU_DRAIN_US     1000u   /* held up: the C5's pull-down on this long first */
#define GU_SLICE_US     1000u   /* ... then each slice */
#define GU_HOLD_SLICES  4
#define GU_HOLD_FRAC    64u     /* ... high for at least 1/64 of what is read in each (a TX: a sixteenth at the least) */

enum { GU_PULL_NONE, GU_PULL_DOWN, GU_PULL_UP };

/* The two lines' pins, as the look works them: the C5's (grove_uart.cpp), or lines a host test makes. */
typedef struct {
    void *ctx;
    bool (*own)(void *ctx, int pin);            /* its output the GPIO's own again: off, set low, the weakest drive. False: it did not take */
    int (*look)(void *ctx, int pin);            /* one look: 1 high, 0 low, -1 the output did not come on */
    uint32_t (*rise)(void *ctx, int pin);       /* held low a moment, then let go: the ns until it reads high (GU_RISE_MAX: not by then) */
    void (*pull)(void *ctx, int pin, int how);  /* an input with the C5's pull said (GU_PULL_*) */
    int (*level)(void *ctx, int pin);           /* the line, read */
    uint32_t (*us)(void *ctx);                  /* a microsecond clock */
    void (*wait)(void *ctx, uint32_t us);
    void (*let_go)(void *ctx, int pin);         /* as it rests until the next probe: pulled up, its drive as it was */
} gu_pins_t;

/* What a line showed (the C5's console says it when it takes a line, and when one looked driven but
 * was not held up). */
typedef struct {
    bool tried;                 /* looked at (white is only when yellow is not taken) */
    bool owned;                 /* its output was the GPIO's own for the looks */
    uint8_t looks, high, dead;  /* the looks: done, read high, the drive not on */
    uint8_t slices, held;       /* held up: slices read, and high enough */
    uint32_t reads, highs;      /* ... what was read in them, and high */
} gu_seen_t;

/* The looks at a line, its pulls as they are (the C5's pull-up while the port is looked at; its
 * pull-down on an open port's RX). */
static inline bool gu_driven(const gu_pins_t *p, int pin, gu_seen_t *s)
{
    s->owned = p->own(p->ctx, pin);
    if (!s->owned) return false;
    for (int i = 0; i < GU_LOOKS; i++) {
        if (i) p->wait(p->ctx, GU_LOOK_US);
        int v = p->look(p->ctx, pin);
        s->looks++;
        if (v < 0) s->dead++;
        else if (v) s->high++;
    }
    return !s->dead && s->high >= GU_LOOK_MIN;
}

/* Held up against the C5's pull-down (left on; gu_probe lets the line go after). */
static inline bool gu_held_up(const gu_pins_t *p, int pin, gu_seen_t *s)
{
    p->pull(p->ctx, pin, GU_PULL_DOWN);
    p->wait(p->ctx, GU_DRAIN_US);
    for (int k = 0; k < GU_HOLD_SLICES; k++) {
        uint32_t t0 = p->us(p->ctx), n = 0, hi = 0;
        do {
            n++;
            if (p->level(p->ctx, pin)) hi++;
        } while (p->us(p->ctx) - t0 < GU_SLICE_US);
        s->slices++;
        s->reads += n;
        s->highs += hi;
        if (hi * GU_HOLD_FRAC < n) return false;
        s->held++;
    }
    return true;
}

/* The line a serial unit's TX holds up: rx_a (yellow) if it does, else rx_b (white) if it does, else
 * -1; each line let go after (pulled up). seen[0] and seen[1]: what each showed. */
static inline int gu_probe(const gu_pins_t *p, int rx_a, int rx_b, gu_seen_t seen[2])
{
    const int pins[2] = { rx_a, rx_b };
    memset(seen, 0, 2 * sizeof(gu_seen_t));
    for (int i = 0; i < 2; i++) {
        seen[i].tried = true;
        p->pull(p->ctx, pins[i], GU_PULL_UP);
        bool yes = gu_driven(p, pins[i], &seen[i]) && gu_held_up(p, pins[i], &seen[i]);
        p->let_go(p->ctx, pins[i]);
        if (yes) return pins[i];
    }
    return -1;
}

/* ------------------------------------------------------------------ M5Stack's Unit Synth there? */
/* It only listens (midi_core.h), so nothing it sends can give it away; its wiring does. Its MIDI input
 * (yellow) rests on 2.2 kOhm to its own 3.3 V, and its white pin goes nowhere. Of M5Stack's units no other
 * has both: an I2C unit pulls both lines up, a serial unit's TX is found before this is asked (gu_probe),
 * a sensor's output drives or pulls its line, and what only takes a signal (a relay, the Laser TX, a light's
 * data) pulls it down or leaves it alone. So:
 *   yellow holds up against the C5's pull-down (gu_held_up);
 *   white goes where the C5's own pull takes it, down and up, and stays there: nothing is on it (a unit's
 *   TX that is sending changes while it is watched);
 *   yellow, held low a moment and let go, is high again in under a quarter of the time white takes: white has
 *   only the C5's pull-up (about 45 kOhm) on the same lead, and yellow has it too, so what else pulls yellow
 *   up is 15 kOhm or less. Another board's own weak pull-up on an RX, as on a unit still starting, is not.
 * The looks hold yellow low about a microsecond, GU_RISES times: a MIDI input waits out half a bit, 16 us,
 * before it takes a start bit. The chip hears nothing. */
#define GU_RISES    4
#define GU_RISE_MAX 20000u                      /* ns: not high by then */
#define GU_FLOAT_US 100u                        /* a pull on a line with nothing on it: there by then (45 kOhm and 200 pF: 9 us), then watched as long */
#define GU_FLOATS   4
#define GU_FLOAT_FRAC 20u                       /* ... and at most one read in this many not where it was pulled */

typedef struct {
    bool held;                  /* yellow held up against the pull-down */
    bool floats;                /* white went where it was pulled */
    uint32_t yNs, wNs;          /* yellow's and white's rise, the longest of yellow's and the shortest of white's */
} gu_synth_t;

/* Nothing on the line: low all along with the C5's pull-down on, high all along with its pull-up, every time
 * (but for a spike now and then, a few microseconds in the hundred watched: a lead picks them up). Left
 * pulled up. */
static inline bool gu_floats(const gu_pins_t *p, int pin)
{
    for (int i = 0; i < 2 * GU_FLOATS; i++) {
        const int want = i & 1;
        p->pull(p->ctx, pin, want ? GU_PULL_UP : GU_PULL_DOWN);
        p->wait(p->ctx, GU_FLOAT_US);
        const uint32_t t0 = p->us(p->ctx);
        uint32_t n = 0, off = 0;
        do {
            n++;
            if (!p->level(p->ctx, pin) != !want) off++;
        } while (p->us(p->ctx) - t0 < GU_FLOAT_US);
        if (off * GU_FLOAT_FRAC > n) return false;
    }
    return true;
}

static inline bool gu_synth(const gu_pins_t *p, int y, int w, gu_synth_t *s)
{
    gu_seen_t h;
    memset(s, 0, sizeof *s);
    memset(&h, 0, sizeof h);
    s->held = gu_held_up(p, y, &h);
    if (s->held) s->floats = gu_floats(p, w);
    if (s->floats && p->own(p->ctx, y) && p->own(p->ctx, w)) {
        p->pull(p->ctx, y, GU_PULL_UP);
        p->pull(p->ctx, w, GU_PULL_UP);
        p->wait(p->ctx, GU_FLOAT_US);
        s->wNs = GU_RISE_MAX;
        for (int i = 0; i < GU_RISES; i++) {
            uint32_t a = p->rise(p->ctx, y), b = p->rise(p->ctx, w);
            if (a > s->yNs) s->yNs = a;
            if (b < s->wNs) s->wNs = b;
            p->wait(p->ctx, GU_FLOAT_US);
        }
    }
    p->let_go(p->ctx, y);
    p->let_go(p->ctx, w);
    return s->floats && s->wNs && s->yNs * 4u < s->wNs;
}
