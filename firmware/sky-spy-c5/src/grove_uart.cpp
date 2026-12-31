/**
 * grove_uart.cpp - a serial unit on the Grove port, the C5's side. See grove_uart.h.
 *
 * Looking for one (grove_uart_probe, grove_uart_core.h gu_probe on the pins here): a line driven
 * low with the C5's weakest drive for a third of a microsecond and read meanwhile, sixteen times a
 * quarter of a millisecond apart (the C5's pull-up on between them), two of them high: driven (a
 * pull-up, an I2C unit's or the C5's own, cannot hold it up against that; a TX resting high, or
 * sending its ones, does); then held up against the C5's own pull-down for 4 ms (a line with
 * nothing on it falls). Before the looks the pin's output is taken back from whatever peripheral
 * had it (IDF leaves it routed from the I2C controller after a scan, and the look then drove the
 * controller's high: every line read as driven). Nothing else touches the port first.
 *
 * Hearing: an RMT RX channel on the unit's TX, 10 MHz, runs under 1 us dropped as noise; a level
 * held 2 ms ends a capture (a byte at 9600 baud takes 1 ms), half a millisecond at MIDI's rate
 * (gu_idle_ns). The driver hands its symbols over in
 * pieces (partial receive) to on_rx, which copies them into a ring and, at a capture's end, starts
 * the next at once; loop() decodes the ring (grove_uart_core.h). A capture with framing errors
 * whose shortest run is another rate's bit moves the decoder to that rate; one whose shortest run is
 * MIDI's bit moves it there with or without them.
 *
 * Sending: an RMT TX channel on the unit's RX, resting high. A message's bytes become their runs
 * and go out eight bytes to a transaction (40 symbols at most: each fits the channel's memory
 * whole, so the hardware times every edge whatever the radios are doing; between two the line
 * rests a few microseconds, a longer stop bit). A message waits GU_GAP_MS after the last: a
 * Meshtastic node sends what it read once its line is quiet for its read timeout, so two closer
 * together would go to the mesh as one. A stream (MIDI: grove_uart_stream) has no such gap and no
 * answer: its bytes go out in order as soon as the ones before have gone.
 *
 * A unit that only listens (M5Stack's Unit Synth: grove_uart_open_tx) has the TX channel alone, its
 * pin open drain when the unit pulls the line up itself: with the C5's pull-down on it, the line says
 * whether the unit is there whenever nothing is being sent (grove_uart_tx_high).
 */
#include "grove_uart.h"

#include <Arduino.h>
#include <driver/gpio.h>
#include <driver/rmt_encoder.h>
#include <driver/rmt_rx.h>
#include <driver/rmt_tx.h>
#include <esp_attr.h>
#include <esp_cpu.h>
#include <soc/gpio_reg.h>
#include <soc/gpio_sig_map.h>
#include <string.h>

#include "grove_uart_core.h"

#define RING       1024u           /* RMT words between on_rx and the loop: a long line's worth */
#define RXBUF      64              /* the driver's buffer, handed over piece by piece */
#define GLITCH_NS  1000            /* shorter: noise (a bit at 115200 baud is 8.7 us) */
#define PER_TX     8               /* bytes a transaction: 40 RMT words at most, in a channel's 48 */
#define QUEUE      4               /* messages waiting to go */
#define BACK_MS    50              /* a unit told of is in again once its line has been high this long (a spike on a loose lead is none) */
#define STREAM     512u            /* a stream's bytes waiting: 160 ms of MIDI */
#define STREAM_GO  48              /* ... of them at a time: what comes in meanwhile waits 15 ms at most */

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

/* ------------------------------------------------------------- looking */
/* The pins as grove_uart_core.h's gu_probe works them. */
static uint32_t s_lookCycles;          /* a look's hold, GU_LOOK_NS, in CPU cycles */
static uint32_t s_usCycles;            /* a microsecond in them */

/* Its output the GPIO's own again (GPIO_OUT_REG's level, GPIO_ENABLE_REG's enable), as IDF's
 * gpio_output_enable routes a plain GPIO: a pin made an input keeps its output routed from the
 * peripheral that had it last, and a look would drive that peripheral's idle level (high) onto the
 * line instead of a low. Off first; then low, and the weakest drive. */
