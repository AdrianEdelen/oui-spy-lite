/*
 * mic_rotor_test - the MIC module's rotor mark (lib/recon_shell/src/mic_rotor.c), fed exactly as
 * the Recon feeds it (mic.cpp: 32 kHz, the DC blocker, a 2048-point FFT every 1024 samples, a
 * waterfall row the max of two, 64 ms), on sounds made here in a quiet room's noise:
 *
 *   marked     a quad (four rotors a few percent apart, each drifting) at 150, 200 and 650 Hz
 *              blade-pass, loud and far; a fan (a rotor too: ROTOR? is honest)
 *   never      60, 50 and 120 Hz mains hum; an engine (its fundamental under 90 Hz); speech-like
 *              pitch glides; a melody; beeps; the room alone
 *   held       the mark stays while the quad does and goes within the hold after it stops; clipped
 *              rows teach it nothing
 *
 * With arguments, each is a recording (raw 16-bit mono at 32 kHz, `afconvert -f WAVE -d LEI16@32000
 * -c 1` then the data chunk) run the same way: the seconds it was marked and the first mark.
 */
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
#include "mic_dsp.h"
#include "mic_rotor.h"
}

static int g_pass = 0, g_fail = 0;
#define CHECK(c, ...) do { if (c) ++g_pass; else { ++g_fail; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static const int RATE = 32000;
static const double PI = 3.14159265358979323846;

static uint32_t g_seed = 1;
static double rnd(void)            /* -1 .. 1 */
{
    g_seed = g_seed * 1664525u + 1013904223u;
    return (g_seed >> 8) / 8388608.0 - 1.0;
}
static double gauss(void) { return (rnd() + rnd() + rnd() + rnd()) * 0.866; }

static void *alloc(size_t n) { return calloc(1, n); }

/* mic.cpp's take(), the parts the mark sees */
struct Pipe {
    mic_fft_t fft;
    mic_dc_t dc;
    std::vector<int16_t> win = std::vector<int16_t>(MIC_FFT_N), hop;
    std::vector<uint8_t> codes = std::vector<uint8_t>(MIC_BINS), acc = std::vector<uint8_t>(MIC_BINS);
    int fill = 0, hops = 0;
    uint32_t ms = 0;
    mic_rotor_t rot;
    float marked_s = 0, first_s = -1, last_hz = 0;
    bool clip = false;
    std::vector<float> hzs;
    Pipe()
    {
        mic_fft_init(&fft, alloc);
        mic_dc_init(&dc, 0.998f);
        mic_rotor_init(&rot);
    }
    void row(void)
    {
        mic_rotor_row(&rot, acc.data(), MIC_BINS, (float)RATE / MIC_FFT_N, ms, clip);
        if (getenv("MIC_ROTOR_DEBUG")) {          /* each row: the comb that held last, the track */
            int h = 0;
            for (int i = 0; i < MIC_ROTOR_ROWS; ++i) h += rot.hit[i];
            const mic_comb_t &c = rot.comb;
            printf("  %5.2f s  track %6.1f  held %2d %s%s  spread %4.1f  comb %6.1f m%2d low%d rise %4.1f odd %4.0f even %4.0f mask %04x\n",
                   ms / 1000.0, rot.f0, h, rot.marked ? "MARK" : "    ", rot.hum ? " hum" : "", rot.spread, c.f0, c.matched, c.low,
                   c.rise, c.odd, c.even, (unsigned)c.hmask);
        }
        mic_rotor_mark_t m;
        if (mic_rotor_mark(&rot, ms, &m)) {
            marked_s += 0.064f;
            if (first_s < 0) first_s = ms / 1000.0f;
            last_hz = m.hz;
            hzs.push_back(m.hz);
        }
        ms += 64;
    }
    void feed(const int16_t *x, int n)
    {
        for (int i = 0; i < n; ++i) {
            hop.push_back(x[i]);
            if ((int)hop.size() < 1024) continue;
            mic_dc_run(&dc, hop.data(), hop.data(), 1024);
            memmove(win.data(), win.data() + 1024, (MIC_FFT_N - 1024) * 2);
            memcpy(win.data() + MIC_FFT_N - 1024, hop.data(), 1024 * 2);
            hop.clear();
            fill += 1024;
            if (fill < MIC_FFT_N) continue;
            mic_fft_codes(&fft, win.data(), codes.data());
            if (!hops) acc = codes;
            else
                for (int k = 0; k < MIC_BINS; ++k) acc[k] = codes[k] > acc[k] ? codes[k] : acc[k];
            if (++hops < 2) continue;
            hops = 0;
            row();
        }
    }
};

