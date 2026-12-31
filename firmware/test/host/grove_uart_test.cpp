// grove_uart_test: a serial unit on the Grove port as the C5's RMT sends to it and hears it
// (lib/recon_shell/src/grove_uart_core.h): every byte's runs at every rate, sent and heard back
// with the sender's clock off by up to 3 %, the line resting between bytes or not, a capture
// ending on the RMT's idle; a break; the rate found from what is heard; lines as Meshtastic's
// serial module (TEXTMSG) writes them, its sender's name and text, and a UnitV2's longer ones; a long
// line cut into link-sized pieces between characters; text checked as UTF-8; whether the unit is
// still there (pulled out, a restart, quiet, talking, sending, swapped for an I2C unit).
// Whether a line is a serial unit's TX at all (gu_probe, gu_driven, gu_held_up) on the port's lines
// modelled by the nanosecond (a capacitance, what is on it, the C5's pulls and drive, its input's
// threshold): an empty port under every kind of noise a lead left in it picks up (drift, spikes weak
// and strong, mains hum, crosstalk bursts), with the C5's output its own and left with the I2C
// controller (as on dev before this fix); units sending text, a UnitV2's JSON, radar frames and zeros
// back to back, their TX on either line, their RX never pulled down nor held low; I2C pull-ups of
// 1 to 10 kOhm; looks whose drive does not come on; a slow drain; the open port's look at a quiet unit.
// MIDI (31250 baud) told from every other rate by its notes alone, whatever rate the line was heard at;
// and M5Stack's Unit Synth told by its wiring (gu_synth) on the same lines: on leads of several lengths,
// never on an empty port, an I2C unit's pull-ups, a serial unit's lines or a weak pull-up of another board.
#include "grove_uart_core.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static int g_fail = 0, g_pass = 0;
#define CHECK(c)                                                              \
    do {                                                                      \
        if (c) ++g_pass;                                                      \
        else {                                                                \
            ++g_fail;                                                         \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);               \
        }                                                                     \
    } while (0)

static uint32_t g_seed = 12345;
static uint32_t rnd(uint32_t n)
{
    g_seed = g_seed * 1103515245u + 12345u;
    return (g_seed >> 8) % n;
}

// The RMT's idle: a level held longer than this ends a capture (its last run reads 0 ticks).
// grove_uart.cpp sets 2 ms: past any run in a byte at 9600 baud (9 bits, 0.94 ms). At MIDI's rate 0.5 ms.
static const uint32_t IDLE_TICKS = 20000;
static uint32_t idle_ticks(uint32_t baud) { return (uint32_t)((uint64_t)gu_idle_ns(baud) * (GU_TICK_HZ / 1000000u) / 1000u); }

// A line as the wire carries it: each byte's runs, the line resting high `gap` bits after each
// (0: back to back), the sender's clock `skew` (0.02 = 2 % slow) off.
static std::vector<gu_run_t> wire(const std::string &s, uint32_t baud, double skew, int gapmax)
{
    std::vector<gu_run_t> out;
    double bit = (double)GU_TICK_HZ / baud * (1.0 + skew);
    for (unsigned char c : s) {
        gu_run_t r[10];
        int n = gu_byte_runs(c, baud, r);
        for (int i = 0; i < n; i++) {
            uint32_t t = (uint32_t)(r[i].ticks * (1.0 + skew) + 0.5);
            if (!out.empty() && out.back().level == r[i].level) out.back().ticks += t;   // a stop bit into the rest
            else out.push_back({r[i].level, t});
        }
        if (gapmax) {
            uint32_t g = (uint32_t)(rnd(gapmax + 1) * bit);
            if (g) out.back().ticks += g;
        }
    }
    return out;
}

// The runs as the RMT gives them: a run held past its idle is the capture's end (0 ticks), and
// the line is then heard again from its next edge. The line rests high after the last byte.
static std::vector<gu_run_t> heard(std::vector<gu_run_t> w, uint32_t idle = IDLE_TICKS)
{
    if (!w.empty() && w.back().level == 1) w.back().ticks = 0;
    else w.push_back({1, 0});
    for (auto &r : w)
        if (r.ticks >= idle) r.ticks = 0;
    return w;
}

static std::string decode(const std::vector<gu_run_t> &runs, uint32_t baud, uint32_t *bad = nullptr)
{
    gu_dec_t d;
    gu_dec_init(&d, baud);
    std::string out;
    for (auto &r : runs) {
        uint8_t b;
        if (gu_dec_run(&d, r.level, r.ticks, &b)) out.push_back((char)b);
    }
    if (bad) *bad = d.bad;
    return out;
}

// ------------------------------------------------------------------ a byte's runs
static void runs_of_every_byte()
{
    for (int bi = 0; bi < GU_NBAUDS; bi++) {
        uint32_t baud = k_gu_bauds[bi];
        bool ok = true;
        for (int v = 0; v < 256; v++) {
            gu_run_t r[10];
            int n = gu_byte_runs((uint8_t)v, baud, r);
            uint32_t sum = 0;
            if (n < 2 || n > 10 || n % 2 || r[0].level != 0 || r[n - 1].level != 1) ok = false;
            for (int i = 0; i < n; i++) {
                if (i && r[i].level == r[i - 1].level) ok = false;
                if (!r[i].ticks || r[i].ticks > 32767) ok = false;   // an RMT run holds 15 bits
                sum += r[i].ticks;
            }
            // the byte's edges sit on its own bit times: 10 bits in all, rounded once
            if (sum != (uint32_t)(((uint64_t)10 * GU_TICK_HZ + baud / 2) / baud)) ok = false;
            // and its bits read back off the runs, bit by bit
            uint16_t frame = 0;
            int at = 0;
            uint32_t edge = 0;
            for (int i = 0; i < n; i++) {
                edge += r[i].ticks;
                int to = (int)(((uint64_t)edge * baud + GU_TICK_HZ / 2) / GU_TICK_HZ);
                for (; at < to && at < 10; at++)
                    if (r[i].level) frame |= (uint16_t)(1u << at);
            }
            if (at != 10 || frame != (uint16_t)((v << 1) | 0x200)) ok = false;
        }
        CHECK(ok);
    }
}

// ------------------------------------------------------------------ sent and heard
static std::string all_bytes()
{
    std::string s;
    for (int v = 0; v < 256; v++) s.push_back((char)v);
    return s;
}

static void heard_back()
{
    const std::string texts[] = {
        "hello from the Recon",
        "\r\nK7QX: meet at the north gate 0930\r\n",
        all_bytes(),
        std::string(250, 'U'),        // 0x55: a run a bit, the most runs a byte
        std::string(40, '\0'),        // the longest low runs
        std::string(40, '\xFF'),      // the longest high runs: the line resting after every start bit
    };
    const double skews[] = {-0.03, -0.02, -0.01, 0.0, 0.01, 0.02, 0.03};
    for (int bi = 0; bi < GU_NBAUDS; bi++) {
        uint32_t baud = k_gu_bauds[bi];
        for (const auto &t : texts)
            for (double sk : skews)
                for (int gap : {0, 3, 40}) {
                    uint32_t bad = 99;
                    std::string got = decode(heard(wire(t, baud, sk, gap), idle_ticks(baud)), baud, &bad);
                    if (got != t || bad) {
                        printf("  baud %u skew %.2f gap %d: %zu of %zu bytes, %u bad\n", baud, sk, gap, got.size(),
                               t.size(), bad);
                        CHECK(false);
                    } else
                        CHECK(true);
                }
    }
}

