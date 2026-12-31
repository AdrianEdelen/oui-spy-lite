/* pluto_core_test.cpp - a PlutoSDR on the Recon's USB-C (lib/recon_shell/src/pluto_core.h) against a made-up one
 * (fake_pluto.h):
 *
 *   find       its interface among a Pluto's (network, disk, serial port, IIO), never a mesh detect's; cut
 *              short at every byte
 *   maths      the transform against a plain one, every size; a carrier's level and column; the logarithm
 *   start      what a unit covers: an AD9361's range, an AD9363's, an older firmware's; no radio in it
 *   receive    its transmitter off before anything else is set, never calibrated, never on after that
 *   settings   only what changed is sent; the gain again where its table changes; every span and size
 *   fresh      each burst is of the tuning asked for, the first after a retune too
 *   packets    answers of whole packets, samples in 2-byte pieces, a daemon that writes all at once
 *   unplugged  pulled at each transfer of a session: told so at once, and the next one plugged in works
 *   trouble    it hangs at each command, answers garbage at each, refuses each setting, brings half: never
 *              stuck, and receiving again once it behaves; one that is still starting
 */
#include <stdio.h>
#include <stdlib.h>

#include <algorithm>
#include <string>
#include <vector>

#define PLT_RX 2048
#include "fake_pluto.h"
#include "usb_desc.h"