static std::vector<int16_t> to16(const std::vector<double> &v)
{
    std::vector<int16_t> o(v.size());
    for (size_t i = 0; i < v.size(); ++i) {
        double s = v[i] * 32767.0;
        o[i] = (int16_t)(s > 32767 ? 32767 : s < -32768 ? -32768 : lrint(s));
    }
    return o;
}
static double amp(double dbfs) { return pow(10.0, dbfs / 20.0); }

/* a quiet room: a little hiss and some rumble, about -72 dBFS */
static void room(std::vector<double> &v)
{
    double lp = 0;
    for (auto &s : v) {
        lp += 0.03 * (gauss() - lp);
        s += amp(-82) * gauss() + amp(-66) * lp;
    }
}

/* a quad: four rotors bpf * (1 + d), each drifting by a slow random walk (+-1.5 %), harmonics
 * falling as h^-0.7, and their turbulence; level = RMS of it all, dBFS */
static void quad(std::vector<double> &v, double bpf, double level, size_t from = 0, size_t to = SIZE_MAX)
{
    const double d[4] = { -0.018, -0.006, 0.007, 0.019 };
    std::vector<double> part(v.size(), 0.0);
    double ph[4][40] = {}, wob[4] = {};
    for (int r = 0; r < 4; ++r)
        for (int h = 0; h < 40; ++h) ph[r][h] = rnd() * PI;
    double lp = 0;
    for (size_t i = from; i < v.size() && i < to; ++i) {
        if (i % 320 == 0)
            for (int r = 0; r < 4; ++r) {
                wob[r] += 0.0015 * gauss();
                if (wob[r] > 0.015) wob[r] = 0.015;
                if (wob[r] < -0.015) wob[r] = -0.015;
            }
        double s = 0;
        for (int r = 0; r < 4; ++r) {
            double f = bpf * (1 + d[r]) * (1 + wob[r]);
            for (int h = 1; h < 40 && h * f < RATE / 2 - 500; ++h) {
                ph[r][h] += 2 * PI * h * f / RATE;
                s += pow(h, -0.7) * sin(ph[r][h]);
            }
        }
        lp += 0.2 * (gauss() - lp);
        part[i] = s + 1.2 * lp;
    }
    double e = 0;
    size_t n = 0;
    for (size_t i = from; i < v.size() && i < to; ++i, ++n) e += part[i] * part[i];
    double k = n ? amp(level) / sqrt(e / n) : 0;
    for (size_t i = from; i < v.size() && i < to; ++i) v[i] += k * part[i];
}

/* one steady rotor: a fan's blade-pass and a few harmonics */
static void fan(std::vector<double> &v, double bpf, double level)
{
    double ph[8] = {}, k = amp(level) / 0.9;
    for (size_t i = 0; i < v.size(); ++i) {
        double s = 0;
        for (int h = 1; h <= 6; ++h) {
            ph[h] += 2 * PI * h * bpf * (1 + 0.0005 * sin(i * 1e-4)) / RATE;
            s += pow(h, -1.2) * sin(ph[h]);
        }
        v[i] += k * s;
    }
}

/* mains hum: mains x h, never moving; odd: odd harmonics only louder; from: the first harmonic */
static void hum(std::vector<double> &v, double mains, double level, int from = 1, bool odd = true)
{
    for (size_t i = 0; i < v.size(); ++i) {
        double s = 0;
        for (int h = from; h <= 12; ++h) s += (odd && (h & 1) ? 1.0 : 0.6) * pow(h, -0.5) * sin(2 * PI * h * mains * i / RATE + h);
        v[i] += amp(level) * 0.5 * s;
    }
}

/* an engine: firing at 35 Hz (sliding up and down), harmonics to 1.5 kHz */
static void engine(std::vector<double> &v, double level)
{
    double ph[50] = {};
    for (size_t i = 0; i < v.size(); ++i) {
        double f = 35 * (1 + 0.15 * sin(2 * PI * i / (RATE * 4.0))), s = 0;
        for (int h = 1; h < 45; ++h) {
            ph[h] += 2 * PI * h * f / RATE;
            s += pow(h, -0.5) * sin(ph[h]);
        }
        v[i] += amp(level) * 0.3 * s;
    }
}