// A byte cut off by the capture's end: its last bits were the line resting (1s), and so its stop.
static void capture_ends_mid_byte()
{
    for (int v : {0xFF, 0x80, 0xF0, 0x7F, 0x01, 0x00}) {
        std::vector<gu_run_t> w = wire(std::string(1, (char)v), 38400, 0.0, 0);
        std::string got = decode(heard(w), 38400);
        CHECK(got.size() == 1 && (uint8_t)got[0] == v);
    }
    // two captures: the line rests past the RMT's idle between two lines, each heard whole
    std::string a = "ABCD: one", b = "EFGH: two";
    std::vector<gu_run_t> w = wire(a, 38400, 0.0, 0);
    w.back().ticks += IDLE_TICKS * 3;
    std::vector<gu_run_t> w2 = wire(b, 38400, 0.0, 0);
    w.insert(w.end(), w2.begin(), w2.end());
    CHECK(decode(heard(w), 38400) == a + b);
}

// A break (the line low for 20 bits, as a unit resetting, or pulled away): one framing error, and
// the next byte after the line is high again is heard.
static void a_break()
{
    std::vector<gu_run_t> w = wire("ok", 38400, 0.0, 0);
    w.push_back({0, 20 * 260});
    w.push_back({1, 2 * 260});
    std::vector<gu_run_t> w2 = wire("go", 38400, 0.0, 0);
    w.insert(w.end(), w2.begin(), w2.end());
    uint32_t bad = 0;
    CHECK(decode(heard(w), 38400, &bad) == "okgo");
    CHECK(bad == 1);
    // the line low past the idle (the unit gone, the pull-down holding it): an end low, then nothing
    gu_dec_t d;
    gu_dec_init(&d, 38400);
    uint8_t b = 0;
    CHECK(gu_dec_run(&d, 0, 0, &b) == 0);
    CHECK(d.bad == 1);
    CHECK(gu_dec_run(&d, 0, 0, &b) == 0);   // still low: counted once
    CHECK(d.bad == 1);
    CHECK(gu_dec_run(&d, 1, 5000, &b) == 0);   // high again: resting
    std::string got;
    for (auto &r : heard(wire("x", 38400, 0.0, 0)))
        if (gu_dec_run(&d, r.level, r.ticks, &b)) got.push_back((char)b);
    CHECK(got == "x");
}

// A line sent at another rate than the one the decoder runs at: framing errors, and the rate the
// runs say is the one it was sent at.
static void the_rate()
{
    const char *line = "\r\nAB12: rate check\r\n";
    for (int bi = 0; bi < GU_NBAUDS; bi++) {
        uint32_t baud = k_gu_bauds[bi];
        for (double sk : {-0.03, 0.0, 0.03}) {
            gu_rate_t r;
            gu_rate_reset(&r);
            for (auto &x : heard(wire(line, baud, sk, 2))) gu_rate_run(&r, x.ticks);
            CHECK(gu_rate_baud(&r) == baud);
        }
        if (baud != GU_BAUD_DEFAULT) {
            uint32_t bad = 0;
            std::string got = decode(heard(wire(line, baud, 0.0, 0)), GU_BAUD_DEFAULT, &bad);
            CHECK(got != line);
        }
    }
    // too few runs to tell, a glitch, nothing near a rate
    gu_rate_t r;
    gu_rate_reset(&r);
    for (int i = 0; i < 5; i++) gu_rate_run(&r, 260);
    CHECK(gu_rate_baud(&r) == 0);
    for (int i = 0; i < 5; i++) gu_rate_run(&r, 260);
    gu_rate_run(&r, 3);                     // under 1 us: not counted
    gu_rate_run(&r, 0);                     // a capture's end: not counted
    CHECK(gu_rate_baud(&r) == 38400);
    gu_rate_reset(&r);
    for (int i = 0; i < 20; i++) gu_rate_run(&r, 400 + rnd(9000));   // 400 ticks: no rate's bit
    CHECK(gu_rate_baud(&r) == 0);
    CHECK(gu_baud_near(GU_TICK_HZ / 115200) == 115200);
    CHECK(gu_baud_near(GU_TICK_HZ / 57600) == 57600);
    CHECK(gu_baud_near(GU_TICK_HZ / 9600 * 11 / 10) == 9600);    // 10 % off: still it
    CHECK(gu_baud_near(GU_TICK_HZ / 9600 * 13 / 10) == 0);       // 30 % off: none
}

// MIDI: 31250 baud told from what is heard (gu_rate_midi), whatever rate the decoder ran at and with or
// without a framing error in it: from one note struck. No other rate's text, nor its longest runs, is taken
// for it, with the sender's clock up to 3 % off either way.
static bool midi_in(const std::string &b, uint32_t baud, double skew, int gap, gu_rate_t *out = nullptr)
{
    gu_rate_t r;
    gu_rate_reset(&r);
    for (auto &x : heard(wire(b, baud, skew, gap))) gu_rate_run(&r, x.ticks);
    if (out) *out = r;
    return gu_rate_midi(&r);
}

static void the_midi_rate()
{
    const std::string note("\x90\x3C\x64", 3), off("\x80\x3C\x40", 3), low("\x9F\x00\x01", 3), chord("\x90\x3C\x64\x40\x64\x43\x64", 7);
    for (double sk : {-0.03, -0.01, 0.0, 0.01, 0.03}) {
        for (const auto &m : { note, off, low, chord }) CHECK(midi_in(m, GU_BAUD_MIDI, sk, 0));
        CHECK(midi_in(note + off, GU_BAUD_MIDI, sk, 3));
        // the real-time bytes alone (a clock, active sensing: one low run each) tell nothing, and point nowhere else
        gu_rate_t r;
        CHECK(!midi_in(std::string(1, '\xF8'), GU_BAUD_MIDI, sk, 0, &r) && !gu_rate_baud(&r));
        CHECK(!midi_in(std::string(1, '\xFE'), GU_BAUD_MIDI, sk, 0, &r) && !gu_rate_baud(&r));
        CHECK(!midi_in(std::string(24, '\xF8'), GU_BAUD_MIDI, sk, 2, &r) && !gu_rate_baud(&r));
        CHECK(!midi_in(std::string(24, '\xFE'), GU_BAUD_MIDI, sk, 2, &r) && !gu_rate_baud(&r));
    }
    // every note at every velocity says its rate, whatever its bytes are
    int told = 0;
    for (int n = 0; n < 128; n++)
        for (int v = 1; v < 128; v += 7) {
            const char m[3] = { (char)0x90, (char)n, (char)v };
            told += midi_in(std::string(m, 3), GU_BAUD_MIDI, 0.01, 0);
        }
    CHECK(told == 128 * 19);
    // the other rates: lines of text, JSON, every byte, and the bytes whose runs are the nearest to a MIDI
    // bit (two bits at 57600, four at 115200): never MIDI
    std::string all;
    for (int v = 0; v < 256; v++) all.push_back((char)v);
    const std::string texts[] = { "\r\nAB12: rate check\r\n", "{\"running\":\"face_detector\",\"num\":2}\n", all,
                                  std::string(40, '\x33'), std::string(40, '\xCC'), std::string(40, '\x0F'), std::string(40, '\xF0'),
                                  std::string(40, '\x78'), std::string(40, '\xE1'), std::string(40, '\x66') };
    for (int bi = 0; bi < GU_NBAUDS; bi++) {
        if (k_gu_bauds[bi] == GU_BAUD_MIDI) continue;
        for (double sk : {-0.03, 0.0, 0.03})
            for (const auto &t : texts)
                if (midi_in(t, k_gu_bauds[bi], sk, 2)) {
                    printf("  taken for MIDI: %u baud, clock %+.0f %%, %zu bytes from %02X\n", k_gu_bauds[bi], sk * 100, t.size(), (uint8_t)t[0]);
                    CHECK(false);
                } else
                    CHECK(true);
    }
    // a note heard at 38400 often makes no framing error at all: the errors alone would miss it
    int silent = 0;
    for (int n = 0; n < 128; n++) {
        const char m[3] = { (char)0x90, (char)n, 100 };
        uint32_t bad = 0;
        decode(heard(wire(std::string(m, 3), GU_BAUD_MIDI, 0.0, 0)), GU_BAUD_DEFAULT, &bad);
        silent += bad == 0;
    }
    CHECK(silent > 0);
    // few runs, or none of one bit
    gu_rate_t r;
    gu_rate_reset(&r);
    for (int i = 0; i < 7; i++) gu_rate_run(&r, 320);
    CHECK(!gu_rate_midi(&r));
    gu_rate_run(&r, 320);
    CHECK(gu_rate_midi(&r));
    gu_rate_run(&r, 260);                    // a shorter one among them: not MIDI's
    CHECK(!gu_rate_midi(&r));
    // at its rate a capture ends half a millisecond after the last edge: past any run of a byte, 3 % slow
    CHECK(gu_idle_ns(GU_BAUD_MIDI) > 1.03 * 9 * 1e9 / GU_BAUD_MIDI);
    for (int bi = 0; bi < GU_NBAUDS; bi++) CHECK(gu_idle_ns(k_gu_bauds[bi]) > 1.03 * 9 * 1e9 / k_gu_bauds[bi]);
}

