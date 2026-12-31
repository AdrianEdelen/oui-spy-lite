/* pluto_probe.cpp - what a PlutoSDR on this computer's USB is and how fast it answers, through the very code the
 * Recon runs (lib/recon_shell/src/pluto_core.h), over libusb. It receives only: the Pluto's transmitter is
 * switched off as the Recon does it. Nothing is stored in the Pluto; its own power off and on undoes all of it.
 *
 *   cd firmware/oui-spy-recon-blue
 *   c++ -std=gnu++17 -O2 -DPLT_RX=2048 -I lib/recon_shell/src tools/pluto_probe.cpp \
 *       $(pkg-config --cflags --libs libusb-1.0) -o pluto_probe
 *   ./pluto_probe [--wait] [--xml <file>] [--fm <MHz>]     (--made-up: the host tests' Pluto, no hardware;
 *                                                           --as-sold: that one with a plain AD9363's range)
 * --fm is where it listens: a strong station you know. Without it, or on a unit that does not tune there (as sold
 * an AD9363 starts at 325 MHz), it looks for a busy place by itself.
 *
 * It prints: its USB descriptors (the length at full speed, which the Recon's host takes up to 256 bytes of),
 * iiod's version and the firmware's, the tuning range, rates, filter and gains, how long a retune, a rate, an
 * opening, a burst and a closing take, whether a burst right after a retune is already of the new frequency,
 * and which way round the spectrum is. Its serial number is never printed.
 */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>

#include <algorithm>
#include <string>
#include <vector>

#include <libusb.h>

#include "../test/host/fake_pluto.h"
#include "pluto_core.h"

static double now_us()
{
    timeval t;
    gettimeofday(&t, nullptr);
    return t.tv_sec * 1e6 + t.tv_usec;
}

/* ------------------------------------------------------------------ the transfers */
static libusb_device_handle *g_h;
static plt_usb_t g_u;

static int usbErr(int r)
{
    return r == LIBUSB_ERROR_NO_DEVICE ? PLT_GONE : r == LIBUSB_ERROR_TIMEOUT ? PLT_TIMEOUT : PLT_XFER;
}
static int u_out(void *, const uint8_t *p, int n, uint32_t ms)
{
    int got = 0;
    const int r = libusb_bulk_transfer(g_h, g_u.out, (unsigned char *)p, n, &got, ms);
    if (r == LIBUSB_ERROR_PIPE) libusb_clear_halt(g_h, g_u.out);
    return r ? usbErr(r) : got;
}
static int u_in(void *, uint8_t *p, int n, uint32_t ms)
{
    int got = 0;
    const int r = libusb_bulk_transfer(g_h, g_u.in, p, n, &got, ms);
    if (r == LIBUSB_ERROR_PIPE) libusb_clear_halt(g_h, g_u.in);
    return r ? usbErr(r) : got;
}
static int u_ctrl(void *, uint8_t req, uint16_t value, uint32_t ms)
{
    const int r = libusb_control_transfer(g_h, 0x41, req, value, g_u.intf, nullptr, 0, ms);
    return r < 0 ? usbErr(r) : 0;
}

/* ------------------------------------------------------------------ the radio */
static plt_run_t R;
static std::vector<int16_t> g_iq(PLT_N_MAX * 2 + 2048);
static plt_fft_t F;
static std::vector<uint8_t> g_rf(PLT_N_MAX);
static FakePluto *g_fake;

static void *al(size_t n) { return calloc(1, n); }
static double clock_us() { return g_fake ? g_fake->us : now_us(); }

static bool ok(int r, const char *what)
{
    if (r >= 0) return true;
    char w[48];
    printf("  %s: %s (%d), at: %s\n", what, plt_why(r, w, sizeof w), r, R.p.at);
    return false;
}
static int burst(const plt_cfg_t &c)
{
    uint32_t w;
    const int r = plt_turn(&R, &c, &w);
    if (r) return r;
    plt_fft_size(&F, R.p.n);
    return plt_spectrum(&F, g_iq.data(), g_rf.data());
}
static plt_cfg_t cfg(double mhz, uint32_t fs, int gain, int n)
{
    plt_cfg_t c;
    c.lo = (int64_t)llround(mhz * 1e6);
    c.fs = fs;
    c.gain = (int16_t)gain;
    c.n = (uint16_t)n;
    return c;
}