/* speech-like: syllables of 120-260 ms, each a pitch glide between 95 and 210 Hz, its harmonics
 * shaped by two formants, gaps between them */
static void speech(std::vector<double> &v, double level)
{
    size_t i = 0;
    double ph = 0;
    while (i < v.size()) {
        size_t len = (size_t)(RATE * (0.12 + 0.14 * (rnd() * 0.5 + 0.5))), gap = (size_t)(RATE * (0.04 + 0.08 * (rnd() * 0.5 + 0.5)));
        double f0a = 95 + 115 * (rnd() * 0.5 + 0.5), f0b = f0a * (1 + 0.25 * rnd());
        double fa = 500 + 300 * rnd(), fb = 1500 + 500 * rnd();
        for (size_t j = 0; j < len && i < v.size(); ++j, ++i) {
            double t = (double)j / len, f0 = f0a + (f0b - f0a) * t, env = sin(PI * t);
            ph += 2 * PI * f0 / RATE;
            double s = 0;
            for (int h = 1; h * f0 < 4000; ++h) {
                double f = h * f0, g = exp(-pow((f - fa) / 250, 2)) + 0.5 * exp(-pow((f - fb) / 400, 2)) + 0.05;
                s += g * sin(h * ph);
            }
            v[i] += amp(level) * env * s * 0.6;
        }
        i += gap;
    }
}

/* a melody: notes of 280 ms up and down a scale, each with six harmonics */
static void melody(std::vector<double> &v, double level)
{
    const int scale[] = { 60, 62, 64, 65, 67, 69, 71, 72, 71, 69, 67, 65, 64, 62 };
    size_t note = (size_t)(RATE * 0.28);
    double ph = 0;
    for (size_t i = 0; i < v.size(); ++i) {
        int n = scale[(i / note) % 14];
        double f = 440 * pow(2.0, (n - 69) / 12.0), t = (double)(i % note) / note, env = t < 0.05 ? t / 0.05 : 1.0 - 0.4 * t;
        ph += 2 * PI * f / RATE;
        double s = 0;
        for (int h = 1; h <= 6; ++h) s += pow(h, -1.0) * sin(h * ph);
        v[i] += amp(level) * env * s * 0.6;
    }
}

/* a monotone talker: a man's voice held to 120 Hz +-3 %, syllables of 150-250 ms swelling and
 * falling 15-20 dB, gaps of 20-50 ms (no glide to give it away, only the syllables) */
static void monotone(std::vector<double> &v, double level)
{
    size_t i = 0;
    double ph = 0;
    while (i < v.size()) {
        size_t len = (size_t)(RATE * (0.15 + 0.10 * (rnd() * 0.5 + 0.5))), gap = (size_t)(RATE * (0.02 + 0.03 * (rnd() * 0.5 + 0.5)));
        double f0 = 120 * (1 + 0.03 * rnd()), fa = 500 + 250 * rnd(), fb = 1500 + 400 * rnd(), peak = amp(-8 * (rnd() * 0.5 + 0.5));
        for (size_t j = 0; j < len && i < v.size(); ++j, ++i) {
            double t = (double)j / len, env = peak * pow(sin(PI * t), 2.0);
            ph += 2 * PI * f0 / RATE;
            double s = 0;
            for (int h = 1; h * f0 < 4000; ++h) {
                double f = h * f0, g = exp(-pow((f - fa) / 250, 2)) + 0.5 * exp(-pow((f - fb) / 400, 2)) + 0.05;
                s += g * sin(h * ph);
            }
            v[i] += amp(level) * env * s * 0.6;
        }
        i += gap;
    }
}

/* sustained music: chords of 1.6 s (a bass note and a triad, each with harmonics), each struck and
 * fading, a little vibrato */
