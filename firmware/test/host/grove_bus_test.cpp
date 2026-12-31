// grove_bus_test - the C5's Grove port (sky-spy-c5/src/grove.cpp, compiled in whole) on a made-up bus
// (grove_stub/Wire.h): each unit plugged in alone, found by itself, named, read, and what it sends the
// S3 read back through the real link framing (link_proto.h) and the S3's own frame assembly
// (thermal_img.h).
//   Thermal (MLX90640): the datasheet's example part (its EEPROM, its RAM words) measuring a scene
//     with one hot pixel, subpage after subpage: frames of 32 x 24 about a second apart once the
//     camera has settled, the hot pixel the hottest, the readings the arithmetic's, the bus at
//     400 kHz; an MLX90641 named, never read; pulled out: noticed, its stream freed.
//   Thermal2: its ESP32's frames (a subpage each, (C + 64) x 128) merged into one picture, pixel for pixel;
//     seen while it boots: unknown, then told apart 3 s later. A chip nobody knows: asked 3 more times.
//   ToF (VL53L0X) and ToF4M (VL53L1X), both through Pololu's libraries, Sonic I2C (RCWL-9620, past
//     4500 mm no echo), Heart (MAX30100: named), NCIR (MLX90614, by its PEC; never sent 0xFF, its sleep
//     command), NCIR2, TMOS PIR, Weight I2C, KMeterISO; a reading as before sent again only every
//     SAME_MS; a unit on the Seeed wiring; units behind a PaHub, each channel on its own.
//   A serial unit (grove_uart.h stood in for, its still-there logic grove_uart_core.h's own on the
//     lines as they are): a UnitV2 switched to a function as the S3 asks, its findings sent on as the
//     S3's compact line (unitv2_core.h), at most every CAM_MS; pulled out.
//   MIDI (midi_core.h): M5Stack's Unit Synth told by its wiring (yellow pulled up, white loose; asked
//     twice, no I2C ever on it), set up 0.5 s after it gets power, played, pulled out, swapped with an
//     I2C unit and a serial one, ten minutes beside every kind of noise; its Unit MIDI (a serial unit
//     on white at 31250 baud), sent nothing until it sends a note, then named, passed on (THRU), what
//     is played said to the S3; both told of by the port's mode. What reaches the synthesizer is read
//     by a SAM2695 that keeps what sounds and what is set, as its datasheet says.
//   TVOC (SGP30): named by its feature set (Sensirion's check), asked again when an answer is spoilt or
//     late, named later when it starts slowly, read once a second. Its 15 s after each IAQ init no
//     reading but the seconds until one (its start; set up again after a minute of 400 / 0, in clean
//     air or reset by a dip in its supply; its clock a little slow; behind a PaHub), the S3's side of
//     it (grove_warm_core.h) fed those lines as they come: WARMING UP from the first to its reading.
//   Swaps, every way round: empty, TVOC, the Unit C6L, ENV's SHT30, a PaHub's channel; the C6L out
//     and back (a restart); a chip holding SDA low as it goes in, or mid-read, on either wiring.
//   An empty port (grove_uart_core.h's gu_probe on the lines modelled here: the pins' outputs left
//     with Wire and the RMT as IDF leaves them, noise on them): the field log reproduced with the
//     look as it was (none, then a serial unit found and gone every 1.5 s); as it is, "none" for 10
//     minutes on every kind of noise, after a TVOC unit or a C6L went, with its output left with
//     Wire, with looks noise reads through. The TVOC unit taken for a serial one as it was (at once
//     on a port Wire had, at the first look for more when plugged in from the start), named as it
//     is; the C6L found on a port Wire had, its evidence on the console, quiet 10 minutes without a
//     flap, swapped for the TVOC unit (noticed; blind to it with its output left with Wire).
// Every SENSOR line is checked to be JSON by Python afterwards.
#include "glass_preview.h"
#include "../../sky-spy-c5/src/grove.cpp"   // its statics, so each case starts clean

#include <algorithm>
#include <string>
#include <vector>

#include "grove_warm_core.h"
#include "mlx90640_core.h"

uint32_t g_ms = 1000, g_us;
HostPort Serial, Serial0;
TwoWire Wire;

// A transfer takes the bus's time, as on the C5: its bytes and the address, 9 clocks each at the
// bus's rate (a driver that waits on a chip by reading it again, as Pololu's do, sees time pass).
static void bus_time(int bytes)
{
    uint32_t hz = Wire.hz ? Wire.hz : 100000;
    delayMicroseconds((uint32_t)((uint64_t)(bytes + 1) * 9 * 1000000 / hz));
}