/* ------------------------------------------------------------------ where to listen */
/* The mean of so many pictures there, 1024 columns, in codes. */
static bool picture(double mhz, uint32_t fs, int times, std::vector<double> &sum)
{
    const int n = 1024;
    sum.assign((size_t)n, 0);
    for (int i = 0; i < times; ++i) {
        if (!ok(burst(cfg(mhz, fs, 30, n)), "a burst")) return false;
        for (int c = 0; c < n; ++c) sum[(size_t)c] += g_rf[(size_t)c] / (double)times;
    }
    return true;
}
/* How much there is to see in one: how far its middle three quarters are from flat. Noise alone is flat; the edges
 * of a signal are not. */
static double uneven(const std::vector<double> &s)
{
    const int n = (int)s.size();
    double m = 0, x = 0, xx = 0;
    for (int c = n / 8; c < n * 7 / 8; ++c)
        if (abs(c - n / 2) > 4) m++, x += s[(size_t)c], xx += s[(size_t)c] * s[(size_t)c];
    return sqrt(std::max(0.0, xx / m - x / m * (x / m)));
}
/* The place asked for, or the one with the most to see of some where a transmitter is always on nearly everywhere:
 * FM, TV, cell towers (those that send all the time). 0: it could not listen. */
static double place(double asked, uint32_t fs)
{
    static const double k[] = { 98, 479, 503, 527, 551, 575, 599, 635, 737, 751, 763, 806, 881, 942, 1842, 1962, 2120, 2140, 2355 };
    const double lo = R.p.lo_min / 1e6, hi = R.p.lo_max / 1e6 - 2;
    if (asked >= lo && asked <= hi) return asked;
    if (asked > 0) printf("  it does not tune to %.1f MHz\n", asked);
    double best = 0, most = -1;
    int tried = 0;
    for (double f : k) {
        if (f < lo || f > hi) continue;
        std::vector<double> s;
        if (!picture(f, fs, 12, s)) return 0;
        tried++;
        const double u = uneven(s);
        if (u > most) most = u, best = f;
    }
    if (best > 0) printf("  it listens round %.0f MHz: the most to see of %d places\n", best, tried);
    return best;
}

struct Times {
    std::vector<double> v;
    void add(double x) { v.push_back(x); }
    void print(const char *what)
    {
        if (v.empty()) return;
        std::sort(v.begin(), v.end());
        printf("  %-34s %7.2f ms  (%.2f to %.2f, %zu times)\n", what, v[v.size() / 2] / 1000, v.front() / 1000, v.back() / 1000, v.size());
    }
};

static void attr(const char *what)
{
    char t[256];
    const int r = plt_read(&R.p, what, t, sizeof t);
    if (r >= 0) printf("  %-56s %s\n", what, t);
    else printf("  %-56s %s\n", what, r == -2 || r == -6 || r == -19 ? "(none)" : "(error)");
}