static bool pin_own(void *, int pin)
{
    const uint32_t cfg = GPIO_FUNC0_OUT_SEL_CFG_REG + 4u * (uint32_t)pin;
    REG_WRITE(GPIO_ENABLE_W1TC_REG, 1u << pin);
    REG_WRITE(cfg, SIG_GPIO_OUT_IDX);
    gpio_set_level((gpio_num_t)pin, 0);
    gpio_set_drive_capability((gpio_num_t)pin, GPIO_DRIVE_CAP_0);
    if (!s_lookCycles) {
        s_usCycles = (uint32_t)getCpuFrequencyMhz();
        s_lookCycles = s_usCycles * GU_LOOK_NS / 1000u;
    }
    return (REG_READ(cfg) & GPIO_FUNC0_OUT_SEL_M) == SIG_GPIO_OUT_IDX;
}

/* One look: the output on, the enable read back (the write has landed: the pin drives from here,
 * and it is known to), held GU_LOOK_NS, the line read, the output off. Well under the RMT's 1 us
 * glitch filter on an open port's RX, and under the half bit a UART waits out for a start bit. */
static int IRAM_ATTR pin_look(void *, int pin)
{
    const uint32_t bit = 1u << pin;
    uint32_t en, in;
    portENTER_CRITICAL(&s_mux);
    REG_WRITE(GPIO_ENABLE_W1TS_REG, bit);
    __asm__ __volatile__("fence" ::: "memory");
    en = REG_READ(GPIO_ENABLE_REG);
    const uint32_t t0 = esp_cpu_get_cycle_count();
    while (esp_cpu_get_cycle_count() - t0 < s_lookCycles) {
    }
    in = REG_READ(GPIO_IN_REG);
    REG_WRITE(GPIO_ENABLE_W1TC_REG, bit);
    __asm__ __volatile__("fence" ::: "memory");
    (void)REG_READ(GPIO_ENABLE_REG);
    portEXIT_CRITICAL(&s_mux);
    if (!(en & bit)) return -1;
    return (in & bit) ? 1 : 0;
}

/* Held low a microsecond, then let go: the nanoseconds until it reads high again, GU_RISE_MAX when it has
 * not by then, or never went low (a driver holds it up: no pull-up to time). Interrupts off meanwhile,
 * 21 us at the most. */
static uint32_t IRAM_ATTR pin_rise(void *, int pin)
{
    const uint32_t bit = 1u << pin, most = s_usCycles * (GU_RISE_MAX / 1000u);
    uint32_t dt = 0;
    bool up = false;
    portENTER_CRITICAL(&s_mux);
    REG_WRITE(GPIO_ENABLE_W1TS_REG, bit);
    __asm__ __volatile__("fence" ::: "memory");
    (void)REG_READ(GPIO_ENABLE_REG);
    uint32_t t0 = esp_cpu_get_cycle_count();
    while (esp_cpu_get_cycle_count() - t0 < s_usCycles) {
    }
    const bool low = !(REG_READ(GPIO_IN_REG) & bit);
    REG_WRITE(GPIO_ENABLE_W1TC_REG, bit);
    __asm__ __volatile__("fence" ::: "memory");
    (void)REG_READ(GPIO_ENABLE_REG);
    t0 = esp_cpu_get_cycle_count();
    while (low && !up && dt < most) {
        up = (REG_READ(GPIO_IN_REG) & bit) != 0;
        dt = esp_cpu_get_cycle_count() - t0;
    }
    portEXIT_CRITICAL(&s_mux);
    return up ? dt * 1000u / s_usCycles : GU_RISE_MAX;
}

static void pin_pull(void *, int pin, int how)
{
    gpio_set_direction((gpio_num_t)pin, GPIO_MODE_INPUT);
    gpio_set_pull_mode((gpio_num_t)pin, how == GU_PULL_DOWN ? GPIO_PULLDOWN_ONLY : how == GU_PULL_UP ? GPIO_PULLUP_ONLY : GPIO_FLOATING);
}

static int pin_level(void *, int pin) { return (int)((REG_READ(GPIO_IN_REG) >> pin) & 1u); }
static uint32_t pin_us(void *) { return micros(); }
static void pin_wait(void *, uint32_t us) { delayMicroseconds(us); }