static int g_fail, g_checks;
#define CHECK(c, ...)                                                                                                  \
    do {                                                                                                               \
        g_checks++;                                                                                                    \
        if (!(c)) {                                                                                                    \
            g_fail++;                                                                                                  \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

// ------------------------------------------------------------------ the bus

static std::vector<FakeChip *> g_chips;
static uint8_t g_hubMask;          // the PaHub's channels on
static bool g_hub;

static FakeChip *at(uint8_t a)
{
    if (!Wire.on) return nullptr;
    for (FakeChip *c : g_chips) {
        if (c->addr != a || c->sda != Wire.sda || !c->here()) continue;
        if (c->hubCh >= 0 && !(g_hub && (g_hubMask >> c->hubCh & 1))) continue;
        return c;
    }
    return nullptr;
}

// A chip holding its SDA low holds one of the C5's two lines low whichever wiring it uses: no transfer
// gets through. What Wire says then: g_heldErr 5, its 25 ms timeout run out; 2, at once, as if no one
// answered (the controller's arbitration lost, reported as a NACK).
static int g_heldErr = 5;
static bool held(void)
{
    for (FakeChip *c : g_chips)
        if (c->hold > 0) return true;
    return false;
}
static uint8_t held_err(void)
{
    if (g_heldErr == 5) delay(25);
    return (uint8_t)g_heldErr;
}

static void wire_pins(int sda, int scl, bool on);   // the lines (below): Wire's on them, or let go
bool TwoWire::begin(int s, int c, uint32_t f)
{
    on = true;
    sda = s;
    scl = c;
    hz = f;
    wire_pins(s, c, true);
    return true;
}
void TwoWire::end()
{
    if (on) wire_pins(sda, scl, false);
    on = false;
}
bool TwoWire::setClock(uint32_t f)
{
    hz = f;
    return true;
}
void TwoWire::beginTransmission(uint8_t a)
{
    txa = a;
    ntx = 0;
}
size_t TwoWire::write(uint8_t b)
{
    if (ntx < (int)sizeof tx) tx[ntx++] = b;
    return 1;
}
size_t TwoWire::write(const uint8_t *b, size_t n)
{
    for (size_t i = 0; i < n; i++) write(b[i]);
    return n;
}
uint8_t TwoWire::endTransmission(bool stop)
{
    transfers++;
    bus_time(ntx);
    if (held()) return held_err();
    if (txa == 0 && Wire.on) {                      // a general call: every chip on the lines sees SDA low
        for (FakeChip *g : g_chips)
            if (g->sda == Wire.sda && (g->hubCh < 0 || (g_hub && (g_hubMask >> g->hubCh & 1)))) g->general_call();
        return 2;
    }
    FakeChip *c = at(txa);
    if (!c) return 2;   // address NACK
    if (ntx && !c->write(tx, ntx, stop)) return 3;
    return 0;
}
size_t TwoWire::requestFrom(uint8_t a, size_t n, bool)
{
    transfers++;
    bus_time((int)n);
    nrx = irx = 0;
    if (held()) {
        held_err();
        return 0;
    }
    FakeChip *c = at(a);
    if (!c || n > 128) return 0;   // Wire's 128-byte buffer
    nrx = c->read(rx, (int)n);
    return (size_t)nrx;
}
int TwoWire::read() { return irx < nrx ? rx[irx++] : -1; }
int TwoWire::available() { return nrx - irx; }

// ------------------------------------------------------------------ a serial unit

// The RMT port as grove.cpp sees it (grove_uart.h): a unit whose TX rests high on one of the lines
// (rx; -1: none on the port), the lines it sends, heard on the next pass, and what the C5 sent it.
// Whether one is there is grove_uart_core.h's own gu_probe, and whether it is still there its own
// gu_here and gu_driven, all on the lines as modelled below (the C5's pulls, its looks, where each
// pin's output comes from, noise): high while a TX drives the RX line or an I2C unit's pull-ups hold
// it; an edge on it is heard (the RMT makes a capture of it).
//
// What only listens (M5Stack's Unit Synth) has the TX alone, open drain when the unit pulls its input up.
// A stream (grove_uart_stream) goes out at the rate it is open at, ten bits a byte, and is heard by the
// synthesizer (Sam2695) when one is on the line. unitBaud: the rate the unit talks at, when it is not the
// one the C5 listens at: what it sends then tells the rate and is not heard (grove_uart.cpp capture_end).
struct FakeSerial {
    bool mesh = false;
    int rx = -1;
    bool open = false;
    int pin = -1;                   // the C5's RX while open
    int tx = -1;                    // ... and its TX
    bool stay = false, gone = false;   // told of (grove_uart_stay), and out
    uint32_t backAt = 0;
    uint32_t unitBaud = 0;
    std::vector<uint8_t> st;        // the stream's bytes not gone yet
    int stN = 0;                    // ... and how many have
    uint32_t stUs = 0;              // ... gone up to then
    bool wasHigh = false;
    gu_here_t here;
    int looks = 0;                  // the looks at whether it is driven
    uint32_t baud = 0;
    std::vector<std::string> out;   // its lines, for the C5 to hear
    std::vector<std::string> got;   // what the C5 sent it
    std::vector<uint8_t> bytes;     // bytes it sends that are not lines (a PM2.5 unit's frames)
    int sent = 0;                   // a message gone, its length, for grove_uart_sent
    uint8_t id = 0;
};
static FakeSerial g_ser;

// M5Stack's synthesizer, the SAM2695 of the Unit Synth and the Unit MIDI, as far as the Recon uses it: what
// sounds and what is set, from the bytes on its MIDI input. Deaf for 500 ms after it gets power (early counts
// what came then). As it powers up: volume full, piano everywhere, the reverb on, 64 of every channel into it.
struct Sam2695 {
    bool there = false;
    uint32_t from = 0;
    int early = 0, notes = 0;
    midi_rx_t rx = {};
    uint8_t on[16][128] = {};
    uint8_t prog[16] = {}, send[16];
    int vol = 127, rev = 4;
    std::vector<std::vector<uint8_t>> m;   // every message, whole
    Sam2695() { memset(send, 64, sizeof send); }
    void hear(uint8_t c)
    {
        uint8_t b[MIDI_MSG_MAX];
        if (!there) return;
        if (g_ms - from < 500) {
            early++;
            return;
        }
        int n = midi_byte(&rx, c, b);
        if (!n) return;
        m.emplace_back(b, b + n);
        const int ch = b[0] & 15;
        switch (b[0] & 0xF0) {
        case 0x90: case 0x80:
            on[ch][b[1]] = (b[0] & 0x10) ? b[2] : 0;
            if ((b[0] & 0x10) && b[2]) notes++;
            break;
        case 0xC0: prog[ch] = b[1]; break;
        case 0xB0:
            if (b[1] == 120 || b[1] == 123) memset(on[ch], 0, 128);
            if (b[1] == 80) rev = b[2];
            if (b[1] == 91) send[ch] = b[2];
            break;
        case 0xF0:
            if (n == 8 && b[1] == 0x7F && b[3] == 4 && b[4] == 1) vol = b[6];
            break;
        default: break;
        }
    }
    int sounding(void) const
    {
        int n = 0;
        for (auto &c : on)
            for (uint8_t v : c) n += v != 0;
        return n;
    }
};
static Sam2695 g_sam;
static bool g_synth;             // the Unit Synth on the port: yellow on its 2.2 kOhm, white loose

// The stream's bytes that have gone by now.
static void st_tick(void)
{
    const uint32_t us = micros(), per = 10000000u / (g_ser.baud ? g_ser.baud : GU_BAUD_DEFAULT);
    if (g_ser.st.empty()) g_ser.stUs = us;
    while (!g_ser.st.empty() && us - g_ser.stUs >= per) {
        g_sam.hear(g_ser.st.front());
        g_ser.stN++;
        g_ser.st.erase(g_ser.st.begin());
        g_ser.stUs += per;
    }
}

static const gu_pins_t *pins(void);     // the C5's pins as gu_probe works them, on the lines below
static int probe_now(int a, int b, gu_seen_t *seen) { return gu_probe(pins(), a, b, seen); }
static int (*g_probe)(int, int, gu_seen_t *) = probe_now;   // the look grove.cpp runs: grove_uart.cpp's, or the one before
int grove_uart_probe(int rx_a, int rx_b, gu_seen_t seen[2]) { return g_probe(rx_a, rx_b, seen); }
bool grove_uart_synth(int y, int w, gu_synth_t *seen) { return gu_synth(pins(), y, w, seen); }
bool grove_uart_floats(int pin) { return gu_floats(pins(), pin); }
static void ser_pins(int rx, int tx, bool open, bool od = false);   // the lines (below): the RMT's on them, or let go
bool grove_uart_open_tx(int tx, uint32_t baud, bool od)
{
    grove_uart_close();
    g_ser.tx = tx;
    g_ser.baud = baud ? baud : GU_BAUD_DEFAULT;
    ser_pins(-1, tx, true, od);
    return true;
}
bool grove_uart_open(int rx, int tx, uint32_t baud)
{
    grove_uart_close();
    g_ser.open = true;
    g_ser.pin = rx;
    g_ser.tx = tx;
    g_ser.wasHigh = true;
    gu_here_init(&g_ser.here, millis());
    g_ser.baud = baud ? baud : GU_BAUD_DEFAULT;
    ser_pins(rx, tx, true);
    return true;
}
void grove_uart_close(void)
{
    if (g_ser.tx >= 0) ser_pins(g_ser.pin, g_ser.tx, false);
    g_ser.mesh = g_ser.open = g_ser.stay = g_ser.gone = false;
    g_ser.pin = g_ser.tx = -1;
    g_ser.st.clear();
}
bool grove_uart_is_open(void) { return g_ser.open; }
uint32_t grove_uart_baud(void) { return g_ser.baud; }
void grove_uart_set_baud(uint32_t b)
{
    for (int i = 0; i < GU_NBAUDS; i++)
        if (k_gu_bauds[i] == b) g_ser.baud = b;
}
bool grove_uart_mesh(void) { return g_ser.mesh; }
static grove_uart_byte_fn g_byteFn;
void grove_uart_bytes(grove_uart_byte_fn fn) { g_byteFn = fn; }
int digitalRead(uint8_t p);
static bool still_driven(void)   // grove_uart.cpp's: gu_driven on the open port's RX, its pull-down kept
{
    gu_seen_t s;
    memset(&s, 0, sizeof s);
    return gu_driven(pins(), g_ser.pin, &s);
}
void grove_uart_stay(void)
{
    g_ser.stay = true;
    g_ser.gone = digitalRead((uint8_t)g_ser.pin) == 0;
    g_ser.backAt = 0;
}
bool grove_uart_out(void) { return g_ser.gone; }
bool grove_uart_tx_high(void) { return g_ser.tx >= 0 && digitalRead((uint8_t)g_ser.tx) == 1; }
bool grove_uart_stream(const uint8_t *p, int n)
{
    if (g_ser.tx < 0 || n <= 0 || (size_t)n > 512 - g_ser.st.size()) return false;
    st_tick();
    g_ser.st.insert(g_ser.st.end(), p, p + n);
    return true;
}
bool grove_uart_quiet(void) { return g_ser.st.empty() && !g_ser.sent; }
void grove_uart_drain(uint32_t ms)
{
    for (uint32_t t0 = g_ms; g_ms - t0 < ms && !g_ser.st.empty(); delay(1)) st_tick();
}
bool grove_uart_tick(uint32_t now, grove_uart_line_fn line)
{
    if (!g_ser.open) return false;
    st_tick();
    bool driven = g_ser.rx == g_ser.pin, high = digitalRead((uint8_t)g_ser.pin) == 1;
    bool heard = (driven && (!g_ser.out.empty() || !g_ser.bytes.empty())) || high != g_ser.wasHigh;
    g_ser.wasHigh = high;
    g_ser.here.midi = g_ser.baud == GU_BAUD_MIDI;
    int h = gu_here(&g_ser.here, now, high, heard, !g_ser.st.empty());
    if (g_ser.stay) {                // as grove_uart.cpp's: out, the port stays, and what waits is no one's
        if (!g_ser.gone) g_ser.gone = h == GU_GONE;
        else if (!high) g_ser.backAt = 0;
        else if (!g_ser.backAt) g_ser.backAt = now;
        else if (now - g_ser.backAt >= 50) g_ser.gone = false;
        if (g_ser.gone) g_ser.st.clear();
        else g_ser.backAt = 0;
    } else {
        if (h == GU_GONE) return false;
        if (h == GU_LOOK) {
            g_ser.looks++;
            if (!still_driven() && !still_driven()) return false;
        }
    }
    if (!driven) return true;
    if (!g_ser.bytes.empty() && g_ser.unitBaud && g_ser.unitBaud != g_ser.baud) {   // at a rate the C5 does not listen at
        for (size_t i = 0; i < g_ser.bytes.size(); i++)
            if (g_byteFn) g_byteFn((uint8_t)(0xE0 ^ g_ser.bytes[i] << 1));            // ... heard as rubbish
        g_ser.bytes.clear();
        if (!g_ser.stay) g_ser.baud = g_ser.unitBaud;                                // ... that tells it
        return true;
    }
    std::vector<uint8_t> by;
    by.swap(g_ser.bytes);
    for (uint8_t b : by)
        if (g_byteFn) g_byteFn(b);
    std::vector<std::string> o;
    o.swap(g_ser.out);
    for (auto &l : o) {
        int f, t;
        if (gu_mesh_split(l.c_str(), (int)l.size(), &f, &t)) g_ser.mesh = true;
        line(l.c_str(), (int)l.size());
    }
    return true;
}
bool grove_uart_send(const uint8_t *p, int n, uint8_t id)
{
    if (!g_ser.open || g_ser.sent || n <= 0 || n > GU_SEND_MAX) return false;
    g_ser.got.emplace_back((const char *)p, (size_t)n);
    g_ser.sent = n;
    g_ser.id = id;
    return true;
}
void grove_uart_send_tick(uint32_t) { st_tick(); }
int grove_uart_sent(uint8_t *id)
{
    int n = g_ser.sent;
    *id = g_ser.id;
    g_ser.sent = 0;
    return n;
}

// ------------------------------------------------------------------ the lines

// GPIO8 (yellow) and GPIO9 (white) as the C5 reads them: its own output low wins; then a chip holding
// its SDA low; then a serial unit's TX resting high; then an I2C unit's pull-ups (any chip plugged in,
// or g_pullups: a unit whose chip does not answer yet), or the Unit Synth's on its MIDI input (yellow
// alone); then the C5's own pull-up; then its pull-down
// (low, but for a spike strong enough to beat it); else, with nothing holding the line, noise on it
// or what the last pull or drive left on it. A rise the C5 makes on one line is a clock to a chip
// holding the other.
// Where each pin's output comes from, as on the C5 (grove_uart_core.h): the GPIO's own (GPIO_OUT,
// GPIO_ENABLE) until a peripheral takes it (Wire.begin both lines, grove_uart_open the TX for the
// RMT) or an output is made of it; made an input or let go it stays the peripheral's, and only the
// look's own() gives it back. A look turns the output on: the GPIO's own drives low, weakly (a TX
// resting high holds the line up against it, nothing else does); a peripheral's drives that
// peripheral's idle level, high, and reads it back.
enum { SRC_GPIO, SRC_PERIPH };
struct PinState {
    uint8_t mode = INPUT;
    uint8_t out = HIGH;
    uint8_t src = SRC_GPIO;   // where its output comes from
    uint8_t charge = LOW;     // what the last pull or drive left on the line
};
static PinState g_pin[2];
static bool g_pullups;
static int g_laser = -1;      // a Laser RX on white: 1 its beam received (its output high), 0 broken; -1 none
static PinState *pin_of(uint8_t p) { return p == 8 ? &g_pin[0] : p == 9 ? &g_pin[1] : nullptr; }
static bool unit_pullups(void) { return g_pullups || !g_chips.empty(); }

// Noise on a line nothing holds (the port empty), by the microsecond, each kind from a seed:
//   NOISE_DRIFT   a line with no pull hovering at the threshold: high or low at random, a new level
//                 every 1 to 64 us; the C5's pull-down holds it low
//   NOISE_SPIKES  a spike 1 to 3 us wide somewhere in every 500 us; one in 40 strong enough to beat
//                 the C5's pull-down (none beats its drive)
//   NOISE_HUM     mains picked up on a lead left in the port: high 10 ms of every 20; not under the
//                 pull-down
enum { NOISE_NONE, NOISE_DRIFT, NOISE_SPIKES, NOISE_HUM, NOISE_KINDS };
static const char *const k_noise[] = { "quiet", "drift", "spikes", "hum" };
static int g_noise;
static uint32_t g_noiseSeed;
static uint32_t mix3(uint32_t a, uint32_t b, uint32_t c)
{
    uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u ^ (c + 0x165667B1u) * 0xC2B2AE3Du;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    h *= 0x297A2D39u;
    h ^= h >> 15;
    return h;
}
// Noise holding line p high now, nothing else holding it (pulled: the C5's pull-down is on).
static bool noise_high(uint8_t p, bool pulled)
{
    uint64_t t = (uint64_t)g_ms * 1000u + g_us;
    switch (g_noise) {
    case NOISE_DRIFT: {
        if (pulled) return false;
        uint32_t d = 1u + (mix3(g_noiseSeed, p, (uint32_t)(t >> 6)) & 63u);
        return (mix3(g_noiseSeed + 1, p, (uint32_t)(t / d)) & 1u) != 0;
    }
    case NOISE_SPIKES: {
        uint32_t h = mix3(g_noiseSeed, p, (uint32_t)(t / 500)), at = h % 500, w = 1 + (h >> 9) % 3, in = (uint32_t)(t % 500);
        if (in < at || in >= at + w) return false;
        return !pulled || (h >> 12) % 40 == 0;
    }
    case NOISE_HUM:
        return !pulled && (t / 10000) % 2 == 1;
    default:
        return false;
    }
}

void pinMode(uint8_t p, uint8_t mode)
{
    PinState *s = pin_of(p);
    if (!s) return;
    s->mode = mode;
    if (mode & 0x02) s->src = SRC_GPIO;           // made an output: the GPIO's own again (gpio_output_enable)
    if (mode & PULLUP) s->charge = HIGH;
    else if (mode & PULLDOWN) s->charge = LOW;
}
void digitalWrite(uint8_t p, uint8_t v)
{
    PinState *s = pin_of(p);
    if (!s) return;
    bool rise = (s->mode & 0x02) && !s->out && v;
    s->out = v ? HIGH : LOW;
    if (!rise || digitalRead(p) != HIGH) return;
    for (FakeChip *c : g_chips)
        if (c->hold > 0 && c->sda != p) c->hold--;
}
int digitalRead(uint8_t p)
{
    PinState *s = pin_of(p);
    if (!s) return LOW;
    bool out = (s->mode & 0x02) != 0;
    if (out && !s->out) return LOW;
    for (FakeChip *c : g_chips)
        if (c->hold > 0 && c->sda == p) return LOW;
    if (p == 9 && g_laser >= 0) return g_laser ? HIGH : LOW;
    if (g_ser.rx == p || unit_pullups() || (g_synth && p == 8)) return HIGH;
    if (out && !(s->mode & OPEN_DRAIN)) return HIGH;
    if (s->mode & PULLUP) return HIGH;
    bool down = (s->mode & PULLDOWN) != 0;
    if (noise_high(p, down)) return HIGH;
    return down ? LOW : s->charge;
}

// Wire on its two lines (the I2C controller's outputs, open drain, its pull-ups on), or let go (as
// IDF leaves them: the pull-ups still on, the outputs off and still the controller's).
static void wire_pins(int sda, int scl, bool)
{
    for (int p : { sda, scl }) {
        PinState *s = pin_of((uint8_t)p);
        if (!s) continue;
        s->mode = INPUT_PULLUP;
        s->src = SRC_PERIPH;
        s->charge = HIGH;
    }
}
// The port opened for a serial unit (its RX pulled down, its TX the RMT's, resting high), or closed
// (both pins reset: pulled up, the TX's output still the RMT's). rx -1: the TX alone; od: open drain, the
// C5's pull-down on it (resting, nothing here drives it).
static void ser_pins(int rx, int tx, bool open, bool od)
{
    PinState *r = rx < 0 ? nullptr : pin_of((uint8_t)rx), *t = pin_of((uint8_t)tx);
    if (open) {
        if (r) {
            r->mode = INPUT_PULLDOWN;
            r->charge = LOW;
        }
        t->mode = od ? INPUT_PULLDOWN : OUTPUT;
        t->out = HIGH;
        t->src = SRC_PERIPH;
        t->charge = od ? LOW : HIGH;
        return;
    }
    for (PinState *s : { r, t }) {
        if (!s) continue;
        s->mode = INPUT_PULLUP;
        s->charge = HIGH;
    }
}

// The pins as gu_probe works them (grove_uart.cpp's pin_* on the C5). g_ownBroken: the C5 before
// this fix, the output never taken back from the peripheral that had it.
static bool g_ownBroken;
static bool g_looksFooled;   // every look reads the line as it lies (its drive no match for what is on it): the
                             // pull-down's test alone between noise and a serial unit
static int g_looks;          // looks taken, every line
static bool p_own(void *, int pin)
{
    if (!g_ownBroken) pin_of((uint8_t)pin)->src = SRC_GPIO;
    return true;
}
static int p_look(void *, int pin)
{
    PinState *s = pin_of((uint8_t)pin);
    g_looks++;
    for (FakeChip *c : g_chips)
        if (c->hold > 0 && c->sda == pin) return s->charge = LOW;
    if (s->src != SRC_GPIO) return s->charge = HIGH;   // the peripheral's idle level, driven and read back
    if (g_ser.rx == pin) return HIGH;                  // a TX resting high holds it up against the weak low
    if (g_looksFooled) return digitalRead((uint8_t)pin);
    return s->charge = LOW;                            // pull-ups, noise, what a pull left: all give way
}
static uint32_t p_rise(void *, int pin)   // the C5's pull-up alone on a short lead: 1.4 us; with a kOhm beside it, a tenth
{
    if (g_ser.rx == pin) return GU_RISE_MAX;
    return unit_pullups() || (g_synth && pin == 8) ? 200 : 1400;
}
static void p_pull(void *, int pin, int how)
{
    pinMode((uint8_t)pin, how == GU_PULL_DOWN ? INPUT_PULLDOWN : how == GU_PULL_UP ? INPUT_PULLUP : INPUT);
}
static int p_level(void *, int pin)
{
    delayMicroseconds(1);   // a read takes about that on the C5, its clock read with it
    return digitalRead((uint8_t)pin);
}
static uint32_t p_us(void *) { return micros(); }
static void p_wait(void *, uint32_t us) { delayMicroseconds(us); }
static void p_let_go(void *, int pin) { pinMode((uint8_t)pin, INPUT_PULLUP); }
static const gu_pins_t k_pins = { nullptr, p_own, p_look, p_rise, p_pull, p_level, p_us, p_wait, p_let_go };
static const gu_pins_t *pins(void) { return &k_pins; }

// The look as it was before this fix (dev 421021d0): the looks alone, no held up, and (with
// g_ownBroken) the pin's output never taken back.
static int probe_before(int a, int b, gu_seen_t *seen)
{
    const int pin[2] = { a, b };
    memset(seen, 0, 2 * sizeof(gu_seen_t));
    for (int i = 0; i < 2; i++) {
        seen[i].tried = true;
        p_pull(nullptr, pin[i], GU_PULL_NONE);
        bool yes = gu_driven(pins(), pin[i], &seen[i]);
        p_let_go(nullptr, pin[i]);
        if (yes) return pin[i];
    }
    return -1;
}

// ------------------------------------------------------------------ the chips

// 8-bit registers in a file: a write's first byte points, the rest are stored from there on.
struct Reg8 : FakeChip {
    uint8_t r[256] = {};
    uint8_t p = 0;
    bool write(const uint8_t *b, int n, bool) override
    {
        p = b[0];
        for (int i = 1; i < n; i++) wr(p++, b[i]);
        return true;
    }
    int read(uint8_t *b, int n) override
    {
        for (int i = 0; i < n; i++) b[i] = rd(p++);
        return n;
    }
    virtual void wr(uint8_t reg, uint8_t v) { r[reg] = v; }
    virtual uint8_t rd(uint8_t reg) { return r[reg]; }
};

// 16-bit registers (VL53L1X)
struct Reg16 : FakeChip {
    uint8_t r[65536] = {};
    uint16_t p = 0;
    bool write(const uint8_t *b, int n, bool) override
    {
        if (n < 2) return true;
        p = (uint16_t)(b[0] << 8 | b[1]);
        for (int i = 2; i < n; i++) wr(p++, b[i]);
        return true;
    }
    int read(uint8_t *b, int n) override
    {
        for (int i = 0; i < n; i++) b[i] = rd(p++);
        return n;
    }
    virtual void wr(uint16_t reg, uint8_t v) { r[reg] = v; }
    virtual uint8_t rd(uint16_t reg) { return r[reg]; }
};

// The MLX90640 of the datasheet's example (its EEPROM; its RAM's aux words), chess pattern, looking
// at a scene: each pixel's raw word is the one its own calibration turns into the scene's temperature
// there (found by bisection through mlx90640_core itself, at the C5's emissivity and reflected
// temperature). A raw word alone is no temperature: with this EEPROM the same word reads 87 C in one
// place and 186 C in a corner. A subpage lands every period of its refresh (control register 0x800D
// bits 9:7, 2 a second as it powers up; written, from the next one on): its pattern's pixels written,
// its flag (status bit 3) up. It is kept to the microsecond and brought up to date at every transfer,
// so one can land while a subpage is being read, as on the camera. slowUs: each transfer that much
// longer (a bus or driver that drags); reset(): its supply dipped, its refresh its EEPROM's again.
static const uint16_t k_ee_example[48] = {
    0x4210, 0xFFBB, 0x0202, 0xF202, 0xF2F2, 0xE2E2, 0xD1E1, 0xB1D1, 0xF10F, 0xF00F, 0xE0EF, 0xE0EF, 0xE1E1, 0xF3F2, 0xF404, 0xE504,
    0x79A6, 0x2F44, 0xFFDD, 0x2210, 0x3333, 0x2233, 0xEF01, 0x9ACC, 0xEEDC, 0x10FF, 0x2221, 0x3333, 0x2333, 0x0112, 0xEEFF, 0xBBDD,
    0x18EF, 0x2FF1, 0x5952, 0x9D68, 0x5454, 0x0994, 0x6956, 0x5354, 0x2363, 0xE446, 0xFBB5, 0x044B, 0xF020, 0x9797, 0x9797, 0x2889,
};
struct FakeMlx : FakeChip {
    uint16_t ee[MLX_EE_WORDS], ram[MLX_RAM_WORDS], status = 0, ctrl = 0x1901;
    uint16_t p = 0;
    int hot = 5 * 32 + 20;                 // the hot pixel: row 6, column 21 as the datasheet counts
    float cold = 25.0f, warm = 60.0f;      // the scene: everything at cold, the hot pixel at warm
    int16_t scene[MLX_PIX];
    uint64_t nextUs = 0;                   // when the next subpage lands
    uint32_t subpages = 0, slowUs = 0, rateWrites = 0;
    bool mlx90641 = false;
    FakeMlx()
    {
        addr = 0x33;
        memset(ee, 0, sizeof ee);
        for (int i = 0; i < 48; i++) ee[0x10 + i] = k_ee_example[i];
        for (int i = 0; i < MLX_PIX; i++) ee[0x40 + i] = 0x08A0;
        memset(ram, 0, sizeof ram);
        aux();
        look_at();
    }
    void aux()
    {
        ram[0x300] = 0x4BF2;
        ram[0x308] = 0xFFCA;
        ram[0x328] = 0xFFC8;
        ram[0x30A] = 0x1881;
        ram[0x320] = 0x06AF;
        ram[0x32A] = 0xCCC5;
    }
    void look_at()   // each pixel's raw word for the scene
    {
        static mlx_params_t p;
        static uint16_t fr[MLX_FRAME_WORDS];
        static float t[MLX_PIX];
        mlx_extract(ee, &p);
        memcpy(fr, ram, sizeof ram);
        fr[MLX_FRAME_CTRL] = ctrl;
        for (int sub = 0; sub < 2; sub++) {
            fr[MLX_FRAME_SUB] = (uint16_t)sub;
            mlx_frame_t f;
            mlx_frame_begin(fr, &p, MLX_EMS, MLX_TR, &f);
            for (int i = 0; i < MLX_PIX; i++) {
                if (((((i / 32) & 1) ^ (i & 1))) != sub) continue;
                float want = i == hot ? warm : cold;
                int lo = -30000, hi = 30000;
                while (hi - lo > 1) {
                    int mid = (lo + hi) / 2;
                    fr[i] = (uint16_t)(int16_t)mid;
                    mlx_frame_pixels(fr, &p, &f, t, i, i + 1);
                    if (t[i] != t[i] || t[i] < want) lo = mid;
                    else hi = mid;
                }
                scene[i] = (int16_t)hi;
            }
        }
    }
    uint32_t period_us() const { return 2000000u >> ((ctrl >> 7) & 7); }
    int code() const { return (ctrl >> 7) & 7; }
    void tick()   // the camera measuring: the subpages that have landed by now
    {
        uint64_t now = (uint64_t)g_ms * 1000u + g_us;
        if (!nextUs) nextUs = now + period_us();
        while (now >= nextUs) {
            int sub = (int)(subpages++ & 1);
            for (int i = 0; i < MLX_PIX; i++)
                if ((((i / 32) & 1) ^ (i & 1)) == sub) ram[i] = (uint16_t)scene[i];
            aux();
            status = (uint16_t)((status & 0x0030) | 0x0008 | sub);
            nextUs += period_us();
        }
    }
    void reset()
    {
        ctrl = 0x1901;
        status = 0;
    }
    uint16_t word(uint16_t a)
    {
        if (a >= 0x2400 && a < 0x2400 + MLX_EE_WORDS) return (uint16_t)(ee[a - 0x2400] | (a == 0x240A && mlx90641 ? 0x0040 : 0));
        if (a >= 0x0400 && a < 0x0400 + MLX_RAM_WORDS) return ram[a - 0x0400];
        if (a == 0x8000) return status;
        if (a == 0x800D) return ctrl;
        return 0;
    }
    bool write(const uint8_t *b, int n, bool) override
    {
        if (n < 2) return false;
        tick();
        p = (uint16_t)(b[0] << 8 | b[1]);
        if (n == 4 && p == 0x8000) status = (uint16_t)((status & 0x0007) | ((b[2] << 8 | b[3]) & 0x0030));   /* bit 3 (new data) written 0 */
        if (n == 4 && p == 0x800D) {
            ctrl = (uint16_t)(b[2] << 8 | b[3]);
            rateWrites++;
        }
        return true;
    }
    int read(uint8_t *b, int n) override
    {
        delayMicroseconds(slowUs);
        tick();
        for (int i = 0; i + 1 < n; i += 2) {
            uint16_t w = word(p++);
            b[i] = (uint8_t)(w >> 8);
            b[i + 1] = (uint8_t)w;
        }
        return n;
    }
};

// M5Stack's Thermal2, as its own firmware (M5Unit-Thermal2-Internal-FW) behaves: a subpage made at its
// refresh (0x0B: 2000 >> rate ms apart, the two after a change let go), the newest one put out (0x6E
// bit 0 set, subpages alternating) once the last one was read through to the end with auto refresh on
// (0x0A bit 2), or once 0x6E is written 0; its pointer kept from read to read. Its settings it keeps in
// its flash: every write to them counted.
struct FakeThermal2 : FakeChip {
    uint8_t img[0x380] = {};               // the register image from 0x00; the frame from 0x6E
    uint16_t p = 0;
    uint32_t frames = 0, bootAt = 0;       // its ESP32 answers before it has booted, with nothing
    uint32_t setWrites = 0;                // writes to its settings (0x08-0x3F)
    uint64_t nextUs = 0;                   // the sensor's next subpage
    uint8_t rate = 0xFF;                   // the refresh the sensor runs at
    bool made = false;                     // a subpage made since the last put out
    bool asked = false, done = true;       // 0x6E written 0; the last read through to the end
    int sub = 0;
    float step = 0;                        // the scene moving: degrees added each subpage
    bool noAuto = false;                   // its auto refresh not taken (frames only when asked for)
    int failReads = 0;                     // transfers of the pixels not answered
    float temp(int x, int y) const { return 20.0f + x * 0.5f + y * 0.1f + (x == 20 && y == 5 ? 30.0f : 0.0f) + step * frames; }
    FakeThermal2()
    {
        addr = 0x32;
        img[0x04] = 0x90;
        img[0x05] = 0x64;
        img[0x0A] = 0x04;                  // its defaults: auto refresh
        img[0x0B] = 5;                     // 16 a second
        img[0x0C] = 4;                     // noise filter 4
        img[0x10] = 0xFF;                  // its statistics over the whole frame
        img[0x11] = 0;                     // its alarms off
    }
    uint32_t period_us() const { return 2000000u >> (rate & 7); }
    void tick()
    {
        uint64_t now = (uint64_t)g_ms * 1000;
        if ((img[0x0B] & 7) != rate) {     // a new refresh: the two subpages after it let go
            rate = img[0x0B] & 7;
            nextUs = now + 3ull * period_us();
            made = false;
        }
        if (now >= nextUs) {
            made = true;
            nextUs += period_us();
            if (nextUs <= now) nextUs = now + period_us();
        }
        if (!made || !(asked || ((img[0x0A] & 4) && !noAuto && done))) return;
        made = asked = done = false;
        img[0x6E] = 1;
        img[0x6F] = (uint8_t)sub;
        uint16_t lo = 0xFFFF, hi = 0;
        for (int i = 0; i < 384; i++) {
            int y = i >> 4, x = ((i & 15) << 1) + (((y & 1) != sub) ? 1 : 0);
            uint16_t raw = (uint16_t)lrintf((temp(x, y) + 64.0f) * 128.0f);
            img[0x80 + 2 * i] = (uint8_t)raw;
            img[0x81 + 2 * i] = (uint8_t)(raw >> 8);
            if (raw < lo) lo = raw;
            if (raw > hi) hi = raw;
        }
        uint16_t med = (uint16_t)((lo + hi) / 2);
        uint8_t *s = img + 0x70;
        s[0] = (uint8_t)med, s[1] = (uint8_t)(med >> 8), s[2] = (uint8_t)med, s[3] = (uint8_t)(med >> 8);
        s[8] = (uint8_t)lo, s[9] = (uint8_t)(lo >> 8), s[12] = (uint8_t)hi, s[13] = (uint8_t)(hi >> 8);
        sub ^= 1;
        frames++;
    }
    bool write(const uint8_t *b, int n, bool) override
    {
        p = b[0];
        for (int i = 1; i < n; i++) {
            uint16_t r = (uint16_t)(p + i - 1);
            if (r >= 0x08 && r < 0x40) {
                setWrites++;
                img[r] = b[i];
            } else if (r == 0x6E) {
                img[0x6E] = b[i] & 1;
                if (!(b[i] & 1)) asked = true;   // 0: the next frame, please
            }
        }
        return true;
    }
    int read(uint8_t *b, int n) override
    {
        if (g_ms < bootAt) {
            memset(b, 0, (size_t)n);
            return n;
        }
        if (failReads && p > 0x80) {       // a noisy lead: this transfer lost, the frame still loaded
            failReads--;
            return 0;
        }
        for (int i = 0; i < n; i++) {
            b[i] = p < sizeof img ? img[p] : 0;
            if (p == sizeof img - 1) {     // read through to the end: the frame is taken
                img[0x6E] &= (uint8_t)~1;
                done = true;
            }
            p++;
        }
        return n;
    }
};

struct FakeVL53L0X : Reg8 {
    bool ranging = false, ready = false;
    uint32_t at = 0;
    int mm = 523, step = 0;               // step: each measurement this much farther than the one before
    FakeVL53L0X()
    {
        addr = 0x29;
        r[0xC0] = 0xEE;
        r[0xC1] = 0xAA;
        r[0x92] = 0x80 | 12;             // 12 aperture SPADs
        for (int i = 0; i < 6; i++) r[0xB0 + i] = 0xFF;
    }
    void wr(uint8_t reg, uint8_t v) override
    {
        if (reg == 0x00 && (v & 0x03)) {  // SYSRANGE_START: one shot (1) or back to back (2)
            ranging = v & 0x02;
            ready = false;
            at = g_ms + 30;
        }
        if (reg == 0x0B && v) {           // SYSTEM_INTERRUPT_CLEAR
            ready = false;
            if (ranging) at = g_ms + 30;
            mm += step;
        }
        Reg8::wr(reg, v);
    }
    uint8_t rd(uint8_t reg) override
    {
        if (!ready && at && g_ms >= at) ready = true;
        if (reg == 0x83) return (uint8_t)(r[0x83] | 0x10);    // the SPAD info is in
        if (reg == 0x13) return ready ? 0x07 : 0x00;
        if (reg == 0x14) return (uint8_t)((11 << 3) | (ready ? 1 : 0));
        if (reg == 0x1E) return (uint8_t)(mm >> 8);
        if (reg == 0x1F) return (uint8_t)mm;
        return r[reg];
    }
};

struct FakeVL53L1X : Reg16 {
    bool ranging = false;
    uint32_t at = 0;
    int mm = 1234;
    uint8_t status = 9;                   // RESULT__RANGE_STATUS 9: a valid range
    FakeVL53L1X()
    {
        addr = 0x29;
        r[0x010F] = 0xEA;
        r[0x0110] = 0xCC;
        r[0x00E5] = 0x01;                 // FIRMWARE__SYSTEM_STATUS: booted
        r[0x0006] = 0xB8;                 // OSC_MEASURED__FAST_OSC__FREQUENCY, 4.12 MHz (Pololu's timing sums divide by it)
        r[0x0007] = 0xF0;
        r[0x00DE] = 0x01;                 // RESULT__OSC_CALIBRATE_VAL
        r[0x00DF] = 0xF4;
    }
    void wr(uint16_t reg, uint8_t v) override
    {
        if (reg == 0x0087) {
            ranging = v == 0x40;
            at = g_ms + 30;
        }
        if (reg == 0x0086 && v == 0x01) at = g_ms + 30;
        Reg16::wr(reg, v);
    }
    uint8_t rd(uint16_t reg) override
    {
        if (reg == 0x0031) return ranging && g_ms >= at ? 0 : 1;   // GPIO__TIO_HV_STATUS: bit 0 low, a range ready (Pololu's dataReady)
        if (reg == 0x0089) return status;
        if (reg == 0x0096) return (uint8_t)(mm >> 8);
        if (reg == 0x0097) return (uint8_t)mm;
        return r[reg];
    }
};

struct FakeRcwl : FakeChip {            // no registers: 0x01 measures, a read gives the last distance
    uint32_t um = 1234567, measured = 0;
    FakeRcwl() { addr = 0x57; }
    bool write(const uint8_t *b, int n, bool) override
    {
        if (n == 1 && b[0] == 0x01) measured = um;
        return true;
    }
    int read(uint8_t *b, int n) override
    {
        uint8_t d[3] = { (uint8_t)(measured >> 16), (uint8_t)(measured >> 8), (uint8_t)measured };
        for (int i = 0; i < n; i++) b[i] = d[i % 3];
        return n;
    }
};

struct FakeMax30100 : Reg8 {
    FakeMax30100()
    {
        addr = 0x57;
        r[0xFF] = 0x11;
        r[0xFE] = 0x05;
    }
};

struct FakeMlx90614 : FakeChip {        // SMBus: a read word with its PEC; 0xFF puts it to sleep
    uint8_t cmd = 0;
    bool slept = false;
    FakeMlx90614() { addr = 0x5A; }
    bool write(const uint8_t *b, int n, bool) override
    {
        cmd = b[0];
        if (cmd == 0xFF && n == 1) slept = true;
        return !slept;
    }
    int read(uint8_t *b, int n) override
    {
        if (slept) return 0;
        uint16_t raw = cmd == 0x07 ? 15558 : cmd == 0x06 ? 14889 : 0;   // 38.01 C object, 24.63 C ambient
        uint8_t m[5] = { (uint8_t)(addr << 1), cmd, (uint8_t)(addr << 1 | 1), (uint8_t)raw, (uint8_t)(raw >> 8) };
        uint8_t c = 0;
        for (uint8_t x : m) {
            c ^= x;
            for (int k = 0; k < 8; k++) c = c & 0x80 ? (uint8_t)(c << 1 ^ 0x07) : (uint8_t)(c << 1);
        }
        uint8_t d[3] = { (uint8_t)raw, (uint8_t)(raw >> 8), c };
        for (int i = 0; i < n; i++) b[i] = i < 3 ? d[i] : 0xFF;
        return n;
    }
};

struct FakeNcir2 : Reg8 {               // an STM32: 0x00 the object (hundredths), 0x10 its emissivity, 0xFE version, 0xFF address
    FakeNcir2()
    {
        addr = 0x5A;
        r[0x00] = (uint8_t)3712;
        r[0x01] = (uint8_t)(3712 >> 8);
        r[0x10] = (uint8_t)62258;         // 0.95 of 65535, little-endian (M5Unit-NCIR2)
        r[0x11] = (uint8_t)(62258 >> 8);
        r[0xFE] = 2;
        r[0xFF] = 0x5A;
    }
};

struct FakeSths : Reg8 {                // TMOS PIR
    FakeSths()
    {
        addr = 0x5A;
        r[0x0F] = 0xD3;
        r[0x23] = 0x04;                   // a new sample
        r[0x25] = 0x04;                   // presence, no motion
        r[0x28] = (uint8_t)2350;
        r[0x29] = (uint8_t)(2350 >> 8);
    }
};

struct FakeScales : Reg8 {
    FakeScales()
    {
        addr = 0x26;
        r[0xFE] = 4;
        r[0xFF] = 0x26;
        float g = 123.4f;
        memcpy(r + 0x10, &g, 4);
    }
};

struct FakeKmeter : Reg8 {
    FakeKmeter()
    {
        addr = 0x66;
        r[0xFE] = 1;
        r[0xFF] = 0x66;
        int32_t tp = 51225, ti = 2410;
        memcpy(r + 0x00, &tp, 4);
        memcpy(r + 0x10, &ti, 4);
        r[0x20] = 0;                      // ready
    }
};

struct FakeHub : FakeChip {             // PaHub: its channel register
    FakeHub() { addr = 0x70; }
    bool write(const uint8_t *b, int n, bool) override
    {
        if (n) g_hubMask = b[n - 1];
        return true;
    }
    int read(uint8_t *b, int n) override
    {
        for (int i = 0; i < n; i++) b[i] = g_hubMask;
        return n;
    }
};

// Sensirion's chips answer in words, each with its CRC (grove.cpp crc8), and say nothing at all (a
// NACK, even to their address) while they work on a command.
struct SensirionChip : FakeChip {
    uint32_t busyUntil = 0;
    uint8_t out[9];
    int nout = 0;
    bool here() override { return g_ms >= busyUntil; }
    void word(int i, uint16_t w)
    {
        out[3 * i] = (uint8_t)(w >> 8);
        out[3 * i + 1] = (uint8_t)w;
        out[3 * i + 2] = crc8(out + 3 * i, 2);
        if (nout < 3 * i + 3) nout = 3 * i + 3;
    }
    int read(uint8_t *b, int n) override
    {
        for (int i = 0; i < n; i++) b[i] = i < nout ? out[i] : 0xFF;
        return n;
    }
};

// The TVOC unit's SGP30: its feature set (0x202F), IAQ init (0x2003; 400 / 0 for 15 s after it, its
// own 15 s, warmMs on our clock, and for good without it), a measurement (0x2008). How long it works
// on each is its own; the datasheet's most is 10, 10 and 12 ms. Powered up at startAt (nothing
// before); spoil: that many feature-set answers come spoilt (a bad CRC).
struct FakeSgp30 : SensirionChip {
    uint16_t fs = 0x0022, eco2 = 450, tvoc = 12;
    int idMs = 2, measMs = 11, spoil = 0, warmMs = 15000;
    uint32_t startAt = 0, initAt = 0;
    int inits = 0, measures = 0, asks = 0;
    FakeSgp30() { addr = 0x58; }
    bool here() override { return g_ms >= startAt && SensirionChip::here(); }
    bool write(const uint8_t *b, int n, bool) override
    {
        if (n != 2) return false;
        uint16_t c = (uint16_t)(b[0] << 8 | b[1]);
        nout = 0;
        if (c == 0x202F) {
            asks++;
            word(0, fs);
            if (spoil > 0) {
                spoil--;
                out[2] ^= 0x5A;
            }
            busyUntil = g_ms + idMs;
        } else if (c == 0x2003) {
            inits++;
            initAt = g_ms | 1;
            busyUntil = g_ms + 10;
        } else if (c == 0x2008) {
            measures++;
            bool warm = !initAt || g_ms - initAt < (uint32_t)warmMs;
            word(0, warm ? 400 : eco2);
            word(1, warm ? 0 : tvoc);
            busyUntil = g_ms + measMs;
        } else {
            return false;
        }
        return true;
    }
};

// ENV II / III's SHT30: its status (0xF32D), a single shot without clock stretching (0x2400, 15 ms):
// 23.5 C, 41 %.
struct FakeSht3x : SensirionChip {
    FakeSht3x() { addr = 0x44; }
    bool write(const uint8_t *b, int n, bool) override
    {
        if (n != 2) return false;
        uint16_t c = (uint16_t)(b[0] << 8 | b[1]);
        nout = 0;
        if (c == 0xF32D) {
            word(0, 0x8010);
        } else if (c == 0x2400) {
            word(0, (uint16_t)((23.5 + 45) / 175 * 65535 + 0.5));
            word(1, (uint16_t)(41.0 / 100 * 65535 + 0.5));
            busyUntil = g_ms + 15;
        } else {
            return false;
        }
        return true;
    }
};

// ------------------------------------------------------------------ the C5's side, read back

struct Heard {
    std::vector<std::string> lines;          // LINE SENSOR JSON
    std::vector<uint32_t> at;                // ... and when each came
    thermal_asm_t img;
    int frames = 0, pieces = 0;
    std::vector<uint32_t> frameAt;           // when each whole frame came
    std::vector<uint8_t> frameSeq;           // ... and its sequence
};
static Heard g_h;
static link_parser_t g_parser;

static void on_packet(void *, uint8_t type, uint8_t a, uint8_t, const uint8_t *p, int len)
{
    if (type != LINK_T_LINE) return;
    if (a == LINK_LINE_SENSOR) {
        g_h.lines.emplace_back((const char *)p, (size_t)len);
        g_h.at.push_back(g_ms);
    }
    if (a == LINK_LINE_THERMAL) {
        g_h.pieces++;
        if (thermal_asm_put(&g_h.img, p, len) == 1) {
            g_h.frames++;
            g_h.frameAt.push_back(g_ms);
            g_h.frameSeq.push_back(g_h.img.h.seq);
        }
    }
}

static std::string g_all;       // every SENSOR line, for Python
static std::string g_console;   // the C5's console since fresh()

static void drain(void)
{
    link_parser_feed(&g_parser, Serial0.out.data(), (int)Serial0.out.size(), on_packet, nullptr);
    Serial0.out.clear();
    g_console.append((const char *)Serial.out.data(), Serial.out.size());
    Serial.out.clear();
}
static int said(const char *x)   // console lines since fresh() that hold x
{
    int n = 0;
    for (size_t at = g_console.find(x); at != std::string::npos; at = g_console.find(x, at + 1)) n++;
    return n;
}

static void tick_chips(void)
{
    for (FakeChip *c : g_chips) {
        if (auto *m = dynamic_cast<FakeMlx *>(c)) m->tick();
        if (auto *t = dynamic_cast<FakeThermal2 *>(c)) t->tick();
    }
}

static void run(uint32_t ms)   // the C5's loop: a grove pass every 2 ms
{
    uint32_t end = g_ms + ms;
    while (g_ms < end) {
        tick_chips();
        grove_tick();
        drain();
        g_ms += 2;
    }
}

static void ctl(const char *c);
static void fresh(void)   // a C5 just started, the port empty
{
    for (FakeChip *c : g_chips) delete c;
    g_chips.clear();
    g_hub = false;
    g_hubMask = 0;
    s_ndev = 0;
    s_sda = s_scl = -1;
    s_bus = s_relook = s_paused = s_retry = s_suspect = false;
    s_lookAt = s_reportAt = 0;
    s_unit[0] = 0;
    memset(s_chUnit, 0, sizeof s_chUnit);
    s_hub = 0;
    s_hubMask = -1;
    s_hz = 100000;
    s_uart = s_umesh = s_ucam = s_ucamV = s_camDue = false;
    s_urx = s_utx = -1;
    s_ubaud = GU_BAUD_DEFAULT;
    s_t2Rate = 0xFF;                       // a C5 just started: no Thermal2 settings asked for yet
    s_t2Noise = T2_NOISE;
    s_camAt = 0;
    s_camHash = 0;
    s_upms = s_uasr = false;
    if (s_pmode != PM_AUTO) ctl("mode auto");
    s_synth = s_synSaid = s_umidi = s_mOut = false;
    s_synAgain = s_synLow = s_synWhite = 0;
    s_mo = MidiOut();
    s_mi = MidiIn();
    g_synth = false;
    g_sam = Sam2695();
    g_laser = -1;
    s_pmsHash = 0;
    s_pmsAt = s_asrHeard = 0;
    glassClockAt = 0;
    s_frameAt = 0;
    strlcpy(s_show, "OUI SPY|RECON", sizeof s_show);
    strlcpy(s_clockText, "----", sizeof s_clockText);
    g_ser = FakeSerial();
    g_pin[0] = g_pin[1] = PinState();
    g_pullups = false;
    g_noise = NOISE_NONE;
    g_ownBroken = g_looksFooled = false;
    g_probe = probe_now;
    g_looks = 0;
    g_console.clear();
    memset(s_noteWhy, 0, sizeof s_noteWhy);
    g_heldErr = 5;
    s_failAddr = s_failCh = 0;
    free(s_mlx);
    s_mlx = nullptr;
    free(s_t2);
    s_t2 = nullptr;
    if (s_out) memset(s_out, 0, 2 * sizeof(ThOut));
    memset(&s_tn, 0, sizeof s_tn);
    s_noteAt = s_tickAt = s_thDue = 0;
    Wire.on = false;
    g_h.lines.clear();
    g_h.at.clear();
    memset(&g_h.img, 0, sizeof g_h.img);
    g_h.frames = g_h.pieces = 0;
    g_h.frameAt.clear();
    g_h.frameSeq.clear();
    link_parser_init(&g_parser);
    grove_begin();
}

static std::string last_report(void)
{
    for (auto it = g_h.lines.rbegin(); it != g_h.lines.rend(); ++it)
        if (it->find("\"port\"") != std::string::npos) return *it;
    return "";
}

static std::string last_port(const char *kind)   // the newest {"port":kind,...}; kind "hub": with its "ch"
{
    std::string k = std::string("{\"port\":\"") + kind + "\"";
    for (auto it = g_h.lines.rbegin(); it != g_h.lines.rend(); ++it)
        if (it->compare(0, k.size(), k) == 0) return *it;
    return "";
}

static std::string last_hub(int ch)
{
    std::string k = "{\"port\":\"hub\",\"ch\":" + std::to_string(ch) + ",";
    for (auto it = g_h.lines.rbegin(); it != g_h.lines.rend(); ++it)
        if (it->compare(0, k.size(), k) == 0) return *it;
    return "";
}

static std::string last_of(const char *chip)
{
    std::string k = std::string("{\"s\":\"") + chip + "\"";
    for (auto it = g_h.lines.rbegin(); it != g_h.lines.rend(); ++it)
        if (it->compare(0, k.size(), k) == 0) return *it;
    return "";
}

static void keep_lines(void)
{
    for (auto &l : g_h.lines) g_all += l + "\n";
}

static bool has(const std::string &s, const char *x) { return s.find(x) != std::string::npos; }


// ------------------------------------------------------------------ M5Stack's units the Recon drives (grove-m5)
struct Fake4Relay : Reg8 {              // an STM32 with no version or address register
    Fake4Relay() { addr = 0x26; }
};
struct FakeMcp4725 : FakeChip {         // the DAC unit: a fast write sets it; five bytes read, no pointer
    uint16_t code = 0x800;              // its EEPROM's mid-scale at power-up
    FakeMcp4725() { addr = 0x60; }
    bool write(const uint8_t *b, int n, bool) override
    {
        if (n == 2 && !(b[0] & 0xF0)) code = (uint16_t)((b[0] & 0x0F) << 8 | b[1]);
        return true;
    }
    int read(uint8_t *b, int n) override
    {
        const uint8_t v[5] = { 0xC0, (uint8_t)(code >> 4), (uint8_t)((code & 0x0F) << 4), 0x08, 0x00 };
        for (int i = 0; i < n; i++) b[i] = i < 5 ? v[i] : 0xFF;
        return n;
    }
};
struct FakeGp8413 : FakeChip {          // the DAC2: writes only (a read gives nothing)
    uint8_t range = 0;
    uint16_t out[2] = {};
    int writes = 0;
    FakeGp8413() { addr = 0x59; }
    bool write(const uint8_t *b, int n, bool) override
    {
        if (!n) return true;
        writes++;
        if (b[0] == 0x01 && n == 2) range = b[1];
        if ((b[0] == 0x02 || b[0] == 0x04) && n == 3) out[b[0] == 0x04] = (uint16_t)(b[1] | b[2] << 8) >> 1;
        return true;
    }
    int read(uint8_t *, int) override { return 0; }
};
struct Fake8Servos : Reg8 {
    Fake8Servos()
    {
        addr = 0x25;
        r[0xFE] = 2;
        r[0xFF] = 0x25;
    }
};
struct FakeRoller : Reg8 {
    FakeRoller()
    {
        addr = 0x64;
        r[0xFE] = 3;
        r[0xF4] = 1;
        r[0xFF] = 0x64;
        int32_t spd = 150000, pos = 9050, cur = 12345, vin = 1205, t = 31;   // 1500 rpm, 90.5 deg, 123.45 mA, 12.05 V
        memcpy(r + 0x60, &spd, 4);
        memcpy(r + 0x90, &pos, 4);
        memcpy(r + 0xC0, &cur, 4);
        memcpy(r + 0x34, &vin, 4);
        memcpy(r + 0x38, &t, 4);
    }
};
// The OLEDs: a control byte (0x00 commands, 0x40 data), page addressing as M5GFX drives them.
struct FakeOled : FakeChip {
    bool sh;                            // SH1107 (the OLED unit), else SSD1315 (the Mini OLED)
    uint8_t ram[16][128] = {};
    int page = 0, col = 0, colLo = 0, colHi = 127;
    bool on = false;
    int datas = 0;
    FakeOled(bool sh1107) : sh(sh1107) { addr = 0x3C; }
    bool write(const uint8_t *b, int n, bool) override
    {
        if (!n) return true;
        if (b[0] == 0x40) {
            datas++;
            for (int i = 1; i < n; i++) {
                ram[page & 15][col & 127] = b[i];
                if (++col > colHi) col = colLo;
            }
            return true;
        }
        for (int i = 1; i < n; i++) {
            uint8_t c = b[i];
            if (c == 0xAF) on = true;
            else if (c == 0xAE) on = false;
            else if ((c & 0xF0) == 0xB0) page = c & 0x0F;
            else if ((c & 0xF0) == 0x10) col = (col & 0x0F) | (c & 0x0F) << 4;
            else if (c < 0x10 && sh) col = (col & 0xF0) | c;
            else if (c == 0x21 && i + 2 < n) { colLo = col = b[i + 1]; colHi = b[i + 2]; i += 2; }
            else if (c == 0x22 && i + 2 < n) { page = b[i + 1]; i += 2; }
        }
        return true;
    }
    int read(uint8_t *b, int n) override
    {
        for (int i = 0; i < n; i++) b[i] = sh ? (on ? 0x07 : 0x47) : (on ? 0x03 : 0x43);
        return n;
    }
    int lit(void) const
    {
        int k = 0;
        for (auto &p : ram)
            for (uint8_t v : p) k += __builtin_popcount(v);
        return k;
    }
};
struct FakeLcd : FakeChip {             // the LCD unit's own commands (Panel_M5UnitLCD)
    uint8_t last = 0;
    std::vector<uint8_t> px = std::vector<uint8_t>(240 * 135);
    int rects = 0, rot = 0, bright = 0;
    int line = 0, at = 0, first=0, lastX=239, lastY=134, space=255;
    FakeLcd() { addr = 0x3E; }
    bool write(const uint8_t *b, int n, bool) override
    {
        if (!n) return true;
        last = b[0];
        if (b[0]==0x2a && n==3) {first=b[1];lastX=b[2];}
        if (b[0]==0x2b && n==3) { line=b[1]; lastY=b[2]; at=first; }
        if (b[0]==0x49) {
            for(int i=1;i+1<n;i+=2) {
                if(at>lastX) { ++line; at=first; }
                if(!b[i] || line>lastY || at+b[i]>lastX+1) return false;
                memset(&px[line*240+at],b[i+1],b[i]);
                at+=b[i];
            }
        }
        if (b[0]==0x41 && at>lastX) { ++line; at=first; }
        if (b[0]==0x41 && n>1 && n<=121 && line<135 && at+n-1<=240) {
            memcpy(&px[line*240+at],b+1,n-1);
            at+=n-1;
        }
        if (b[0] == 0x36 && n == 2) rot = b[1];
        if (b[0] == 0x22 && n == 2) bright = b[1];
        if (b[0] == 0x69 && n == 6) {
            rects++;
            for (int y = b[2]; y <= b[4] && y < 135; y++)
                for (int x = b[1]; x <= b[3] && x < 240; x++) px[y * 240 + x] = b[5];
        }
        return true;
    }
    int read(uint8_t *b, int n) override
    {
        static const uint8_t id[4] = { 0x77, 0x89, 0x00, 0x05 };
        for (int i = 0; i < n; i++) b[i] = last == 0x04 && i < 4 ? id[i] : last == 0x09 ? space : 0;
        return n;
    }
    int lit(void) const
    {
        int k = 0;
        for (uint8_t v : px) k += v != 0;
        return k;
    }
};
// The ID unit's ATECC608B: asleep (no answer to its address) until a general call; its wake answer,
// then a Read of the config zone with its CRC; 0x01 puts it to sleep again.
static uint16_t crc_atecc(const uint8_t *d, int n) { return atecc_crc(d, n); }
struct FakeAtecc : FakeChip {
    bool awake = false, woke = false;
    uint8_t resp[35];
    int nresp = 0, reads = 0, sleeps = 0, badCrc = 0;
    FakeAtecc() { addr = 0x35; }
    bool here() override { return awake; }
    void general_call() override
    {
        if (!awake) woke = true;
        awake = true;
    }
    bool write(const uint8_t *b, int n, bool) override
    {
        if (n == 1 && b[0] == 0x01) {
            awake = false;
            sleeps++;
            return true;
        }
        if (n == 8 && b[0] == 0x03 && b[1] == 7 && b[2] == 0x02 && b[3] == 0x80) {
            uint16_t c = crc_atecc(b + 1, 5);
            if ((uint16_t)(b[6] | b[7] << 8) != c) {
                badCrc++;
                return true;
            }
            uint8_t cfg[32] = { 0x01, 0x23, 0xAB, 0xCD, 0x00, 0x00, 0x60, 0x03, 0x11, 0x22, 0x33, 0x44, 0x01, 0x00, 0x00, 0x00 };
            resp[0] = 35;
            memcpy(resp + 1, cfg, 32);
            uint16_t r = crc_atecc(resp, 33);
            resp[33] = (uint8_t)r;
            resp[34] = (uint8_t)(r >> 8);
            nresp = 35;
            reads++;
        }
        return true;
    }
    int read(uint8_t *b, int n) override
    {
        if (woke) {
            woke = false;
            static const uint8_t w[4] = { 0x04, 0x11, 0x33, 0x43 };
            for (int i = 0; i < n; i++) b[i] = i < 4 ? w[i] : 0xFF;
            return n;
        }
        for (int i = 0; i < n; i++) b[i] = i < nresp ? resp[i] : 0xFF;
        nresp = 0;
        return n;
    }
};
struct FakePca9554 : Reg8 {             // no auto-increment: a read gives its register again and again
    FakePca9554()
    {
        addr = 0x27;
        r[0] = 0x5A;
        r[1] = 0xFF;
        r[2] = 0x00;
        r[3] = 0xFF;
    }
    int read(uint8_t *b, int n) override
    {
        for (int i = 0; i < n; i++) b[i] = r[p];
        return n;
    }
};
struct FakeDigiClock : Reg8 {
    std::string text;
    FakeDigiClock()
    {
        addr = 0x30;
        r[0xFE] = 2;
    }
    bool write(const uint8_t *b, int n, bool stop) override
    {
        if (n > 1 && b[0] == 0x20) text.assign((const char *)b + 1, strnlen((const char *)b + 1, (size_t)n - 1));
        return Reg8::write(b, n, stop);
    }
};

static void ctl(const char *c) { grove_ctl((const uint8_t *)c, (int)strlen(c)); }

// The longest grove pass while ms run: under the loop's budget (about 40 ms) whatever is on the port.
static uint32_t longest_pass(uint32_t ms)
{
    uint32_t end = g_ms + ms, most = 0;
    while (g_ms < end) {
        tick_chips();
        uint64_t t0 = (uint64_t)g_ms * 1000 + g_us;
        grove_tick();
        uint64_t t1 = (uint64_t)g_ms * 1000 + g_us;
        if (t1 - t0 > most * 1000ull) most = (uint32_t)((t1 - t0) / 1000);
        drain();
        g_ms += 2;
    }
    return most;
}

static void test_m5_outputs(void)
{
    // the 4Relay unit: told from the weight unit at 0x26 (no version, no address register), its relays
    // read and set, each relay's light with it
    fresh();
    auto *rl = new Fake4Relay;
    g_chips.push_back(rl);
    run(3000);
    CHECK(has(last_report(), "\"unit\":\"4RELAY\"") && has(last_report(), "4relay@26"), "%s", last_report().c_str());
    CHECK(last_of("4relay") == "{\"s\":\"4relay\",\"a\":38,\"rl\":0}", "%s", last_of("4relay").c_str());
    ctl("relay 5");
    run(600);
    CHECK(rl->r[0x11] == 0x55, "relays 1 and 3, their lights too: %02X", rl->r[0x11]);
    CHECK(last_of("4relay") == "{\"s\":\"4relay\",\"a\":38,\"rl\":5}", "%s", last_of("4relay").c_str());
    ctl("relay 16");
    run(10);
    CHECK(last_of("grove") == "{\"s\":\"grove\",\"err\":\"relays 0-15\"}", "%s", last_of("grove").c_str());
    CHECK(Wire.hz == 100000, "100 kHz");
    keep_lines();

    // the weight unit still the weight unit
    fresh();
    g_chips.push_back(new FakeScales);
    run(3000);
    CHECK(has(last_report(), "\"unit\":\"WEIGHT\""), "%s", last_report().c_str());
    ctl("relay 1");
    run(10);
    CHECK(last_of("grove") == "{\"s\":\"grove\",\"err\":\"no 4relay unit\"}", "never a relay: %s", last_of("grove").c_str());
    keep_lines();

    // the DAC unit: its output read back, set in mV
    fresh();
    auto *dac = new FakeMcp4725;
    g_chips.push_back(dac);
    run(3000);
    CHECK(has(last_report(), "\"unit\":\"DAC\""), "%s", last_report().c_str());
    CHECK(last_of("mcp4725") == "{\"s\":\"mcp4725\",\"a\":96,\"vo\":1.650}", "mid-scale: %s", last_of("mcp4725").c_str());
    ctl("dac 3300");
    run(2500);
    CHECK(dac->code == 4095, "full: %u", dac->code);
    CHECK(last_of("mcp4725") == "{\"s\":\"mcp4725\",\"a\":96,\"vo\":3.300}", "%s", last_of("mcp4725").c_str());
    ctl("dac 3301");
    run(10);
    CHECK(has(last_of("grove"), "mv 0-3300"), "%s", last_of("grove").c_str());
    keep_lines();

    // the DAC2: nothing written until it is asked; then 0-10 V and both outputs
    fresh();
    auto *d2 = new FakeGp8413;
    g_chips.push_back(d2);
    run(3000);
    CHECK(has(last_report(), "\"unit\":\"DAC2\""), "%s", last_report().c_str());
    CHECK(d2->writes == 0, "nothing written unasked: %d", d2->writes);
    CHECK(last_of("gp8413") == "{\"s\":\"gp8413\",\"a\":89,\"rng\":10}", "%s", last_of("gp8413").c_str());
    ctl("dac 5000 10000");
    run(2500);
    CHECK(d2->range == 0x11 && d2->out[0] == 16384 && d2->out[1] == 32767, "%02X %u %u", d2->range, d2->out[0], d2->out[1]);
    CHECK(last_of("gp8413") == "{\"s\":\"gp8413\",\"a\":89,\"vo\":5.000,\"vo2\":10.000,\"rng\":10}", "%s", last_of("gp8413").c_str());
    keep_lines();

    // 8Servos: a servo set (its pin made a servo's first), read back
    fresh();
    auto *sv = new Fake8Servos;
    g_chips.push_back(sv);
    run(3000);
    CHECK(has(last_report(), "\"unit\":\"8SERVOS\""), "%s", last_report().c_str());
    ctl("servo 3 90");
    run(600);
    CHECK(sv->r[2] == 3 && sv->r[0x52] == 90, "pin 3 a servo at 90: %u %u", sv->r[2], sv->r[0x52]);
    CHECK(last_of("8servos") == "{\"s\":\"8servos\",\"a\":37,\"s3\":90}", "%s", last_of("8servos").c_str());
    ctl("servo 9 90");
    run(10);
    CHECK(has(last_of("grove"), "servo 1-8"), "%s", last_of("grove").c_str());
    sv->r[0] = 7;                       // a mode no 8Servos V1 has: not taken for one
    CHECK(identify(0x25) == CH_UNKNOWN || !Wire.on, "a pin mode over 5: not V1");
    keep_lines();

    // the Roller: its readings; speed, position, off
    fresh();
    auto *ro = new FakeRoller;
    g_chips.push_back(ro);
    run(3000);
    CHECK(has(last_report(), "\"unit\":\"ROLLER\""), "%s", last_report().c_str());
    CHECK(last_of("roller") == "{\"s\":\"roller\",\"a\":100,\"on\":0,\"mode\":\"off\",\"rpm\":1500,\"pos\":90.5,\"i\":0.123,\"vin\":12.05,\"t\":31}",
          "%s", last_of("roller").c_str());
    ctl("roller spd -300");
    run(10);
    int32_t v;
    memcpy(&v, ro->r + 0x40, 4);
    CHECK(ro->r[0x01] == 1 && v == -30000 && ro->r[0x00] == 1, "speed mode, -300 rpm, on: %u %d %u", ro->r[1], v, ro->r[0]);
    ctl("roller pos 720");
    run(10);
    memcpy(&v, ro->r + 0x80, 4);
    CHECK(ro->r[0x01] == 2 && v == 72000, "position mode, 720 deg: %u %d", ro->r[1], v);
    ctl("roller off");
    run(10);
    CHECK(ro->r[0x00] == 0, "off");
    ctl("roller spd");
    run(10);
    CHECK(has(last_of("grove"), "roller off"), "%s", last_of("grove").c_str());
    keep_lines();

    // behind a PaHub: a relay unit on channel 3, its command with the channel
    fresh();
    g_hub = true;
    g_chips.push_back(new FakeHub);
    auto *rh = new Fake4Relay;
    rh->hubCh = 3;
    g_chips.push_back(rh);
    run(4000);
    CHECK(has(last_hub(3), "\"unit\":\"4RELAY\""), "%s", last_hub(3).c_str());
    ctl("relay @3 8");
    run(600);
    CHECK(rh->r[0x11] == 0x88, "relay 4 through channel 3: %02X", rh->r[0x11]);
    CHECK(last_of("4relay") == "{\"s\":\"4relay\",\"a\":38,\"ch\":3,\"rl\":8}", "%s", last_of("4relay").c_str());
    ctl("relay @2 8");
    run(10);
    CHECK(has(last_of("grove"), "no 4relay unit"), "none on channel 2: %s", last_of("grove").c_str());
    ctl("relay @9 8");
    run(10);
    CHECK(has(last_of("grove"), "bad channel"), "%s", last_of("grove").c_str());
    keep_lines();
}

static void test_m5_screens(void)
{
    // the OLED unit (SH1107 by its status ID): set up, the Recon's text drawn, a page a pass
    fresh();
    auto *o = new FakeOled(true);
    g_chips.push_back(o);
    run(3000);
    CHECK(has(last_report(), "\"unit\":\"OLED\""), "%s", last_report().c_str());
    CHECK(o->on, "switched on");
    CHECK(o->lit() > 0, "its default text drawn");
    ctl("show CO2|612 PPM");
    uint32_t most = longest_pass(2000);
    CHECK(last_of("sh1107") == "{\"s\":\"sh1107\",\"a\":60,\"txt\":\"CO2|612 PPM\"}", "%s", last_of("sh1107").c_str());
    uint8_t fb[128 * 64 / 8];
    mono_t m = { fb, 128, 64 };
    mono_render(&m, "CO2|612 PPM");
    int want = 0;
    for (uint8_t b : fb) want += __builtin_popcount(b);
    CHECK(o->lit() == want, "the picture whole: %d of %d", o->lit(), want);
    CHECK(most < 40, "a pass under the loop's budget: %u ms", most);
    ctl("show \"QUOTED\"");
    run(2000);
    CHECK(last_of("sh1107") == "{\"s\":\"sh1107\",\"a\":60,\"txt\":\" QUOTED \"}", "a quote never breaks the line: %s", last_of("sh1107").c_str());
    keep_lines();

    // Unit OLED turns the same app image through its native SH1107 page mapping.
    for (int page = 0; page < 8; ++page) {
        uint8_t pkt[154] = {0xF2, 1, (uint8_t)page};
        memcpy(pkt + 3, fb + 128 * page, 128);
        memcpy(pkt + 131, "ABOUT", 5);
        grove_ctl(pkt, sizeof pkt);
    }
    run(2000);
    CHECK(o->lit() == want && has(last_of("sh1107"), "APP|ABOUT"), "OLED app frame: %s", last_of("sh1107").c_str());
    bool rotated = true;
    for (int x = 0; x < 128; ++x) for (int y = 0; y < 64; ++y)
        rotated &= mono_px(&m, x, y) == bool(o->ram[x / 8][32 + 63 - y] & (1u << (x % 8)));
    CHECK(rotated, "OLED app orientation and window");

    // the Mini OLED (no ID: anything else at 0x3C), 72 x 40 at column 28
    fresh();
    auto *mo = new FakeOled(false);
    g_chips.push_back(mo);
    run(3000);
    CHECK(has(last_report(), "\"unit\":\"MINI / GLASS2\""), "%s", last_report().c_str());
    ctl("show 23.4 C");
    run(2000);
    int outside = 0;
    for (int p = 0; p < 16; p++)
        for (int c = 0; c < 128; c++)
            if (mo->ram[p][c] && (p > 4 || c < 28 || c > 99)) outside++;
    CHECK(mo->lit() > 0 && !outside, "drawn in its 72 x 40 alone: %d lit, %d outside", mo->lit(), outside);
    keep_lines();

    for (int turn : {0,1,2,3,2}) {
        const uint8_t cmd[] = {0xF2,(uint8_t)turn};
        grove_ctl(cmd,2);
        run(1200);
        uint8_t data[360]={};
        mono_t ref={data,72,40};
        mono_render(&ref,"23.4 C");
        bool match=true;
        for (int y=0;y<40;y++) for(int x=0;x<72;x++) {
            int dx=(turn==1 || turn==2)?71-x:x, dy=turn>=2?39-y:y;
            if (!!mono_px(&ref,x,y)!=!!(mo->ram[dy/8][28+dx]&(1<<(dy%8)))) match=false;
        }
        CHECK(match,"clock orientation %d",turn);
    }
    struct Glass : Reg8 {
        uint8_t buf[128] = {}, pixels[8][128] = {};
        int shows = 0;
        Glass() { addr = 0x3D; r[0xFE] = 2; }
        bool write(const uint8_t *b, int n, bool stop) override {
            if (n == 4 && b[0] == 0x90 && b[1] < 128) buf[b[1]] = b[3];
            else if (n == 6 && b[0] == 0xB0 && b[2] < 64 && b[3] == 128 && b[4] == 8)
                memcpy(pixels[b[2]/8], buf, 128);
            else if (n == 2 && b[0] == 0x10) shows++;
            else if (n) return Reg8::write(b,n,stop);
            return true;
        }
    };
    struct Glass2 : FakeOled {
        Glass2() : FakeOled(false) { addr = 0x3D; }
        int read(uint8_t *, int) override { return 0; }
    };
    for (int variant = 0; variant < 3; variant++) {
        fresh();
        Glass *g = variant == 0 ? new Glass : nullptr;
        FakeOled *g2 = variant == 1 ? new Glass2 : variant == 2 ? new FakeOled(false) : nullptr;
        if (g) g_chips.push_back(g); else g_chips.push_back(g2);
        run(3000);
        CHECK(has(last_report(), g ? "GLASS\"" : variant == 1 ? "GLASS2" : "MINI / GLASS2"), "%s", last_report().c_str());
        uint8_t pkt[154] = {0xF2, 1};
        memcpy(pkt + 131, "SENSORS", 7);
        for (int seq = 1; seq <= 2; seq++) {
            pkt[1] = seq;
            for (int page = 0; page < 8; page++) {
                if (seq == 1 && page == 4) continue;
                pkt[2] = page;
                memset(pkt + 3, page + 1, 128);
                grove_ctl(pkt, sizeof pkt);
            }
            run(1200);
            CHECK((s_frameAt != 0) == (seq == 2), "only complete frames");
        }
        auto ram = g ? g->pixels : g2->ram;
        CHECK(!memcmp(ram, s_frame, 1024) && ram[7][127] == 8 && (!g || g->shows >= 2), "all Glass pages %d", variant);
        const uint8_t flipY[]={0xF2,3};
        grove_ctl(flipY,2);
        ctl("show RECON|12:34 UTC");
        run(500);
        CHECK(!memcmp(ram, s_frame, 1024), "no double flip on live frame %d",variant);
        run(2200);
        CHECK(glass_eye(s_dev[0]),"eye while waiting for reboot %d",variant);
        const uint8_t clockMode=0xF2;
        grove_ctl(&clockMode,1);
        run(1200);
        uint8_t textData[1024]={};
        mono_t text={textData,variant==2?72:128,variant==2?40:64};
        mono_render(&text,"RECON|12:34 UTC");
        bool aligned=true;
        for(int y=0;y<text.h;++y) for(int x=0;x<text.w;++x) {
            const int dy=text.h-1-y, dx=x+(128-text.w)/2;
            if (!!mono_px(&text,x,y)!=!!(ram[dy/8][dx]&(1<<(dy%8)))) aligned=false;
        }
        CHECK(aligned,"clock uses selected orientation after timeout %d",variant);
        CHECK(memcmp(ram, s_frame, 1024), "return to text after timeout");
        keep_lines();
    }

    // Boot stream arrives before the S3 has received any Grove report.
    fresh();
    auto *bootGlass = new FakeOled(false);
    g_chips.push_back(bootGlass);
    run(1000);
    CHECK(bootGlass->lit()>0 && has(last_of("ssd1315"),"BOOT|EYE"),"eye before animation");
    for (int f=0; f<111; f+=3) {
        uint8_t packet[154]={0xF2,(uint8_t)f};
        memcpy(packet+131,"BOOT",5);
        for(int page=0;page<8;++page) {
            packet[2]=page;
            memcpy(packet+3,glassPreview[f]+128*page,128);
            grove_ctl(packet,sizeof packet);
        }
        run(100);
        CHECK(!memcmp(bootGlass->ram,glassPreview[f],1024),"Glass boot LCD frame %d",f);
    }

    // the LCD unit: its ID, turned, the text as rectangles a few a pass
    fresh();
    auto *l = new FakeLcd;
    g_chips.push_back(l);
    run(3000);
    CHECK(has(last_report(), "\"unit\":\"LCD\""), "%s", last_report().c_str());
    CHECK(l->rot == 1 && l->bright == 96, "turned, bright: %d %d", l->rot, l->bright);
    ctl("show RECON|12:34 UTC");
    most = longest_pass(3000);
    std::vector<uint8_t> big(240 * 135 / 8 + 240);
    mono_t mb = { big.data(), 240, 135 };
    mono_render(&mb, "RECON|12:34 UTC");
    int lw = 0;
    for (int y = 0; y < 135; y++)
        for (int x = 0; x < 240; x++) lw += mono_px(&mb, x, y);
    CHECK(l->lit() == lw, "the text whole: %d of %d", l->lit(), lw);
    CHECK(last_of("unitlcd") == "{\"s\":\"unitlcd\",\"a\":62,\"txt\":\"RECON|12:34 UTC\"}", "%s", last_of("unitlcd").c_str());
    CHECK(most < 40, "a pass under the loop's budget: %u ms", most);
    uint8_t color[242]={0xf3,134};
    color[2]=0xe0; color[241]=0x1c;
    grove_ctl(color,sizeof color); run(20);
    CHECK(l->px[134*240]==0xe0 && l->px.back()==0x1c,"LCD scanline endpoints");
    color[1]=135; color[241]=0xff;
    grove_ctl(color,sizeof color); run(20);
    CHECK(l->px.back()==0x1c,"row outside LCD ignored");
    CHECK(Wire.hz==400000,"standalone LCD fast I2C");
    uint8_t span[]={0xf4,134,233,1,2,3,4,5,6};
    l->space=0;
    grove_ctl(span,sizeof span); run(10);
    CHECK(lcdCount==1,"retry busy display");
    l->space=255; run(20);
    CHECK(!lcdCount && l->px[134*240+233]==1 && l->px[134*240+238]==6 && l->px.back()==0x1c,"partial row preserved neighbors");
    for(int x=0;x<240;x++) color[x+2]=x/10;
    color[1]=96; grove_ctl(color,sizeof color); run(20);
    CHECK(!memcmp(&l->px[96*240],color+2,240),"RLE scanline matches source");
    for(int x=0;x<240;x++) color[x+2]=x;
    grove_ctl(color,sizeof color); run(20);
    CHECK(!memcmp(&l->px[96*240],color+2,240),"raw scanline matches source");
    span[2]=235; grove_ctl(span,sizeof span);
    CHECK(!lcdCount,"invalid window rejected");
    uint8_t level[1024], page[131]={0xf5,1};
    for(int pass=0;pass<4;++pass) {
        for(int i=0;i<1024;i++) level[i]=pass==0?0:pass==1?i*73:pass==2?0xff:0x15;
        ++page[1];
        for(int i=0;i<8;i++) {
            page[2]=i;
            memcpy(page+3,level+128*i,128);
            grove_ctl(page,131);
            if(i==5) CHECK(!panel.waiting,"partial map not exposed");
        }
        l->space=0; run(5); l->space=255;
        run(1200);
        bool same=true;
        for(int y=0;y<135;y++) for(int x=0;x<240;x++) {
            int a=(2*x+1)*128/480,b=(2*(y-7)+1)*64/240;
            bool on=y>=7 && y<127 && (level[128*(b/8)+a]&(1<<(b&7)));
            int dx=a-64,dy=b-32;
            int want=!on?0:dx*dx+dy*dy<=25?0xfc:0x1f;
            if(l->px[240*y+x]!=want && same) { fprintf(stderr,"pass %d at %d,%d want %d got %d line %u pending %d\n",pass,x,y,want,l->px[240*y+x],panel.line,grove_lcd_pending()); same=false; }
        }
        CHECK(same && !grove_lcd_pending(),"complete map matches fallback %d",pass);
    }
    lcd_reset();
    keep_lines();

    // the Digi-Clock: its text, written when it changes
    fresh();
    auto *dc = new FakeDigiClock;
    g_chips.push_back(dc);
    run(3000);
    CHECK(has(last_report(), "\"unit\":\"DIGI-CLOCK\""), "%s", last_report().c_str());
    ctl("clock 12:34");
    run(1500);
    CHECK(dc->text == "12:34" && dc->r[0x30] == 8, "%s %u", dc->text.c_str(), dc->r[0x30]);
    CHECK(last_of("digiclock") == "{\"s\":\"digiclock\",\"a\":48,\"txt\":\"12:34\"}", "%s", last_of("digiclock").c_str());
    keep_lines();
}

static void test_m5_odds(void)
{
    // the ID unit: asleep, found woken, its serial number read with good CRCs, asleep again
    uint8_t w[2] = { 0x04, 0x11 };
    CHECK(atecc_crc(w, 2) == 0x4333, "Microchip's CRC: the wake answer's own: %04X", atecc_crc(w, 2));
    fresh();
    auto *id = new FakeAtecc;
    g_chips.push_back(id);
    run(3000);
    CHECK(has(last_report(), "\"unit\":\"ID\"") && has(last_report(), "atecc608@35"), "%s", last_report().c_str());
    CHECK(last_of("atecc608") == "{\"s\":\"atecc608\",\"a\":53,\"sn\":\"0123ABCD1122334401\"}", "%s", last_of("atecc608").c_str());
    CHECK(!id->badCrc && id->reads >= 1, "its commands' CRC good: %d bad, %d reads", id->badCrc, id->reads);
    CHECK(!id->awake, "asleep between looks");
    run(12000);
    CHECK(has(last_report(), "\"unit\":\"ID\""), "still found asleep: %s", last_report().c_str());
    keep_lines();

    // behind a PaHub too
    fresh();
    g_hub = true;
    g_chips.push_back(new FakeHub);
    auto *ih = new FakeAtecc;
    ih->hubCh = 1;
    g_chips.push_back(ih);
    run(4000);
    CHECK(has(last_hub(1), "\"unit\":\"ID\""), "%s", last_hub(1).c_str());
    CHECK(has(last_of("atecc608"), "\"ch\":1,\"sn\":\"0123ABCD1122334401\""), "%s", last_of("atecc608").c_str());
    keep_lines();

    // EXT.IO: its pins and which are inputs, read only
    fresh();
    auto *x = new FakePca9554;
    g_chips.push_back(x);
    run(3000);
    CHECK(has(last_report(), "\"unit\":\"EXT.IO\""), "%s", last_report().c_str());
    CHECK(last_of("pca9554") == "{\"s\":\"pca9554\",\"a\":39,\"io\":90,\"dir\":255}", "%s", last_of("pca9554").c_str());
    CHECK(x->r[1] == 0xFF && x->r[2] == 0 && x->r[3] == 0xFF, "nothing written");
    keep_lines();
}

// M5Stack's serial units that send frames: the PM2.5 unit's PMSA003 (one a second, the same again every
// 2 s), the ASR unit's commands (each one sent, with its words)
static void test_m5_serial(void)
{
    fresh();
    g_ser.rx = 8;
    run(500);
    CHECK(has(last_port("uart"), "\"unit\":\"SERIAL\""), "%s", last_port("uart").c_str());
    pms_t v = {};
    v.pm[0] = 5;
    v.pm[1] = 12;
    v.pm[2] = 20;
    for (int i = 0; i < 6; i++) v.n[i] = (uint16_t)(900 - i * 150);
    uint8_t f[PMS_LEN];
    pms_frame(&v, f);
    int before = (int)g_h.lines.size();
    for (int k = 0; k < 4; k++) {       // four frames, a second apart, the same
        g_ser.bytes.insert(g_ser.bytes.end(), f, f + PMS_LEN);
        run(1000);
    }
    CHECK(has(last_port("uart"), "\"unit\":\"PM2.5\""), "named by its frame: %s", last_port("uart").c_str());
    CHECK(last_of("pmsa003") == "{\"s\":\"pmsa003\",\"a\":0,\"pm1\":5,\"pm25\":12,\"pm10\":20,\"n03\":900,\"n05\":750,\"n10\":600,\"n25\":450,"
                                "\"n50\":300,\"n100\":150}",
          "%s", last_of("pmsa003").c_str());
    int sent = 0;
    for (int i = before; i < (int)g_h.lines.size(); i++) sent += has(g_h.lines[i], "\"s\":\"pmsa003\"");
    CHECK(sent == 2, "the same every 2 s: %d", sent);
    f[10] ^= 1;                         // a byte spoilt: no reading from it
    g_ser.bytes.insert(g_ser.bytes.end(), f, f + PMS_LEN);
    run(100);
    CHECK(has(last_of("pmsa003"), "\"pm1\":5,"), "a bad frame dropped: %s", last_of("pmsa003").c_str());
    g_ser.out.push_back("BM text that looks like a line");
    run(100);
    CHECK(last_of("uart").empty(), "its bytes are no one's text: %s", last_of("uart").c_str());
    keep_lines();

    fresh();
    g_ser.rx = 8;
    run(500);
    uint8_t a[5];
    asr_frame(0xFF, a);
    g_ser.bytes.insert(g_ser.bytes.end(), a, a + 5);
    run(50);
    CHECK(has(last_port("uart"), "\"unit\":\"ASR\""), "named by its frame: %s", last_port("uart").c_str());
    CHECK(last_of("asr") == "{\"s\":\"asr\",\"a\":0,\"cmd\":\"hi, M five\",\"cid\":255,\"hn\":1}", "%s", last_of("asr").c_str());
    asr_frame(0x18, a);
    g_ser.bytes.push_back(0x00);        // noise first
    g_ser.bytes.insert(g_ser.bytes.end(), a, a + 5);
    run(50);
    CHECK(last_of("asr") == "{\"s\":\"asr\",\"a\":0,\"cmd\":\"turn on the lights\",\"cid\":24,\"hn\":2}", "%s", last_of("asr").c_str());
    asr_frame(0x77, a);
    g_ser.bytes.insert(g_ser.bytes.end(), a, a + 5);
    run(50);
    CHECK(last_of("asr") == "{\"s\":\"asr\",\"a\":0,\"cid\":119,\"hn\":3}", "a number not in its table: %s", last_of("asr").c_str());
    keep_lines();
}

// M5Stack's UnitV (V-Function firmware): named by its FUNC line, its findings in the UnitV2's compact
// line (boxes at 640 x 480), the UnitV2 again when one is plugged in its place
static void test_unitv(void)
{
    fresh();
    g_ser.rx = 8;
    run(500);
    g_ser.out.push_back("{\"FUNC\":\"FACE DETECT\",\"count\":1,\"0\":{\"x\":40,\"y\":30,\"w\":60,\"h\":80,\"value\":0.9,\"classid\":0,"
                        "\"index\":0,\"objnum\":1}}");
    run(300);
    CHECK(has(last_port("uart"), "\"unit\":\"UNITV\""), "named by its line: %s", last_port("uart").c_str());
    CHECK(last_of("unitv2") == "{\"s\":\"unitv2\",\"fn\":\"FACE DETECT\",\"n\":1,\"o\":[[\"face\",90,80,60,120,160]]}", "%s",
          last_of("unitv2").c_str());
    CHECK(last_of("uart").empty(), "no one's message: %s", last_of("uart").c_str());
    g_ser.out.push_back("{\"running\":\"Face Detector\",\"num\":0,\"face\":[]}");
    run(300);
    CHECK(has(last_port("uart"), "\"unit\":\"UNITV2\""), "a UnitV2 in its place: %s", last_port("uart").c_str());
    keep_lines();
}

// M5Stack's Laser RX and TX: picked by the port's mode (neither can be found by itself); the beam's
// breaks counted (a serial link's bits are none), the laser switched, blinked and lent to a link;
// AUTO again finds the units as before
static void test_laser(void)
{
    fresh();
    g_laser = 1;
    run(500);
    CHECK(last_port("laser").empty(), "AUTO: a laser is not looked for");
    ctl("mode key");
    run(100);
    CHECK(has(last_port("gpio"),"KEY"), "manual Key mode");
    g_laser = 0;
    run(5);
    g_laser = 1;
    run(40);
    CHECK(has(last_of("key"),"\"presses\":0"), "bounce ignored");
    g_laser = 0;
    run(120);
    CHECK(has(last_of("key"),"\"pressed\":1,\"presses\":1"), "key pressed");
    g_laser = 1;
    run(80);
    CHECK(has(last_of("key"),"\"holdms\":120"), "released %s",last_of("key").c_str());
    ctl("mode laser-rx");
    run(100);
    CHECK(has(last_port("laser"), "\"unit\":\"LASER RX\""), "%s", last_port("laser").c_str());
    CHECK(last_of("laserrx") == "{\"s\":\"laserrx\",\"a\":0,\"beam\":1,\"brk\":0,\"brkms\":0}", "%s", last_of("laserrx").c_str());
    for (int i = 0; i < 10; i++) {        // 9600 baud over the beam: lows of about a millisecond
        g_laser = 0;
        run(2);
        g_laser = 1;
        run(2);
    }
    CHECK(has(last_of("laserrx"), "\"brk\":0"), "a link's bits are no break: %s", last_of("laserrx").c_str());
    g_laser = 0;
    run(300);
    CHECK(has(last_of("laserrx"), "\"beam\":0,\"brk\":1"), "broken: %s", last_of("laserrx").c_str());
    g_laser = 1;
    run(100);
    std::string l = last_of("laserrx");
    CHECK(has(l, "\"beam\":1,\"brk\":1,\"brkms\":300"), "back, the break's length: %s", l.c_str());

    ctl("mode laser-tx");
    g_laser = -1;
    run(100);
    CHECK(has(last_port("laser"), "\"unit\":\"LASER TX\""), "%s", last_port("laser").c_str());
    CHECK(g_pin[0].mode == OUTPUT && g_pin[0].out == HIGH, "yellow out, high: the laser on");
    ctl("laser off");
    run(10);
    CHECK(g_pin[0].out == LOW && has(last_of("lasertx"), "\"laser\":0"), "%s", last_of("lasertx").c_str());
    ctl("laser blink 200");
    int flips = 0, was = g_pin[0].out;
    for (int i = 0; i < 500; i++) {
        run(2);
        if (g_pin[0].out != was) flips++;
        was = g_pin[0].out;
    }
    CHECK(flips >= 9 && flips <= 11, "200 ms: on 100, off 100 (%d flips a second)", flips);
    ctl("laser blink 5");
    run(10);
    CHECK(has(last_of("grove"), "blink 50-10000"), "%s", last_of("grove").c_str());
    ctl("laser link on");
    run(10);
    CHECK(g_ser.open && has(last_of("lasertx"), "\"link\":1"), "%s", last_of("lasertx").c_str());
    ctl("laser on");
    run(10);
    CHECK(has(last_of("grove"), "link off first"), "%s", last_of("grove").c_str());
    ctl("laser link off");
    run(10);
    CHECK(!g_ser.open && g_pin[0].mode == OUTPUT, "the pin the GPIO's again");

    ctl("mode auto");                     // AUTO: an I2C unit found as ever
    g_chips.push_back(new FakeSht3x);
    run(1500);
    CHECK(has(last_port("i2c"), "sht30@44"), "%s", last_port("i2c").c_str());
    ctl("mode bogus");
    run(10);
    CHECK(has(last_of("grove"), "mode auto, laser-rx"), "%s", last_of("grove").c_str());
    ctl("mode auto");
    keep_lines();
}

// mono_core: every line as large as fits, nothing cut, centred
static void test_mono(void)
{
    char l[MONO_LINES][MONO_LINE + 1];
    CHECK(mono_split("A|BC|DEF|GH", l) == 3, "three lines at most");
    uint8_t fb[72 * 5];
    mono_t m = { fb, 72, 40 };
    mono_render(&m, "A VERY LONG LINE INDEED THAT WILL NOT FIT");
    int lit = 0;
    for (uint8_t b : fb) lit += __builtin_popcount(b);
    CHECK(lit > 0, "a long line drawn smaller, not dropped");
    CHECK(mono_width(3, 2) == 22, "%d", mono_width(3, 2));
}

// ------------------------------------------------------------------ the cases

static void test_nothing(void)
{
    fresh();
    run(500);                           // the first look says what it found, even nothing
    CHECK(last_report() == "{\"port\":\"none\"}", "an empty port: %s", last_report().c_str());
    CHECK(!Wire.on, "an empty port: the pins let go");
    keep_lines();
}

// A number from a line's "key": NAN without one.
static double num_of(const std::string &l, const char *key)
{
    std::string k = std::string("\"") + key + "\":";
    size_t at = l.find(k);
    return at == std::string::npos ? NAN : atof(l.c_str() + at + k.size());
}

// The gaps between whole frames from frame i on: the most, and how many in [lo, hi] ms.
static uint32_t max_gap(size_t from, int *in = nullptr, uint32_t lo = 0, uint32_t hi = 0)
{
    uint32_t most = 0;
    if (in) *in = 0;
    for (size_t i = from + 1; i < g_h.frameAt.size(); i++) {
        uint32_t g = g_h.frameAt[i] - g_h.frameAt[i - 1];
        most = std::max(most, g);
        if (in && g >= lo && g <= hi) (*in)++;
    }
    return most;
}

static void test_mlx(void)
{
    fresh();
    auto *m = new FakeMlx;
    g_chips.push_back(m);
    uint32_t t0 = g_ms;
    run(6000);
    std::string rep = last_report();
    CHECK(has(rep, "\"unit\":\"THERMAL\"") && has(rep, "\"list\":\"mlx90640@33\"") && has(rep, "\"sda\":8"), "the report: %s", rep.c_str());
    CHECK(Wire.hz == 400000, "400 kHz with the camera alone on the bus: %u", Wire.hz);
    CHECK(s_mlx && s_mlx->p.gainEE == 6383, "its calibration from its EEPROM");
    CHECK(m->code() == MLX_FAST && m->rateWrites == 1 && (m->ctrl & ~0x0380) == (0x1901 & ~0x0380),
          "its refresh set to 16 a second, the rest of its control register as it was: 0x%04X, %u writes", m->ctrl, m->rateWrites);
    // a frame after every subpage, 16 a second, once the first four at the new refresh are let go
    CHECK(g_h.frames >= 75, "frames: %d after 6 s", g_h.frames);
    CHECK(g_h.pieces >= g_h.frames * 4 && g_h.pieces <= g_h.frames * 4 + 3, "four pieces a frame: %d for %d", g_h.pieces, g_h.frames);
    if (!g_h.frameAt.empty())
        CHECK(g_h.frameAt[0] - t0 >= 500 + 3 * 62 && g_h.frameAt[0] - t0 <= 1000, "the first frame once the camera settled: %u ms in",
              g_h.frameAt[0] - t0);
    int in = 0;
    uint32_t most = max_gap(1, &in, 56, 68);
    CHECK(most <= 70 && in >= (int)g_h.frameAt.size() - 3, "a frame every 62 ms: the longest gap %u ms, %d of %zu gaps 56-68 ms", most,
          in, g_h.frameAt.size() - 1);
    bool seq = true;
    for (size_t i = 1; i < g_h.frameSeq.size(); i++) seq &= (uint8_t)(g_h.frameSeq[i - 1] + 1) == g_h.frameSeq[i];
    CHECK(seq, "every frame made reached the S3, in order");
    CHECK(s_tn.lost == 0 && s_tn.mixed == 0 && s_tn.dropped == 0, "none lost (%u), read across the next (%u) or dropped (%u)", s_tn.lost,
          s_tn.mixed, s_tn.dropped);
    CHECK(s_tn.reads && s_tn.readMax < 50000, "a subpage read in %.1f ms at the most (the camera's next lands 62 ms on)",
          s_tn.readMax / 1000.0);
    const link_thermal_t &h = g_h.img.h;
    CHECK(h.chip == LINK_THERMAL_MLX90640 && h.addr == 0x33 && h.w == 32 && h.h == 24, "32 x 24 from 0x33");
    int hot = 0;
    for (int i = 0; i < 768; i++)
        if (g_h.img.px[i] > g_h.img.px[hot]) hot = i;
    CHECK(hot == m->hot && g_h.img.px[hot] == 255, "the hot pixel is the hottest: %d (want %d)", hot, m->hot);
    // the scene, through the C5's whole pipeline: 25 C, one pixel at 60 C
    float lo = h.lo / 100.0f, hi = h.hi / 100.0f, ctr = h.ctr / 100.0f;
    CHECK(fabsf(lo - 25.0f) < 0.05f && fabsf(hi - 60.0f) < 0.05f, "coldest %.3f hottest %.3f: the scene's 25 and 60", lo, hi);
    CHECK(fabsf(ctr - 25.0f) < 0.05f, "the centre is the scene's: %.3f", ctr);
    // every other pixel at the scene's 25 C, to within a raw count's step at the least sensitive
    // pixels (the corners, about 0.15 C) and a byte's (0.14 C)
    float worst = 0;
    for (int i = 0; i < 768; i++) {
        if (i == m->hot) continue;
        float d = fabsf(lo + g_h.img.px[i] * (hi - lo) / 255.0f - 25.0f);
        if (d > worst) worst = d;
    }
    CHECK(worst < 0.35f, "every other pixel at 25 C: worst off by %.3f", worst);
    CHECK(h.amb != INT16_MIN && fabsf(h.amb / 100.0f - (39.18f - 8.0f)) < 0.05f, "the surroundings: Ta - 8 = %.2f", h.amb / 100.0f);
    // no LINE SENSOR readings of its own: they ride in the pieces
    CHECK(last_of("mlx90640").empty(), "no reading lines for the camera");
    // streaming alone: no look for more every 30 s (each would stop the bus), the frames steady, and
    // its numbers every 10 s
    uint32_t lookAt = s_lookAt;
    size_t f1 = g_h.frameAt.size();
    run(RELOOK_MS + 5000);
    CHECK(s_lookAt == lookAt, "not looked past while it streams alone (looked %u ms on)", s_lookAt - lookAt);
    most = max_gap(f1, &in, 56, 68);
    CHECK(most <= 70 && in >= (int)(g_h.frameAt.size() - f1) - 3, "35 s on, a frame every 62 ms still: the longest gap %u ms", most);
    std::string stat = last_of("thermal_stat");
    CHECK(has(stat, "\"unit\":\"THERMAL\"") && num_of(stat, "set") == 16 && fabs(num_of(stat, "subs") - 16) < 0.6 &&
              num_of(stat, "lost") == 0 && num_of(stat, "mixed") == 0 && fabs(num_of(stat, "sent") - 16) < 0.6 &&
              num_of(stat, "dropped") == 0 && num_of(stat, "read") > 30 && num_of(stat, "readmax") < 50,
          "its numbers: %s", stat.c_str());
    CHECK(said("thermal_stat") >= 3, "on the C5's console too, every 10 s: %d", said("thermal_stat"));
    // the link backed up: pieces wait, none lost, no frame half sent; the newest goes after
    Serial0.room = 0;
    int f0 = g_h.frames;
    run(1500);
    CHECK(g_h.frames == f0, "nothing goes while the link has no room");
    Serial0.room = 4096;
    run(1500);
    CHECK(g_h.frames > f0 + 15 && g_h.img.lost == 0, "then whole frames again: %d (lost %u)", g_h.frames - f0, g_h.img.lost);
    // pulled out
    g_chips.clear();
    delete m;
    run(10000);
    CHECK(last_report() == "{\"port\":\"none\"}", "pulled out: %s", last_report().c_str());
    CHECK(!s_mlx, "its stream freed");
    keep_lines();

    // Seeed's MLX90641 (16 x 12): named, never streamed
    fresh();
    m = new FakeMlx;
    m->mlx90641 = true;
    g_chips.push_back(m);
    run(4000);
    CHECK(has(last_report(), "\"unit\":\"THERMAL 16X12\"") && has(last_report(), "mlx90641@33"), "an MLX90641: %s", last_report().c_str());
    CHECK(!s_mlx && g_h.frames == 0, "not read");
    keep_lines();
}

// The MLX90640's refresh kept to what the bus can read: set again after a reset, 4 a second at
// 100 kHz, slower when its reads keep landing across the next subpage.
static void test_mlx_rate(void)
{
    // its supply dips mid-stream: its refresh back to 2 a second; set again, the frames back
    fresh();
    auto *m = new FakeMlx;
    g_chips.push_back(m);
    run(3000);
    CHECK(m->code() == MLX_FAST && g_h.frames > 20, "streaming: %d frames", g_h.frames);
    m->reset();
    size_t f0 = g_h.frameAt.size();
    uint32_t at = g_ms;
    run(2500);
    CHECK(m->code() == MLX_FAST && m->rateWrites == 2, "its refresh set again: code %d, %u writes", m->code(), m->rateWrites);
    CHECK(g_h.frameAt.size() > f0 + 15, "and its frames back: %zu", g_h.frameAt.size() - f0);
    if (g_h.frameAt.size() > f0 + 2) {
        size_t k = g_h.frameAt.size() - 1;
        while (k > f0 && g_h.frameAt[k] - g_h.frameAt[k - 1] < 100) k--;   // the gap the reset left
        CHECK(g_h.frameAt[k] - at < 1300, "the first again %u ms after the reset", g_h.frameAt[k] - at);
        CHECK(max_gap(k) <= 70, "then every 62 ms: the longest gap %u", max_gap(k));
    }
    keep_lines();

    // a 100 kHz part beside it (an NCIR): the bus at 100 kHz, the camera at 4 a second, every subpage read whole
    fresh();
    m = new FakeMlx;
    g_chips.push_back(m);
    g_chips.push_back(new FakeMlx90614);
    run(6000);
    CHECK(Wire.hz == 100000 && m->code() == MLX_SLOW, "100 kHz, 4 a second: %u Hz, code %d", Wire.hz, m->code());
    int in = 0;
    size_t n = g_h.frameAt.size();
    uint32_t most = max_gap(n > 12 ? n - 12 : 0, &in, 240, 262);
    CHECK(n >= 15 && most <= 262 && in >= 9, "a frame every 250 ms: %zu frames, the longest gap %u, %d of the last 11 in 240-262", n,
          most, in);
    CHECK(s_tn.mixed == 0 && s_tn.readMax < 200000, "each subpage read whole: %u across the next, %.1f ms at most", s_tn.mixed,
          s_tn.readMax / 1000.0);
    CHECK(!last_of("mlx90614").empty(), "and the NCIR read beside it");
    keep_lines();

    // reads that drag (3 ms more a transfer: 80 ms a subpage, past the 62 the camera gives at 16 a
    // second): every one lands across the next, so it is set to 8 a second, and reads whole there
    fresh();
    m = new FakeMlx;
    m->slowUs = 3000;
    g_chips.push_back(m);
    run(8000);
    CHECK(m->code() == MLX_FAST - 1, "set to 8 a second: code %d", m->code());
    n = g_h.frameAt.size();
    most = max_gap(n > 12 ? n - 12 : 0, &in, 115, 135);
    CHECK(n >= 15 && most <= 135 && in >= 9, "a frame every 125 ms: %zu frames, the longest gap %u, %d of the last 11 in 115-135", n,
          most, in);
    keep_lines();
}

static void test_thermal2(void)
{
    fresh();
    auto *t = new FakeThermal2;
    g_chips.push_back(t);
    run(5000);
    CHECK(has(last_report(), "\"unit\":\"THERMAL2\"") && has(last_report(), "thermal2@32"), "%s", last_report().c_str());
    CHECK(Wire.hz == 400000, "400 kHz: %u", Wire.hz);
    // set as M5Stack's SmoothDraw demo sets it, written only where it differed (it keeps them in its flash)
    CHECK(t->img[0x0B] == 6 && t->img[0x0C] == 8 && t->img[0x0A] == 0x04 && t->img[0x10] == 0xFF && t->img[0x11] == 0 &&
              t->setWrites == 2,
          "32 a second, noise filter 8, auto refresh, the whole frame, no alarms; 2 writes: %u %u 0x%02X 0x%02X %u, %u writes",
          t->img[0x0B], t->img[0x0C], t->img[0x0A], t->img[0x10], t->img[0x11], t->setWrites);
    int in = 0;
    uint32_t most = max_gap(1, &in, 30, 33);
    CHECK(g_h.frames >= 140 && most <= 34 && in >= g_h.frames - 3, "a frame after each of its subpages (32 a second): %d in 5 s, "
          "the longest gap %u ms, %d of %d 30-33 ms", g_h.frames, most, in, g_h.frames - 1);
    CHECK(s_tn.made == 0 || s_tn.dropped == 0, "none replaced before it went: %u", (unsigned)s_tn.dropped);
    const link_thermal_t &h = g_h.img.h;
    CHECK(h.chip == LINK_THERMAL_THERMAL2 && h.w == 32 && h.h == 24 && h.amb == INT16_MIN, "a Thermal2 frame, no surroundings");
    // every pixel from the merged subpages, to within the 1/128 C the unit sends and a byte's step
    // (this end's frames as they come: g_h.img turns nothing round)
    float lo = h.lo / 100.0f, hi = h.hi / 100.0f, worst = 0;
    for (int y = 0; y < 24; y++)
        for (int x = 0; x < 32; x++) {
            float got = lo + g_h.img.px[y * 32 + x] * (hi - lo) / 255.0f, want = t->temp(x, y);
            if (fabsf(got - want) > worst) worst = fabsf(got - want);
        }
    CHECK(worst < (hi - lo) / 255.0f + 0.02f, "every pixel where it belongs: worst %.3f C", worst);
    CHECK(fabsf(lo - 20.0f) < 0.02f && fabsf(hi - (20 + 20 * 0.5f + 0.5f + 30)) < 0.02f, "coldest %.2f hottest %.2f", lo, hi);
    std::string stat = last_of("thermal_stat");
    CHECK(stat.empty() || (has(stat, "\"unit\":\"THERMAL2\"") && num_of(stat, "set") == 32), "its numbers: %s", stat.c_str());

    // set up again (the bus's clock back where it was): nothing written, it is so already
    uint32_t w = t->setWrites;
    int f0 = g_h.frames;
    s_t2->step = T2_CONF;
    run(1000);
    CHECK(t->setWrites == w && g_h.frames - f0 >= 28, "set up again: %u writes, %d frames", t->setWrites - w, g_h.frames - f0);

    // the display asks for others (SENSORS' OPTIONS, sensors.cpp every few seconds): written once, from the next
    // step, and the frames come at the new pace; the same again writes nothing; a malformed one is refused
    {
        static const char slow[] = "thermal 4 12", same[] = "thermal 4 12", bad[] = "thermal 9 1";
        w = t->setWrites;
        grove_ctl((const uint8_t *)slow, (int)sizeof slow - 1);
        run(200);
        CHECK(t->img[0x0B] == 4 && t->img[0x0C] == 12 && t->setWrites == w + 2 && s_t2->rate == 4 && s_t2->noise == 12,
              "8 a second, noise filter 12: %u %u, %u writes", t->img[0x0B], t->img[0x0C], t->setWrites - w);
        f0 = g_h.frames;
        run(3000);
        CHECK(g_h.frames - f0 >= 20 && g_h.frames - f0 <= 26, "8 a second: %d frames in 3 s", g_h.frames - f0);
        grove_ctl((const uint8_t *)same, (int)sizeof same - 1);
        run(200);
        CHECK(t->setWrites == w + 2, "asked again: nothing written (%u)", t->setWrites - w);
        grove_ctl((const uint8_t *)bad, (int)sizeof bad - 1);
        run(20);
        CHECK(has(last_of("grove"), "bad thermal") && s_t2Rate == 4, "refused: %s", last_of("grove").c_str());
        // faster than the bus carries (64 wants 800 kHz): its fastest at 400 kHz, 32
        static const char fast[] = "thermal 7 8";
        grove_ctl((const uint8_t *)fast, (int)sizeof fast - 1);
        run(1000);
        CHECK(t->img[0x0B] == 6 && t->img[0x0C] == 8 && s_t2->rate == 6, "64 asked: 32 set (%u), filter 8 (%u)", t->img[0x0B],
              t->img[0x0C]);
        f0 = g_h.frames;
        run(1000);
        CHECK(g_h.frames - f0 >= 28, "32 a second again: %d", g_h.frames - f0);
        w = t->setWrites;
    }

    // a read cut short (a noisy lead): the frame stays loaded, read again
    t->failReads = 3;
    f0 = g_h.frames;
    run(1000);
    CHECK(t->failReads == 0 && g_h.frames - f0 >= 28 && !s_t2->ask, "three transfers lost: %d frames in 1 s", g_h.frames - f0);

    // the scene warming a degree a subpage: the half not read this time is a subpage behind, a comb
    // along every column; filled in from its new neighbours (thermal_chess_fill), it is not
    t->step = 1.0f;
    run(500);
    float comb = 0;
    lo = h.lo / 100.0f, hi = h.hi / 100.0f;
    for (int y = 1; y < 23; y++)
        for (int x = 1; x < 31; x++) {
            if (abs(x - 20) <= 2 && abs(y - 5) <= 2) continue;   // the hot spot's own edges
            auto at = [&](int xx, int yy) { return lo + g_h.img.px[yy * 32 + xx] * (hi - lo) / 255.0f; };
            float d = fabsf(at(x, y) - (at(x - 1, y) + at(x + 1, y)) / 2);
            if (d > comb) comb = d;
        }
    CHECK(comb < 0.3f, "no comb while it warms: %.2f C between a pixel and its neighbours", comb);
    // still again: every frame the camera's own readings, the hot pixel in each (M5's own rule, measured
    // against what it drew, would fill it with its neighbours' every other frame from here on)
    t->step = 0;
    run(300);
    int steady = 0;
    float worstHi = 0;
    for (int k = 0; k < 16; k++) {
        int f = g_h.frames;
        while (g_h.frames == f) run(2);
        float hot = g_h.img.h.hi / 100.0f;
        if (fabsf(hot - 60.5f) < 0.05f) steady++;
        else worstHi = hot;
    }
    CHECK(steady == 16, "the hot pixel in each of 16 frames once still: %d (one showed %.2f)", steady, worstHi);
    keep_lines();

    // set by something else: auto refresh off, its own LED and buzzer on, alarms on; all as M5's demo
    fresh();
    t = new FakeThermal2;
    t->img[0x0A] = 0x03;
    t->img[0x0B] = 6;
    t->img[0x0C] = 8;
    t->img[0x10] = 0x33;                // its statistics over the middle only
    t->img[0x11] = 0x03;
    g_chips.push_back(t);
    run(3000);
    CHECK(t->img[0x0A] == 0x04 && t->img[0x10] == 0xBF && t->img[0x11] == 0 && t->setWrites == 3,
          "auto refresh on, its LED, buzzer and alarms off, the whole frame (M5's 15 x 11): 0x%02X 0x%02X 0x%02X, %u writes",
          t->img[0x0A], t->img[0x10], t->img[0x11], t->setWrites);
    CHECK(g_h.frames >= 60, "and its frames: %d", g_h.frames);
    keep_lines();

    // a unit that does not load its frames by itself (its auto refresh not taken): none for T2_ASK_MS,
    // then each asked for once the last is read
    fresh();
    t = new FakeThermal2;
    t->noAuto = true;
    g_chips.push_back(t);
    run(3000);
    CHECK(s_t2 && s_t2->ask && g_h.frames >= 60, "asked for: %d frames in 3 s", g_h.frames);
    keep_lines();

    // seen while it boots (its ID reads 0): unknown at first, told apart at a look 3 s later
    fresh();
    t = new FakeThermal2;
    t->bootAt = g_ms + 400;
    g_chips.push_back(t);
    run(1000);
    CHECK(has(last_report(), "\"unit\":\"I2C 0x32\""), "unknown while it boots: %s", last_report().c_str());
    run(4000);
    CHECK(has(last_report(), "\"unit\":\"THERMAL2\""), "then told apart: %s", last_report().c_str());
    CHECK(g_h.frames >= 1, "and its frames come");
    keep_lines();
    // something that never says what it is: asked again LOOK_MS apart ID_TRIES times, then at every
    // look RELOOK_MS apart, named by its address meanwhile
    fresh();
    auto *x = new Reg8;
    x->addr = 0x3A;                     // an address no unit of M5Stack's has (0x3C: the OLEDs, grove-m5)
    x->r[0xFF] = 0x42;
    g_chips.push_back(x);
    run(20000);
    CHECK(has(last_report(), "\"unit\":\"I2C 0x3A\"") && s_ndev == 1 && s_dev[0].tries == ID_TRIES && !s_retry,
          "unknown after %d looks (%d): %s", ID_TRIES, s_ndev ? s_dev[0].tries : -1, last_report().c_str());
    run(RELOOK_MS);
    CHECK(s_ndev == 1 && s_dev[0].tries == ID_TRIES + 1 && !s_retry, "asked again a RELOOK_MS on: %d", s_ndev ? s_dev[0].tries : -1);
    keep_lines();
}

static void test_distance(void)
{
    fresh();
    auto *v = new FakeVL53L0X;
    g_chips.push_back(v);
    run(3000);
    CHECK(has(last_report(), "\"unit\":\"TOF\""), "%s", last_report().c_str());
    CHECK(last_of("vl53l0x") == "{\"s\":\"vl53l0x\",\"a\":41,\"mm\":523}", "%s", last_of("vl53l0x").c_str());
    CHECK(v->ranging, "set up by Pololu's library, ranging back to back");
    v->step = 1;                        // a hand coming nearer: every reading new
    int n0 = (int)g_h.lines.size();
    run(2000);
    CHECK((int)g_h.lines.size() - n0 >= 6, "four readings a second as they change: %d in 2 s", (int)g_h.lines.size() - n0);
    v->step = 0;                        // still: the same reading again only every SAME_MS
    run(500);
    n0 = (int)g_h.lines.size();
    run(1500);
    CHECK((int)g_h.lines.size() - n0 <= 1, "the same reading again once in 2 s at most: %d in 1.5 s", (int)g_h.lines.size() - n0);
    keep_lines();

    fresh();
    auto *l = new FakeVL53L1X;
    g_chips.push_back(l);
    run(3000);
    CHECK(has(last_report(), "\"unit\":\"TOF4M\""), "%s", last_report().c_str());
    // its 1234 mm through Pololu's gain correction (x 2011 / 2048, as ST's API)
    CHECK(last_of("vl53l1x") == "{\"s\":\"vl53l1x\",\"a\":41,\"mm\":1212}", "%s", last_of("vl53l1x").c_str());
    CHECK(l->r[0x0060] == 0x0F && l->r[0x0063] == 0x0D && l->r[0x0069] == 0xB8 && l->r[0x0087] == 0x40,
          "long distance mode (Pololu's VCSEL periods), ranging back to back");
    l->status = 4;                      // a signal failure: nothing to range on
    run(1000);
    CHECK(last_of("vl53l1x") == "{\"s\":\"vl53l1x\",\"a\":41,\"mm\":-1}", "nothing in range: %s", last_of("vl53l1x").c_str());
    keep_lines();

    fresh();
    auto *u = new FakeRcwl;
    g_chips.push_back(u);
    run(3000);
    CHECK(has(last_report(), "\"unit\":\"SONIC\""), "%s", last_report().c_str());
    CHECK(last_of("sonic") == "{\"s\":\"sonic\",\"a\":87,\"mm\":1234}", "%s", last_of("sonic").c_str());
    u->um = 4600000;                    // past 4.5 m: no echo
    run(1500);
    CHECK(last_of("sonic") == "{\"s\":\"sonic\",\"a\":87,\"mm\":-1}", "no echo: %s", last_of("sonic").c_str());
    keep_lines();
    fresh();                            // 1.118 m: its top byte the MAX30100's part ID, and still the ultrasonic
    u = new FakeRcwl;
    u->um = 0x11'1111;
    g_chips.push_back(u);
    run(3000);
    CHECK(has(last_report(), "\"unit\":\"SONIC\""), "a distance that reads like a part ID: %s", last_report().c_str());
    keep_lines();

    fresh();
    g_chips.push_back(new FakeMax30100);
    run(3000);
    CHECK(has(last_report(), "\"unit\":\"HEART\"") && has(last_report(), "max30100@57"), "%s", last_report().c_str());
    keep_lines();
}

static void test_ir_and_more(void)
{
    fresh();
    auto *n1 = new FakeMlx90614;
    g_chips.push_back(n1);
    run(3000);
    CHECK(has(last_report(), "\"unit\":\"NCIR\""), "%s", last_report().c_str());
    CHECK(last_of("mlx90614") == "{\"s\":\"mlx90614\",\"a\":90,\"obj\":38.01,\"amb\":24.63}", "%s", last_of("mlx90614").c_str());
    CHECK(!n1->slept, "never sent its sleep command");
    keep_lines();

    fresh();
    g_chips.push_back(new FakeNcir2);
    run(3000);
    CHECK(has(last_report(), "\"unit\":\"NCIR2\""), "%s", last_report().c_str());
    CHECK(last_of("ncir2") == "{\"s\":\"ncir2\",\"a\":90,\"obj\":37.12}", "%s", last_of("ncir2").c_str());
    keep_lines();

    fresh();
    auto *p = new FakeSths;
    g_chips.push_back(p);
    run(3000);
    CHECK(has(last_report(), "\"unit\":\"TMOS PIR\""), "%s", last_report().c_str());
    CHECK(last_of("sths34pf80") == "{\"s\":\"sths34pf80\",\"a\":90,\"pres\":1,\"mot\":0,\"amb\":23.5}", "%s", last_of("sths34pf80").c_str());
    CHECK(p->r[0x20] == 0x15, "4 Hz, block data update");
    keep_lines();

    fresh();
    g_chips.push_back(new FakeScales);
    run(3000);
    CHECK(has(last_report(), "\"unit\":\"WEIGHT\""), "%s", last_report().c_str());
    CHECK(last_of("scales") == "{\"s\":\"scales\",\"a\":38,\"wt\":123.4}", "%s", last_of("scales").c_str());
    CHECK(Wire.hz == 100000, "100 kHz");
    keep_lines();

    fresh();
    g_chips.push_back(new FakeKmeter);
    run(3000);
    CHECK(has(last_report(), "\"unit\":\"KMETER\""), "%s", last_report().c_str());
    CHECK(last_of("kmeter") == "{\"s\":\"kmeter\",\"a\":102,\"tp\":512.25,\"amb\":24.10}", "%s", last_of("kmeter").c_str());
    keep_lines();
}

static void test_wiring_and_hub(void)
{
    // the Seeed wiring (SDA on white)
    fresh();
    auto *v = new FakeVL53L0X;
    v->sda = 9;
    g_chips.push_back(v);
    run(3000);
    CHECK(has(last_report(), "\"sda\":9,\"scl\":8") && has(last_report(), "\"unit\":\"TOF\""), "Seeed's wiring: %s", last_report().c_str());
    CHECK(!last_of("vl53l0x").empty(), "read on it");
    keep_lines();

    // a PaHub with the sonic unit on its channel 2: each channel looked at alone, the unit found on its
    // own, and read with its channel alone open (two units of the same address on two channels never
    // answer at once)
    fresh();
    g_hub = true;
    g_chips.push_back(new FakeHub);
    auto *u = new FakeRcwl;
    u->hubCh = 2;
    g_chips.push_back(u);
    run(4000);
    std::string rep = last_port("i2c");
    CHECK(has(rep, "\"unit\":\"PAHUB\"") && has(rep, "pahub@70") && has(rep, "\"hub\":[2]"), "the hub: %s", rep.c_str());
    CHECK(last_hub(2) == "{\"port\":\"hub\",\"ch\":2,\"unit\":\"SONIC\",\"list\":\"sonic@57\"}", "its channel 2: %s",
          last_hub(2).c_str());
    CHECK(g_hubMask == 0x04, "its channel alone open: %02X", g_hubMask);
    CHECK(last_of("sonic") == "{\"s\":\"sonic\",\"a\":87,\"ch\":2,\"mm\":1234}", "read through it: %s", last_of("sonic").c_str());
    keep_lines();

    // two units behind it: each channel's line, each read in turn
    fresh();
    g_hub = true;
    g_chips.push_back(new FakeHub);
    auto *t0 = new FakeVL53L0X;
    t0->hubCh = 0;
    g_chips.push_back(t0);
    auto *sc = new FakeScales;
    sc->hubCh = 5;
    g_chips.push_back(sc);
    run(4000);
    rep = last_port("i2c");
    CHECK(has(rep, "\"hub\":[0,5]"), "two channels: %s", rep.c_str());
    CHECK(has(last_hub(0), "\"unit\":\"TOF\"") && has(last_hub(5), "\"unit\":\"WEIGHT\""), "%s %s", last_hub(0).c_str(),
          last_hub(5).c_str());
    CHECK(last_of("vl53l0x") == "{\"s\":\"vl53l0x\",\"a\":41,\"ch\":0,\"mm\":523}", "%s", last_of("vl53l0x").c_str());
    CHECK(last_of("scales") == "{\"s\":\"scales\",\"a\":38,\"ch\":5,\"wt\":123.4}", "%s", last_of("scales").c_str());
    keep_lines();
}

// A UnitV2 on the port (its TX resting high on the yellow line): taken as a serial unit, never as I2C;
// the S3's switch (its rate, then the function, as sensors_cam_run sends them) goes to it; its findings
// come back as the S3's compact line, CAM_MS apart at most and the same again only every SAME_MS; its
// answer to a switch at once; a line too long for the C5 still says a camera is there; pulled out:
// the port empty again.
static void test_unitv2(void)
{
    fresh();
    g_ser.rx = 8;
    run(500);
    CHECK(last_port("uart") == "{\"port\":\"uart\",\"rx\":8,\"tx\":9,\"baud\":38400,\"unit\":\"SERIAL\"}", "a serial unit: %s",
          last_port("uart").c_str());
    CHECK(!Wire.on, "never opened as I2C");

    static const char baud[] = "baud 115200";
    grove_ctl((const uint8_t *)baud, (int)sizeof baud - 1);
    char cmd[96];
    int n = uv2_cmd("Face Detector", cmd, sizeof cmd);
    grove_send((const uint8_t *)cmd, n, 0);
    run(100);
    CHECK(last_of("uart") == "{\"s\":\"uart\",\"sent\":" + std::to_string(n) + ",\"id\":0}", "the switch sent: %s",
          last_of("uart").c_str());
    CHECK(g_ser.baud == 115200 && has(last_port("uart"), "\"baud\":115200"), "at its rate: %s", last_port("uart").c_str());
    CHECK(g_ser.got.size() == 1 && g_ser.got[0] == "{\"function\":\"Face Detector\",\"args\":\"\"}\n", "its command: %s",
          g_ser.got.empty() ? "" : g_ser.got[0].c_str());

    g_ser.out.push_back("{\"msg\":\"function switched to Face Detector.\"}");
    run(10);
    CHECK(has(last_port("uart"), "\"unit\":\"UNITV2\""), "named by its answer: %s", last_port("uart").c_str());
    CHECK(last_of("unitv2") == "{\"s\":\"unitv2\",\"msg\":\"function switched to Face Detector.\"}", "its answer: %s",
          last_of("unitv2").c_str());

    static const char face[] = "{\"running\":\"Face Detector\",\"num\":1,\"face\":[{\"x\":100,\"y\":80,\"w\":120,\"h\":140,"
                               "\"prob\":0.9}]}";
    int before = (int)g_h.lines.size();
    for (int i = 0; i < 25; i++) {      // a line every 40 ms, the same face: sent once
        g_ser.out.push_back(face);
        run(40);
    }
    int sent = 0;
    for (int i = before; i < (int)g_h.lines.size(); i++) sent += has(g_h.lines[i], "\"s\":\"unitv2\"");
    CHECK(sent == 1, "the same findings once in a second: %d", sent);
    CHECK(has(last_of("unitv2"), "\"fn\":\"Face Detector\",\"n\":1"), "%s", last_of("unitv2").c_str());
    before = (int)g_h.lines.size();
    for (int i = 0; i < 25; i++) {      // a face moving: at most every CAM_MS
        std::string m = std::string("{\"running\":\"Face Detector\",\"num\":1,\"face\":[{\"x\":") + std::to_string(100 + i) +
                        ",\"y\":80,\"w\":120,\"h\":140,\"prob\":0.9}]}";
        g_ser.out.push_back(m);
        run(40);
    }
    sent = 0;
    for (int i = before; i < (int)g_h.lines.size(); i++) sent += has(g_h.lines[i], "\"s\":\"unitv2\"");
    CHECK(sent >= 4 && sent <= 6, "moving: CAM_MS apart (%d in 1 s)", sent);
    run(300);                           // the newest goes once it is due
    CHECK(has(last_of("unitv2"), "\"o\":[[\"face\",90,124,"), "the newest at last: %s", last_of("unitv2").c_str());

    // a camera's line cut by the C5 (past GU_RX_MAX): no findings, but a camera all the same
    fresh();
    g_ser.rx = 8;
    run(100);
    g_ser.out.push_back(std::string("{\"num\":9,\"obj\":[{\"x\":1,\"y\":2,\"w\":3,\"h\":4,\"type\":\"per") +
                        "\",\"running\":\"Object Rec");
    run(10);
    CHECK(has(last_port("uart"), "\"unit\":\"UNITV2\""), "a cut line: %s", last_port("uart").c_str());
    CHECK(last_of("unitv2").empty(), "and nothing of it sent");

    // pulled out: its line low GU_GONE_MS (the C5's pull-down), and the port looked at at once
    g_ser.rx = -1;
    run(GU_GONE_MS - 100);
    CHECK(has(last_report(), "\"port\":\"uart\""), "not gone before GU_GONE_MS: %s", last_report().c_str());
    run(200);
    CHECK(last_port("none") == "{\"port\":\"none\"}" && last_port("none") == last_report(), "gone: %s", last_report().c_str());
    keep_lines();
}

// ------------------------------------------------------------------ the TVOC unit, and swaps

// The C5's loop until ok() holds, at most max ms: how long it took (max + 1: it never did).
static uint32_t wait_for(bool (*ok)(void), uint32_t max)
{
    uint32_t t0 = g_ms;
    while (!ok()) {
        if (g_ms - t0 > max) return max + 1;
        tick_chips();
        grove_tick();
        drain();
        g_ms += 2;
    }
    return g_ms - t0;
}
static bool now_none(void) { return last_report() == "{\"port\":\"none\"}"; }
static bool now_tvoc(void) { return has(last_report(), "\"port\":\"i2c\"") && has(last_report(), "\"unit\":\"TVOC\""); }
static bool now_uart(void) { return has(last_report(), "\"port\":\"uart\""); }
static bool now_temp(void) { return has(last_report(), "\"unit\":\"TEMP / HUMIDITY\""); }
static bool now_58(void) { return has(last_report(), "\"unit\":\"I2C 0x58\""); }
static bool hub_empty(void) { return has(last_report(), "\"unit\":\"PAHUB\"") && has(last_report(), "\"hub\":[]"); }

// Whatever is on the port taken out: its lines fall to the C5's own pulls.
static void unplug(void)
{
    for (FakeChip *c : g_chips) delete c;
    g_chips.clear();
    g_ser.rx = -1;
    g_pullups = false;
    g_hub = false;
    g_synth = false;
    g_sam.there = false;
}
static FakeSgp30 *plug_tvoc(int sda = 8)
{
    auto *v = new FakeSgp30;
    v->sda = sda;
    g_chips.push_back(v);
    return v;
}
// A report: what is on the port, {"port":...}.
static bool is_report(const std::string &l) { return l.compare(0, 8, "{\"port\":") == 0; }
// Reports from line from on that hold x.
static int reports_since(size_t from, const char *x)
{
    int n = 0;
    for (size_t i = from; i < g_h.lines.size(); i++) n += is_report(g_h.lines[i]) && has(g_h.lines[i], x);
    return n;
}

static void test_tvoc(void)
{
    // plugged into an empty port: named at the next look, asked once, set up once, read once a second,
    // its first 15 s no reading (test_tvoc_warm)
    fresh();
    run(500);
    CHECK(now_none(), "empty: %s", last_report().c_str());
    FakeSgp30 *v = plug_tvoc();
    uint32_t t = wait_for(now_tvoc, LOOK_MS + 200);
    CHECK(t <= LOOK_MS + 200 && has(last_report(), "\"list\":\"sgp30@58\""), "empty -> TVOC: %u ms, %s", t, last_report().c_str());
    CHECK(v->asks == 1 && v->inits == 1, "asked %d times, set up %d times", v->asks, v->inits);
    run(3000);
    CHECK(has(last_of("sgp30"), "\"warmup\":") && !has(last_of("sgp30"), "\"tvoc\""), "warming up, no reading: %s",
          last_of("sgp30").c_str());
    run(15000);
    CHECK(last_of("sgp30") == "{\"s\":\"sgp30\",\"a\":88,\"eco2\":450,\"tvoc\":12}", "its readings: %s", last_of("sgp30").c_str());
    CHECK(v->measures >= 17 && v->measures <= 20 && v->inits == 1, "a measurement a second: %d in 18 s, set up %d times", v->measures,
          v->inits);
    keep_lines();

    // every feature set of product type 0 from version 0x20 on (Sensirion's check), and nothing else
    static const struct { uint16_t fs; bool tvoc; } k_fs[] = { { 0x0020, true }, { 0x0022, true }, { 0x0030, true },
                                                               { 0x1022, false }, { 0x0010, false } };
    for (auto &k : k_fs) {
        fresh();
        v = plug_tvoc();
        v->fs = k.fs;
        run(500);
        CHECK(k.tvoc ? now_tvoc() : now_58(), "feature set 0x%04X: %s", k.fs, last_report().c_str());
    }

    // its first answer spoilt on the wire: asked again at once, named at the first look
    fresh();
    v = plug_tvoc();
    v->spoil = 1;
    run(500);
    CHECK(now_tvoc() && v->asks == 2 && v->inits == 1, "a spoilt answer asked again: %s (asked %d times)", last_report().c_str(), v->asks);

    // slower than the datasheet's most (14 ms to its feature set, 15 to a measurement): read again a
    // moment later, never a failure
    fresh();
    v = plug_tvoc();
    v->idMs = 14;
    v->measMs = 15;
    run(500);
    CHECK(now_tvoc(), "a slow one named: %s", last_report().c_str());
    run(17000);
    CHECK(last_of("sgp30") == "{\"s\":\"sgp30\",\"a\":88,\"eco2\":450,\"tvoc\":12}" && v->inits == 1 && s_dev[0].fails == 0,
          "a slow one read: %s, set up %d times", last_of("sgp30").c_str(), v->inits);

    // still starting as a look asks (no answer at all for 150 ms): named at the next look
    fresh();
    run(500);
    run(s_lookAt + LOOK_MS - 50 - g_ms);
    v = plug_tvoc();
    v->startAt = g_ms + 150;
    t = wait_for(now_tvoc, LOOK_MS + 300);
    CHECK(t <= LOOK_MS + 300 && reports_since(0, "\"I2C 0x58\"") == 0, "starting as it was looked for: named in %u ms", t);

    // answering, but not as itself for its first 8 asks (4 looks): unknown meanwhile, asked again
    // RELOOK_MS on, named then
    fresh();
    v = plug_tvoc();
    v->spoil = 8;
    run(500);
    CHECK(now_58(), "not told apart yet: %s", last_report().c_str());
    t = wait_for(now_tvoc, RELOOK_MS + ID_TRIES * LOOK_MS);
    CHECK(t <= RELOOK_MS + ID_TRIES * LOOK_MS && v->inits == 1, "named in the end: %u ms on, asked %d times", t, v->asks);
    keep_lines();
}

// ------------------------------------------------------------------ warming up, the C5's lines and the S3's screen

// The S3's side of it (grove_warm_core.h, as sensors.cpp keeps it): each reading line of the port's own
// unit (or channel g_warmCh's) taken in as it comes; what it shows every 100 ms (g_seen).
struct Seen {
    uint32_t t;
    int left;
};
static gw_warm_t g_warm;
static size_t g_warmSeen;
static int g_warmCh = -1;
static std::vector<Seen> g_seen;

static void s3_fresh(int ch = -1)
{
    memset(&g_warm, 0, sizeof g_warm);
    g_warmSeen = g_h.lines.size();
    g_warmCh = ch;
    g_seen.clear();
}

static int warm_of(const std::string &l)   // a line's "warmup"; -1: none
{
    size_t w = l.find("\"warmup\":");
    return w == std::string::npos ? -1 : atoi(l.c_str() + w + 9);
}

static void s3_take(void)
{
    for (; g_warmSeen < g_h.lines.size(); g_warmSeen++) {
        const std::string &l = g_h.lines[g_warmSeen];
        if (l.compare(0, 6, "{\"s\":\"") != 0) continue;
        size_t c = l.find("\"ch\":");
        if ((c == std::string::npos ? -1 : atoi(l.c_str() + c + 5)) != g_warmCh) continue;
        std::string chip = l.substr(6, l.find('"', 6) - 6);
        gw_take(&g_warm, chip.c_str(), warm_of(l), g_ms);
    }
}

static void run_s3(uint32_t ms)   // run(), the S3 taking each line as it comes
{
    uint32_t end = g_ms + ms, next = g_ms;
    while (g_ms < end) {
        tick_chips();
        grove_tick();
        drain();
        s3_take();
        if (g_ms >= next) {
            g_seen.push_back({ g_ms, gw_left(&g_warm, g_ms) });
            next += 100;
        }
        g_ms += 2;
    }
}

// Since the chip's last IAQ init: its first line says 15, then a line a second, one less each, down to
// 1, no reading among them; then its reading (want) 15 s after the init (16 at most: a second's grace
// while its own 15 s run long on our clock); the S3 saying WARMING UP from the first of those lines to
// that reading, the seconds right to one, counting down, and not before or after.
static void check_warm(const char *what, const FakeSgp30 *v, const char *want)
{
    uint32_t init = v->initAt;
    size_t first = 0, read = 0;
    std::string ws;
    int expect = 15;
    bool down = true;
    for (size_t i = 0; i < g_h.lines.size(); i++) {
        if (g_h.at[i] < init || g_h.lines[i].compare(0, 13, "{\"s\":\"sgp30\",") != 0) continue;
        if (!first) first = i + 1;
        int w = warm_of(g_h.lines[i]);
        if (w < 0) {
            read = i + 1;
            break;
        }
        ws += std::to_string(w) + " ";
        down = down && w == expect--;
    }
    CHECK(first && warm_of(g_h.lines[first - 1]) == 15, "%s: its first line since the init: %s", what,
          first ? g_h.lines[first - 1].c_str() : "none");
    CHECK(down && expect == 0, "%s: 15 down to 1, a line a second: %s", what, ws.c_str());
    CHECK(read && has(g_h.lines[read - 1], want), "%s: then its reading: %s", what, read ? g_h.lines[read - 1].c_str() : "none");
    if (!first || !read) return;
    uint32_t t0 = g_h.at[first - 1], t1 = g_h.at[read - 1];
    CHECK(t1 - init >= 15000 && t1 - init < 16100, "%s: its reading %u ms after the init", what, t1 - init);
    int last = 99, off = 0, wrong = 0;
    for (const Seen &x : g_seen) {
        if (x.t < init) continue;
        if (x.t < t0 || x.t >= t1) {            // not warming up: not said
            wrong += x.left != 0;
            continue;
        }
        uint32_t gone = x.t - init;
        int truth = gone >= 15000 ? 1 : (int)((15000 - gone + 999) / 1000);
        wrong += x.left < 1 || x.left > last;
        off = std::max(off, abs(x.left - truth));
        last = x.left;
    }
    CHECK(wrong == 0 && off <= 1, "%s: the S3 says WARMING UP from its first line to its reading, counting down (%d wrong, %d s off)",
          what, wrong, off);
}

static void test_tvoc_warm(void)
{
    // the S3's keeping of it alone: counted down, 1 at the least; only the chip that said it says it is
    // done; its lines stopped: said no more GW_GRACE_MS after it would have ended; millis() wrapping
    gw_warm_t w = {};
    CHECK(gw_left(&w, 5000) == 0, "nothing said: not warming up");
    CHECK(gw_take(&w, "sgp30", 12, 5000) && gw_left(&w, 5000) == 12 && gw_left(&w, 9999) == 8, "12 s said: %d, 4999 ms on %d",
          gw_left(&w, 5000), gw_left(&w, 9999));
    CHECK(!gw_take(&w, "sht30", -1, 6000) && gw_left(&w, 6000) == 11, "another chip's reading there: still warming up");
    CHECK(gw_left(&w, 17000) == 1 && gw_left(&w, 5000 + 12000 + GW_GRACE_MS - 1) == 1 &&
              gw_left(&w, 5000 + 12000 + GW_GRACE_MS) == 0,
          "no line since: 1 to its end and GW_GRACE_MS more, then not said");
    CHECK(gw_take(&w, "sgp30", -1, 7000) && gw_left(&w, 7000) == 0, "its reading: done");
    CHECK(!gw_take(&w, "sgp30", -1, 8000), "a reading again: nothing changes");
    gw_take(&w, "sgp30", 15, 0xFFFFF000u);
    CHECK(gw_left(&w, 0xFFFFF000u + 5000u) == 10, "across millis() wrapping: %d", gw_left(&w, 0xFFFFF000u + 5000u));
    gw_take(&w, "sgp30", 0, 1000);
    CHECK(gw_left(&w, 1000) == 1, "0 s said: 1");
    gw_take(&w, "sgp30", 999, 1000);
    CHECK(gw_left(&w, 1000) == 255, "999 s said: 255 at most (%d)", gw_left(&w, 1000));

    // plugged in: its first 15 s
    fresh();
    run(500);
    FakeSgp30 *v = plug_tvoc();
    s3_fresh();
    run_s3(LOOK_MS + 200 + 17000);
    CHECK(v->inits == 1, "set up once: %d", v->inits);
    check_warm("its start", v, "\"eco2\":450,\"tvoc\":12}");
    for (size_t i = 0; i < g_h.lines.size(); i++)
        if (g_h.lines[i].compare(0, 13, "{\"s\":\"sgp30\",") == 0) {
            CHECK(g_h.lines[i] == "{\"s\":\"sgp30\",\"a\":88,\"warmup\":15}", "the line as it goes: %s", g_h.lines[i].c_str());
            break;
        }
    keep_lines();

    // its init stamped after a read's pass began (on the C5 time passes between the two): never
    // more than 15 s said, and still no reading
    fresh();
    run(500);
    v = plug_tvoc();
    wait_for(now_tvoc, LOOK_MS + 200);
    run(10);                                    // set up, and read once
    Dev *d = nullptr;
    for (int i = 0; i < s_ndev; i++)
        if (s_dev[i].chip == CH_SGP30) d = &s_dev[i];
    CHECK(d && d->ready, "set up: %s", d ? "yes" : "not found");
    if (d) d->okAt = d->readAt + 1500;          // the next read's pass begins before it
    run(3000);
    int most = 0;
    for (auto &l : g_h.lines)
        if (has(l, "\"s\":\"sgp30\"")) most = std::max(most, warm_of(l));
    CHECK(most == 15 && !has(last_of("sgp30"), "\"tvoc\""), "an init after its pass began: at most 15 s said (%d), %s", most,
          last_of("sgp30").c_str());
    keep_lines();

    // its own 15 s half a second long on our clock: 400 / 0 still at 15 s, still no reading then
    fresh();
    run(500);
    v = plug_tvoc();
    v->warmMs = 15500;
    s3_fresh();
    run_s3(LOOK_MS + 200 + 17500);
    check_warm("its clock slow", v, "\"eco2\":450,\"tvoc\":12}");
    int fake = 0;
    for (auto &l : g_h.lines) fake += has(l, "\"eco2\":400");
    CHECK(fake == 0, "and 400 / 0 never sent as a reading: %d times", fake);
    keep_lines();

    // clean air (400 / 0 its true reading): set up again after a minute of it, as before; its 15 s
    // after that init no reading again
    fresh();
    run(500);
    v = plug_tvoc();
    v->eco2 = 400;
    v->tvoc = 0;
    run(LOOK_MS + 200 + 20000);
    CHECK(has(last_of("sgp30"), "\"eco2\":400,\"tvoc\":0}"), "clean air, a reading: %s", last_of("sgp30").c_str());
    s3_fresh();
    run_s3(44000);
    CHECK(v->inits == 2, "a minute of 400 / 0: set up again (%d)", v->inits);
    run_s3(17000);
    check_warm("set up again in clean air", v, "\"eco2\":400,\"tvoc\":0}");
    keep_lines();

    // reset by a dip in its supply (its init lost: 400 / 0 for good): set up again a minute on, no
    // reading its 15 s after that init, its readings after
    fresh();
    run(500);
    v = plug_tvoc();
    run(LOOK_MS + 200 + 20000);
    CHECK(has(last_of("sgp30"), "\"eco2\":450,\"tvoc\":12}"), "reading: %s", last_of("sgp30").c_str());
    v->initAt = 0;
    s3_fresh();
    run_s3(64500);                      // its next read 400 / 0, a minute of it, set up at the read after
    CHECK(v->inits == 2, "reset: set up again a minute on (%d)", v->inits);
    run_s3(17000);
    check_warm("set up again after a reset", v, "\"eco2\":450,\"tvoc\":12}");
    keep_lines();

    // behind a PaHub, on its channel 3: the same, its channel in each line
    fresh();
    g_hub = true;
    g_chips.push_back(new FakeHub);
    v = plug_tvoc();
    v->hubCh = 3;
    s3_fresh(3);
    run_s3(LOOK_MS + 200 + 17000);
    check_warm("behind a PaHub", v, "\"ch\":3,\"eco2\":450,\"tvoc\":12}");
    CHECK(has(last_hub(3), "\"unit\":\"TVOC\""), "named on its channel: %s", last_hub(3).c_str());
    keep_lines();
}

static void test_swaps(void)
{
    // the TVOC unit pulled out: noticed at its next read, the port said empty at once
    fresh();
    plug_tvoc();
    run(1500);
    CHECK(now_tvoc(), "TVOC: %s", last_report().c_str());
    unplug();
    uint32_t t = wait_for(now_none, 3000);
    CHECK(t <= 1100, "TVOC -> empty: %u ms", t);

    // the Unit C6L (its TX on white): found, never clocked as I2C, quiet and still there; pulled out
    // (its line low GU_GONE_MS); the TVOC unit in its place 2 s later, at the next look
    fresh();
    g_ser.rx = 9;
    t = wait_for(now_uart, 500);
    CHECK(t < 100 && has(last_report(), "\"rx\":9,\"tx\":8"), "a serial unit: %s", last_report().c_str());
    uint32_t xfers = Wire.transfers;
    run(10000);
    CHECK(now_uart() && Wire.transfers == xfers && g_ser.looks >= 4, "quiet 10 s: still there, looked at %d times, %u I2C transfers",
          g_ser.looks, Wire.transfers - xfers);
    unplug();
    t = wait_for(now_none, 3000);
    CHECK(t >= GU_GONE_MS && t <= GU_GONE_MS + 100, "C6L -> empty: %u ms", t);
    run(2000);
    plug_tvoc();
    t = wait_for(now_tvoc, LOOK_MS + 200);
    CHECK(t <= LOOK_MS + 200, "then the TVOC unit: %u ms", t);
    keep_lines();

    // the C6L swapped for the TVOC unit by hand, out 300 ms, its line then held up by the TVOC's
    // pull-ups: the quiet look finds it not driven, the TVOC unit is named at once, no "none" between
    fresh();
    g_ser.rx = 9;
    run(5000);
    g_ser.out.push_back("Bob: hi");
    run(50);
    size_t mark = g_h.lines.size();
    unplug();
    run(300);
    CHECK(now_uart(), "300 ms out: still the C6L (%s)", last_report().c_str());
    plug_tvoc();
    t = wait_for(now_tvoc, GU_QUIET_MS + 1000);
    CHECK(t <= GU_QUIET_MS + 200 && reports_since(mark, "\"none\"") == 0, "C6L -> TVOC in 300 ms: named %u ms after it went in", t);

    // swapped in one go (no low between): the same, at the next quiet look
    fresh();
    g_ser.rx = 8;
    run(5000);
    unplug();
    plug_tvoc();
    t = wait_for(now_tvoc, GU_QUIET_MS + 1000);
    CHECK(t <= GU_QUIET_MS + 200, "C6L -> TVOC at once: %u ms", t);

    // the TVOC unit swapped for the C6L in one go: its next read fails, the port is looked at for a
    // serial unit before any more I2C; one transfer at most reaches the C6L, none after
    fresh();
    plug_tvoc();
    run(2000);
    unplug();
    g_ser.rx = 9;
    xfers = Wire.transfers;
    t = wait_for(now_uart, 2000);
    CHECK(t <= 1100 && Wire.transfers - xfers <= 1 && !Wire.on, "TVOC -> C6L: %u ms, %u I2C transfers", t, Wire.transfers - xfers);
    run(5000);
    CHECK(now_uart() && Wire.transfers - xfers <= 1, "none after: %u", Wire.transfers - xfers);
    keep_lines();

    // the TVOC unit swapped for ENV's SHT30, and back
    fresh();
    plug_tvoc();
    run(2000);
    unplug();
    g_chips.push_back(new FakeSht3x);
    t = wait_for(now_temp, 2000);
    CHECK(t <= 1100, "TVOC -> SHT30: %u ms", t);
    run(2500);
    CHECK(last_of("sht30") == "{\"s\":\"sht30\",\"a\":68,\"t\":23.50,\"h\":41.0}", "its reading: %s", last_of("sht30").c_str());
    unplug();
    FakeSgp30 *v = plug_tvoc();
    t = wait_for(now_tvoc, 3000);
    CHECK(t <= READ_MS + 100 && v->inits == 1, "SHT30 -> TVOC: %u ms", t);
    keep_lines();

    // behind a PaHub, on its channel 3: pulled out, the channel said empty at its next read
    fresh();
    g_hub = true;
    g_chips.push_back(new FakeHub);
    v = plug_tvoc();
    v->hubCh = 3;
    run(2000);
    CHECK(has(last_hub(3), "\"unit\":\"TVOC\""), "behind the hub: %s", last_hub(3).c_str());
    g_chips.pop_back();
    delete v;
    t = wait_for(hub_empty, 3000);
    CHECK(t <= 1100, "pulled off the hub: %u ms, %s", t, last_report().c_str());
    keep_lines();

    // the C6L restarting (its TX let go for a second): the C6L still, no I2C, no "none"
    fresh();
    g_ser.rx = 9;
    run(3000);
    mark = g_h.lines.size();
    xfers = Wire.transfers;
    g_ser.rx = -1;
    run(1000);
    g_ser.rx = 9;
    run(6000);
    CHECK(now_uart() && reports_since(mark, "\"none\"") == 0 && Wire.transfers == xfers, "a restart: still there (%s)",
          last_report().c_str());

    // a chip holding SDA low as the TVOC unit goes in (a transfer cut short): clocked free, named at
    // the first look, on either wiring, whatever Wire says meanwhile
    for (int err : { 5, 2 })
        for (int sda : { 8, 9 }) {
            fresh();
            g_heldErr = err;
            run(500);
            v = plug_tvoc(sda);
            v->hold = 5;
            t = wait_for(now_tvoc, LOOK_MS + 500);
            CHECK(t <= LOOK_MS + 500 && v->hold == 0, "held SDA (%s wiring, Wire says %d): named in %u ms", sda == 8 ? "M5Stack" : "Seeed",
                  err, t);
        }

    // the bus held while the TVOC unit is read (a glitch): that read fails, the bus is clocked free
    // before the next, and the unit goes on as it was (not told apart again, not set up again)
    fresh();
    v = plug_tvoc();
    run(2000);
    int was = v->measures;
    v->hold = 3;
    run(3000);
    CHECK(v->hold == 0 && v->inits == 1 && v->asks == 1 && now_tvoc() && v->measures >= was + 2,
          "a held bus mid-read: freed, %d measurements since, set up %d times", v->measures - was, v->inits);
    keep_lines();
}

// ------------------------------------------------------------------ an empty port, and the look itself

static std::string tail(const std::string &s, size_t n = 240) { return s.size() > n ? "..." + s.substr(s.size() - n) : s; }

// Every report since fresh() "none" (one at least), and no serial unit found on the console.
static bool none_for_good(void)
{
    int n = 0;
    for (auto &l : g_h.lines) {
        if (!is_report(l)) continue;
        if (l != "{\"port\":\"none\"}") return false;
        n++;
    }
    return n > 0 && !said("[GROVE] a serial unit");
}

static void test_empty_port(void)
{
    // The field log (dev 421021d0, both Recons, nothing in the port): the look as it was, on a C5 whose
    // pins keep the I2C controller's output after Wire.end() (IDF 5.5's gpio_output_disable leaves the
    // GPIO matrix's routing as it was): "none" at the first look, a serial unit at the next (Wire's idle
    // level read back as driven), gone 1.5 s after (its RX low under the C5's pull-down), found again
    // at once, for good.
    fresh();
    g_probe = probe_before;
    g_ownBroken = true;
    run(12000);
    int found = said("[GROVE] a serial unit"), gone = said("[GROVE] the serial unit is gone");
    CHECK(!g_h.lines.empty() && g_h.lines[0] == "{\"port\":\"none\"}" && found >= 5 && gone >= 5,
          "the look as it was, the port empty: first %s, then found %d times and gone %d times in 12 s",
          g_h.lines.empty() ? "nothing" : g_h.lines[0].c_str(), found, gone);

    // As it is, on every kind of noise a lead left in the port picks up, 10 minutes each: "none" for good
    for (int k = 0; k < NOISE_KINDS; k++)
        for (uint32_t seed = 1; seed <= 2; seed++) {
            fresh();
            g_noise = k;
            g_noiseSeed = seed;
            run(600000);
            CHECK(none_for_good() && g_looks >= 6000 && !said("[GROVE] not a serial unit"), "empty, %s (seed %u), 10 min, %d looks: %s",
                  k_noise[k], seed, g_looks, tail(g_console).c_str());
        }

    // Its output left with Wire (as if own() did nothing): the looks read Wire's idle level as driven,
    // but the line falls under the C5's pull-down: "none" for good, the console told once why
    fresh();
    g_ownBroken = true;
    run(600000);
    CHECK(none_for_good() && said("[GROVE] not a serial unit") == 1 && said("but high 0% of 1 ms under the C5's pull-down") == 2,
          "its output left with Wire, 10 min: %s", tail(g_console).c_str());

    // Looks no stronger than a plain read (the charge a pull left on the line, or noise, read through
    // them): the pull-down's test alone, every kind of noise, 10 minutes each: "none" for good
    for (int k = 0; k < NOISE_KINDS; k++) {
        fresh();
        g_looksFooled = true;
        g_noise = k;
        g_noiseSeed = 7;
        run(600000);
        CHECK(none_for_good(), "looks fooled, %s, 10 min: %s", k_noise[k], tail(g_console).c_str());
    }

    // A unit that was there and went: the port empty after the TVOC unit (Wire's output left on both
    // lines), and after the C6L (the RMT's on its TX): "none" from then on
    fresh();
    plug_tvoc();
    run(3000);
    unplug();
    run(3000);
    size_t mark = g_h.lines.size();
    run(120000);
    CHECK(now_none() && reports_since(mark, "\"uart\"") == 0 && !said("[GROVE] a serial unit"), "the TVOC unit out, 2 min: %s",
          tail(g_console).c_str());
    fresh();
    g_ser.rx = 9;
    run(3000);
    unplug();
    run(3000);
    mark = g_h.lines.size();
    run(120000);
    CHECK(now_none() && reports_since(mark, "\"uart\"") == 0 && said("[GROVE] a serial unit") == 1, "the C6L out, 2 min: %s",
          tail(g_console).c_str());

    // The TVOC unit (its pull-ups on both lines) plugged into a port Wire had: the look as it was took
    // it for a serial unit on yellow (the 09:11 report), and, plugged in from the start, turned it into
    // one at the first look for more (30 s on); as it is: the TVOC unit, for good
    fresh();
    g_probe = probe_before;
    g_ownBroken = true;
    run(4000);
    plug_tvoc();
    uint32_t t = wait_for(now_uart, LOOK_MS + 100);
    CHECK(t <= LOOK_MS + 100 && has(last_report(), "\"rx\":8"), "the TVOC unit, the look as it was: %s", last_report().c_str());
    fresh();
    g_probe = probe_before;
    g_ownBroken = true;
    plug_tvoc();
    t = wait_for(now_tvoc, 1000);
    run(RELOOK_MS + 1000);
    CHECK(t <= 1000 && now_uart(), "the TVOC unit from the start, the look as it was: named in %u ms, then %s", t, last_report().c_str());
    fresh();
    run(4000);
    plug_tvoc();
    t = wait_for(now_tvoc, LOOK_MS + 100);
    mark = g_h.lines.size();
    run(120000);
    CHECK(t <= LOOK_MS + 100 && now_tvoc() && reports_since(mark, "\"uart\"") == 0 && !said("[GROVE] a serial unit") &&
              !said("[GROVE] not a serial unit"),
          "the TVOC unit into a port Wire had: named in %u ms, then 2 min: %s", t, tail(g_console).c_str());

    // The C6L (its TX on white) plugged into a port Wire had: found at the next look, its line's
    // evidence on the console; quiet 10 minutes: still there, never gone, looked at every 2 s (no
    // flapping); then swapped in one go for the TVOC unit: named at the next quiet look. With its
    // output left with Wire the quiet look read Wire's idle level, and kept the C6L for good.
    for (int broken = 0; broken < 2; broken++) {
        fresh();
        g_ownBroken = broken;
        g_noise = NOISE_DRIFT;
        g_noiseSeed = 3;
        run(4000);
        g_ser.rx = 9;
        t = wait_for(now_uart, LOOK_MS + 100);
        CHECK(t <= LOOK_MS + 100 && has(last_report(), "\"rx\":9,\"tx\":8") &&
                  said("its TX on GPIO9 (driven at 16 of 16 looks, high 100% of 4 ms under the C5's pull-down), its RX on GPIO8") == 1,
              "the C6L into a port Wire had%s: %u ms, %s", broken ? " (its output left with Wire)" : "", t, tail(g_console).c_str());
        if (broken) {
            run(5000);
        } else {
            mark = g_h.lines.size();
            uint32_t xfers = Wire.transfers;
            run(600000);
            CHECK(now_uart() && reports_since(mark, "\"none\"") == 0 && !said("the serial unit is gone") && g_ser.looks >= 290 &&
                      Wire.transfers == xfers,
                  "the C6L quiet 10 min: looked at %d times, gone %d times, %u I2C transfers", g_ser.looks,
                  said("the serial unit is gone"), Wire.transfers - xfers);
        }
        unplug();
        plug_tvoc();
        t = wait_for(now_tvoc, 30000);
        if (broken)
            CHECK(t > 30000 && now_uart(), "its output left with Wire: blind to the swap (%s)", last_report().c_str());
        else
            CHECK(t <= GU_QUIET_MS + 200, "then C6L -> TVOC in one go: %u ms", t);
    }

    // The bus test's lines as gu_probe finds them, alone: nothing (-1) on an empty port, a TX on
    // either line found on it, pull-ups (the TVOC unit) not a TX
    gu_seen_t seen[2];
    fresh();
    CHECK(gu_probe(pins(), 8, 9, seen) == -1 && seen[0].tried && seen[1].tried && !seen[0].high && !seen[1].high, "gu_probe, empty");
    g_ser.rx = 8;
    CHECK(gu_probe(pins(), 8, 9, seen) == 8 && seen[0].high == GU_LOOKS && seen[0].held == GU_HOLD_SLICES && !seen[1].tried,
          "gu_probe, a TX on yellow");
    g_ser.rx = 9;
    CHECK(gu_probe(pins(), 8, 9, seen) == 9 && !seen[0].high && seen[1].held == GU_HOLD_SLICES, "gu_probe, a TX on white");
    g_ser.rx = -1;
    plug_tvoc();
    CHECK(gu_probe(pins(), 8, 9, seen) == -1 && !seen[0].high && !seen[1].high, "gu_probe, pull-ups");
    keep_lines();
}

// ------------------------------------------------------------------ MIDI: the Unit Synth, the Unit MIDI

static void plug_synth(void)
{
    g_synth = true;
    g_sam = Sam2695();
    g_sam.there = true;
    g_sam.from = g_ms;
}
// The Unit MIDI: its MIDI IN (an optocoupler's output) on white, resting high; its synthesizer on yellow.
static void plug_midi(void)
{
    g_ser.rx = 9;
    g_ser.unitBaud = MIDI_BAUD;
    g_sam = Sam2695();
    g_sam.there = true;
    g_sam.from = g_ms;
}
static void keys(std::initializer_list<int> b)   // what a keyboard sends into it
{
    for (int c : b) g_ser.bytes.push_back((uint8_t)c);
}
static bool now_synth(void) { return has(last_report(), "\"port\":\"synth\""); }
static bool now_midi(void) { return has(last_report(), "\"unit\":\"MIDI\""); }
static bool in_tune(int prog, int vol, int rev, bool all)   // what the synthesizer has set, as the Recon says it
{
    for (int c = 0; c < 16; c++) {
        const bool ours = all || c == 0 || c == MIDI_DRUMS;
        if (c != MIDI_DRUMS && g_sam.prog[c] != (ours ? prog - 1 : 0)) return false;
        if (g_sam.send[c] != (ours ? (rev ? MIDI_WET : 0) : 64)) return false;
    }
    return g_sam.vol == vol && (!rev || g_sam.rev == rev - 1);
}
static std::string err_of(const char *c)   // what a command is answered: "" when it is not
{
    const size_t mark = g_h.lines.size();
    ctl(c);
    drain();
    for (size_t i = mark; i < g_h.lines.size(); i++)
        if (has(g_h.lines[i], "\"s\":\"grove\"")) return g_h.lines[i];
    return "";
}

static void test_synth(void)
{
    // plugged in from the start: its wiring seen, seen again 0.3 s on, taken; not one I2C transfer on its
    // MIDI input, nothing sent before it listens, then what is set
    fresh();
    plug_synth();
    uint32_t xfers = Wire.transfers;
    uint32_t t = wait_for(now_synth, 1000);
    CHECK(t >= SYN_AGAIN_MS && t <= SYN_AGAIN_MS + 50, "a Synth: named in %u ms", t);
    CHECK(last_report() == "{\"port\":\"synth\",\"pin\":8,\"unit\":\"SYNTH\",\"list\":\"synth\"}", "%s", last_report().c_str());
    CHECK(reports_since(0, "\"none\"") == 0 && Wire.transfers == xfers && !Wire.on, "never asked as I2C (%u transfers)", Wire.transfers - xfers);
    run(400);
    CHECK(g_ser.stN == 0, "nothing sent before it listens (%d bytes)", g_ser.stN);
    run(200);
    CHECK(g_sam.early == 0 && in_tune(1, 60, 0, false), "set up: volume %d, reverb %d, %d messages", g_sam.vol, g_sam.send[0], (int)g_sam.m.size());
    CHECK(last_of("synth") == "{\"s\":\"synth\",\"a\":0,\"prog\":1,\"vol\":60,\"rev\":0}", "%s", last_of("synth").c_str());

    // played: a note for its time, one held until let go, one never let go, a drum, the same key again
    ctl("synth note 60 90 300");
    run(10);
    CHECK(g_sam.on[0][60] == 90, "a note struck (%d)", g_sam.on[0][60]);
    run(280);
    CHECK(g_sam.on[0][60] == 90, "... held 0.3 s");
    run(30);
    CHECK(!g_sam.sounding(), "... let go");
    ctl("synth on 64");
    run(6000);
    CHECK(g_sam.on[0][64] == 100, "held until let go");
    ctl("synth off 64");
    run(10);
    CHECK(!g_sam.sounding(), "let go");
    ctl("synth on 67 127");
    run(9900);
    CHECK(g_sam.on[0][67] == 127, "held 9.9 s");
    run(200);
    CHECK(!g_sam.sounding(), "its letting go never came: let go at 10 s");
    ctl("synth drum 38");
    run(10);
    CHECK(g_sam.on[9][38] == 100 && !g_sam.on[0][38], "a drum, on channel 10");
    run(250);
    CHECK(!g_sam.sounding(), "... let go");
    int was = g_sam.notes;
    ctl("synth on 60");
    ctl("synth on 60");
    run(10);
    CHECK(g_sam.notes == was + 2 && g_sam.sounding() == 1, "the same key twice: struck twice, one sounds");
    ctl("synth off 60");
    run(10);
    CHECK(!g_sam.sounding(), "... and one letting go ends it");

    // what is set: sent, and said at once
    size_t mark = g_h.lines.size();
    ctl("synth prog 49");
    ctl("synth vol 100");
    ctl("synth reverb 5");
    run(10);
    CHECK(in_tune(49, 100, 5, false), "strings, full, a hall: volume %d, reverb %d at %d", g_sam.vol, g_sam.rev, g_sam.send[0]);
    CHECK(last_of("synth") == "{\"s\":\"synth\",\"a\":0,\"prog\":49,\"vol\":100,\"rev\":5}" && g_h.lines.size() - mark == 1, "%s",
          last_of("synth").c_str());
    ctl("synth reverb 0");
    run(10);
    CHECK(g_sam.send[0] == 0 && g_sam.send[9] == 0, "no reverb: none of it sent there");

    // what it is not asked: said why, nothing sent
    was = g_ser.stN;
    static const struct { const char *c, *why; } k_bad[] = {
        { "synth note 128", "notes 0-127" },      { "synth note", "unknown" },          { "synth note 60 0", "velocity 1-127" },
        { "synth note 60 100 5", "20-10000 ms" }, { "synth note 60 100 10001", "20-10000 ms" },
        { "synth note C4", "bad number" },        { "synth on 60 100 400", "notes 0-127" }, { "synth prog 0", "instruments 1-128" },
        { "synth prog 129", "instruments 1-128" }, { "synth vol 101", "volume 0-100" }, { "synth reverb 9", "reverb 0-8" },
        { "synth thru on", "the midi unit only" }, { "synth loud", "synth on, off, note" }, { "synth note 1 2 3 4", "bad number" },
        { "synth off", "notes 0-127" },
    };
    for (auto &k : k_bad) {
        const std::string e = err_of(k.c);
        if (!strcmp(k.c, "synth note") || !strcmp(k.c, "synth off")) CHECK(has(e, "\"err\""), "%s: %s", k.c, e.c_str());
        else CHECK(has(e, k.why), "%s: %s", k.c, e.c_str());
    }
    run(10);
    CHECK(g_ser.stN == was && !g_sam.sounding(), "nothing sent of those");

    // sixteen held, and one more: the one held longest gives way
    for (int i = 0; i < 17; i++) {
        ctl(("synth on " + std::to_string(40 + i)).c_str());
        run(20);
    }
    CHECK(g_sam.sounding() == 16 && !g_sam.on[0][40] && g_sam.on[0][56], "16 at once, the oldest let go (%d sound)", g_sam.sounding());
    ctl("synth stop");
    run(20);
    CHECK(!g_sam.sounding(), "stop: silent");
    keep_lines();

    // quiet ten minutes beside every kind of noise its loose white pin picks up: there all along, its reading
    // every 2 s, never an I2C transfer
    for (int k = 0; k < NOISE_KINDS; k++) {
        fresh();
        plug_synth();
        run(2000);
        g_noise = k;
        g_noiseSeed = 5;
        mark = g_h.lines.size();
        xfers = Wire.transfers;
        run(600000);
        int lines = 0;
        for (size_t i = mark; i < g_h.lines.size(); i++) lines += has(g_h.lines[i], "\"s\":\"synth\"");
        CHECK(now_synth() && !said("the Synth is gone") && reports_since(mark, "\"none\"") == 0 && Wire.transfers == xfers && lines >= 295 &&
                  lines <= 301,
              "a Synth, %s, 10 min: %d readings, gone %d times", k_noise[k], lines, said("the Synth is gone"));
    }
    // ... and plugged into a port with noise on it: named within two looks
    for (int k = 0; k < NOISE_KINDS; k++) {
        fresh();
        g_noise = k;
        g_noiseSeed = 11;
        run(4000);
        plug_synth();
        t = wait_for(now_synth, 3 * LOOK_MS);
        CHECK(t <= 2 * LOOK_MS + 400, "a Synth into a port with %s: named in %u ms", k_noise[k], t);
    }

    // pulled out with a note held: noticed at once, the port empty; in again: found, and as it was set
    fresh();
    plug_synth();
    run(1200);
    ctl("synth prog 57");
    ctl("synth vol 30");
    ctl("synth on 72");
    run(20);
    unplug();
    t = wait_for(now_none, 1000);
    CHECK(t <= SYN_LOW_MS + 50, "Synth -> empty: %u ms", t);
    CHECK(has(err_of("synth note 60"), "no synth unit"), "then there is none to play");
    run(5000);
    plug_synth();
    t = wait_for(now_synth, LOOK_MS + 500);
    run(700);
    CHECK(t <= LOOK_MS + 400 && in_tune(57, 30, 0, false) && !g_sam.sounding() && !g_sam.early, "in again: %u ms, set as it was (volume %d)", t, g_sam.vol);
    keep_lines();

    // swapped in one go: for ENV's SHT30 (its pull-ups on both lines) within 2 s, named; the Synth back in
    // its place at the next failed read; for the Unit C6L (its TX on white), nothing sent to its mesh
    unplug();
    g_chips.push_back(new FakeSht3x);
    t = wait_for(now_temp, 5000);
    CHECK(t <= SYN_WHITE_MS + 100, "Synth -> SHT30: %u ms", t);
    run(2500);
    unplug();
    plug_synth();
    t = wait_for(now_synth, 5000);
    CHECK(t <= READ_MS + SYN_AGAIN_MS + 200, "SHT30 -> Synth: %u ms", t);
    run(2500);
    CHECK(in_tune(57, 30, 0, false) && !g_sam.sounding(), "... set up, whatever it heard of the I2C before");
    unplug();
    was = g_ser.stN;
    g_ser.rx = 9;
    t = wait_for(now_uart, 5000);
    CHECK(t <= SYN_WHITE_MS + 100 && g_ser.stN == was, "Synth -> C6L: %u ms, %d bytes sent to it", t, g_ser.stN - was);
    run(5000);
    CHECK(g_ser.stN == was && has(last_report(), "\"unit\":\"SERIAL\""), "... and none after: %s", last_report().c_str());
    unplug();
    plug_synth();
    t = wait_for(now_synth, 5000);
    CHECK(t <= GU_GONE_MS + SYN_AGAIN_MS + 200, "C6L -> Synth: %u ms", t);
    keep_lines();

    // only its wiring once (a plug going in): the port asked as ever the second time
    fresh();
    g_synth = true;
    run(150);
    CHECK(s_synAgain && !now_synth(), "seen once: not taken yet");
    g_synth = false;
    g_chips.push_back(new FakeSht3x);
    t = wait_for(now_temp, 2000);
    CHECK(t <= SYN_AGAIN_MS + 100 && !said("[GROVE] a Synth"), "an I2C unit after all: %u ms, %s", t, last_report().c_str());

    // the port taken for an update with a note held: let go first; found again after
    fresh();
    plug_synth();
    run(1200);
    ctl("synth on 50");
    run(20);
    grove_pause(true);
    CHECK(!g_sam.sounding() && g_ser.tx < 0, "paused: silent, the pins let go");
    CHECK(has(err_of("synth note 60"), "no synth unit"), "paused: nothing played");
    grove_pause(false);
    run(1500);
    CHECK(now_synth() && in_tune(1, 60, 0, false), "after it: %s", last_report().c_str());
    keep_lines();

    // told of (PORT MODE SYNTH): there at once whatever the lines say, its input driven both ways, and set
    // again before a note after 3 s of nothing (it may have been out), but not with a note held
    fresh();
    run(500);
    ctl("mode synth");
    run(20);
    CHECK(last_report() == "{\"port\":\"synth\",\"pin\":8,\"unit\":\"SYNTH\",\"list\":\"synth\",\"mode\":\"synth\"}", "%s",
          last_report().c_str());
    CHECK(g_pin[0].mode == OUTPUT, "its input driven both ways");
    run(3000);
    plug_synth();
    run(5000);
    was = g_ser.stN;
    run(60000);
    CHECK(g_ser.stN == was && g_sam.prog[0] == 0 && g_sam.vol == 127, "nothing of itself while quiet");
    ctl("synth prog 41");
    ctl("synth note 60 100 400");
    run(40);
    CHECK(in_tune(41, 60, 0, false) && g_sam.on[0][60] == 100, "a note: what is set first (volume %d, %d sound)", g_sam.vol, g_sam.sounding());
    run(1000);
    ctl("synth on 48");
    run(4000);
    ctl("synth on 52");
    run(20);
    CHECK(g_sam.sounding() == 2, "a second key 4 s on: the first still sounds (%d)", g_sam.sounding());
    mark = g_h.lines.size();
    ctl("mode synth");
    run(100);
    CHECK(g_sam.sounding() == 2 && reports_since(mark, "port") == 0, "the same mode again: nothing done");
    ctl("mode auto");
    CHECK(!g_sam.sounding(), "another mode: silent first");
    run(1000);
    CHECK(now_synth() && !has(last_report(), "mode"), "AUTO: found by itself: %s", last_report().c_str());
    CHECK(has(err_of("mode bogus"), "mode auto, laser-rx, laser-tx, synth, midi"), "%s", last_of("grove").c_str());
    keep_lines();
}

static void test_midi(void)
{
    // plugged in, its keyboard quiet: a serial unit, and nothing sent to it (it could be a node of a mesh)
    fresh();
    plug_midi();
    uint32_t xfers = Wire.transfers;
    run(5000);
    CHECK(now_uart() && has(last_report(), "\"unit\":\"SERIAL\"") && has(last_report(), "\"rx\":9,\"tx\":8"), "%s", last_report().c_str());
    CHECK(has(err_of("synth note 60"), "no synth unit") && g_ser.stN == 0 && Wire.transfers == xfers, "nothing sent to it (%d bytes)", g_ser.stN);

    // the first note tells its rate, the next names it; what is set goes first, on every channel, then the note
    keys({ 0x90, 60, 100 });
    run(20);
    CHECK(has(last_report(), "\"baud\":31250") && g_ser.stN == 0, "its rate: %s", last_report().c_str());
    keys({ 0x90, 60, 100 });
    run(80);
    CHECK(last_report() == "{\"port\":\"uart\",\"rx\":9,\"tx\":8,\"baud\":31250,\"unit\":\"MIDI\"}", "named: %s", last_report().c_str());
    CHECK(in_tune(1, 76, 0, true) && g_sam.on[0][60] == 100 && !g_sam.early, "set up, and the note passed on (volume %d, %d sound)", g_sam.vol,
          g_sam.sounding());
    CHECK(last_of("midi") == "{\"s\":\"midi\",\"a\":0,\"n\":1,\"mch\":1,\"msg\":\"C4 ON 100\",\"keys\":[60]}", "%s", last_of("midi").c_str());
    CHECK(last_of("synth") == "{\"s\":\"synth\",\"a\":0,\"prog\":1,\"vol\":60,\"rev\":0,\"thru\":1}", "%s", last_of("synth").c_str());

    // let go; a chord in running status; a key struck and let go between two lines is in one; a minute held
    // through THRU (no 10 s limit)
    keys({ 0x80, 60, 0 });
    run(200);
    CHECK(!g_sam.sounding() && has(last_of("midi"), "\"msg\":\"C4 OFF\",\"keys\":[]"), "let go: %s", last_of("midi").c_str());
    size_t mark = g_h.lines.size();
    keys({ 0x92, 48, 80, 52, 80, 55, 80 });
    run(10);
    keys({ 0x92, 72, 90, 72, 0 });
    run(300);
    CHECK(g_sam.on[2][48] == 80 && g_sam.on[2][52] == 80 && g_sam.on[2][55] == 80 && g_sam.sounding() == 3, "a chord, %d sound", g_sam.sounding());
    bool seen = false;
    for (size_t i = mark; i < g_h.lines.size(); i++) seen |= has(g_h.lines[i], "\"keys\":[48,52,55,72]");
    CHECK(seen && has(last_of("midi"), "\"mch\":3,\"msg\":\"C5 OFF\",\"keys\":[48,52,55]"), "a quick one seen: %s", last_of("midi").c_str());
    run(60000);
    CHECK(g_sam.sounding() == 3, "held a minute: still held");
    keys({ 0x82, 48, 0, 52, 0, 55, 0 });
    run(200);
    CHECK(!g_sam.sounding(), "and let go");

    // fast: 40 notes a second for ten seconds, a line every 100 ms at most, every note passed on
    mark = g_h.lines.size();
    int was = g_sam.notes;
    for (int i = 0; i < 400; i++) {
        keys({ 0x90, 36 + i % 60, 100, 36 + i % 60, 0 });
        run(24);
    }
    run(200);
    int lines = 0;
    for (size_t i = mark; i < g_h.lines.size(); i++) lines += has(g_h.lines[i], "\"s\":\"midi\"");
    CHECK(g_sam.notes - was == 400 && !g_sam.sounding() && lines >= 80 && lines <= 101, "400 notes: %d passed on, %d lines", g_sam.notes - was, lines);

    // a clock at 120: its tempo; stopped: none
    const uint32_t beat0 = g_ms;
    for (int i = 0; i < 96; i++) {
        keys({ 0xF8 });
        while (g_ms - beat0 < (uint32_t)(i + 1) * 125 / 6) run(1);   // 20.83 ms apart
    }
    CHECK(num_of(last_of("midi"), "bpm") >= 119 && num_of(last_of("midi"), "bpm") <= 121, "the tempo: %s", last_of("midi").c_str());
    run(3000);
    CHECK(!has(last_of("midi"), "bpm"), "stopped: %s", last_of("midi").c_str());

    // active sensing with a key held, then its cable pulled out: what it held is let go within a second or so;
    // neither that nor a reset is passed on; a volume set by system exclusive is
    for (int i = 0; i < 10; i++) {
        keys({ 0xFE });
        run(300);
    }
    keys({ 0x90, 64, 100 });
    for (int i = 0; i < 10; i++) {
        run(300);
        keys({ 0xFE });
    }
    CHECK(g_sam.sounding() == 1, "held");
    run(MIDI_SENSE_MS + 200);
    CHECK(!g_sam.sounding() && has(last_of("midi"), "\"keys\":[]"), "its keyboard gone: silent (%s)", last_of("midi").c_str());
    keys({ 0xFF, 0xF0, 0x7F, 0x7F, 0x04, 0x01, 0x00, 0x40, 0xF7 });
    run(20);
    bool bad = false;
    for (auto &x : g_sam.m) bad |= x[0] == 0xFE || x[0] == 0xFF;
    CHECK(!bad && g_sam.vol == 0x40, "no sensing, no reset passed on; a system exclusive is (volume %d)", g_sam.vol);

    // an instrument picked on the keyboard: said; on another channel: passed on, not said
    keys({ 0xC0, 24 });
    run(20);
    CHECK(g_sam.prog[0] == 24 && has(last_of("synth"), "\"prog\":25"), "%s", last_of("synth").c_str());
    keys({ 0xC5, 40 });
    run(20);
    CHECK(g_sam.prog[5] == 40 && has(last_of("synth"), "\"prog\":25"), "%s", last_of("synth").c_str());

    // THRU off with a key held: let go, and nothing passed on; the Recon still plays and still hears
    keys({ 0x90, 62, 100 });
    run(20);
    CHECK(g_sam.on[0][62] == 100, "held through THRU");
    ctl("synth thru off");
    run(40);
    CHECK(!g_sam.sounding() && has(last_of("synth"), "\"thru\":0"), "THRU off: silent, %s", last_of("synth").c_str());
    keys({ 0x90, 65, 100 });
    run(200);
    CHECK(!g_sam.sounding() && has(last_of("midi"), "\"msg\":\"F4 ON 100\""), "heard, not passed on: %s", last_of("midi").c_str());
    ctl("synth note 70 100 100");
    run(20);
    CHECK(g_sam.on[0][70] == 100, "the Recon plays it all the same");
    ctl("synth thru on");
    ctl("synth prog 10");
    ctl("synth reverb 3");
    ctl("synth vol 100");
    run(80);
    CHECK(in_tune(10, 127, 3, true), "set on every channel (volume %d)", g_sam.vol);
    grove_send((const uint8_t *)"hello", 5, 7);
    run(10);
    CHECK(last_of("uart") == "{\"s\":\"uart\",\"err\":\"a midi unit takes no text\",\"id\":7}", "%s", last_of("uart").c_str());
    keep_lines();

    // pulled out, and a Meshtastic node (the Unit C6L) in its place: a serial unit at its own rate, nothing
    // sent to it; its text is text again
    unplug();
    uint32_t t = wait_for(now_none, 3000);
    CHECK(t >= GU_OUT_MS && t <= GU_OUT_MS + 60, "MIDI -> empty: %u ms", t);
    was = g_ser.stN;
    const int texts = said("a line from the serial unit");
    g_ser.rx = 9;
    g_ser.unitBaud = 0;
    t = wait_for(now_uart, LOOK_MS + 200);
    CHECK(t <= LOOK_MS + 200 && has(last_report(), "\"baud\":38400,\"unit\":\"SERIAL\""), "the C6L: %s", last_report().c_str());
    g_ser.out.push_back("Bob: hi");
    run(5000);
    CHECK(g_ser.stN == was && said("a line from the serial unit") == texts + 1, "nothing sent to it (%d bytes), its text heard: %s",
          g_ser.stN - was, tail(g_console).c_str());

    CHECK(has(last_port("uart"), "\"unit\":\"MESHTASTIC\""), "C6L auto: %s", last_port("uart").c_str());
    unplug();
    wait_for(now_none, 3000);
    CHECK(!grove_uart_mesh(), "no stale Meshtastic state after unplug");

    // swapped for the node as fast as a hand can (the plug out 60 ms), the keys still held through THRU: the MIDI
    // unit is gone before the node is in, and not a byte reaches it, whatever it sends
    fresh();
    plug_midi();
    run(1000);
    keys({ 0x90, 60, 100 });
    run(20);
    keys({ 0x90, 60, 0, 64, 100, 67, 100 });
    run(20);
    ctl("synth on 72");
    run(200);
    CHECK(now_midi() && g_sam.sounding() == 3, "%s", last_report().c_str());
    unplug();
    run(60);
    g_ser.rx = 9;
    g_ser.unitBaud = GU_BAUD_DEFAULT;
    was = g_ser.stN;
    run(2000);
    keys({ 'B', 'o', 'b', ':', ' ', 'h', 'i', '\r', '\n' });
    run(8000);
    CHECK(has(last_report(), "\"baud\":38400,\"unit\":\"SERIAL\""), "no MIDI unit any more (%s)", last_report().c_str());
    CHECK(has(err_of("synth note 60"), "no synth unit") && g_ser.stN == was, "... and nothing played into the mesh (%d bytes)", g_ser.stN - was);
    keep_lines();

    // told of (PORT MODE MIDI) with nothing plugged in: there, out; in: set up by itself half a second on, and
    // played with no keyboard at all; another rate's bytes do not move it; out and in again: set up again
    fresh();
    run(500);
    ctl("mode midi");
    run(20);
    CHECK(last_report() == "{\"port\":\"uart\",\"rx\":9,\"tx\":8,\"baud\":31250,\"unit\":\"MIDI\",\"mode\":\"midi\",\"here\":0}", "%s",
          last_report().c_str());
    CHECK(has(err_of("synth note 60"), "no synth unit"), "out: nothing to play");
    g_noise = NOISE_SPIKES;                       // a loose lead's spikes do not bring it in
    g_noiseSeed = 9;
    mark = g_h.lines.size();
    run(120000);
    CHECK(reports_since(mark, "\"here\":1") == 0 && last_of("midi").empty(), "spikes on a loose lead, 2 min: out (%d times in)",
          reports_since(mark, "\"here\":1"));
    g_noise = NOISE_NONE;
    plug_midi();
    t = wait_for([] { return has(last_report(), "\"here\":1"); }, 1000);
    CHECK(t <= 100, "in: %u ms", t);
    run(700);
    CHECK(in_tune(1, 76, 0, true) && !g_sam.early, "set up by itself (volume %d, %d bytes too early)", g_sam.vol, g_sam.early);
    ctl("synth on 60");
    run(20);
    CHECK(g_sam.on[0][60] == 100, "played with no keyboard");
    ctl("baud 9600");
    g_ser.unitBaud = 9600;
    keys({ 1, 2, 3, 4, 5, 6, 7, 8 });
    run(50);
    CHECK(g_ser.baud == MIDI_BAUD && now_midi(), "its rate stays");
    g_ser.unitBaud = MIDI_BAUD;
    unplug();
    t = wait_for([] { return has(last_report(), "\"here\":0"); }, 3000);
    CHECK(t >= GU_OUT_MS && t <= GU_OUT_MS + 20 && g_ser.open, "out: %u ms, the port kept", t);
    run(5000);
    plug_midi();
    run(1000);
    CHECK(in_tune(1, 76, 0, true) && !g_sam.sounding() && !g_sam.early, "in again: set up again");
    keys({ 0x99, 36, 110 });
    run(120);
    CHECK(g_sam.on[9][36] == 110 && has(last_of("midi"), "\"mch\":10,\"msg\":\"C2 ON 110\",\"keys\":[36]"), "%s", last_of("midi").c_str());
    ctl("mode auto");
    CHECK(!g_sam.sounding(), "AUTO: silent first");
    run(1000);
    CHECK(has(last_report(), "\"unit\":\"SERIAL\"") && !has(last_report(), "mode"), "AUTO: a serial unit until it sends a note: %s", last_report().c_str());
    keep_lines();
}

struct FakeGesture : Reg8 {
    int bank = 0;
    uint8_t other[256] = {};
    FakeGesture() { addr = 0x73; sda = 8; r[0] = 0x20; r[1] = 0x76; }
    void wr(uint8_t reg, uint8_t v) override {
        if (reg == 0xef) bank = v;
        else (bank ? other : r)[reg] = v;
    }
    uint8_t rd(uint8_t reg) override {
        if (reg == 0xef) return bank;
        auto result = (bank ? other : r)[reg];
        if (!bank && (reg == 0x43 || reg == 0x44)) r[reg] = 0;
        return result;
    }
};

static void test_gesture()
{
    fresh();
    auto *g = new FakeGesture;
    g_chips.push_back(g);
    run(3000);
    CHECK(has(last_report(), "GESTURE"), "U127: %s", last_report().c_str());
    CHECK(!g->bank && g->r[0x41] == 255 && g->r[0x42] == 1 && g->other[0x72] == 1, "PAJ setup");
    CHECK(last_of("paj7620").empty(), "no phantom gesture");
    const char *names[] = {"UP","DOWN","LEFT","RIGHT","FORWARD","BACKWARD","CLOCKWISE","COUNTERCLOCKWISE","WAVE","WAVE"};
    for (int i = 0; i < 10; ++i) {
        if (i < 8) g->r[0x43] = 1 << i;
        else g->r[0x44] = 1;
        run(100);
        std::string line = last_of("paj7620");
        std::string match = std::string("\"gest\":\"") + names[i] + "\",\"gcnt\":" + std::to_string(i+1) + "}";
        CHECK(line.find(match) != std::string::npos, "event %d: %s", i, line.c_str());
    }
    auto n = g_h.lines.size();
    run(100);
    for (; n < g_h.lines.size(); ++n) CHECK(!has(g_h.lines[n], "gcnt"), "no repeated idle samples");
    unplug();
    run(3000);
    CHECK(now_none(), "U127 removed");
}

int main(int argc, char **argv)
{
    test_nothing();
    test_gesture();
    test_mlx();
    test_mlx_rate();
    test_thermal2();
    test_distance();
    test_ir_and_more();
    test_wiring_and_hub();
    test_unitv2();
    test_tvoc();
    test_tvoc_warm();
    test_swaps();
    test_empty_port();
    test_m5_outputs();
    test_m5_screens();
    test_m5_odds();
    test_m5_serial();
    test_unitv();
    test_laser();
    test_synth();
    test_midi();
    test_mono();
    fresh();
    if (argc > 1) {
        FILE *f = fopen(argv[1], "w");
        if (f) {
            fputs(g_all.c_str(), f);
            fclose(f);
        }
    }
    printf("%s: %d checks, %d failed\n", g_fail ? "FAIL" : "ok", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