// ------------------------------------------------------------------ lines
static std::vector<std::string> lines_of(const std::string &bytes)
{
    gu_line_t l;
    memset(&l, 0, sizeof l);
    std::vector<std::string> out;
    for (unsigned char c : bytes) {
        int n = gu_line_byte(&l, c);
        if (n) out.push_back(std::string(l.buf, n));
    }
    return out;
}

static void lines()
{
    // Meshtastic's serial module (TEXTMSG): println(); printf("%s: %s", name, text); println();
    auto v = lines_of("\r\nK7QX: meet at the north gate\r\n\r\n???: from a node with no name\r\n");
    CHECK(v.size() == 2);
    CHECK(v.size() == 2 && v[0] == "K7QX: meet at the north gate");
    CHECK(v.size() == 2 && v[1] == "???: from a node with no name");
    v = lines_of("plain\nlines\n");
    CHECK(v.size() == 2 && v[1] == "lines");
    // M5Stack's UnitV (V-Function) ends each line with a bare '\r'
    v = lines_of("{\"FUNC\":\"FACE DETECT\",\"count\":0}\r{\"FUNC\":\"FACE DETECT\",\"count\":1}\r");
    CHECK(v.size() == 2 && v[1] == "{\"FUNC\":\"FACE DETECT\",\"count\":1}");
    // the longest a module sends: 233 bytes of text, a 4-character name of 4-byte characters
    std::string name = "\xF0\x9F\x93\xA1\xF0\x9F\x93\xA1\xF0\x9F\x93\xA1\xF0\x9F\x93\xA1";
    std::string text(233, 'z');
    v = lines_of("\r\n" + name + ": " + text + "\r\n");
    CHECK(v.size() == 1 && v[0] == name + ": " + text);
    CHECK((int)(name.size() + 2 + text.size()) <= GU_LINE_MAX);
    // a line longer than a link packet comes whole (a UnitV2's runs to several hundred bytes)
    v = lines_of(std::string(300, 'a') + "\n");
    CHECK(v.size() == 1 && v[0].size() == 300);
    // no line end for longer than the buffer: let out as it is, the rest a line of its own
    v = lines_of(std::string(GU_RX_MAX + 100, 'a') + "\n");
    CHECK(v.size() == 2 && v[0].size() == GU_RX_MAX && v[1].size() == 100);
    // a line no longer than GU_LINE_MAX fits a link packet (LINK_PAYLOAD_MAX 255)
    CHECK(GU_LINE_MAX <= 255);
}

// A long line to the S3 as pieces: GU_LINE_MAX bytes at most, cut between characters, the whole of
// it and nothing more.
static void pieces()
{
    CHECK(gu_text_piece("", 0) == 0);
    CHECK(gu_text_piece("short", 5) == 5);
    std::string a(GU_LINE_MAX, 'a');
    CHECK(gu_text_piece(a.data(), (int)a.size()) == GU_LINE_MAX);
    for (int lead = 0; lead < 4; lead++) {          // every place a 4-byte character can fall across the cut
        std::string s = std::string((size_t)lead, 'x');
        while ((int)s.size() < 3 * GU_LINE_MAX) s += "\xF0\x9F\x93\xA1 caf\xC3\xA9 ";
        int at = 0, k, parts = 0;
        std::string back;
        while ((k = gu_text_piece(s.data() + at, (int)s.size() - at)) > 0) {
            CHECK(k <= GU_LINE_MAX);
            CHECK(gu_line_text(s.data() + at, k));   // each piece well-formed UTF-8 on its own
            back.append(s, (size_t)at, (size_t)k);
            at += k;
            parts++;
        }
        CHECK(back == s && parts >= 3);
    }
}

static bool text_ok(const std::string &s) { return gu_line_text(s.data(), (int)s.size()); }

static void text()
{
    CHECK(text_ok("plain ASCII, a tab\tand punctuation: !?"));
    CHECK(text_ok("caf\xC3\xA9 \xE2\x82\xAC 5"));                  // 2- and 3-byte characters
    CHECK(text_ok("\xF0\x9F\x93\xA1 on the hill"));                 // a 4-byte character (U+1F4E1)
    CHECK(text_ok(""));
    CHECK(!text_ok("bell\x07"));                                     // control characters
    CHECK(!text_ok("del\x7F"));
    CHECK(!text_ok(std::string("nul\0x", 5)));
    CHECK(!text_ok("\x80 lone continuation"));
    CHECK(!text_ok("cut \xE2\x82"));                                 // a character cut at the end
    CHECK(!text_ok("cut \xF0\x9F\x93"));
    CHECK(!text_ok("\xC0\x80 overlong"));
    CHECK(!text_ok("\xF5\x80\x80\x80 past U+10FFFF"));
    CHECK(!text_ok("\xC3\x28 bad continuation"));
}

static void mesh_split()
{
    int f = -1, t = -1;
    std::string s = "K7QX: meet at the north gate";
    CHECK(gu_mesh_split(s.data(), (int)s.size(), &f, &t) && f == 4 && s.substr(t) == "meet at the north gate");
    s = "???: hi";
    CHECK(gu_mesh_split(s.data(), (int)s.size(), &f, &t) && s.substr(0, f) == "???" && s.substr(t) == "hi");
    s = "\xF0\x9F\x93\xA1\xF0\x9F\x93\xA1: 12:30 at the gate";            // a name of 4-byte characters, a colon in the text
    CHECK(gu_mesh_split(s.data(), (int)s.size(), &f, &t) && f == 8 && s.substr(t) == "12:30 at the gate");
    for (const char *no : {"no colon here", "a:b no space", ": empty name", "x:", "a very long first word: then text"}) {
        s = no;
        CHECK(!gu_mesh_split(s.data(), (int)s.size(), &f, &t));
    }
}

// ------------------------------------------------------------------ what goes out
// A message goes out as its bytes, no line end, at most GU_SEND_MAX of them, in transactions of
// a few bytes (each fits the RMT's memory, so the hardware times every edge); between
// transactions the line rests a little (the driver starting the next): heard back whole.
static void sent_in_pieces()
{
    std::string msg = "Recon here: all clear at the ridge, moving to the second point now";
    CHECK((int)msg.size() <= GU_SEND_MAX);
    std::vector<gu_run_t> w;
    for (size_t at = 0; at < msg.size(); at += 8) {
        std::vector<gu_run_t> part = wire(msg.substr(at, 8), 38400, 0.0, 0);
        uint32_t pause = 30 + rnd(600);                 // 3 to 63 us of the line resting
        part.back().ticks += pause;
        for (auto &r : part) {
            if (!w.empty() && w.back().level == r.level) w.back().ticks += r.ticks;
            else w.push_back(r);
        }
    }
    CHECK(decode(heard(w), 38400) == msg);
    // 8 bytes: 40 RMT words at most (10 runs a byte, two a word) in a channel of 48
    int words = 0;
    for (int i = 0; i < 8; i++) {
        gu_run_t r[10];
        words += gu_byte_runs(0x55, 9600, r) / 2;
    }
    CHECK(words <= 48);
}