static void xml(const char *file)
{
    if (plt_cmd(&R.p, "PRINT") < 0) return;
    const int n = plt_answer(&R.p, PLT_MS);
    if (n <= 0 || n > 1000000) {
        printf("  no description of itself (%d)\n", n);
        return;
    }
    std::vector<uint8_t> b((size_t)n + 4096);
    if (plt_take(&R.p, b.data(), n + 1, 5000) < 0) return;
    const std::string s(b.begin(), b.begin() + n);
    printf("  its description of itself: %d bytes\n", n);
    for (size_t at = 0; (at = s.find("<context-attribute name=\"", at)) != std::string::npos;) {
        at += 25;
        const size_t e = s.find('"', at), v = s.find("value=\"", e), ve = s.find('"', v + 7);
        if (e == std::string::npos || v == std::string::npos || ve == std::string::npos) break;
        const std::string name = s.substr(at, e - at);
        if (name.find("serial") == std::string::npos) printf("    %-28s %s\n", name.c_str(), s.substr(v + 7, ve - v - 7).c_str());
        at = ve;
    }
    for (size_t at = 0; (at = s.find("<device id=\"", at)) != std::string::npos;) {
        const size_t e = s.find('>', at);
        printf("    %s\n", s.substr(at, e - at + 1).c_str());
        at = e;
    }
    if (file) {
        std::string o = s;                                        /* its serial number stays out of the file too */
        for (size_t at = 0; (at = o.find("serial\" value=\"", at)) != std::string::npos;) {
            at += 15;
            const size_t e = o.find('"', at);
            if (e == std::string::npos) break;
            o.replace(at, e - at, "-");
        }
        FILE *f = fopen(file, "w");
        if (f) {
            fwrite(o.data(), 1, o.size(), f);
            fclose(f);
            printf("    all of it in %s\n", file);
        }
    }
}

/* ------------------------------------------------------------------ its descriptors */
static void descriptors(libusb_device *d)
{
    libusb_device_descriptor dd;
    libusb_get_device_descriptor(d, &dd);
    static const char *const sp[] = { "?", "1.5 Mbit/s", "12 Mbit/s", "480 Mbit/s", "5 Gbit/s", "10 Gbit/s" };
    const int s = libusb_get_device_speed(d);
    unsigned char t[128];
    printf("USB %04x:%04x at %s\n", dd.idVendor, dd.idProduct, s >= 0 && s < 6 ? sp[s] : "?");
    if (dd.iManufacturer && libusb_get_string_descriptor_ascii(g_h, dd.iManufacturer, t, sizeof t) > 0) printf("  made by      %s\n", t);
    if (dd.iProduct && libusb_get_string_descriptor_ascii(g_h, dd.iProduct, t, sizeof t) > 0) printf("  product      %s\n", t);
    /* the configuration as it is now, and as a full-speed host (the Recon) would see it */
    for (int type : { 2, 7 }) {
        uint8_t b[1024];
        const int n = libusb_control_transfer(g_h, 0x80, 6, (uint16_t)(type << 8), 0, b, sizeof b, 1000);
        if (n < 9) {
            printf("  %s: none (%d)\n", type == 2 ? "configuration" : "configuration at the other speed", n);
            continue;
        }
        const int total = b[2] | b[3] << 8;
        plt_usb_t u;
        const bool iio = plt_find_iio(b, (size_t)n, &u);
        printf("  %s: %d bytes, %d interfaces, %d mA%s\n", type == 2 ? "configuration" : "configuration at the other speed", total, b[4], b[8] * 2,
               total > 256 ? "  <- MORE THAN THE RECON'S HOST TAKES (256)" : "");
        if (iio) printf("    IIO: interface %d, %d pipes, the first IN %02x OUT %02x, packets of %d\n", u.intf, u.pipes, u.in, u.out, u.mps);
        else printf("    no IIO interface in it\n");
        for (int i = 0; i + 1 < n && b[i] > 1; i += b[i])
            if (b[i + 1] == 4 && b[i] >= 9) printf("    interface %d: class %02x %02x %02x, %d endpoints\n", b[i + 2], b[i + 5], b[i + 6], b[i + 7], b[i + 4]);
    }
}

static bool openUsb(bool wait)
{
    if (libusb_init(nullptr)) return false;
    for (;;) {
        libusb_device **l;
        const ssize_t n = libusb_get_device_list(nullptr, &l);
        for (ssize_t i = 0; i < n && !g_h; ++i) {
            libusb_device_descriptor dd;
            if (libusb_get_device_descriptor(l[i], &dd) || dd.idVendor != PLT_VID) continue;
            const int r = libusb_open(l[i], &g_h);
            if (r) {
                printf("USB %04x:%04x would not open: %s\n", dd.idVendor, dd.idProduct, libusb_error_name(r));
                g_h = nullptr;
                continue;
            }
            descriptors(l[i]);
        }
        if (n >= 0) libusb_free_device_list(l, 1);
        if (g_h) break;
        if (!wait) {
            printf("no Pluto (USB 0456) on this computer\n");
            return false;
        }
        sleep(2);
    }
    uint8_t b[1024];
    const int n = libusb_control_transfer(g_h, 0x80, 6, 2 << 8, 0, b, sizeof b, 1000);
    if (n < 9 || !plt_find_iio(b, (size_t)n, &g_u)) {
        printf("no IIO interface: not a Pluto's firmware\n");
        return false;
    }
    const int r = libusb_claim_interface(g_h, g_u.intf);
    if (r) {
        printf("its interface is taken: %s\n", libusb_error_name(r));
        return false;
    }
    return true;
}

