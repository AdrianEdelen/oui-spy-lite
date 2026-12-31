// fake_espsdr.h - a simulated ESP-SDR on the C5, for the host tests of the Recon's side of it (sdr_proto_test.cpp,
// sdr_link_test.cpp), built from ESP-SDR's own protocol documents (docs/protocol.md, docs/spectrum.md): the replies,
// SPEC streams of SPC1 frames (CRC32), SPS1 records and SPECEND, DATA payloads, the receiver lease, REBOOT; and the
// Recon's own build (firmware/esp-sdr-c5 patch 0002): FX lines, BAT lines, START?.
#pragma once

#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "sdr_proto.h"

static uint32_t rnd_state = 12345;
static uint32_t rnd() { return rnd_state = rnd_state * 1664525u + 1013904223u; }

static uint32_t ref_crc32(const uint8_t *p, size_t n)
{
    uint32_t c = 0xFFFFFFFFu;
    for (size_t i = 0; i < n; ++i) {
        c ^= p[i];
        for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}

static const char *k_c5_specinfo()
{
    static std::string s;
    if (s.empty()) {
        s = "SPECINFO {\"continuous\":false,\"transports\":[\"USB\",\"UART\"],\"profiles\":[";
        const unsigned rates[] = { 80000000, 40000000, 20000000, 10000000, 8000000, 4000000 };
        bool first = true;
        for (unsigned r = 0; r < 6; ++r)
            for (unsigned n = 256; n <= 2048; n *= 2) {
                char t[64];
                snprintf(t, sizeof t, "%s[%u,%u,%u,1,1,0]", first ? "" : ",", rates[r], r, n);
                s += t;
                first = false;
            }
        s += "]}";
    }
    return s.c_str();
}

struct Sim {
    // what it is
    bool reboot_cap = true;
    bool answers = true;            // false: a C5 that never speaks ESP-SDR
    bool fx_cap = false;            // the Recon's own build (firmware/esp-sdr-c5 patch 0002): FX BAT
    bool start_cap = false;         // ... and START (START?: its own start, step by step)
    bool cell_cap = false;
    bool start_refused = false;     // START in CAPS, yet START? answered ERR
    // the Recon's build: the FX lines it took in, the level, the battery it sends
    std::vector<std::string> fx;
    int level = 2;
    int active = 1;                 // the port that answers (its last command's): BAT only on the UART
    double display_until = -1;      // BAT lines until then (30 s after the display's last FX line)
    double bat_next = 0;
    int bats = 0;
    bool bat_before_reply = false;  // a BAT line between every command and its reply (its idle turn came first)
    std::string stream_in;          // a line begun "FX " inside a stream
    bool draining = false;          // the rest of a stopping line, read with it
    // the receiver
    unsigned mhz = 2412, bw = 0;
    bool agc = true;
    int gain = -1;
    // the lease: 0 nobody, 1 the UART (the S3), 2 USB
    int owner = 0;
    double lease_until = 0;
    // a stream
    bool streaming = false;
    unsigned bins = 0, rate = 0, det = 0, frames = 0, ffts = 0;
    double tone_offset_hz = 5e6;    // RF above the LO
    // what it sends; what it got
    std::string out, in_line;
    std::vector<std::string> commands;
    bool rebooted = false;
    bool drop_specend = false;
    bool stall = false;
    unsigned corrupt_next_frame = 0;  // 1: flip a byte in the next frame
    double now = 0;

    void say(const char *fmt, ...)
    {
        char b[2048];
        va_list a;
        va_start(a, fmt);
        vsnprintf(b, sizeof b, fmt, a);
        va_end(a);
        out += b;
        out += '\n';
    }

    // A frame of the spectrum: noise around code 60, a tone where ESP-SDR puts it (f_bb =
    // f_LO - f_RF: RF above the LO at negative frequency), 28-byte header, bins, CRC32.
    void frame()
    {
        std::vector<uint8_t> f(28 + bins + 4);
        memcpy(&f[0], "SPC1", 4);
        auto p32 = [&](size_t at, uint32_t v) { for (int i = 0; i < 4; ++i) f[at + i] = (uint8_t)(v >> (8 * i)); };
        auto p16 = [&](size_t at, uint16_t v) { f[at] = (uint8_t)v; f[at + 1] = (uint8_t)(v >> 8); };
        p32(4, frames);
        uint64_t first = (uint64_t)frames * 1000;
        p32(8, (uint32_t)first);
        p32(12, (uint32_t)(first >> 32));
        p32(16, bins * 3);
        p16(20, 3);
        f[22] = (uint8_t)(8 | (det ? 1 : 0));
        f[23] = 40;
        p16(24, 0);
        unsigned l2 = 0;
        while ((1u << l2) < bins) l2++;
        f[26] = (uint8_t)l2;
        f[27] = 2;
        double fs = sdr_rate_hz(rate);
        long k = lround(-tone_offset_hz * bins / fs);   // natural FFT index of f_bb = -offset
        k = ((k % (long)bins) + bins) % bins;
        for (unsigned j = 0; j < bins; ++j) f[28 + j] = (uint8_t)(56 + rnd() % 9);
        f[28 + k] = 160;
        p32(28 + bins, ref_crc32(&f[0], 28 + bins));
        if (corrupt_next_frame) {
            f[28 + (rnd() % bins)] ^= 0x10;
            corrupt_next_frame = 0;
        }
        out.append((const char *)&f[0], f.size());
        frames++;
        ffts += 3;
    }

    void stats()
    {
        uint8_t s[40] = {};
        memcpy(s, "SPS1", 4);
        s[4] = 100;
        s[8] = 10;
        uint32_t c = ref_crc32(s, 36);
        for (int i = 0; i < 4; ++i) s[36 + i] = (uint8_t)(c >> (8 * i));
        out.append((const char *)s, 40);
    }

    // An FX line, taken in quietly (recon_board_fx): no reply, no lease, no change of port.
    void fx_line(const std::string &l, int port)
    {
        fx.push_back(l);
        unsigned v;
        char x;
        if (sscanf(l.c_str(), "FX L %u %c", &v, &x) == 1 && v <= 3) level = (int)v;
        if (port == 1) display_until = now + 30.0;
    }
    bool bat_due() const { return fx_cap && now < display_until && active == 1 && now >= bat_next; }
    void bat()
    {
        bat_next = now + 2.0;
        bats++;
        say("BAT {\"mv\":%d,\"min\":%d,\"max\":%d,\"usb\":0,\"src\":\"sdr\"}", 3912 + bats % 7, 3901, 3925);
    }

    void end_stream(bool by_host)
    {
        streaming = false;
        if (drop_specend) return;
        say("SPECEND 0 0 %u %u %u 0 0 %u 0 0 %u %u", ffts, ffts * bins, 12345, frames, ffts, by_host ? 1 : 0);
    }

    void command(const std::string &l, int port)
    {
        commands.push_back(l);
        if (bat_before_reply ? fx_cap && active == 1 : bat_due()) bat();   // its idle turn came before it read the command
        active = port;
        if (owner && owner != port && now < lease_until) {
            say("ERR busy");
            return;
        }
        owner = port;
        lease_until = now + 5.0;
        unsigned a, b, c, d, e, n;
        char x;
        unsigned long long nonce;
        if (sscanf(l.c_str(), "SYNC %llu %c", &nonce, &x) == 1) say("SYNC %llu", nonce);
        else if (l == "INFO") say("C5SDR 6 burst 16380");
        else if (l == "CAPS")
            say("CAPS VERSION GPIO SPEC SPECN SPECCAPS SPECSTAT DCT UARTBAUD RXLIMITS GAIN HWAGC IQ8 SERIALLEASE%s TUNEEXT LPF LPF12 ALPF DUALSERIAL%s%s%s",
                reboot_cap ? " REBOOT" : "", fx_cap ? " FX BAT" : "", start_cap ? " START" : "", cell_cap ? " CELL" : "");
        else if (cell_cap && l=="CELL 2355000 -1") say("CELL 2355000 -1 333 62 81");
        else if (l == "START?" && start_cap && !start_refused)
            say("START main 295 nvs 9 wifi 42 phy 309 radio 5 rx 52 usb 3 board 6 serve 3 line 36");
        else if (l == "LIMITS?")
            say("LIMITS {\"gain\":[0,84,1],\"bandwidth\":[11,48,1,0],\"rates\":[80000000,40000000,20000000,10000000,8000000,4000000],\"bits\":[8,10]}");
        else if (l == "SPECINFO?") say("%s", k_c5_specinfo());
        else if (sscanf(l.c_str(), "FREQ %u %c", &a, &x) == 1 && a >= 100 && a <= 6000) { mhz = a; say("OK"); }
        else if (l == "GAIN HARDWARE") { agc = true; gain = -1; say("OK"); }
        else if (sscanf(l.c_str(), "GAIN MANUAL %u %c", &a, &x) == 1) {
            if (a <= 84) { agc = false; gain = (int)a; say("OK"); }
            else say("ERR gain");
        } else if (l == "GAIN?") say("GAIN %s %d 0 84 0", agc ? "HARDWARE" : "MANUAL", agc ? -1 : gain);
        else if (sscanf(l.c_str(), "BANDWIDTH %u %c", &a, &x) == 1 && (a == 0 || (a >= 11 && a <= 48))) { bw = a; say("OK"); }
        else if (l == "RELEASE") { say("OK"); owner = 0; }
        else if (l == "REBOOT" && reboot_cap) {
            say("OK");
            rebooted = true;
            owner = 0;
            // the ROM's banner at 115200, seen at 2 Mbaud: noise
            for (int i = 0; i < 40; ++i) out += (char)(rnd() & 0xFF);
        } else if ((sscanf(l.c_str(), "CAP16 %u %u %c", &a, &b, &x) == 2 || sscanf(l.c_str(), "CAP20 %u %u %c", &a, &b, &x) == 2) &&
                   a >= 256 && a <= 16380 && b <= 5) {
            unsigned bits = l[3] == '2' ? 20 : 16;
            uint32_t len = sdr_data_bytes(a, bits);
            std::vector<uint8_t> pl(len);
            for (auto &v : pl) v = (uint8_t)rnd();
            say("DATA %u %08x %u", a, ref_crc32(pl.data(), len), 205);
            out.append((const char *)pl.data(), len);
        } else if (sscanf(l.c_str(), "SPEC %u %u %u %u %u %u %c", &a, &b, &c, &d, &e, &n, &x) == 6) {
            if (b != 1 || !c || c > 8 || d > 1 || e > 5 || n < 256 || n > 2048 || (n & (n - 1))) {
                say("ERR spec_args");
                return;
            }
            streaming = true;
            bins = n;
            rate = e;
            det = d;
            frames = ffts = 0;
            say("SPEC %u %u %u %u", n, sdr_rate_hz(e), n, mhz);
        } else say("ERR command");
    }

    // Bytes from the host (the S3 on the UART: port 1).
    void rx(const uint8_t *p, size_t n, int port = 1)
    {
        if (!answers) return;
        for (size_t i = 0; i < n; ++i) {
            char ch = (char)p[i];
            if (streaming && fx_cap) {
                // the Recon's build (recon_in_byte): an FX line goes through, anything else stops it,
                // the rest of the stopping line read with it
                if (ch == '\n') {
                    bool is_fx = stream_in.size() >= 3 && !stream_in.compare(0, 3, "FX ");
                    std::string l = stream_in;
                    stream_in.clear();
                    if (is_fx) fx_line(l, port);
                    else end_stream(true);
                    continue;
                }
                if (stream_in.size() < 3 ? ch != "FX "[stream_in.size()] : stream_in.size() >= 127) {
                    stream_in.clear();
                    end_stream(true);
                    draining = true;
                    continue;
                }
                stream_in += ch;
                continue;
            }
            if (streaming) {
                // any byte stops it; a newline ends what the stop reads
                end_stream(true);
                if (p[i] == '\n') continue;
                continue;
            }
            if (draining) {
                if (ch == '\n') draining = false;
                continue;
            }
            if (ch == '\r') continue;
            if (ch != '\n') {
                if (in_line.size() < 127) in_line += ch;
                continue;
            }
            if (in_line.empty()) continue;
            std::string l = in_line;
            in_line.clear();
            if (fx_cap && l.size() >= 3 && !l.compare(0, 3, "FX ")) {   // taken in before the lease
                fx_line(l, port);
                continue;
            }
            command(l, port);
        }
    }

    // Time passes: a stream sends a few frames (and a statistics record now and then).
    void run(double dt, int nframes)
    {
        now += dt;
        if (!streaming || stall) {
            if (!streaming && bat_due()) bat();     // idle: between commands
            return;
        }
        for (int i = 0; i < nframes; ++i) {
            frame();
            if (frames % 25 == 0) stats();
            if (bat_due()) bat();                   // between two records
        }
    }
};