static int g_pass, g_fail;
#define CHECK(c, ...)                                                                                                  \
    do {                                                                                                               \
        if (c) {                                                                                                       \
            g_pass++;                                                                                                  \
        } else {                                                                                                       \
            g_fail++;                                                                                                  \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

static void *al(size_t n) { return calloc(1, n); }

struct Rig {
    FakePluto f;
    plt_run_t r;
    std::vector<int16_t> iq;
    plt_fft_t fft;
    std::vector<uint8_t> rf;
    int top = 0;
    Rig()
    {
        iq.resize(PLT_N_MAX * 2 + 512);
        rf.resize(PLT_N_MAX);
        plt_fft_init(&fft, PLT_N_MAX, al);
        begin();
    }
    ~Rig()
    {
        free(fft.win);
        free(fft.cs);
        free(fft.sn);
        free(fft.z);
        free(fft.rev);
    }
    Rig(const Rig &) = delete;
    void begin(int in_max = 4096)
    {
        memset(&r, 0, sizeof r);
        const plt_io_t io = f.io(in_max);
        plt_init(&r.p, &io, iq.data());
    }
    int turn(const plt_cfg_t &c, uint32_t *wait = nullptr)
    {
        uint32_t w;
        const int e = plt_turn(&r, &c, &w);
        if (wait) *wait = w;
        if (e) return e;
        plt_fft_size(&fft, r.p.n);
        top = plt_spectrum(&fft, iq.data(), rf.data());
        return 0;
    }
    /* turns until one brings a burst, the waits taken; the last error when none does */
    int until(const plt_cfg_t &c, int most)
    {
        int e = 0;
        for (int k = 0; k < most; ++k) {
            uint32_t w;
            if (!(e = turn(c, &w))) return 0;
            f.us += w * 1000.0;
        }
        return e;
    }
    /* the strongest column, and what frequency that is */
    double peak(int *code = nullptr)
    {
        const int n = r.p.n;
        int b = 0;
        for (int k = 1; k < n; ++k)
            if (rf[k] > rf[b]) b = k;
        if (code) *code = rf[b];
        return (double)r.p.lo + ((double)b / n - 0.5) * r.p.fs;
    }
    void clean(const char *what)
    {
        CHECK(f.misuse.empty(), "%s: %s (%zu in all)", what, f.misuse.empty() ? "" : f.misuse[0].c_str(), f.misuse.size());
        f.misuse.clear();
    }
};

static plt_cfg_t cfg(double mhz, uint32_t fs = 56000000, int gain = 40, int n = 1024)
{
    plt_cfg_t c;
    c.lo = (int64_t)(mhz * 1e6);
    c.fs = fs;
    c.gain = (int16_t)gain;
    c.n = (uint16_t)n;
    return c;
}

/* ------------------------------------------------------------------ its interface */
static void t_find()
{
    plt_usb_t u;
    V p = plutoDesc();
    CHECK(plt_find_iio(p.data(), p.size(), &u), "a Pluto's interface not found");
    CHECK(u.intf == 5 && u.in == 0x86 && u.out == 0x04 && u.pipes == 3 && u.mps == 64, "intf %d in %02x out %02x pipes %d mps %d", u.intf, u.in,
          u.out, u.pipes, u.mps);
    CHECK(p.size() <= 256, "a descriptor of %zu bytes: the S3's host takes 256", p.size());
    p = plutoDesc(512);
    CHECK(plt_find_iio(p.data(), p.size(), &u) && u.mps == 512, "at high speed: mps %d", u.mps);
    V n = nodeDesc();
    CHECK(!plt_find_iio(n.data(), n.size(), &u), "a mesh detect taken for a Pluto");
    CHECK(!plt_find_iio(nullptr, 0, &u), "nothing taken for a Pluto");
    /* cut short at every byte, and each byte wrong in turn: never past the end (the sanitizer's), and a find is
     * whole */
    p = plutoDesc();
    for (size_t k = 0; k <= p.size(); ++k) {
        V c(p.begin(), p.begin() + (long)k);
        const bool got = plt_find_iio(c.data(), c.size(), &u);
        if (got) CHECK(u.in == 0x86 && u.out == 0x04 && u.mps == 64, "cut at %zu: in %02x out %02x", k, u.in, u.out);
    }
    for (size_t k = 0; k < p.size(); ++k)
        for (int b : { 0, 1, 2, 9, 255 }) {
            V c = p;
            c[k] = (uint8_t)b;
            plt_find_iio(c.data(), c.size(), &u);
        }
    g_pass++;
}

/* ------------------------------------------------------------------ maths */
static void t_maths()
{
    /* the logarithm */
    double worst = 0;
    for (double db = -119; db <= 6; db += 0.0137) {
        const double p = pow(10, db / 10);
        const int got = plt_code((float)p);
        const double want = 2 * (db + 120);
        worst = std::max(worst, fabs(got - std::min(255.0, want)));
    }
    CHECK(worst <= 0.51, "a power's code is %.3f codes off", worst);
    CHECK(plt_code(0.0f) == 0 && plt_code(1e-20f) == 0 && plt_code(1e9f) == 255, "the ends");
    CHECK(plt_code(1.0f) == PLT_CODE_FS, "full scale: %d", plt_code(1.0f));

    plt_fft_t f;
    CHECK(plt_fft_init(&f, PLT_N_MAX, al), "no tables");
    CHECK(!plt_fft_size(&f, 1000) && !plt_fft_size(&f, 4096) && !plt_fft_size(&f, 4), "a size it has no tables for");
    srand(7);
    for (int n = 8; n <= PLT_N_MAX; n *= 2) {
        CHECK(plt_fft_size(&f, n), "size %d", n);
        std::vector<int16_t> iq((size_t)n * 2);
        std::vector<uint8_t> rf((size_t)n);
        for (auto &x : iq) x = (int16_t)(rand() % 4096 - 2048);
        const int top = plt_spectrum(&f, iq.data(), rf.data());
        int mx = 0;
        for (auto x : iq) mx = std::max(mx, abs((int)x));
        CHECK(top == mx, "the strongest sample: %d for %d", top, mx);
        /* against the plain sum */
        double mi = 0, mq = 0;
        for (int k = 0; k < n; ++k) {
            mi += iq[2 * k];
            mq += iq[2 * k + 1];
        }
        mi /= n;
        mq /= n;
        double off = 0;
        for (int c = 0; c < n; c += n > 256 ? 37 : 1) {
            const int b = (c + n / 2) % n;
            double re = 0, im = 0;
            for (int k = 0; k < n; ++k) {
                const double w = (0.5 - 0.5 * cos(2 * M_PI * k / n)) * 2.0 / n / 2048, a = -2 * M_PI * (double)((long)b * k % n) / n;
                const double i = (iq[2 * k] - mi) * w, q = (iq[2 * k + 1] - mq) * w;
                re += i * cos(a) - q * sin(a);
                im += i * sin(a) + q * cos(a);
            }
            const double want = std::max(0.0, 20 * log10(hypot(re, im) + 1e-30) + 120) * 2;
            off = std::max(off, fabs(want - rf[c]));
        }
        CHECK(off <= 0.6, "size %d: %.2f codes from the plain sum", n, off);
    }
    /* a carrier's column and level: at each side of the LO, full scale and 60 dB under it */
    for (int n = PLT_N_MIN; n <= PLT_N_MAX; n *= 2) {
        plt_fft_size(&f, n);
        std::vector<int16_t> iq((size_t)n * 2);
        std::vector<uint8_t> rf((size_t)n);
        for (int bin : { -n / 2 + 3, -n / 4, -7, 9, n / 4, n / 2 - 4 }) {
            for (double a : { 2047.0, 204.7, 20.47 }) {
                for (int k = 0; k < n; ++k) {
                    const double ph = 2 * M_PI * (double)((long)bin * k % n) / n;
                    iq[2 * k] = (int16_t)lround(a * cos(ph) + 100 * (a < 1000));     /* with an offset of the receiver's own */
                    iq[2 * k + 1] = (int16_t)lround(a * sin(ph) - 60 * (a < 1000));
                }
                plt_spectrum(&f, iq.data(), rf.data());
                int b = 0;
                for (int k = 0; k < n; ++k)
                    if (rf[k] > rf[b]) b = k;
                const double want = 240 + 2 * 20 * log10(a / 2048);
                CHECK(b == bin + n / 2 && fabs(rf[b] - want) <= 1.0, "n %d bin %d at %.0f: column %d for %d, code %d for %.1f", n, bin, a, b,
                      bin + n / 2, rf[b], want);
                CHECK(rf[n / 2] < rf[b] - 60 || abs(bin) < 4, "the receiver's own offset still shows: %d against %d", rf[n / 2], rf[b]);
            }
        }
    }
    free(f.win);
    free(f.cs);
    free(f.sn);
    free(f.z);
    free(f.rev);

    double lo, hi;
    CHECK(plt_range("[70000000 1 6000000000]", &lo, &hi) && lo == 70e6 && hi == 6e9, "a span");
    CHECK(plt_range("[-3 1 71]", &lo, &hi) && lo == -3 && hi == 71, "a span from under 0");
    CHECK(plt_range("61440000 30720000 2083333", &lo, &hi) && lo == 2083333 && hi == 61440000, "a list");
    CHECK(!plt_range("", &lo, &hi) && !plt_range("[1 2]", &lo, &hi) && !plt_range("rx", &lo, &hi) && !plt_range("[9 1 2]", &lo, &hi),
          "no range at all");
    char t[24];
    CHECK(!strcmp(plt_i64(t, 6000000000LL), "6000000000") && !strcmp(plt_i64(t, 0), "0") && !strcmp(plt_i64(t, -12), "-12") &&
              !strcmp(plt_i64(t, INT64_MIN), "-9223372036854775808"),
          "numbers as text");
    char w[40];
    CHECK(!strcmp(plt_why(PLT_GONE, w, sizeof w), "unplugged") && !strcmp(plt_why(-22, w, sizeof w), "error -22"), "an error's words");
}

/* ------------------------------------------------------------------ starting */
static void t_start()
{
    Rig a;
    CHECK(plt_start(&a.r.p) == 0, "it would not start: %s", a.r.p.at);
    const plt_t *p = &a.r.p;
    CHECK(p->lo_min == 70000000 && p->lo_max == 6000000000LL && p->fs_max == 61440000 && p->fs_min == 2083334 && p->bw_max == 56000000,
          "an AD9361: %lld %lld %lld %lld", (long long)p->lo_min, (long long)p->lo_max, (long long)p->fs_max, (long long)p->bw_max);
    CHECK(p->g_min == 0 && p->g_max == 71, "its gain: %d %d", p->g_min, p->g_max);
    CHECK(p->txoff && !strncmp(p->version, "0.25.v0.25", 10), "tx %d version '%s'", p->txoff, p->version);
    a.clean("starting");

    Rig b;                                                    /* an AD9363 to its driver */
    b.f.loMin = 325e6;
    b.f.loMax = 3.8e9;
    b.f.bwCap = 20e6;
    CHECK(plt_start(&b.r.p) == 0 && b.r.p.lo_min == 325000000 && b.r.p.lo_max == 3800000000LL && b.r.p.bw_max == 20000000, "an AD9363: bw %lld",
          (long long)b.r.p.bw_max);
    b.clean("an AD9363");

    Rig c;                                                    /* an older firmware, a FIR and a divider left on */
    for (const char *k : { "ad9361-phy O altvoltage0 frequency_available", "ad9361-phy I voltage0 sampling_frequency_available",
                           "ad9361-phy I voltage0 hardwaregain_available", "ad9361-phy calib_mode", "ad9361-phy in_out_voltage_filter_fir_en" })
        c.f.lacks.insert(k);
    c.f.fir = true;
    c.f.fs = 1000000;
    c.f.decim = 8;
    CHECK(plt_start(&c.r.p) == 0, "an older firmware: %s", c.r.p.at);
    CHECK(c.r.p.lo_min == 325000000 && c.r.p.lo_max == 3800000000LL && c.r.p.fs_max == 61440000 && c.r.p.g_max == 71, "its ranges");
    CHECK(!c.f.fir, "the filter a former program left on is still on");
    CHECK(c.turn(cfg(2437)) == 0 && c.f.decim == 1 && c.f.fs == 56000000, "the divider left on: by %.0f, %.0f S/s", c.f.decim, c.f.fs);
    c.clean("an older firmware");

    Rig d;                                                    /* iiod, and no AD936x */
    d.f.has_phy = false;
    CHECK(plt_start(&d.r.p) == PLT_NORADIO, "no radio in it");
    d.clean("no radio");
    Rig e;
    e.f.has_cap = false;
    CHECK(plt_start(&e.r.p) == PLT_NORADIO, "no samples from it");
    e.clean("no samples");
}

static void t_receive()
{
    Rig a;
    a.f.air = { { 2450e6, 2 } };
    CHECK(a.turn(cfg(2437)) == 0, "no burst");
    /* every rate, bandwidth, gain and frequency after that: its transmitter never calibrated, never on */
    for (uint32_t fs : { 3000000u, 56000000u, 20000000u, 5000000u })
        for (int g : { -1, 0, 50 }) CHECK(a.turn(cfg(915, fs, g)) == 0, "fs %u gain %d", fs, g);
    CHECK(!a.f.tx && a.f.txAtt == -89.75 && a.f.txCal == 0, "tx on %d, %.2f dB, %d calibrations", a.f.tx, a.f.txAtt, a.f.txCal);
    /* what came before its oscillator went off: nothing but reading and the calibrations stopped */
    size_t off = 0;
    for (; off < a.f.log.size() && a.f.log[off] != "WRITE ad9361-phy OUTPUT altvoltage1 powerdown 1"; ++off)
        if (!a.f.log[off].compare(0, 5, "WRITE"))
            CHECK(a.f.log[off] == "WRITE ad9361-phy calib_mode 14", "before the transmitter was off: %s", a.f.log[off].c_str());
    CHECK(off < a.f.log.size(), "its oscillator was never switched off");
    for (const std::string &l : a.f.log)
        CHECK(l.compare(0, 8, "WRITEBUF") && l.find("dds") == std::string::npos && l.find("altvoltage1 frequency") == std::string::npos,
              "a command for its transmitter: %s", l.c_str());
    a.clean("receiving");
    /* a unit that will not say so is told apart */
    Rig b;
    b.f.refuses["ad9361-phy O altvoltage1 powerdown"] = -22;
    CHECK(b.turn(cfg(2437)) == 0 && !b.r.p.txoff, "a transmitter left on, taken for off");
}

/* ------------------------------------------------------------------ settings */
static std::vector<std::string> sent(FakePluto &f, size_t from)
{
    std::vector<std::string> o;
    for (size_t i = from; i < f.log.size(); ++i)
        if (f.log[i][0] != '=') o.push_back(f.log[i]);
    return o;
}

static void t_settings()
{
    Rig a;
    a.f.air = { { 2450e6, 4 }, { 5800e6, 4 }, { 98.1e6, 4 }, { 433.92e6, 4 } };
    CHECK(a.turn(cfg(2437)) == 0, "no burst");
    size_t at = a.f.log.size();
    CHECK(a.turn(cfg(2437)) == 0, "again");
    CHECK(sent(a.f, at).size() == 1, "%zu commands for one more burst", sent(a.f, at).size());
    at = a.f.log.size();
    CHECK(a.turn(cfg(2440)) == 0, "a scroll");
    std::vector<std::string> s = sent(a.f, at);
    CHECK(s.size() == 2 && s[0] == "WRITE ad9361-phy OUTPUT altvoltage0 frequency 10", "a scroll sent %zu: %s", s.size(), s[0].c_str());
    at = a.f.log.size();
    CHECK(a.turn(cfg(2440, 56000000, 41)) == 0 && a.f.gain == 41, "the gain: %.0f", a.f.gain);
    s = sent(a.f, at);
    CHECK(s.size() == 2, "a gain sent %zu", s.size());
    /* the gain: over the top, under the floor, its own control, and kept over a table's edge */
    CHECK(a.turn(cfg(2440, 56000000, 90)) == 0 && a.f.gain == 71, "over the top: %.0f", a.f.gain);
    CHECK(a.turn(cfg(5800, 56000000, 90)) == 0 && a.f.gain == 62 && a.r.p.g_max == 62, "over 4 GHz: %.0f", a.f.gain);
    CHECK(a.turn(cfg(98, 56000000, 90)) == 0 && a.f.gain == 73 && a.r.p.g_max == 73, "under 1.3 GHz: %.0f", a.f.gain);
    CHECK(a.turn(cfg(98, 56000000, 0)) == 0 && a.f.gain == 0 && a.f.manual, "none: %.0f", a.f.gain);
    CHECK(a.turn(cfg(98, 56000000, -1)) == 0 && !a.f.manual, "its own control");
    CHECK(a.turn(cfg(5800, 56000000, -1)) == 0 && !a.f.manual, "its own control, retuned");
    CHECK(a.turn(cfg(5800, 56000000, 30)) == 0 && a.f.manual && a.f.gain == 30, "back by hand: %.0f", a.f.gain);
    /* outside the unit: its edge */
    CHECK(a.turn(cfg(10)) == 0 && a.r.p.lo == 70000000, "under it: %lld", (long long)a.r.p.lo);
    CHECK(a.turn(cfg(9000)) == 0 && a.r.p.lo == 6000000000LL, "over it: %lld", (long long)a.r.p.lo);
    CHECK(a.turn(cfg(2437, 80000000)) == 0 && a.r.p.fs == 61440000, "a rate over it: %u", a.r.p.fs);
    CHECK(a.turn(cfg(2437, 1000000)) == 0 && a.r.p.fs == 2083334, "a rate under it: %u", a.r.p.fs);
    /* the spans and the sizes: each carrier where it is */
    for (uint32_t fs : { 56000000u, 40000000u, 20000000u, 10000000u, 5000000u, 3000000u })
        for (int n = PLT_N_MIN; n <= PLT_N_MAX; n *= 2) {
            CHECK(a.turn(cfg(433, fs, 30, n)) == 0, "fs %u n %d", fs, n);
            CHECK(a.r.p.n == n && a.r.p.fs == fs && a.f.fs == fs && a.f.bw == fs && a.r.p.bw == fs, "set: n %d fs %u bw %.0f", a.r.p.n, a.r.p.fs, a.f.bw);
            const double hz = a.peak();
            CHECK(fabs(hz - 433.92e6) <= fs / (double)n, "fs %u n %d: the carrier at %.0f", fs, n, hz);
        }
    /* an AD9363's filter stops at 20 MHz */
    Rig b;
    b.f.bwCap = 20e6;
    CHECK(b.turn(cfg(2437)) == 0 && b.r.p.bw == 20000000 && b.f.bw == 20e6, "an AD9363 at 56 MS/s: %u", b.r.p.bw);
    b.clean("an AD9363");
    a.clean("settings");
}

static void t_fresh()
{
    Rig a;
    /* a carrier every 25 MHz, each 13 MHz above a tuning used: one burst after a retune it stands there, alone */
    for (double m = 100; m < 5900; m += 100) a.f.air.push_back({ m * 1e6, 6 });
    uint32_t r = 99;
    for (int k = 0; k < 300; ++k) {
        r = r * 1103515245u + 12345;
        const double m = 100 * (1 + (r >> 16) % 57), off = (double)((int)((r >> 8) % 23) - 11);
        const plt_cfg_t c = cfg(m + off, k % 50 == 49 ? 40000000 : 56000000, 35, k % 40 == 39 ? 512 : 1024);
        CHECK(a.turn(c) == 0, "turn %d", k);
        int code;
        const double hz = a.peak(&code);
        if (off != 0) CHECK(fabs(hz - m * 1e6) <= 2.0 * a.r.p.fs / a.r.p.n && code > 120, "tuned to %.0f: the carrier of %.0f at %.1f (%d)", m + off, m, hz / 1e6, code);
    }
    CHECK(a.f.kbufs == 1, "%d kernel buffers", a.f.kbufs);
    a.clean("retunes");
    /* the block caught as the buffer opened still in it when the radio is tuned on: never shown */
    Rig b;
    b.f.air = { { 1000e6, 6 }, { 3000e6, 6 } };
    CHECK(b.turn(cfg(1010)) == 0 && fabs(b.peak() - 1000e6) < 60000, "the first");
    b.f.refuseRead = 1;
    CHECK(b.turn(cfg(1010, 56000000, 35, 512)) == -110, "no samples as it opens");
    CHECK(b.turn(cfg(2985, 56000000, 35, 512)) == 0 && fabs(b.peak() - 3000e6) < 120000, "tuned to 2985, the carrier at %.1f", b.peak() / 1e6);
    b.clean("an old block");
}

/* ------------------------------------------------------------------ packets */
static void t_packets()
{
    for (int mps : { 64, 512 })
        for (int in_max : { 4096, 1024, 512 })
            for (int how = 0; how < 3; ++how) {
                Rig a;
                a.f.mps = mps;
                a.f.dribble = how == 1;
                a.f.lumps = how == 2;
                a.begin(in_max);
                a.f.air = { { 2450e6, 4 } };
                for (int n = PLT_N_MIN; n <= PLT_N_MAX; n *= 2) {
                    CHECK(a.turn(cfg(2437, 56000000, 40, n)) == 0, "packets of %d, transfers of %d, way %d, %d samples", mps, in_max, how, n);
                    CHECK(fabs(a.peak() - 2450e6) <= 56e6 / n, "the carrier at %.1f", a.peak() / 1e6);
                }
                a.clean("packets");
            }
    /* blocks smaller than a burst: several to a READBUF, its channel mask once */
    for (int k : { 256, 300, 1000 }) {
        Rig a;
        a.f.blockMax = k;
        for (int n = PLT_N_MIN; n <= PLT_N_MAX; n *= 2) {
            CHECK(a.turn(cfg(2437, 56000000, 40, n)) == 0, "blocks of %d, %d samples: %s", k, n, a.r.p.at);
            CHECK(a.turn(cfg(2437, 56000000, 40, n)) == 0, "again");
        }
        a.clean("blocks");
    }
    /* every length of answer around a packet's: a version, then a value, that end on it, before it, after it */
    for (int len = 1; len <= 200; ++len) {
        Rig a;
        a.f.version = "0.25." + std::string((size_t)len, 'x');
        CHECK(plt_connect(&a.r.p) == 0, "a version line of %d", len + 6);
        char t[300];
        a.clean("a version");
        /* a value of len bytes, read whole, then the next answer still in step */
        struct Odd : FakePluto {};
        a.f.has_phy = true;
        a.f.calib = std::string((size_t)len, 'm');
        const int r = plt_read(&a.r.p, "ad9361-phy calib_mode", t, sizeof t);
        CHECK(r == len && (int)strlen(t) == len, "a value of %d read as %d", len, r);
        char s[20];
        CHECK(plt_read(&a.r.p, "ad9361-phy calib_mode", s, sizeof s) == (len < 19 ? len : 19), "cut to fit");
        double v;
        CHECK(plt_read_num(&a.r.p, "ad9361-phy OUTPUT altvoltage0 frequency", &v) == 0 && v == 2400000000.0, "out of step after it");
        a.clean("a value");
    }
    /* every length of command around a packet's: one line, one short packet's end */
    for (int len = 1; len < 100; ++len) {
        Rig a;
        plt_connect(&a.r.p);
        char t[40];
        const std::string w = "ad9361-phy " + std::string((size_t)len, 'a');
        CHECK(len + 16 >= PLT_LINE_MAX || plt_read(&a.r.p, w.c_str(), t, sizeof t) == -2, "a command of %d", len + 16);
        double v;
        CHECK(plt_read_num(&a.r.p, "ad9361-phy INPUT voltage0 sampling_frequency", &v) == 0, "out of step after it");
        a.clean("a command");
    }
    Rig a;
    plt_connect(&a.r.p);
    CHECK(plt_read(&a.r.p, (std::string("ad9361-phy ") + std::string(200, 'a')).c_str(), a.r.p.version, 8) == PLT_PROTO, "a line too long is not sent");
    CHECK(plt_read(&a.r.p, "ad9361-phy INPUT voltage7 rssi", a.r.p.version, 8) == -6 && plt_read(&a.r.p, "xadc temp", a.r.p.version, 8) == -19, "errnos");
    a.clean("errors");
}

/* ------------------------------------------------------------------ unplugged */
static const plt_cfg_t k_walk[] = {
    { 2437000000LL, 56000000, 40, 1024 }, { 2440000000LL, 56000000, 40, 1024 }, { 5800000000LL, 56000000, 40, 1024 },
    { 5800000000LL, 20000000, -1, 512 },  { 98000000LL, 3000000, 20, 2048 },    { 98000000LL, 3000000, 20, 2048 },
};
#define N_WALK (sizeof k_walk / sizeof k_walk[0])

static void t_unplugged()
{
    Rig whole;
    for (const plt_cfg_t &c : k_walk) CHECK(whole.turn(c) == 0, "the walk itself");
    const int all = whole.f.ops;
    CHECK(all > 60, "%d transfers", all);
    for (int k = 0; k < all; ++k) {
        Rig a;
        a.f.unplugAt = k;
        int e = 0;
        size_t i = 0;
        for (; i < N_WALK && !e; ++i) e = a.turn(k_walk[i]);
        CHECK(e == PLT_GONE, "pulled at transfer %d: %d", k, e);
        CHECK(a.f.ops <= k + 1, "pulled at transfer %d, %d more tried", k, a.f.ops - k - 1);
        a.clean("pulled");
        CHECK(a.turn(k_walk[0]) == PLT_GONE, "still out");
        a.f.replug();                                          /* the same one again: everything set afresh */
        a.f.air = { { 2450e6, 4 } };
        CHECK(a.turn(k_walk[0]) == 0 && fabs(a.peak() - 2450e6) < 60000 && !a.f.tx && a.f.txCal == 0, "plugged in again after transfer %d", k);
        a.clean("plugged in again");
    }
}

/* ------------------------------------------------------------------ trouble */
static void t_trouble()
{
    Rig whole;
    for (const plt_cfg_t &c : k_walk) whole.turn(c);
    const int all = whole.f.cmds;
    /* it hangs at each command in turn; then at garbage in each answer's place */
    for (int how = 0; how < 2; ++how)
        for (int k = 0; k < all; ++k) {
            Rig a;
            if (how) a.f.junkAt = k;
            else a.f.quietAt = k;
            a.f.rng = 1000u + (uint32_t)k * 77u;
            a.f.air = { { 2450e6, 4 }, { 101e6, 4 } };
            int bad = 0;
            for (const plt_cfg_t &c : k_walk) {
                const double t0 = a.f.us;
                const int o0 = a.f.ops;
                uint32_t w;
                const int e = a.turn(c, &w);
                CHECK(a.f.us - t0 < 30e6 && a.f.ops - o0 < 400, "a turn of %.1f s and %d transfers", (a.f.us - t0) / 1e6, a.f.ops - o0);
                if (e) {
                    bad++;
                    CHECK(e != PLT_GONE && w > 0 && w <= 2000, "command %d: error %d, wait %u", k, e, (unsigned)w);
                    CHECK(a.until(c, how ? 3 : 1) == 0, "command %d (%s): not receiving again at once: %s", k, how ? "garbage" : "a hang", a.r.p.at);
                }
            }
            CHECK(bad <= (how ? 2 : 1), "one fault, %d turns lost", bad);
            CHECK(a.turn(k_walk[0]) == 0 && fabs(a.peak() - 2450e6) < 60000, "command %d: the wrong picture after it", k);
            CHECK(!a.f.tx && !a.f.dead, "command %d: tx %d dead %d", k, a.f.tx, a.f.dead);
        }
    /* each setting refused: said so, named, not hidden; and done once it is taken */
    const char *const keys[] = { "ad9361-phy I voltage0 sampling_frequency", "ad9361-phy I voltage0 rf_bandwidth", "ad9361-phy O altvoltage0 frequency",
                                 "ad9361-phy I voltage0 gain_control_mode", "ad9361-phy I voltage0 hardwaregain" };
    const char *const names[] = { "its rate", "its bandwidth", "its frequency", "its gain", "its gain" };
    for (int k = 0; k < 5; ++k) {
        Rig a;
        a.f.air = { { 2450e6, 4 } };
        a.f.refuses[keys[k]] = -22;
        for (int t = 0; t < 12; ++t) {
            uint32_t w;
            CHECK(a.turn(cfg(2437), &w) == -22 && !strcmp(a.r.p.at, names[k]), "refused %s: %s", keys[k], a.r.p.at);
            a.f.us += w * 1000.0;
        }
        a.f.refuses.clear();
        CHECK(a.until(cfg(2437), 3) == 0 && a.f.fs == 56000000 && a.f.manual && a.f.gain == 40 && a.f.lo == 2437e6 && fabs(a.peak() - 2450e6) < 60000,
              "%s taken at last", keys[k]);
        a.clean("refused");
    }
    /* half a burst, no samples at all, another program's buffer */
    Rig b;
    b.f.air = { { 2450e6, 4 } };
    b.f.shortAt = 3;
    int e = 0, n = 0;
    for (int k = 0; k < 8; ++k) {
        e = b.turn(cfg(2437));
        if (e) {
            n++;
            CHECK(e == PLT_SHORT, "half a burst: %d", e);
        }
    }
    CHECK(n == 1 && !e && fabs(b.peak() - 2450e6) < 60000, "half a burst: %d turns lost", n);
    b.f.refuseRead = 2;
    CHECK(b.turn(cfg(2437)) == -110 && b.turn(cfg(2437)) == -110 && b.turn(cfg(2437)) == 0, "no samples from the radio");
    b.f.buf = false;                                           /* its buffer gone under us: opened again */
    CHECK(b.turn(cfg(2437)) == -9 && b.turn(cfg(2437)) == 0, "its buffer gone");
    CHECK(b.r.starts == 0 && b.r.up, "started over for an error in step");
    b.f.refuseRead = 100;
    for (int k = 0; k < 20; ++k) b.turn(cfg(2437));
    CHECK(b.r.starts > 0, "never started over");
    b.f.refuseRead = 0;
    CHECK(b.until(cfg(2437), 3) == 0, "receiving again");
    b.clean("no samples");

    /* still starting: its USB is there, its daemon not yet */
    Rig c;
    c.f.air = { { 2450e6, 4 } };
    c.f.replug(20e6);
    const double t0 = c.f.us;
    int turns = 0;
    for (; turns < 100; ++turns) {
        uint32_t w;
        if (c.turn(cfg(2437), &w) == 0) break;
        c.f.us += w * 1000.0;
    }
    CHECK(turns < 100 && c.f.us - t0 < 30e6 && fabs(c.peak() - 2450e6) < 60000, "a Pluto that takes 20 s: %d turns, %.1f s", turns, (c.f.us - t0) / 1e6);
    c.clean("starting");

    /* garbage for ever, of every kind, and errors at random: no crash, no turn without an end */
    uint32_t r = 4711;
    for (int k = 0; k < 400; ++k) {
        struct Noise {
            uint32_t r;
            int n;
            static int o(void *, const uint8_t *, int n, uint32_t) { return n; }
            static int i(void *c, uint8_t *p, int n, uint32_t)
            {
                Noise *z = (Noise *)c;
                z->n++;
                static const char *const k[] = { "0\n", "4096\n", "00000003\n", "-110\n", "-22\n", "0.25.x\n", "7\n", "[1 1 5]\n\0\n" };
                z->r = z->r * 1103515245u + 12345;
                const unsigned w = (z->r >> 16) % 12;
                if (w < 8) {
                    const int l = (int)strlen(k[w]);
                    memcpy(p, k[w], (size_t)l);
                    return l;
                }
                if (w == 8) return 0;
                if (w == 9) return PLT_TIMEOUT;
                for (int j = 0; j < n; ++j) p[j] = (uint8_t)((z->r = z->r * 1103515245u + 12345) >> 16);
                return w == 10 ? n : (int)((z->r >> 12) % (unsigned)n);
            }
            static int c(void *, uint8_t, uint16_t, uint32_t) { return 0; }
        } z = { r += 977, 0 };
        Rig a;
        plt_io_t io = { &z, Noise::o, Noise::i, Noise::c, 64, 4096 };
        plt_init(&a.r.p, &io, a.iq.data());
        for (int t = 0; t < 10; ++t) a.turn(cfg(2437));
        CHECK(z.n < 200000, "%d transfers", z.n);
    }
}

int main()
{
    t_find();
    t_maths();
    t_start();
    t_receive();
    t_settings();
    t_fresh();
    t_packets();
    t_unplugged();
    t_trouble();
    printf("%s: %d checks, %d failed\n", g_fail ? "FAILED" : "ok", g_pass + g_fail, g_fail);
    return g_fail ? 1 : 0;
}