static void chords(std::vector<double> &v, double level)
{
    const int prog[4][4] = { { 48, 60, 64, 67 }, { 45, 57, 60, 64 }, { 41, 53, 57, 60 }, { 43, 55, 59, 62 } };
    size_t len = (size_t)(RATE * 1.6);
    double ph[4] = {};
    for (size_t i = 0; i < v.size(); ++i) {
        const int *c = prog[(i / len) % 4];
        double t = (double)(i % len) / RATE, env = (t < 0.02 ? t / 0.02 : exp(-1.2 * t)), s = 0;
        for (int k = 0; k < 4; ++k) {
            double f = 440 * pow(2.0, (c[k] - 69) / 12.0) * (1 + 0.004 * sin(2 * PI * 5.5 * i / RATE));
            ph[k] += 2 * PI * f / RATE;
            for (int h = 1; h <= 8; ++h) s += pow(h, -1.1) * sin(h * ph[k]) * (k ? 0.6 : 1.0);
        }
        v[i] += amp(level) * env * s * 0.3;
    }
}

/* the Recon's own beeps: a 2 kHz square, 90 ms every half second */
static void beeps(std::vector<double> &v, double level)
{
    for (size_t i = 0; i < v.size(); ++i)
        if (i % (RATE / 2) < (size_t)(RATE * 0.09)) v[i] += amp(level) * (sin(2 * PI * 2000.0 * i / RATE) >= 0 ? 1 : -1);
}

static Pipe run(const std::vector<double> &v)
{
    Pipe p;
    auto s = to16(v);
    p.feed(s.data(), (int)s.size());
    return p;
}

static std::vector<double> secs(double s) { return std::vector<double>((size_t)(RATE * s), 0.0); }

static void marked(const char *what, double bpf, const std::vector<double> &v, double max_first = 2.5)
{
    Pipe p = run(v);
    double secs_total = v.size() / (double)RATE;
    CHECK(p.first_s >= 0 && p.first_s <= max_first, "%s: first marked at %.2f s", what, p.first_s);   /* (1.5 s to decide) */
    CHECK(p.marked_s >= 0.6 * (secs_total - max_first), "%s: marked only %.1f s of %.1f", what, p.marked_s, secs_total);
    if (bpf > 0) CHECK(fabs(p.last_hz - bpf) <= 0.04 * bpf, "%s: marked at %.1f Hz, the blade-pass is %.0f", what, p.last_hz, bpf);
    printf("marked  %-34s first %.2f s, marked %.1f of %.1f s, at %.1f Hz\n", what, p.first_s, p.marked_s, secs_total, p.last_hz);
}

static void never(const char *what, const std::vector<double> &v)
{
    Pipe p = run(v);
    CHECK(p.first_s < 0, "%s: marked at %.2f s (%.1f Hz), %.1f s in all", what, p.first_s, p.last_hz, p.marked_s);
    printf("never   %-34s %s\n", what, p.first_s < 0 ? "not marked" : "MARKED");
}