static void pin_let_go(void *, int pin)
{
    gpio_set_drive_capability((gpio_num_t)pin, GPIO_DRIVE_CAP_DEFAULT);   /* as I2C and the RMT find it */
    gpio_reset_pin((gpio_num_t)pin);                                       /* pulled up, as it rests */
}

static const gu_pins_t k_pins = { nullptr, pin_own, pin_look, pin_rise, pin_pull, pin_level, pin_us, pin_wait, pin_let_go };

int grove_uart_probe(int rx_a, int rx_b, gu_seen_t seen[2]) { return gu_probe(&k_pins, rx_a, rx_b, seen); }
bool grove_uart_synth(int y, int w, gu_synth_t *seen) { return gu_synth(&k_pins, y, w, seen); }
bool grove_uart_floats(int pin) { return gu_floats(&k_pins, pin); }

/* ------------------------------------------------------------- the channels */
static rmt_channel_handle_t s_rx, s_tx;
static rmt_encoder_handle_t s_enc;
static rmt_receive_config_t s_rcfg;
static rmt_symbol_word_t s_rxbuf[RXBUF];
static uint32_t s_ring[RING];
static volatile uint32_t s_head, s_tail, s_lost;
static volatile bool s_armed;
static int s_rxpin = -1, s_txpin = -1;
static uint32_t s_baud = GU_BAUD_DEFAULT;

/* The driver's pieces of a capture, in its interrupt: into the ring; at the capture's end the
 * next is started at once (rmt_receive is allowed here). */
static bool IRAM_ATTR on_rx(rmt_channel_handle_t ch, const rmt_rx_done_event_data_t *e, void *user)
{
    (void)user;
    uint32_t h = s_head;
    for (size_t i = 0; i < e->num_symbols; i++) {
        if (h - s_tail >= RING) {
            s_lost = s_lost + 1;
            continue;
        }
        s_ring[h & (RING - 1)] = e->received_symbols[i].val;
        h++;
    }
    s_head = h;
    if (e->flags.is_last) s_armed = rmt_receive(ch, s_rxbuf, sizeof(s_rxbuf), &s_rcfg) == ESP_OK;
    return false;
}

/* ------------------------------------------------------------- hearing */
static gu_dec_t s_dec;
static gu_rate_t s_rate;
static gu_line_t s_line;
static uint32_t s_badAtCapture;        /* the decoder's framing errors when this capture began */
static uint32_t s_badAtLine;           /* ... and when this line began: a line with one is dropped */
static bool s_mesh;
static gu_here_t s_here;               /* still there? (grove_uart_core.h) */
static bool s_stay;                    /* told of, not found (grove_uart_stay): its rate and its port are kept */
static bool s_out;                     /* ... and it is not plugged in now */
static uint32_t s_backAt;              /* ... its line high again since (0: low) */
static grove_uart_byte_fn s_byteFn;    /* each byte as it comes, too (grove_uart_bytes) */

void grove_uart_bytes(grove_uart_byte_fn fn) { s_byteFn = fn; }

static void hear_reset(void)
{
    s_rcfg.signal_range_max_ns = gu_idle_ns(s_baud);   /* from the next capture on */
    gu_dec_init(&s_dec, s_baud);
    gu_rate_reset(&s_rate);
    s_line.n = 0;
    s_badAtCapture = s_badAtLine = 0;
}

/* A capture's end: a rate that its framing errors and its shortest run point to is taken, and MIDI's on
 * its shortest run alone. */
static void capture_end(void)
{
    if (!s_stay) {
        uint32_t b = gu_rate_midi(&s_rate) ? GU_BAUD_MIDI : s_dec.bad != s_badAtCapture ? gu_rate_baud(&s_rate) : 0;
        if (b && b != s_baud) {
            s_baud = b;
            hear_reset();
            return;
        }
    }
    gu_rate_reset(&s_rate);
    s_badAtCapture = s_dec.bad;
}

static void heard_run(int level, uint32_t ticks, grove_uart_line_fn line)
{
    gu_rate_run(&s_rate, ticks);
    uint8_t b;
    if (gu_dec_run(&s_dec, level, ticks, &b)) {
        if (s_byteFn) s_byteFn(b);
        int n = gu_line_byte(&s_line, b);
        if (n) {
            if (s_dec.bad == s_badAtLine && gu_line_text(s_line.buf, n)) {
                int f, t;
                if (gu_mesh_split(s_line.buf, n, &f, &t)) s_mesh = true;
                if (line) line(s_line.buf, n);
            }
            s_badAtLine = s_dec.bad;
        }
    }
    if (!ticks) capture_end();
}