// Still there? (gu_here) The unit's TX line, pulled down by the C5, pass by pass.
static void still_there()
{
    gu_here_t h;
    // pulled out: gone once low GU_GONE_MS on end, not before; a byte's zeros (or a restart's second)
    // never come near
    gu_here_init(&h, 1000);
    uint32_t t = 1000;
    for (; t < 1000 + GU_GONE_MS; t += 5) CHECK(gu_here(&h, t, false, false, false) == GU_HERE);
    CHECK(gu_here(&h, t, false, false, false) == GU_GONE);
    gu_here_init(&h, 1000);
    int gone = 0;
    for (t = 1000; t < 60000; t += 2) gone += gu_here(&h, t, (t / 2) % 7 != 0, (t % 40) == 0, false) == GU_GONE;   // talking
    CHECK(gone == 0);
    gu_here_init(&h, 1000);
    for (t = 1000; t < 2000; t += 5) gu_here(&h, t, false, t == 1000, false);   // out a second, back
    for (; t < 1000 + 2 * GU_GONE_MS; t += 5) CHECK(gu_here(&h, t, true, t == 2000, false) != GU_GONE);

    // high and quiet: looked at GU_QUIET_MS after it was last heard, then every GU_QUIET_MS while it
    // stays quiet; never while it talks or a message goes out
    gu_here_init(&h, 1000);
    int looks = 0;
    uint32_t first = 0;
    for (t = 1000; t <= 1000 + 10 * GU_QUIET_MS; t++)
        if (gu_here(&h, t, true, false, false) == GU_LOOK) {
            if (!looks++) first = t;
        }
    CHECK(first == 1000 + GU_QUIET_MS);
    CHECK(looks == 10);
    gu_here_init(&h, 1000);
    looks = 0;
    for (t = 1000; t < 60000; t += 3) looks += gu_here(&h, t, true, (t % 999) < 3, false) == GU_LOOK;   // a line a second
    CHECK(looks == 0);
    gu_here_init(&h, 1000);
    looks = 0;
    for (t = 1000; t < 60000; t += 3) looks += gu_here(&h, t, true, false, true) == GU_LOOK;            // sending all along
    CHECK(looks == 0);
    // a swap: out 300 ms (the edge heard), an I2C unit's pull-up then: looked at GU_QUIET_MS after it went in
    gu_here_init(&h, 1000);
    for (t = 1000; t < 6000; t += 2) gu_here(&h, t, true, false, false);
    for (; t < 6300; t += 2) CHECK(gu_here(&h, t, false, t == 6000, false) == GU_HERE);
    first = 0;
    for (; t < 6300 + 3 * GU_QUIET_MS && !first; t += 2)
        if (gu_here(&h, t, true, t == 6300, false) == GU_LOOK) first = t;
    CHECK(first == 6300 + GU_QUIET_MS);
    // millis() wrapping: still counts right
    gu_here_init(&h, 0xFFFFFF00u);
    for (t = 0xFFFFFF00u; t != 0xFFFFFF00u + GU_GONE_MS - 10; t += 10) CHECK(gu_here(&h, t, false, false, false) == GU_HERE);
    CHECK(gu_here(&h, t + 20, false, false, false) == GU_GONE);

    // at MIDI's rate: out once the line is low with no edge for GU_OUT_MS; not while bytes come, whatever the
    // level at each pass (zeros back to back: low nine tenths of it, handed over every 8 ms), nor another unit
    gu_here_init(&h, 1000);
    h.midi = true;
    for (t = 1000; t < 1000 + GU_OUT_MS; t += 2) CHECK(gu_here(&h, t, false, t == 1000, false) == GU_HERE);
    CHECK(gu_here(&h, t, false, false, false) == GU_GONE);
    CHECK(gu_here(&h, t + 2, true, true, false) == GU_HERE);   // and in again
    gu_here_init(&h, 1000);
    h.midi = true;
    gone = 0;
    for (t = 1000; t < 60000; t += 2) gone += gu_here(&h, t, t % 20 == 0, t % 8 == 0, false) == GU_GONE;
    CHECK(gone == 0);
    gu_here_init(&h, 1000);
    h.midi = true;
    for (t = 1000; t < 2400; t += 2) gone += gu_here(&h, t, false, t % 8 == 0, false) == GU_GONE;   // only lows seen, bytes all the same
    CHECK(gone == 0);
    gu_here_init(&h, 1000);
    for (t = 1000; t < 2400; t += 2) gone += gu_here(&h, t, false, false, false) == GU_GONE;        // (a node that restarts)
    CHECK(gone == 0);
}

// ------------------------------------------------------------------ a serial unit there? (gu_probe)

// The port's two lines by the nanosecond, as the C5 looks at them: each a capacitance charged toward
// what is on it through whatever is on it (all of it taken together as one source behind one
// resistance), read against VDD / 2, either way at random within VBAND of it. On a line: a unit's TX
// (its runs, or resting high), an I2C unit's pull-ups, a unit's RX (its own pull-up, or none), noise;
// the C5's pull-up or pull-down, and its output while it looks (low, the weakest drive; high if it is
// still a peripheral's, as on dev before this fix).
static const double VDD = 3.3;
static const double VBAND = 0.4;          // around VDD / 2: read either way
static const double R_DRIVE = 200;        // the C5's weakest drive (GPIO_DRIVE_CAP_0, about 140 ohm), taken weaker
static const double R_PULL = 45e3;        // the C5's pull-up and pull-down
static const double R_TX = 40;            // a unit's TX
static const uint64_t NONE = UINT64_MAX;

#define CHECKF(c, ...)                                                        \
    do {                                                                      \
        if (c) ++g_pass;                                                      \
        else {                                                                \
            ++g_fail;                                                         \
            printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #c);               \
            printf(__VA_ARGS__);                                              \
            printf("\n");                                                     \
        }                                                                     \
    } while (0)

// Noise a lead left in the port picks up (none of it a driver):
//   drift: the line wandering anywhere between the rails, a new level every 2 us, 50 us or 2 ms, through
//     10 MOhm (all that holds a line with nothing on it);
//   spikes: one in every 500 us, 0.1 to 3 us wide, to VDD through 200 kOhm (the C5's pull-down holds
//     the line under it) or through 5 kOhm (strong: it lifts the line out from under the pull-down,
//     not out from under the C5's drive);
//   hum: mains, 50 or 60 Hz, rail to rail through 1 MOhm;
//   crosstalk: a 1 MHz square wave through 10 kOhm, in bursts of 100 us every 5 ms (a clock or a PWM
//     line beside the lead; it too lifts the line out from under the pull-down while it lasts).
enum { N_QUIET, N_DRIFT_FAST, N_DRIFT, N_DRIFT_SLOW, N_SPIKES, N_SPIKES_STRONG, N_HUM50, N_HUM60, N_XTALK, N_KINDS };
static const char *const k_kind[N_KINDS] = { "quiet", "drift 2 us", "drift 50 us", "drift 2 ms", "spikes",
                                             "strong spikes", "hum 50 Hz", "hum 60 Hz", "crosstalk" };

static uint32_t mix(uint32_t a, uint32_t b)
{
    uint32_t h = a * 0x9E3779B1u ^ (b + 0x7F4A7C15u) * 0x85EBCA77u;
    h ^= h >> 15;
    h *= 0x2C1B3C6Du;
    h ^= h >> 12;
    h *= 0x297A2D39u;
    h ^= h >> 15;
    return h;
}