/* ------------------------------------------------------------------ */
int main(int argc, char **argv)
{
    bool wait = false, madeup = false, assold = false;
    const char *file = nullptr;
    double asked = 0;
    for (int i = 1; i < argc; ++i) {
        if (!strcmp(argv[i], "--wait")) wait = true;
        else if (!strcmp(argv[i], "--made-up")) madeup = true;
        else if (!strcmp(argv[i], "--as-sold")) madeup = assold = true;
        else if (!strcmp(argv[i], "--xml") && i + 1 < argc) file = argv[++i];
        else if (!strcmp(argv[i], "--fm") && i + 1 < argc) asked = atof(argv[++i]);
    }
    setvbuf(stdout, nullptr, _IOLBF, 0);
    plt_fft_init(&F, PLT_N_MAX, al);
    plt_io_t io = { nullptr, u_out, u_in, u_ctrl, 512, 16384 };
    if (madeup) {
        g_fake = new FakePluto;
        g_fake->mps = 512;
        for (double m = 88.1; m < 108; m += 1.7) g_fake->air.push_back({ m * 1e6, 4 });
        for (double m : { 746.3, 748.9, 749.6, 753.2, 757.4 }) g_fake->air.push_back({ m * 1e6, 3 });
        if (assold) g_fake->loMin = 325e6, g_fake->loMax = 3800e6, g_fake->bwCap = 20e6;
        io = g_fake->io(16384);
    } else {
        if (!openUsb(wait)) return 1;
        io.mps = g_u.mps;
    }
    plt_init(&R.p, &io, g_iq.data());

    printf("\nstarting it as the Recon does\n");
    double t0 = clock_us();
    if (!ok(plt_start(&R.p), "start")) return 1;
    R.up = true;
    const plt_t &p = R.p;
    printf("  started in %.0f ms, iiod %s\n", (clock_us() - t0) / 1000, p.version);
    printf("  tunes %.3f to %.3f MHz, %.3f to %.3f MS/s, filter up to %.1f MHz, gain %d to %d dB here\n", p.lo_min / 1e6, p.lo_max / 1e6, p.fs_min / 1e6,
           p.fs_max / 1e6, p.bw_max / 1e6, p.g_min, p.g_max);
    printf("  its transmitter: %s\n", p.txoff ? "off" : "IT DID NOT SAY IT IS OFF");

    printf("\nwhat it says\n");
    static const char *const k[] = {
        PLT_PHY " OUTPUT altvoltage0 frequency_available",    PLT_PHY " INPUT voltage0 sampling_frequency_available",
        PLT_PHY " INPUT voltage0 rf_bandwidth_available",     PLT_PHY " INPUT voltage0 hardwaregain_available",
        PLT_PHY " INPUT voltage0 gain_control_mode_available", PLT_PHY " INPUT voltage0 rf_port_select",
        PLT_PHY " INPUT voltage0 rf_port_select_available",   PLT_PHY " INPUT voltage0 bb_dc_offset_tracking_en",
        PLT_PHY " INPUT voltage0 rf_dc_offset_tracking_en",   PLT_PHY " INPUT voltage0 quadrature_tracking_en",
        PLT_PHY " ensm_mode",                                 PLT_PHY " calib_mode",
        PLT_PHY " calib_mode_available",                      PLT_PHY " OUTPUT altvoltage1 powerdown",
        PLT_PHY " OUTPUT voltage0 hardwaregain",              PLT_PHY " xo_correction",
        PLT_PHY " INPUT temp0 input",                         PLT_CAP " INPUT voltage0 sampling_frequency",
        PLT_CAP " INPUT voltage0 sampling_frequency_available", "xadc INPUT temp0 raw",
    };
    for (const char *a : k) attr(a);
    xml(file);

    const uint32_t wide = p.bw_max >= 50000000 ? 56000000u : 20000000u, fs = std::min<uint32_t>(wide, 20000000u);
    printf("\nwhere to listen\n");
    const double fm = place(asked, fs);
    if (fm <= 0) return 1;
    printf("\nhow long it takes (this computer's USB, %d-byte packets; the Recon's moves 4 KB in about 4 ms)\n", io.mps);
    if (!ok(burst(cfg(fm, wide, 30, 1024)), "a burst")) return 1;
    {
        Times small, big, gain, rate, open, read, close, size;
        char v[24];
        for (int i = 0; i < 40; ++i) {
            t0 = clock_us();
            if (!ok(plt_write(&R.p, PLT_PHY " OUTPUT altvoltage0 frequency", plt_i64(v, (int64_t)((fm + i % 2) * 1e6)), PLT_SET_MS), "a retune")) return 1;
            small.add(clock_us() - t0);
        }
        for (int i = 0; i < 40; ++i) {
            const double to = i % 2 ? p.lo_min / 1e6 + 10 : p.lo_max / 1e6 - 10;
            t0 = clock_us();
            if (!ok(plt_write(&R.p, PLT_PHY " OUTPUT altvoltage0 frequency", plt_i64(v, (int64_t)(to * 1e6)), PLT_SET_MS), "a retune")) return 1;
            big.add(clock_us() - t0);
        }
        R.p.lo = 0;
        for (int i = 0; i < 20; ++i) {
            t0 = clock_us();
            if (!ok(plt_write_i(&R.p, PLT_PHY " INPUT voltage0 hardwaregain", 30 + i % 2, PLT_SET_MS), "a gain")) return 1;
            gain.add(clock_us() - t0);
        }
        R.p.gain = -2;
        for (int i = 0; i < 10; ++i) {
            plt_cfg_t c = cfg(fm, i % 2 ? wide : 5000000u, 30, 1024);
            t0 = clock_us();
            if (!ok(plt_apply(&R.p, &c), "a rate")) return 1;
            rate.add(clock_us() - t0);
        }
        for (int i = 0; i < 10; ++i) {
            t0 = clock_us();
            if (!ok(plt_close(&R.p), "a closing")) return 1;
            close.add(clock_us() - t0);
            t0 = clock_us();
            if (!ok(plt_open(&R.p, 1024), "an opening")) return 1;
            open.add(clock_us() - t0);
        }
        if (!ok(plt_burst(&R.p), "a burst")) return 1;
        for (int i = 0; i < 200; ++i) {
            t0 = clock_us();
            if (!ok(plt_burst(&R.p), "a burst")) return 1;
            read.add(clock_us() - t0);
        }
        small.print("a retune of 1 MHz");
        big.print("a retune from end to end");
        gain.print("a gain");
        rate.print("a rate (closed, set, opened)");
        close.print("a closing");
        open.print("an opening");
        read.print("a burst of 1024 samples");
        for (uint32_t sps : { wide, 20000000u, 3000000u })
            for (int n : { 256, 512, 1024, 2048 }) {
                if (!ok(burst(cfg(fm, sps, 30, n)), "a burst")) return 1;
                Times t;
                for (int i = 0; i < 60; ++i) {
                    t0 = clock_us();
                    if (!ok(plt_burst(&R.p), "a burst")) return 1;
                    t.add(clock_us() - t0);
                }
                char w[64];
                snprintf(w, sizeof w, "%d samples at %g MS/s", n, sps / 1e6);
                t.print(w);
            }
    }

    /* The spectrum round fm, then with the LO 2 MHz higher: the right way round everything in it goes 2 MHz down,
     * mirrored it goes up. The whole picture is compared, so it does not hang on one station. And the first burst
     * after a retune against later ones. */
    printf("\nwhich way round, and how soon after a retune (round %.1f MHz)\n", fm);
    const int n = 1024;
    std::vector<double> s0, s1;
    if (!picture(fm, fs, 60, s0) || !picture(fm + 2, fs, 60, s1)) return 1;
    int b = n / 8;
    for (int c = n / 8; c < n * 7 / 8; ++c)
        if (abs(c - n / 2) > 4 && s0[(size_t)c] > s0[(size_t)b]) b = c;
    const double a0 = ((double)b / n - 0.5) * fs / 1e6;
    printf("  the strongest is %+.2f MHz from the middle, code %.0f\n", a0, s0[(size_t)b]);
    auto alike = [&](int by) {                                   /* how alike s1 and s0 moved by so many columns are, -1 to 1 */
        double m = 0, x = 0, y = 0, xx = 0, yy = 0, xy = 0;
        for (int c = n / 8; c < n * 7 / 8; ++c) {
            const int o = c + by;
            if (o < n / 8 || o >= n * 7 / 8 || abs(c - n / 2) < 5 || abs(o - n / 2) < 5) continue;
            const double u = s1[(size_t)c], v = s0[(size_t)o];
            m++, x += u, y += v, xx += u * u, yy += v * v, xy += u * v;
        }
        const double d = sqrt((xx - x * x / m) * (yy - y * y / m));
        return d > 0 ? (xy - x * y / m) / d : 0;
    };
    const int by = (int)lround(2e6 / fs * n);
    const double right = alike(by), wrong = alike(-by);
    printf("  alike as the right way round %.2f, as mirrored %.2f: %s\n", right, wrong,
           right > 0.4 && right > wrong + 0.2   ? "THE RIGHT WAY ROUND"
           : wrong > 0.4 && wrong > right + 0.2 ? "MIRRORED"
                                                : "not told (too little on the air there: try a strong station with --fm <MHz>, or no --fm)");
    int late = 0, tries = 40;
    for (int i = 0; i < tries; ++i) {
        const double off = i % 2 ? 900 : 300;
        const plt_cfg_t far = cfg(fm + off <= p.lo_max / 1e6 ? fm + off : fm - off, fs, 30, n), near = cfg(fm, fs, 30, n);
        if (!ok(burst(far), "a burst") || !ok(burst(near), "a burst")) return 1;
        const int col = (int)lround((a0 * 1e6 / fs + 0.5) * n);
        int first = 0, then = 0;
        for (int c = col - 3; c <= col + 3; ++c) first = std::max<int>(first, g_rf[(size_t)std::min(n - 1, std::max(0, c))]);
        for (int j = 0; j < 4; ++j) {
            if (!ok(burst(near), "a burst")) return 1;
            int m = 0;
            for (int c = col - 3; c <= col + 3; ++c) m = std::max<int>(m, g_rf[(size_t)std::min(n - 1, std::max(0, c))]);
            then += m;
        }
        if (first < then / 4 - 20) late++;
    }
    printf("  the first burst after a retune lacked it %d times in %d%s\n", late, tries, late > tries / 10 ? "  <- IT IS NOT SETTLED YET THEN" : "");
    const int top = burst(cfg(fm, wide, 30, 1024));
    printf("  strongest sample at 30 dB: %d of 2047\n", top);
    const int agc = burst(cfg(fm, wide, -1, 1024));
    printf("  and with its own gain control: %d\n", agc);
    attr(PLT_PHY " INPUT voltage0 hardwaregain");
    attr(PLT_PHY " INPUT temp0 input");
    plt_stop(&R.p);
    printf("\ndone: %u bursts, %u commands\n", (unsigned)R.p.bursts, (unsigned)R.p.cmds);
    if (g_fake) {
        for (const std::string &m : g_fake->misuse) printf("  MISUSE: %s\n", m.c_str());
        return g_fake->misuse.empty() ? 0 : 1;
    }
    libusb_release_interface(g_h, g_u.intf);
    libusb_close(g_h);
    libusb_exit(nullptr);
    return 0;
}