/* ------------------------------------------------------------- sending */
struct Msg {
    uint8_t b[GU_SEND_MAX];
    int n;
    uint8_t id;
};
static Msg s_q[QUEUE];
static int s_qn;                        /* waiting, s_q[0] the next (or the one going) */
static bool s_going;
static bool s_goingMsg;                 /* ... a message, not a stream's bytes */
static uint8_t s_st[STREAM];            /* a stream's bytes waiting: put and taken in loop() */
static uint32_t s_stIn, s_stOut;
static uint32_t s_doneAt;               /* the last message went (0: none yet) */
static rmt_symbol_word_t s_sym[GU_SEND_MAX * 5];   /* the one going: kept until it has gone */
static int s_sentN;                     /* a message has gone: its bytes (-1: none of it went), once */
static uint8_t s_sentId;

/* The bytes' transactions queued; how many of them (0: the channel took none). */
static int start(const uint8_t *b, int bytes)
{
    rmt_transmit_config_t cfg;
    memset(&cfg, 0, sizeof cfg);
    cfg.loop_count = 0;
    cfg.flags.eot_level = 1;               /* resting high between transactions and after */
    cfg.flags.queue_nonblocking = 1;
    int k = 0;
    for (int at = 0; at < bytes; at += PER_TX) {
        int k0 = k, end = at + PER_TX < bytes ? at + PER_TX : bytes;
        for (int i = at; i < end; i++) {
            gu_run_t r[10];
            int n = gu_byte_runs(b[i], s_baud, r);
            for (int j = 0; j + 1 < n; j += 2) {    /* a byte's runs are even: low first, high last */
                s_sym[k].level0 = r[j].level;
                s_sym[k].duration0 = r[j].ticks;
                s_sym[k].level1 = r[j + 1].level;
                s_sym[k].duration1 = r[j + 1].ticks;
                k++;
            }
        }
        if (rmt_transmit(s_tx, s_enc, &s_sym[k0], (size_t)(k - k0) * sizeof(rmt_symbol_word_t), &cfg) != ESP_OK) return at;
    }
    return bytes;
}

static int s_goingN;                    /* the bytes of the message going that the channel took */

static void pop(uint32_t now, int sent)
{
    s_doneAt = now ? now : 1;
    s_sentN = sent > 0 ? sent : -1;
    s_sentId = s_q[0].id;
    memmove(&s_q[0], &s_q[1], sizeof(Msg) * (size_t)(s_qn - 1));
    s_qn--;
}

static void send_tick(uint32_t now)
{
    if (s_going) {
        if (rmt_tx_wait_all_done(s_tx, 0) != ESP_OK) return;
        s_going = false;
        if (s_goingMsg) pop(now, s_goingN);
    }
    if (s_stIn != s_stOut) {                   /* a stream's bytes: what waits, at once */
        uint8_t b[STREAM_GO];
        int n = 0;
        while (n < STREAM_GO && s_stOut != s_stIn) b[n++] = s_st[s_stOut++ & (STREAM - 1)];
        s_goingMsg = false;
        s_going = start(b, n) > 0;
        return;
    }
    if (!s_qn || (s_doneAt && now - s_doneAt < GU_GAP_MS)) return;
    s_goingN = start(s_q[0].b, s_q[0].n);
    s_goingMsg = true;
    if (s_goingN > 0) s_going = true;
    else pop(now, 0);                          /* the channel refused it: it goes as not sent */
}

/* ------------------------------------------------------------- the API */
/* The open port's RX looked at again, its pull-down kept (gu_driven alone): still driven? */
static bool still_driven(void)
{
    gu_seen_t s;
    memset(&s, 0, sizeof s);
    bool d = gu_driven(&k_pins, s_rxpin, &s);
    gpio_set_drive_capability((gpio_num_t)s_rxpin, GPIO_DRIVE_CAP_DEFAULT);
    return d;
}