// A unit's TX: its runs (ns) from when it starts, again and again if it loops, else resting high after.
struct Tx {
    std::vector<uint8_t> lvl;
    std::vector<uint64_t> end;   // each run's end
    bool loop = false;
};
static Tx tx_of(const std::vector<gu_run_t> &runs, bool loop)
{
    Tx x;
    uint64_t t = 0;
    for (auto &r : runs) {
        t += (uint64_t)r.ticks * (1000000000ull / GU_TICK_HZ);
        x.lvl.push_back(r.level);
        x.end.push_back(t);
    }
    x.loop = loop;
    return x;
}
static int tx_level(const Tx &x, uint64_t t, uint64_t *next)   // next: in how long it changes
{
    if (x.end.empty()) return 1;
    uint64_t total = x.end.back(), base = 0;
    if (t >= total) {
        if (!x.loop) return 1;
        base = t / total * total;
        t -= base;
    }
    size_t i = (size_t)(std::upper_bound(x.end.begin(), x.end.end(), t) - x.end.begin());
    *next = x.end[i] - t;
    return x.lvl[i];
}

struct Line {
    const Tx *tx = nullptr;      // a unit's TX on it ...
    uint64_t tx0 = 0;            // ... from then on (resting high before)
    double rPullups = 0;         // an I2C unit's pull-ups (0: none)
    bool rx = false;             // a unit's RX on it ...
    double rRxPullup = 0;        // ... with its own pull-up (0: none)
    int noise = N_QUIET;
    uint32_t seed = 1;
    double cap = 55e-12;         // the C5's pin, the port, a cable and a unit's pin
    // the C5
    int pull = GU_PULL_UP;       // as it rests: pulled up
    bool out = false;            // its output on
    bool periph = false;         // its output still a peripheral's (drives high)
    bool ownFails = false;       // own() does not take (the C5's read-back says so)
    bool ownNoop = false;        // own() does nothing, and says it did (dev before this fix: no own at all)
    bool dead = false;           // the output never comes on
    // the line
    double v = VDD;
    uint64_t at = 0;
    // the unit's RX: below VDD / 2 since, the longest it was, and whether the C5's pull-down was ever on it
    bool low = false;
    uint64_t lowSince = 0, longest = 0;
    bool pulledDown = false;
};
static Line g_ln[2];
static uint64_t g_ns = 1000000000ull;
static Line &line_of(int pin) { return g_ln[pin == 9 ? 1 : 0]; }

// What is on a line at t, taken together: its conductance, its conductance times its voltage, and the
// next t anything changes.
static void sources(const Line &l, uint64_t t, double *g, double *gv, uint64_t *next)
{
    double G = 0, GV = 0;
    uint64_t nx = NONE;
    auto add = [&](double v, double r) {
        G += 1 / r;
        GV += v / r;
    };
    auto until = [&](uint64_t at) {
        if (at > t && at < nx) nx = at;
    };
    if (l.out) add(l.periph ? VDD : 0, R_DRIVE);
    if (l.pull == GU_PULL_UP) add(VDD, R_PULL);
    if (l.pull == GU_PULL_DOWN) add(0, R_PULL);
    if (l.rPullups > 0) add(VDD, l.rPullups);
    if (l.rx && l.rRxPullup > 0) add(VDD, l.rRxPullup);
    if (l.tx) {
        if (t < l.tx0) {
            add(VDD, R_TX);
            until(l.tx0);
        } else {
            uint64_t in = NONE;
            add(tx_level(*l.tx, t - l.tx0, &in) ? VDD : 0, R_TX);
            if (in != NONE) until(t + in);
        }
    }
    switch (l.noise) {
    case N_DRIFT_FAST:
    case N_DRIFT:
    case N_DRIFT_SLOW: {
        uint64_t T = l.noise == N_DRIFT_FAST ? 2000 : l.noise == N_DRIFT ? 50000 : 2000000, k = t / T;
        add(VDD * (mix(l.seed, (uint32_t)k) & 0xFFFF) / 65535.0, 10e6);
        until((k + 1) * T);
        break;
    }
    case N_SPIKES:
    case N_SPIKES_STRONG: {
        const uint64_t W = 500000;
        uint64_t k = t / W, w0 = k * W;
        uint32_t h = mix(l.seed, (uint32_t)k);
        uint64_t a = w0 + h % W, b = a + 100 + (h >> 19) % 2900;
        if (t >= a && t < b) add(VDD, l.noise == N_SPIKES ? 200e3 : 5e3);
        until(t < a ? a : t < b ? b : w0 + W);
        break;
    }
    case N_HUM50:
    case N_HUM60: {
        double f = l.noise == N_HUM50 ? 50 : 60;
        uint64_t k = t / 10000;
        add(VDD / 2 * (1 + sin(2 * M_PI * f * (double)(k * 10000) * 1e-9 + l.seed)), 1e6);
        until((k + 1) * 10000);
        break;
    }
    case N_XTALK: {
        const uint64_t P = 5000000, B = 100000;
        uint64_t ph = (uint64_t)mix(l.seed, 0) % P, s = t + P - ph, k = s / P, in = s % P;
        if (in < B) {
            add((in / 500) % 2 ? 0 : VDD, 10e3);
            until(t + (500 - in % 500));
        } else {
            until(t + (P - in));
        }
        (void)k;
        break;
    }
    default: break;
    }
    *g = G;
    *gv = GV;
    *next = nx;
}

// The line on to t: from one change to the next, each an exponential toward what is on it (nothing
// on it: it keeps its charge).
static void advance_to(Line &l, uint64_t t)
{
    const double th = VDD / 2;
    while (l.at < t) {
        double G, GV;
        uint64_t nx;
        sources(l, l.at, &G, &GV, &nx);
        uint64_t end = nx < t ? nx : t;
        if (end <= l.at) end = l.at + 1;
        double v0 = l.v;
        if (G > 0) {
            double vth = GV / G, tau = l.cap / G * 1e9;
            l.v = vth + (v0 - vth) * exp(-(double)(end - l.at) / tau);
            if (l.rx && (v0 < th) != (l.v < th)) {   // the unit's RX crossed its threshold: when
                uint64_t x = l.at + (uint64_t)(tau * log((v0 - vth) / (th - vth)));
                if (l.v < th) {
                    l.low = true;
                    l.lowSince = x;
                } else {
                    l.low = false;
                    l.longest = std::max(l.longest, x - l.lowSince);
                }
            }
        }
        l.at = end;
    }
}
// ... a long gap between looks: its first millisecond and its last 5, the rest skipped (settled long
// before: no time constant here is near it; a low on a unit's RX that has not ended by then goes on).
static void advance(Line &l, uint64_t t)
{
    const uint64_t SETTLE = 1000000, KEEP = 5000000;
    if (t > l.at + SETTLE + KEEP) {
        advance_to(l, l.at + SETTLE);
        l.at = t - KEEP;
    }
    advance_to(l, t);
}
static uint64_t rx_longest(Line &l)
{
    advance(l, g_ns);
    return l.low ? std::max(l.longest, g_ns - l.lowSince) : l.longest;
}
static int read_line(Line &l)
{
    advance(l, g_ns);
    if (l.v > VDD / 2 + VBAND) return 1;
    if (l.v < VDD / 2 - VBAND) return 0;
    return (int)rnd(2);
}