static int recordings(int argc, char **argv)
{
    for (int a = 1; a < argc; ++a) {
        FILE *f = fopen(argv[a], "rb");
        if (!f) { printf("%s: cannot open\n", argv[a]); continue; }
        std::vector<int16_t> s;
        int16_t b[4096];
        size_t n;
        while ((n = fread(b, 2, 4096, f)) > 0) s.insert(s.end(), b, b + n);
        fclose(f);
        Pipe p;
        p.feed(s.data(), (int)s.size());
        float lo = 1e9, hi = 0;
        for (float h : p.hzs) { lo = h < lo ? h : lo; hi = h > hi ? h : hi; }
        std::string name = argv[a];
        name = name.substr(name.find_last_of('/') + 1);
        if (p.first_s >= 0) printf("%-26s %5.1f s  marked %4.1f s, first at %4.1f s, %.0f-%.0f Hz\n", name.c_str(), s.size() / (double)RATE, p.marked_s, p.first_s, lo, hi);
        else printf("%-26s %5.1f s  not marked\n", name.c_str(), s.size() / (double)RATE);
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc > 1) return recordings(argc, argv);

    { auto v = secs(8); room(v); quad(v, 200, -45); marked("quad 200 Hz, -45 dBFS", 200, v); }
    { auto v = secs(8); room(v); quad(v, 150, -55); marked("quad 150 Hz, -55 dBFS (far)", 150, v); }
    { auto v = secs(8); room(v); quad(v, 650, -50); marked("FPV-like quad 650 Hz, -50 dBFS", 650, v); }
    { auto v = secs(8); room(v); quad(v, 280, -60); marked("quad 280 Hz, -60 dBFS (very far)", 280, v, 3.5); }
    { auto v = secs(8); room(v); fan(v, 233, -55); marked("a fan, 7 blades at 2000 rpm", 233, v); }
    {                                                 /* coming closer: 12 dB louder over 8 s */
        auto v = secs(8), q = secs(8);
        room(v);
        quad(q, 220, -52);
        for (size_t i = 0; i < q.size(); ++i) v[i] += q[i] * amp(-6 + 12.0 * i / q.size());
        marked("quad 220 Hz coming closer (+12 dB)", 220, v);
    }

    { auto v = secs(8); room(v); never("the room alone", v); }
    { auto v = secs(8); room(v); hum(v, 60, -50); never("60 Hz mains hum", v); }
    { auto v = secs(8); room(v); hum(v, 50, -50); never("50 Hz mains hum", v); }
    { auto v = secs(8); room(v); hum(v, 60, -50, 2, false); never("120 Hz hum (even harmonics only)", v); }
    { auto v = secs(8); room(v); engine(v, -45); never("an engine at 35 Hz firing", v); }
    for (int talker = 0; talker < 10; ++talker) {     /* ten made-up talkers, 80 s of talk */
        g_seed = 1000 + 77 * talker;
        auto v = secs(8);
        room(v);
        speech(v, -45);
        char what[48];
        snprintf(what, sizeof what, "speech-like pitch glides, talker %d", talker + 1);
        never(what, v);
    }
    { auto v = secs(8); room(v); melody(v, -45); never("a melody", v); }
    for (int talker = 0; talker < 6; ++talker) {
        g_seed = 5000 + 31 * talker;
        auto v = secs(8);
        room(v);
        monotone(v, -40);
        char what[48];
        snprintf(what, sizeof what, "a monotone talker, %d", talker + 1);
        never(what, v);
    }
    { auto v = secs(8); room(v); chords(v, -42); never("chords held 1.6 s", v); }
    { auto v = secs(8); room(v); beeps(v, -40); never("the Recon's beeps", v); }

    /* the mark holds while the quad flies and goes within the hold after it lands */
    {
        auto v = secs(10);
        room(v);
        quad(v, 200, -48, 0, RATE * 5);
        Pipe p;
        auto s = to16(v);
        bool on_at_4 = false, on_at_6 = false, on_at_9 = false;   /* (5 s of quad, the 3 s hold) */
        for (size_t i = 0; i < s.size(); i += 1024) {
            p.feed(s.data() + i, (int)(s.size() - i < 1024 ? s.size() - i : 1024));
            mic_rotor_mark_t m;
            bool on = mic_rotor_mark(&p.rot, p.ms, &m);
            if (p.ms >= 4000 && p.ms < 4064) on_at_4 = on;
            if (p.ms >= 6000 && p.ms < 6064) on_at_6 = on;
            if (p.ms >= 9000 && p.ms < 9064) on_at_9 = on;
        }
        CHECK(on_at_4, "not marked while the quad flies (4 s)");
        CHECK(on_at_6, "the mark did not hold a second after the quad stopped (6 s)");
        CHECK(!on_at_9, "still marked 4 s after the quad stopped (9 s)");
        printf("held    quad 0-5 s: marked at 4 s %d, at 6 s %d, at 9 s %d\n", on_at_4, on_at_6, on_at_9);
    }
    /* clipped rows teach it nothing */
    {
        auto v = secs(6);
        room(v);
        quad(v, 200, -45);
        Pipe p;
        p.clip = true;
        auto s = to16(v);
        p.feed(s.data(), (int)s.size());
        CHECK(p.first_s < 0, "marked from clipped rows");
    }
    /* how far it reaches: the faintest quad at 200 Hz still marked within 3 s */
    {
        double faint = 0;
        for (double lv = -50; lv >= -80; lv -= 2) {
            auto v = secs(6);
            room(v);
            quad(v, 200, lv);
            Pipe p = run(v);
            if (p.first_s >= 0 && p.first_s <= 3.5) faint = lv;
            else break;
        }
        printf("reach   the faintest quad marked within 3.5 s: %.0f dBFS (the room is about -72)\n", faint);
        CHECK(faint <= -60, "a quad at -60 dBFS is not marked");
    }
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