void grove_uart_close(void)
{
    if (s_rx) {
        rmt_disable(s_rx);
        rmt_del_channel(s_rx);
        s_rx = nullptr;
    }
    if (s_tx) {
        rmt_disable(s_tx);
        rmt_del_channel(s_tx);
        s_tx = nullptr;
    }
    if (s_enc) {
        rmt_del_encoder(s_enc);
        s_enc = nullptr;
    }
    if (s_rxpin >= 0) gpio_reset_pin((gpio_num_t)s_rxpin);
    if (s_txpin >= 0) gpio_reset_pin((gpio_num_t)s_txpin);
    s_rxpin = s_txpin = -1;
    s_armed = false;
    s_stay = s_out = false;
    s_qn = 0;
    s_stIn = s_stOut = 0;
    s_going = false;
}

/* The TX channel on tx at s_baud, resting high; od: open drain (the unit pulls the line up), the C5's
 * pull-down on it. Its level can be read either way. */
static bool tx_open(int tx, bool od)
{
    rmt_tx_channel_config_t tc;
    memset(&tc, 0, sizeof tc);
    tc.gpio_num = (gpio_num_t)tx;
    tc.clk_src = RMT_CLK_SRC_DEFAULT;          /* the NeoPixels' channel's too: one clock for the group */
    tc.resolution_hz = GU_TICK_HZ;
    tc.mem_block_symbols = 48;
    tc.trans_queue_depth = (GU_SEND_MAX + PER_TX - 1) / PER_TX + 1;
    tc.flags.init_level = 1;                   /* resting high from the start: no edge on the unit's RX */
    tc.flags.io_od_mode = od;
    tc.flags.io_loop_back = od;                /* its input too (grove_uart_tx_high) */
    rmt_copy_encoder_config_t ec;
    memset(&ec, 0, sizeof ec);
    if (rmt_new_tx_channel(&tc, &s_tx) != ESP_OK || rmt_new_copy_encoder(&ec, &s_enc) != ESP_OK ||
        rmt_enable(s_tx) != ESP_OK) {
        grove_uart_close();
        return false;
    }
    s_txpin = tx;
    if (od) {
        gpio_set_pull_mode((gpio_num_t)tx, GPIO_PULLDOWN_ONLY);
        gpio_input_enable((gpio_num_t)tx);
    }
    s_doneAt = 0;
    s_sentN = 0;
    return true;
}

bool grove_uart_open_tx(int tx, uint32_t baud, bool od)
{
    grove_uart_close();
    s_baud = baud ? baud : GU_BAUD_DEFAULT;
    return tx_open(tx, od);
}

bool grove_uart_open(int rx, int tx, uint32_t baud)
{
    grove_uart_close();
    s_baud = baud ? baud : GU_BAUD_DEFAULT;
    if (!tx_open(tx, false)) return false;

    rmt_rx_channel_config_t rc;
    memset(&rc, 0, sizeof rc);
    rc.gpio_num = (gpio_num_t)rx;
    rc.clk_src = RMT_CLK_SRC_DEFAULT;
    rc.resolution_hz = GU_TICK_HZ;
    rc.mem_block_symbols = 48;
    rmt_rx_event_callbacks_t cb;
    memset(&cb, 0, sizeof cb);
    cb.on_recv_done = on_rx;
    if (rmt_new_rx_channel(&rc, &s_rx) != ESP_OK || rmt_rx_register_event_callbacks(s_rx, &cb, nullptr) != ESP_OK ||
        rmt_enable(s_rx) != ESP_OK) {
        grove_uart_close();
        return false;
    }
    s_rxpin = rx;
    /* pulled down: pulled out, the line goes low and stays there (grove_uart_tick) */
    gpio_pullup_dis((gpio_num_t)rx);
    gpio_pulldown_en((gpio_num_t)rx);

    memset(&s_rcfg, 0, sizeof s_rcfg);
    s_rcfg.signal_range_min_ns = GLITCH_NS;
    s_rcfg.flags.en_partial_rx = 1;
    s_head = 0;
    s_tail = 0;
    s_lost = 0;
    hear_reset();
    s_mesh = false;
    gu_here_init(&s_here, millis());
    s_armed = rmt_receive(s_rx, s_rxbuf, sizeof(s_rxbuf), &s_rcfg) == ESP_OK;
    return true;
}