// The pins as gu_probe works them, on these lines (grove_uart.cpp's pin_* on the C5), each taking
// about the time it takes there.
static bool m_own(void *, int pin)
{
    Line &l = line_of(pin);
    advance(l, g_ns);
    l.out = false;
    g_ns += 1000;
    if (l.ownFails) return false;
    if (!l.ownNoop) l.periph = false;
    return true;
}
static int m_look(void *, int pin)
{
    Line &l = line_of(pin);
    advance(l, g_ns);
    if (!l.dead) l.out = true;
    g_ns += GU_LOOK_NS;
    int v = read_line(l);
    g_ns += 25;
    advance(l, g_ns);
    l.out = false;
    g_ns += 25;
    return l.dead ? -1 : v;
}
static void m_pull(void *, int pin, int how)
{
    Line &l = line_of(pin);
    advance(l, g_ns);
    l.out = false;
    l.pull = how;
    if (l.rx && how == GU_PULL_DOWN) l.pulledDown = true;
    g_ns += 2000;
}
static int m_level(void *, int pin)
{
    g_ns += 150;
    return read_line(line_of(pin));
}
static uint32_t m_us(void *)
{
    g_ns += 350;
    return (uint32_t)(g_ns / 1000);
}
static void m_wait(void *, uint32_t us) { g_ns += (uint64_t)us * 1000; }
static void m_let_go(void *, int pin)
{
    Line &l = line_of(pin);
    advance(l, g_ns);
    l.out = false;
    l.pull = GU_PULL_UP;
    g_ns += 2000;
}
// Held low a microsecond, let go, read every 100 ns until it is high (a line its driver kept up all along
// never went low: as if it had not come back).
static uint32_t m_rise(void *, int pin)
{
    Line &l = line_of(pin);
    advance(l, g_ns);
    if (!l.dead) l.out = true;
    g_ns += 1000;
    int v = read_line(l);
    l.out = false;
    const uint64_t t0 = g_ns;
    if (v) return GU_RISE_MAX;
    while (g_ns - t0 < GU_RISE_MAX) {
        g_ns += 100;
        if (read_line(l)) return (uint32_t)(g_ns - t0);
    }
    return GU_RISE_MAX;
}
static const gu_pins_t k_model = { nullptr, m_own, m_look, m_rise, m_pull, m_level, m_us, m_wait, m_let_go };

// The look as it was on dev (421021d0): no pull between the looks, the looks alone, its output never
// taken back from the peripheral that had it.
static int probe_as_it_was(int a, int b, gu_seen_t seen[2])
{
    const int pin[2] = { a, b };
    memset(seen, 0, 2 * sizeof(gu_seen_t));
    for (int i = 0; i < 2; i++) {
        seen[i].tried = true;
        line_of(pin[i]).ownNoop = true;
        m_pull(nullptr, pin[i], GU_PULL_NONE);
        bool yes = gu_driven(&k_model, pin[i], &seen[i]);
        m_let_go(nullptr, pin[i]);
        if (yes) return pin[i];
    }
    return -1;
}

static void lines_reset(void)   // an empty port, as the C5 leaves it: both lines pulled up, its outputs its own
{
    g_ln[0] = g_ln[1] = Line();
    g_ln[0].at = g_ln[1].at = g_ns;
}
static void next_look(void) { g_ns += 1000000000ull + (uint64_t)rnd(2000) * 1000000ull; }   // 1 to 3 s on

// An empty port. As it is: on every kind of noise, 1000 looks each (the C5 looks every 3 s), never a
// serial unit, and never even a line the looks take for driven (the drive beats all of it). Its output
// left with the I2C controller (Wire had the lines): the looks all say driven, the pull-down's test
// alone says nothing is there, every time; the look as it was took each line it looked at for a
// serial unit, every time.
static void probe_empty()
{
    gu_seen_t seen[2];
    for (int k = 0; k < N_KINDS; k++) {
        lines_reset();
        for (int i = 0; i < 2; i++) {
            g_ln[i].noise = k;
            g_ln[i].seed = 101 + 7 * i + k;
        }
        int found = 0, driven = 0;
        for (int n = 0; n < 1000; n++) {
            next_look();
            found += gu_probe(&k_model, 8, 9, seen) >= 0;
            driven += seen[0].slices + seen[1].slices > 0;
        }
        CHECKF(found == 0 && driven == 0, "empty, %s: found %d times, driven %d", k_kind[k], found, driven);

        int fell = 0;
        found = 0;
        for (int n = 0; n < 1000; n++) {
            next_look();
            for (int i = 0; i < 2; i++) g_ln[i].periph = g_ln[i].ownNoop = true;
            found += gu_probe(&k_model, 8, 9, seen) >= 0;
            fell += seen[0].high == GU_LOOKS && seen[1].high == GU_LOOKS && seen[0].held < GU_HOLD_SLICES && seen[1].held < GU_HOLD_SLICES;
        }
        CHECKF(found == 0 && fell == 1000, "empty, %s, the output Wire's: found %d times, fell under the pull-down %d of 1000", k_kind[k],
               found, fell);

        found = 0;
        for (int n = 0; n < 200; n++) {
            next_look();
            for (int i = 0; i < 2; i++) g_ln[i].periph = true;
            found += probe_as_it_was(8, 9, seen) == 8;
        }
        CHECKF(found == 200, "empty, %s, the look as it was: yellow taken for a TX %d of 200", k_kind[k], found);
    }
}

// What a unit sends, again and again: a byte's worth of runs per character (wire()), the line resting
// up to gapmax bits after each.
struct Trace {
    const char *name;
    Tx tx;
};
static std::vector<Trace> traces(void)
{
    std::string text = "\r\nBob: the quick brown fox jumps over the lazy dog 0123456789\r\n", json, radar, zeros(64, '\0');
    json = "{\"running\":\"face_detector\",\"num\":2,\"face\":[{\"x\":120,\"y\":80,\"w\":64,\"h\":64,\"prob\":0.98},"
           "{\"x\":20,\"y\":30,\"w\":40,\"h\":44,\"prob\":0.71}]}\n";
    for (int i = 0; i < 40; i++) radar.push_back((char)(i % 5 ? rnd(256) : 0x01));   // MR60BHA2 frames: SOF 0x01, binary
    std::vector<Trace> t;
    t.push_back({ "resting", Tx() });
    t.push_back({ "text at 9600", tx_of(wire(text, 9600, 0.01, 3), true) });
    t.push_back({ "text at 38400", tx_of(wire(text, 38400, -0.02, 3), true) });
    t.push_back({ "text at 115200", tx_of(wire(text, 115200, 0.02, 2), true) });
    t.push_back({ "a UnitV2's JSON at 115200, back to back", tx_of(wire(json, 115200, 0, 0), true) });
    t.push_back({ "radar frames at 115200, back to back", tx_of(wire(radar, 115200, 0, 0), true) });
    t.push_back({ "zeros at 9600, back to back", tx_of(wire(zeros, 9600, 0, 0), true) });
    t.push_back({ "zeros at 9600, 3 % fast", tx_of(wire(zeros, 9600, -0.03, 0), true) });
    return t;
}

// A unit, its TX on either line, its RX on the other (its own pull-up, or none): found on its TX's line
// whatever it is sending (never on its RX's), the pull-down's test never failing a line the looks took
// for driven; its RX never pulled down, low only a couple of microseconds a look, under half a bit at
// 115200 (a UART's start bit). Found every time while it rests; while it sends zeros back to back at
// 9600 baud (the least time high of any 8N1 line) most looks miss it now and then, as before: it is
// found at a later one.
static void probe_units()
{
    gu_seen_t seen[2];
    std::vector<Trace> ts = traces();
    for (auto &tr : ts)
        for (int txPin : { 8, 9 })
            for (double rxPull : { 0.0, 45e3 }) {
                lines_reset();
                Line &t = line_of(txPin), &r = line_of(txPin == 8 ? 9 : 8);
                t.tx = &tr.tx;
                r.rx = true;
                r.rRxPullup = rxPull;
                int found = 0, wrong = 0, fell = 0;
                for (int n = 0; n < 300; n++) {
                    next_look();
                    t.tx0 = g_ns - (uint64_t)rnd(1000) * 100000 - rnd(100000);   // anywhere in the last 100 ms
                    int got = gu_probe(&k_model, 8, 9, seen);
                    found += got == txPin;
                    wrong += got >= 0 && got != txPin;
                    const gu_seen_t &s = seen[txPin == 8 ? 0 : 1];
                    fell += s.slices && s.held < GU_HOLD_SLICES;
                }
                bool busy = !tr.tx.end.empty(), zeros = strstr(tr.name, "zeros") != nullptr;
                int least = !busy ? 300 : zeros ? 100 : 290;
                CHECKF(found >= least && !wrong && !fell, "%s, its TX on GPIO%d: found %d of 300, %d on its RX, %d fell under the pull-down",
                       tr.name, txPin, found, wrong, fell);
                uint64_t lo = rx_longest(r);
                CHECKF(!r.pulledDown && lo < 4340, "%s, its RX on GPIO%d (%s): pulled down %d, low %.2f us at the longest", tr.name,
                       txPin == 8 ? 9 : 8, rxPull > 0 ? "its own pull-up" : "no pull-up", (int)r.pulledDown, lo / 1000.0);
            }

    // the look as it was (no pull between the looks): a unit's RX with no pull-up of its own left low
    // from the first look to the last, milliseconds
    Tx idle;
    lines_reset();
    g_ln[1].tx = &idle;
    g_ln[0].rx = true;
    next_look();
    probe_as_it_was(8, 9, seen);
    CHECKF(rx_longest(g_ln[0]) > 3000000, "the look as it was: the RX on yellow low %.0f us", rx_longest(g_ln[0]) / 1000.0);

    // a unit with its TX on yellow: white (its RX) never looked at
    lines_reset();
    g_ln[0].tx = &idle;
    g_ln[1].rx = true;
    next_look();
    CHECK(gu_probe(&k_model, 8, 9, seen) == 8 && !seen[1].tried && rx_longest(g_ln[1]) == 0);
}

// An I2C unit (its pull-ups on both lines: 1 kOhm to 10 kOhm, a PaHub with two units behind it), on
// every kind of noise: never a serial unit, its lines never taken for driven. Its output left with the
// I2C controller and no own(): the pull-ups hold a line up against the pull-down as a TX does, so the
// unit is taken for a serial one on yellow (the TVOC unit's 09:11 report): the output has to be taken
// back. A pin whose output will not come back (own() false): nothing looked at, not driven.
static void probe_pullups()
{
    gu_seen_t seen[2];
    for (double r : { 1e3, 2.2e3, 4.7e3, 10e3, 4.7e3 / 3 })
        for (int k : { N_QUIET, N_DRIFT, N_SPIKES_STRONG, N_HUM50, N_XTALK }) {
            lines_reset();
            for (int i = 0; i < 2; i++) {
                g_ln[i].rPullups = r;
                g_ln[i].noise = k;
                g_ln[i].seed = 31 + i;
            }
            int found = 0, driven = 0;
            for (int n = 0; n < 300; n++) {
                next_look();
                found += gu_probe(&k_model, 8, 9, seen) >= 0;
                driven += seen[0].high + seen[1].high > 0;
            }
            CHECKF(found == 0 && driven == 0, "pull-ups of %.0f ohm, %s: found %d, a look read high %d times", r, k_kind[k], found, driven);
        }
    lines_reset();
    for (int i = 0; i < 2; i++) {
        g_ln[i].rPullups = 4.7e3;
        g_ln[i].periph = g_ln[i].ownNoop = true;
    }
    next_look();
    CHECK(gu_probe(&k_model, 8, 9, seen) == 8 && seen[0].held == GU_HOLD_SLICES);
    lines_reset();
    Tx idle;
    for (int i = 0; i < 2; i++) {
        g_ln[i].tx = &idle;
        g_ln[i].ownFails = true;
    }
    next_look();
    CHECK(gu_probe(&k_model, 8, 9, seen) == -1 && !seen[0].owned && !seen[1].owned && !seen[0].looks && !seen[1].looks);
}

// Looks whose drive does not come on read the line as it lies (a TX's high, or pull-ups'): not driven,
// whatever they read; one dead look of 16 is enough.
static void probe_dead()
{
    gu_seen_t seen[2];
    Tx idle;
    lines_reset();
    g_ln[0].tx = &idle;
    g_ln[0].dead = true;
    g_ln[1].rPullups = 4.7e3;
    g_ln[1].dead = true;
    next_look();
    CHECK(gu_probe(&k_model, 8, 9, seen) == -1 && seen[0].dead == GU_LOOKS && seen[1].dead == GU_LOOKS && !seen[0].slices);
    // the stand-in for a look: 15 good, one dead
    struct One {
        static int look(void *ctx, int)
        {
            int *n = (int *)ctx;
            return ++*n == 7 ? -1 : 1;
        }
        static bool own(void *, int) { return true; }
        static void wait(void *, uint32_t) {}
    };
    int n = 0;
    gu_pins_t p = k_model;
    p.ctx = &n;
    p.look = One::look;
    p.own = One::own;
    p.wait = One::wait;
    gu_seen_t s;
    memset(&s, 0, sizeof s);
    CHECK(!gu_driven(&p, 8, &s) && s.dead == 1 && s.high == GU_LOOKS - 1);
}

// Held up against the pull-down: a TX sending zeros back to back at 9600 baud (high a tenth of the
// time, a sixteenth of any millisecond at the least), its clock 4 % fast or slow, holds every slice,
// from any start; a line that
// was charged up and has a lot of capacitance on it (10 nF, 22 nF: a long lead, a capacitor) drains
// and fails; so does each kind of noise on its own.
static void held_up()
{
    gu_seen_t s;
    for (double skew : { -0.04, 0.0, 0.04 }) {
        Tx zeros = tx_of(wire(std::string(64, '\0'), 9600, skew, 0), true);
        int held = 0;
        for (int n = 0; n < 1000; n++) {
            lines_reset();
            g_ln[0].tx = &zeros;
            next_look();
            g_ln[0].tx0 = g_ns - rnd(10000000);
            memset(&s, 0, sizeof s);
            held += gu_held_up(&k_model, 8, &s);
        }
        CHECKF(held == 1000, "zeros at 9600, its clock %+.0f %%: held up %d of 1000", skew * 100, held);
    }
    for (double c : { 1e-9, 10e-9, 22e-9 }) {
        lines_reset();
        g_ln[0].cap = c;
        next_look();
        memset(&s, 0, sizeof s);
        CHECKF(!gu_held_up(&k_model, 8, &s) && s.slices <= 2, "%.0f nF charged up: held %d slices", c * 1e9, s.held);
    }
    for (int k = 0; k < N_KINDS; k++) {
        int got = 0;
        for (int n = 0; n < 300; n++) {
            lines_reset();
            g_ln[0].noise = k;
            g_ln[0].seed = 5 + n;
            next_look();
            memset(&s, 0, sizeof s);
            got += gu_held_up(&k_model, 8, &s);
        }
        CHECKF(got == 0, "%s alone under the pull-down: held up %d of 300", k_kind[k], got);
    }
}

// The open port's look (grove_uart.cpp's still_driven: gu_driven with the pull-down on its RX): a
// quiet unit resting high, 10 000 looks, driven every time (it never flaps); pull-ups in its place
// (an I2C unit swapped in): not driven, every time; on a line Wire had, the output taken back first.
static void still_driven()
{
    gu_seen_t s;
    Tx idle;
    int yes = 0, pullups = 0;
    lines_reset();
    g_ln[1].tx = &idle;
    g_ln[1].pull = GU_PULL_DOWN;
    for (int n = 0; n < 10000; n++) {
        g_ns += 2000000000ull;
        memset(&s, 0, sizeof s);
        yes += gu_driven(&k_model, 9, &s);
    }
    lines_reset();
    g_ln[1].rPullups = 4.7e3;
    g_ln[1].pull = GU_PULL_DOWN;
    for (int n = 0; n < 1000; n++) {
        g_ns += 2000000000ull;
        g_ln[1].periph = true;
        memset(&s, 0, sizeof s);
        pullups += gu_driven(&k_model, 9, &s);
    }
    CHECKF(yes == 10000 && pullups == 0, "a quiet unit: driven %d of 10000; pull-ups: %d of 1000", yes, pullups);
}