bool grove_uart_is_open(void) { return s_rx != nullptr; }
uint32_t grove_uart_baud(void) { return s_baud; }
bool grove_uart_tx_high(void) { return s_txpin >= 0 && ((REG_READ(GPIO_IN_REG) >> s_txpin) & 1u); }

void grove_uart_stay(void)
{
    if (!s_rx) return;
    s_stay = true;
    s_out = !((REG_READ(GPIO_IN_REG) >> s_rxpin) & 1u);   /* the C5's pull-down is on: high only with a unit there */
    s_backAt = 0;
}
bool grove_uart_out(void) { return s_out; }

void grove_uart_set_baud(uint32_t baud)
{
    for (int i = 0; i < GU_NBAUDS; i++) {
        if (k_gu_bauds[i] != baud) continue;
        if (baud != s_baud) {
            s_baud = baud;
            hear_reset();                       /* heard at the new rate from here on; sent at it too */
        }
        return;
    }
}
bool grove_uart_mesh(void) { return s_mesh; }

bool grove_uart_tick(uint32_t now, grove_uart_line_fn line)
{
    if (!s_rx) return false;
    if (!s_armed) s_armed = rmt_receive(s_rx, s_rxbuf, sizeof(s_rxbuf), &s_rcfg) == ESP_OK;

    /* what was heard */
    bool any = false;
    while (s_tail != s_head) {
        rmt_symbol_word_t w;
        w.val = s_ring[s_tail & (RING - 1)];
        s_tail = s_tail + 1;
        any = true;
        heard_run(w.level0, w.duration0, line);
        if (w.duration0) heard_run(w.level1, w.duration1, line);
    }

    /* still there? Pulled out, or quiet and no longer driven (an I2C unit's pull-up in its place).
     * The look keeps the line's pull-down, and on a line a TX drives it hears nothing: the TX holds
     * it up through each look, and the RMT drops anything under GLITCH_NS anyway. Not driven twice
     * running before it counts: a weak TX that only just passes the look stays */
    bool high = (REG_READ(GPIO_IN_REG) >> s_rxpin) & 1u;
    s_here.midi = s_baud == GU_BAUD_MIDI;
    int here = gu_here(&s_here, now, high, any, s_going);
    if (s_stay) {                              /* out, the port stays: what waits is no one's */
        if (!s_out) s_out = here == GU_GONE;
        else if (!high) s_backAt = 0;
        else if (!s_backAt) s_backAt = now ? now : 1;
        else if (now - s_backAt >= BACK_MS) s_out = false;
        if (s_out) s_stOut = s_stIn;
        else s_backAt = 0;
    } else {
        if (here == GU_GONE) return false;
        if (here == GU_LOOK && !still_driven() && !still_driven()) return false;
    }

    send_tick(now);
    return true;
}

/* Sending alone, for a port that only sends (a Unit Synth; the Laser TX's link: its white pin is not
 * connected, so grove_uart_tick's "still there" would close it). */
void grove_uart_send_tick(uint32_t now)
{
    if (s_tx) send_tick(now);
}

bool grove_uart_send(const uint8_t *p, int n, uint8_t id)
{
    if (!s_tx || n <= 0 || s_qn >= QUEUE) return false;
    if (n > GU_SEND_MAX) n = GU_SEND_MAX;
    Msg &m = s_q[s_qn++];
    memcpy(m.b, p, (size_t)n);
    m.n = n;
    m.id = id;
    return true;
}

int grove_uart_sent(uint8_t *id)
{
    int n = s_sentN;
    if (!n) return 0;
    s_sentN = 0;
    if (id) *id = s_sentId;
    return n;
}

bool grove_uart_stream(const uint8_t *p, int n)
{
    if (!s_tx || n <= 0 || (uint32_t)n > STREAM - (s_stIn - s_stOut)) return false;
    for (int i = 0; i < n; i++) s_st[s_stIn++ & (STREAM - 1)] = p[i];
    return true;
}

bool grove_uart_quiet(void) { return !s_going && s_stIn == s_stOut && !s_qn; }

void grove_uart_drain(uint32_t ms)
{
    for (uint32_t t0 = millis(); s_tx && millis() - t0 < ms; delay(1)) {
        send_tick(millis());
        if (!s_going && s_stIn == s_stOut) return;
    }
}