// ------------------------------------------------------------------ M5Stack's Unit Synth there? (gu_synth)
// Its MIDI input on yellow: 2.2 kOhm up to its own 3.3 V (Line.rPullups), white not connected; the lead's
// capacitance on each. Looked at twice, as grove.cpp does, the serial unit's look first.
static bool synth_there(gu_synth_t *s)
{
    gu_seen_t seen[2];
    for (int k = 0; k < 2; k++) {
        if (gu_probe(&k_model, 8, 9, seen) >= 0) return false;
        if (!gu_synth(&k_model, 8, 9, s)) return false;
        g_ns += 300000000ull;
    }
    return true;
}
static void lead(double pf)
{
    for (auto &l : g_ln) l.cap = pf * 1e-12;
}

static void synth_found()
{
    gu_synth_t s;
    // on a lead of 10 cm to 2 m, its pull-up 5 % off: every time, yellow far quicker than white
    for (double pf : { 25.0, 40.0, 55.0, 110.0, 220.0, 400.0 })
        for (double r : { 2090.0, 2310.0 }) {
            lines_reset();
            lead(pf);
            g_ln[0].rPullups = r;
            int found = 0;
            uint32_t y = 0, w = GU_RISE_MAX;
            for (int n = 0; n < 200; n++) {
                next_look();
                found += synth_there(&s);
                if (s.yNs > y) y = s.yNs;
                if (s.wNs < w) w = s.wNs;
            }
            CHECKF(found == 200, "the Synth, %.0f pF, %.0f ohm: found %d of 200 (yellow up in %u ns at most, white in %u at least)", pf, r, found, y, w);
        }
    // what it hears of the looks: yellow low a microsecond at most, where a MIDI input waits out 16 us
    lines_reset();
    g_ln[0].rPullups = 2.2e3;
    g_ln[0].rx = true;
    next_look();
    CHECK(synth_there(&s));
    uint64_t lo = rx_longest(g_ln[0]);
    CHECKF(lo < 4000, "the Synth's input low %.2f us at the longest", lo / 1000.0);
    // noise on the lead: on a quiet room's every time, under strong spikes and crosstalk now and then not
    // (looked at again 3 s later)
    for (int k = 0; k < N_KINDS; k++) {
        lines_reset();
        g_ln[0].rPullups = 2.2e3;
        for (int i = 0; i < 2; i++) {
            g_ln[i].noise = k;
            g_ln[i].seed = 71 + 3 * i + k;
        }
        int found = 0;
        for (int n = 0; n < 300; n++) {
            next_look();
            found += synth_there(&s);
        }
        int least = k == N_SPIKES_STRONG || k == N_XTALK ? 100 : 290;
        CHECKF(found >= least, "the Synth, %s: found %d of 300", k_kind[k], found);
    }
}

static void synth_not_there()
{
    gu_synth_t s;
    // an empty port, every kind of noise; its output still the I2C controller's
    for (int k = 0; k < N_KINDS; k++)
        for (bool periph : { false, true }) {
            lines_reset();
            for (int i = 0; i < 2; i++) {
                g_ln[i].noise = k;
                g_ln[i].seed = 401 + 7 * i + k;
                g_ln[i].periph = periph;
            }
            int found = 0;
            for (int n = 0; n < 500; n++) {
                next_look();
                found += gu_synth(&k_model, 8, 9, &s);
            }
            CHECKF(found == 0, "empty, %s: taken for the Synth %d times of 500", k_kind[k], found);
        }
    // an I2C unit: pull-ups on both lines, strong and weak, the same or not, its clock's wiring either way
    for (double a : { 1e3, 2.2e3, 4.7e3, 10e3, 47e3 })
        for (double b : { 1e3, 2.2e3, 4.7e3, 10e3, 47e3 })
            for (int k : { N_QUIET, N_DRIFT, N_SPIKES_STRONG, N_XTALK }) {
                if (b > 40e3 && a < 15e3) continue;          // (no unit has one strong and one that weak)
                lines_reset();
                g_ln[0].rPullups = a;
                g_ln[1].rPullups = b;
                for (int i = 0; i < 2; i++) {
                    g_ln[i].noise = k;
                    g_ln[i].seed = 17 + i;
                }
                int found = 0;
                for (int n = 0; n < 100; n++) {
                    next_look();
                    found += gu_synth(&k_model, 8, 9, &s);
                }
                CHECKF(found == 0, "pull-ups of %.0f and %.0f ohm, %s: taken for the Synth %d times of 100", a, b, k_kind[k], found);
            }
    // a serial unit: its TX on white (resting or sending), its RX on yellow with a pull-up of its own or none;
    // its TX on yellow, its RX on white
    std::vector<Trace> ts = traces();
    for (auto &tr : ts)
        for (int txPin : { 8, 9 })
            for (double rxPull : { 0.0, 10e3, 45e3 }) {
                lines_reset();
                Line &t = line_of(txPin), &r = line_of(txPin == 8 ? 9 : 8);
                t.tx = &tr.tx;
                r.rx = true;
                r.rRxPullup = rxPull;
                int found = 0;
                for (int n = 0; n < 200; n++) {
                    next_look();
                    t.tx0 = g_ns - (uint64_t)rnd(1000) * 100000 - rnd(100000);
                    found += gu_synth(&k_model, 8, 9, &s);
                }
                CHECKF(found == 0, "%s, its TX on GPIO%d, pull-up %.0f: taken for the Synth %d times of 200", tr.name, txPin, rxPull, found);
            }
    // another board's weak pull-up on yellow and nothing on white (a lead with one wire in, a unit starting)
    for (double r : { 20e3, 30e3, 45e3, 75e3 })
        for (double pf : { 25.0, 55.0, 220.0 }) {
            lines_reset();
            lead(pf);
            g_ln[0].rPullups = r;
            int found = 0;
            for (int n = 0; n < 200; n++) {
                next_look();
                found += gu_synth(&k_model, 8, 9, &s);
            }
            CHECKF(found == 0, "a pull-up of %.0f ohm on yellow alone, %.0f pF: taken for the Synth %d times of 200", r, pf, found);
        }
    // what only takes a signal: yellow pulled down or with nothing on it, white loose; white pulled up alone
    lines_reset();
    g_ln[1].rPullups = 4.7e3;
    next_look();
    CHECK(!gu_synth(&k_model, 8, 9, &s) && !s.held);
    // a pin whose output will not come back to the GPIO, and one whose drive never comes on: not told, so not taken
    for (int bad : { 0, 1 }) {
        lines_reset();
        g_ln[0].rPullups = 2.2e3;
        g_ln[bad].ownFails = true;
        next_look();
        CHECK(!gu_synth(&k_model, 8, 9, &s) && s.held && s.floats);
        lines_reset();
        g_ln[0].rPullups = 2.2e3;
        g_ln[bad].dead = true;
        next_look();
        CHECK(!gu_synth(&k_model, 8, 9, &s) || bad == 1);    // (white's dead: it only looks slower than it is)
    }
    // every look leaves both lines as they rest: pulled up, nothing driven
    lines_reset();
    g_ln[0].rPullups = 2.2e3;
    next_look();
    gu_synth(&k_model, 8, 9, &s);
    for (auto &l : g_ln) CHECK(!l.out && l.pull == GU_PULL_UP);
    // in its place: an I2C unit's pull-ups no longer let white float; nothing there does
    lines_reset();
    g_ln[1].rPullups = 10e3;
    next_look();
    CHECK(!gu_floats(&k_model, 9));
    lines_reset();
    next_look();
    CHECK(gu_floats(&k_model, 9));
}

int main()
{
    runs_of_every_byte();
    heard_back();
    capture_ends_mid_byte();
    a_break();
    the_rate();
    the_midi_rate();
    lines();
    pieces();
    text();
    mesh_split();
    sent_in_pieces();
    still_there();
    probe_empty();
    probe_units();
    probe_pullups();
    probe_dead();
    held_up();
    still_driven();
    synth_found();
    synth_not_there();
    printf("%s: %d checks, %d failed\n", g_fail ? "FAIL" : "ok", g_pass + g_fail, g_fail);
    return g_fail ? 1 : 0;
}
