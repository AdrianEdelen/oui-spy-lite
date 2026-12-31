/* skey_modem_test.cpp - the sound code's modem (lib/recon_shell/src/skey_modem.c) end to end on the host:
 * frames rendered as the buzzer plays them (LEDC's quantized pitch, a square wave, the timer's jitter),
 * through a model of the Recon's piezo (Murata PKLCS1212E4001: 4 kHz, Q 4, 84 dB SPL at 10 cm), a
 * distance and a room (its reverberation as an exponentially decaying impulse response, the direct
 * sound against it from the room's critical distance), noise at the levels of real places (the
 * octave band at 4 kHz), the ZTS6131 microphone's -26 dBFS at 94 dB SPL, clipped to 16 bits, written
 * to WAV, read back and decoded. Then: the code alone (bits put right), the noise floor where frames
 * still come through, minutes of noise and of speech-like sound with no frame out of them, a burst,
 * a whistle on one tone, jitter, pitch error, frames back to back, and the range in five places.
 *
 *   skey_modem_test [wav dir [parts]]      (run_tests.sh: build-host/skey, all parts)
 *   parts, comma separated: code,clean,awgn,false,hard,range
 */
#include "skey_modem.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

static int g_checks, g_fail;
#define CHECK(c, ...)                                         \
    do {                                                      \
        ++g_checks;                                           \
        if (!(c)) {                                           \
            ++g_fail;                                         \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);       \
            printf(__VA_ARGS__);                              \
            printf("\n");                                     \
        }                                                     \
    } while (0)

static const double PI = 3.14159265358979323846;
static const double FS = SKEY_RATE;

/* ------------------------------------------------------------------ WAV */

static void put32(FILE *f, uint32_t v) { fwrite(&v, 4, 1, f); }
static void put16(FILE *f, uint16_t v) { fwrite(&v, 2, 1, f); }

static bool wav_write(const std::string &path, const std::vector<int16_t> &x)
{
    FILE *f = fopen(path.c_str(), "wb");
    if (!f) return false;
    fwrite("RIFF", 1, 4, f);
    put32(f, 36 + 2 * (uint32_t)x.size());
    fwrite("WAVEfmt ", 1, 8, f);
    put32(f, 16);
    put16(f, 1);
    put16(f, 1);
    put32(f, SKEY_RATE);
    put32(f, SKEY_RATE * 2);
    put16(f, 2);
    put16(f, 16);
    fwrite("data", 1, 4, f);
    put32(f, 2 * (uint32_t)x.size());
    fwrite(x.data(), 2, x.size(), f);
    return fclose(f) == 0;
}

static bool wav_read(const std::string &path, std::vector<int16_t> &x)
{
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return false;
    uint8_t h[44];
    bool ok = fread(h, 1, 44, f) == 44 && !memcmp(h, "RIFF", 4) && !memcmp(h + 8, "WAVEfmt ", 8) && !memcmp(h + 36, "data", 4);
    uint32_t rate, n;
    memcpy(&rate, h + 24, 4);
    memcpy(&n, h + 40, 4);
    ok = ok && rate == SKEY_RATE && h[22] == 1 && h[34] == 16;
    if (ok) {
        x.resize(n / 2);
        ok = fread(x.data(), 2, x.size(), f) == x.size();
    }
    fclose(f);
    return ok;
}

/* ------------------------------------------------------------------ the buzzer, the piezo, the room */

/* The pitch LEDC really makes for a whole number of Hz: 80 MHz over 1024 steps and a divider with 8
 * fractional bits (shell.cpp asks ledcWriteTone for whole Hz). */
static double ledc_hz(double want)
{
    double hz = std::round(want);
    double div = std::round(80e6 / 1024.0 / hz * 256.0) / 256.0;
    return 80e6 / 1024.0 / div;
}

/* The piezo as modelled for the tracker's sound (tracker-sound-work): a 4 kHz resonance of Q 4,
 * second-order high-pass at 1.5 kHz and low-pass at 10 kHz. */
static double piezo_gain(double f)
{
    double x = f / 4000.0 - 4000.0 / f;
    double bp = 1.0 / std::sqrt(1.0 + 16.0 * x * x);
    double r = f / 1500.0, s = f / 10000.0;
    return bp * (r * r / std::sqrt(1.0 + r * r * r * r)) / std::sqrt(1.0 + s * s * s * s);
}

/* A sine at spl dB SPL, as the ZTS6131 reads it (-26 dBFS at 94 dB SPL): its amplitude in PCM. */
static double spl_amp(double spl) { return 32767.0 * std::pow(10.0, (spl - 94.0 - 26.0) / 20.0); }

struct Play {
    double spl10 = 84.0;     /* dB SPL at 10 cm on resonance (Murata: 84 typ, 75 min) */
    double start = 0.25;     /* s of silence first */
    double tail = 0.4;       /* s after */
    double jitterMs = 0.0;   /* each symbol's switch late by up to this (the timer's task) */
    double pitch = 1.0;      /* every tone times this (a divider off) */
};

/* The frames as the mic would hear them 10 cm off the buzzer, at 32 kHz: the square wave's
 * fundamental and third harmonic, each through the piezo, the phase running on through each switch
 * (LEDC changes only its divider). Several frames: each after the last with gap s between. */
static std::vector<double> render(const std::vector<std::vector<uint8_t>> &frames, const Play &p, std::mt19937 &rng, double gap = 0.6)
{
    double frameS = SKEY_SYMS * SKEY_SYM_MS / 1000.0;
    double total = p.start + frames.size() * frameS + (frames.size() - 1) * gap + p.tail;
    std::vector<double> y((size_t)(total * FS), 0.0);
    std::uniform_real_distribution<double> uj(0.0, p.jitterMs / 1000.0);
    double ref = piezo_gain(4000.0), a0 = spl_amp(p.spl10);
    double t0 = p.start;
    for (const auto &tones : frames) {
        std::vector<double> edge(SKEY_SYMS + 1);
        for (int k = 0; k <= SKEY_SYMS; ++k) edge[k] = t0 + k * SKEY_SYM_MS / 1000.0 + (k && k < SKEY_SYMS ? uj(rng) : 0.0);
        double ph = 0;
        int k = 0;
        for (size_t n = (size_t)std::ceil(edge[0] * FS); n < y.size(); ++n) {
            double t = n / FS;
            while (k < SKEY_SYMS && t >= edge[k + 1]) ++k;
            if (k >= SKEY_SYMS) break;
            double f = ledc_hz(skey_tone_hz(tones[k]) * p.pitch);
            ph += 2 * PI * f / FS;
            double g1 = piezo_gain(f) / ref, g3 = piezo_gain(3 * f) / ref / 3.0;
            y[n] += a0 * (g1 * std::sin(ph) + (3 * f < FS / 2 ? g3 * std::sin(3 * ph) : 0.0));
        }
        t0 = edge[SKEY_SYMS] + gap;
    }
    return y;
}

/* A place: noise in the 4 kHz octave band (dB SPL), and the room (rt60 0: outdoors, no echo). */
struct Env {
    const char *name;
    double band4k;           /* dB SPL in the octave band at 4 kHz (NC curves: 20 a bedroom ... 60 a street) */
    double rt60;             /* s */
    double vol;              /* m^3: the critical distance 0.057 sqrt(V / RT60) */
};

static double crit_dist(const Env &e) { return e.rt60 > 0 ? 0.057 * std::sqrt(e.vol / e.rt60) : 1e9; }

/* The room at d m: the direct sound (1 at 10 cm, falling as 1/d) and from 1 ms on an exponentially
 * decaying tail, its energy against the direct sound's (d / critical distance)^2. */
static std::vector<double> room_ir(double d, const Env &e, std::mt19937 &rng)
{
    double direct = 0.1 / d;
    if (e.rt60 <= 0) return { direct };
    int n = (int)(e.rt60 * FS);
    std::vector<double> h(n, 0.0);
    h[0] = direct;
    std::normal_distribution<double> g(0.0, 1.0);
    double tau = e.rt60 / 6.908, energy = 0;
    int e0 = (int)(0.001 * FS);
    for (int i = e0; i < n; ++i) {
        h[i] = g(rng) * std::exp(-(i / FS) / tau);
        energy += h[i] * h[i];
    }
    double want = direct * direct * (d / crit_dist(e)) * (d / crit_dist(e));
    double k = std::sqrt(want / energy);
    for (int i = e0; i < n; ++i) h[i] *= k;
    return h;
}

static void fft(std::vector<std::complex<double>> &a, bool inv)
{
    size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        double ang = 2 * PI / (double)len * (inv ? 1 : -1);
        std::complex<double> wl(std::cos(ang), std::sin(ang));
        for (size_t i = 0; i < n; i += len) {
            std::complex<double> w(1);
            for (size_t j = 0; j < len / 2; ++j) {
                auto u = a[i + j], v = a[i + j + len / 2] * w;
                a[i + j] = u + v;
                a[i + j + len / 2] = u - v;
                w *= wl;
            }
        }
    }
    if (inv)
        for (auto &v : a) v /= (double)n;
}

static std::vector<double> convolve(const std::vector<double> &x, const std::vector<double> &h)
{
    if (h.size() == 1) {
        std::vector<double> y(x);
        for (auto &v : y) v *= h[0];
        return y;
    }
    size_t n = 1;
    while (n < x.size() + h.size()) n <<= 1;
    std::vector<std::complex<double>> a(n), b(n);
    for (size_t i = 0; i < x.size(); ++i) a[i] = x[i];
    for (size_t i = 0; i < h.size(); ++i) b[i] = h[i];
    fft(a, false);
    fft(b, false);
    for (size_t i = 0; i < n; ++i) a[i] *= b[i];
    fft(a, true);
    std::vector<double> y(x.size());
    for (size_t i = 0; i < y.size(); ++i) y[i] = a[i].real();
    return y;
}

/* White noise whose density matches an octave band at 4 kHz of band dB SPL (the band is 2830 Hz
 * wide; 16 kHz of it), plus the mic's own 30 dBA, into 16 bits (clipped). */
static std::vector<int16_t> to_pcm(const std::vector<double> &x, double band4k, std::mt19937 &rng)
{
    double perHz = band4k - 10 * std::log10(2830.0);
    double rmsSpl = 10 * std::log10(std::pow(10.0, (perHz + 10 * std::log10(16000.0)) / 10) + std::pow(10.0, 30.0 / 10));
    double sigma = spl_amp(rmsSpl) / std::sqrt(2.0);
    std::normal_distribution<double> g(0.0, sigma);
    std::vector<int16_t> out(x.size());
    for (size_t i = 0; i < x.size(); ++i) {
        double v = std::round(x[i] + g(rng));
        out[i] = (int16_t)std::max(-32768.0, std::min(32767.0, v));
    }
    return out;
}

static std::vector<skey_frame_t> decode_all(const std::vector<int16_t> &pcm, int block, skey_rx_t *keep = nullptr)
{
    static skey_rx_t rx;
    skey_rx_t *r = keep ? keep : &rx;
    if (!keep) skey_rx_init(r);
    std::vector<skey_frame_t> got;
    skey_frame_t f[4];
    for (size_t i = 0; i < pcm.size(); i += (size_t)block) {
        int n = (int)std::min((size_t)block, pcm.size() - i);
        int k = skey_rx_feed(r, pcm.data() + i, n, f, 4);
        for (int j = 0; j < k; ++j) got.push_back(f[j]);
    }
    return got;
}

static std::vector<uint8_t> payload_of(std::mt19937 &rng)
{
    std::vector<uint8_t> p(SKEY_PAYLOAD);
    for (auto &b : p) b = (uint8_t)rng();
    return p;
}

static std::vector<uint8_t> tones_of(const std::vector<uint8_t> &p)
{
    std::vector<uint8_t> t(SKEY_SYMS);
    skey_encode(p.data(), t.data());
    return t;
}

static bool has(const std::vector<skey_frame_t> &got, const std::vector<uint8_t> &p)
{
    for (const auto &f : got)
        if (!memcmp(f.payload, p.data(), SKEY_PAYLOAD)) return true;
    return false;
}

/* ------------------------------------------------------------------ the tests */

static void test_code(std::mt19937 &rng)
{
    /* the tones: the preamble's banks 0 0 1 1 0 0 1 1, then the data's in turn from bank 0 */
    auto p = payload_of(rng);
    auto t = tones_of(p);
    static const int preBank[SKEY_PRE] = { 0, 0, 1, 1, 0, 0, 1, 1 };
    bool ok = true;
    for (int i = 0; i < SKEY_SYMS; ++i) {
        int bank = t[i] / SKEY_BANK;
        ok = ok && t[i] < SKEY_TONES && bank == (i < SKEY_PRE ? preBank[i] : (i - SKEY_PRE) & 1);
    }
    CHECK(ok, "tones out of their banks");
    CHECK(std::fabs(skey_tone_hz(0) - 3500.0f) < 1e-3 && std::fabs(skey_tone_hz(15) - 4437.5f) < 1e-3, "tone plan");
    /* every tone through LEDC within 1 Hz of its bin */
    double worst = 0;
    for (int i = 0; i < SKEY_TONES; ++i) worst = std::max(worst, std::fabs(ledc_hz(skey_tone_hz(i)) - skey_tone_hz(i)));
    CHECK(worst < 1.0, "LEDC pitch %.2f Hz off", worst);
    /* CRC-16/CCITT-FALSE's check value */
    CHECK(skey_crc16((const uint8_t *)"123456789", 9) == 0x29B1, "crc16 %04X", skey_crc16((const uint8_t *)"123456789", 9));

    /* the code: perfect, then bits flipped (hard decisions), then soft noise */
    int clean = 0, flipOk[13] = { 0 }, flipN = 200;
    for (int r = 0; r < 200; ++r) {
        auto q = payload_of(rng);
        uint8_t bits[SKEY_DATA_SYMS * 3], back[SKEY_PAYLOAD];
        skey_fec_encode(q.data(), bits);
        float llr[SKEY_DATA_SYMS * 3];
        for (int i = 0; i < SKEY_DATA_SYMS * 3; ++i) llr[i] = bits[i] ? -4.0f : 4.0f;
        int fixed = -1;
        if (skey_fec_decode(llr, back, &fixed) && !memcmp(back, q.data(), SKEY_PAYLOAD) && fixed == 0) ++clean;
        for (int e = 1; e <= 12; ++e) {
            float l2[SKEY_DATA_SYMS * 3];
            memcpy(l2, llr, sizeof l2);
            std::vector<int> idx(SKEY_DATA_SYMS * 3);
            for (int i = 0; i < (int)idx.size(); ++i) idx[i] = i;
            std::shuffle(idx.begin(), idx.end(), rng);
            int flipped = 0;
            for (int i = 0; flipped < e; ++i) {
                int c = (43 * idx[i]) % (SKEY_DATA_SYMS * 3);
                if (c >= SKEY_CODED_BITS) continue;   /* a pad bit carries nothing */
                l2[idx[i]] = -l2[idx[i]];
                ++flipped;
            }
            if (skey_fec_decode(l2, back, &fixed) && !memcmp(back, q.data(), SKEY_PAYLOAD) && fixed == e) ++flipOk[e];
        }
    }
    CHECK(clean == 200, "clean %d/200", clean);
    printf("code: random coded bits flipped, frames read right of %d:", flipN);
    for (int e = 1; e <= 12; ++e) printf(" %d:%d", e, flipOk[e]);
    printf("\n");
    for (int e = 1; e <= 4; ++e) CHECK(flipOk[e] == flipN, "%d flips: %d/%d", e, flipOk[e], flipN);
    CHECK(flipOk[8] >= flipN * 9 / 10, "8 flips: %d/%d", flipOk[8], flipN);

    /* a whole symbol wrong (its three bits) in up to 6 places, anywhere */
    int symOk = 0;
    for (int r = 0; r < 200; ++r) {
        auto q = payload_of(rng);
        uint8_t bits[SKEY_DATA_SYMS * 3], back[SKEY_PAYLOAD];
        skey_fec_encode(q.data(), bits);
        float llr[SKEY_DATA_SYMS * 3];
        for (int i = 0; i < SKEY_DATA_SYMS * 3; ++i) llr[i] = bits[i] ? -4.0f : 4.0f;
        for (int k = 0; k < 6; ++k) {
            int s = (int)(rng() % SKEY_DATA_SYMS);
            for (int j = 0; j < 3; ++j) llr[3 * s + j] = (rng() & 1) ? 4.0f : -4.0f;
        }
        if (skey_fec_decode(llr, back, nullptr) && !memcmp(back, q.data(), SKEY_PAYLOAD)) ++symOk;
    }
    printf("code: 6 random symbols scrambled: %d/200 read right\n", symOk);
    CHECK(symOk >= 190, "6 symbols scrambled: %d/200", symOk);

    /* garbage never passes as a frame more than the CRC lets it (1 in 65536) */
    int pass = 0;
    for (int r = 0; r < 20000; ++r) {
        float llr[SKEY_DATA_SYMS * 3];
        for (auto &l : llr) l = (rng() & 1) ? 3.0f : -3.0f;
        uint8_t back[SKEY_PAYLOAD];
        if (skey_fec_decode(llr, back, nullptr)) ++pass;
    }
    CHECK(pass <= 3, "random bits passed the CRC %d times in 20000", pass);
}

/* A clean frame at 30 cm in a quiet place: read at every start within a symbol, in blocks of every
 * size from one sample, its level within 1 dB of the truth. */
static void test_clean(std::mt19937 &rng, const std::string &dir)
{
    Env quiet = { "quiet", 15.0, 0.0, 1.0 };
    auto p = payload_of(rng);
    int ok = 0, n = 0;
    double worstLvl = 0;
    for (int off = 0; off < 640; off += 37) {
        Play pl;
        pl.start = 0.2 + off / FS;
        auto y = convolve(render({ tones_of(p) }, pl, rng), room_ir(0.3, quiet, rng));
        auto pcm = to_pcm(y, quiet.band4k, rng);
        static const int blocks[] = { 1, 7, 64, 333, 1024 };
        for (int b : blocks) {
            auto got = decode_all(pcm, b);
            ++n;
            if (got.size() == 1 && has(got, p)) {
                ++ok;
                /* the truth: 84 dB at 10 cm, 30 cm away, through the piezo at this tone (about 2 dB off the
                 * peak across the band): the frame's median tone */
                double truth = 20 * std::log10(spl_amp(84.0) * (0.1 / 0.3) / 32767.0);
                worstLvl = std::max(worstLvl, std::fabs(got[0].level_db - truth) - 3.0);
            }
        }
    }
    CHECK(ok == n, "clean frames read: %d/%d", ok, n);
    CHECK(worstLvl <= 0.0, "level %.1f dB further from the truth than the piezo's slope", worstLvl);
    printf("clean: %d/%d frames read at 18 start offsets x 5 block sizes\n", ok, n);

    /* the WAV round trip: a frame written, read back from the file, decoded */
    Play pl;
    auto y = convolve(render({ tones_of(p) }, pl, rng), room_ir(0.3, quiet, rng));
    auto pcm = to_pcm(y, quiet.band4k, rng);
    std::string path = dir + "/frame-30cm-quiet.wav";
    std::vector<int16_t> back;
    CHECK(wav_write(path, pcm) && wav_read(path, back) && back == pcm, "WAV round trip %s", path.c_str());
    auto got = decode_all(back, 1024);
    CHECK(got.size() == 1 && has(got, p), "the WAV's frame");
    if (got.size() == 1)
        printf("clean: 30 cm, quiet: level %.1f dBFS, SNR %.1f dB in a bin, sync %.1f, %d bits put right; %s\n", got[0].level_db,
               got[0].snr_db, got[0].sync, got[0].fixed, path.c_str());
}

/* Frames in white noise of a set SNR (the tone over the noise in its 62.5 Hz bin): how many come
 * through, from where the code gives up to where every one does. */
static void test_awgn(std::mt19937 &rng)
{
    printf("noise: frames read of 60 at each SNR (tone over noise in a 62.5 Hz bin), Es/N0:");
    int at[16] = { 0 };
    for (int snr = 0; snr <= 12; snr += 1) {
        int ok = 0;
        for (int r = 0; r < 60; ++r) {
            auto p = payload_of(rng);
            Play pl;
            pl.start = 0.2 + (rng() % 640) / FS;
            pl.jitterMs = 0.5;
            auto y = render({ tones_of(p) }, pl, rng);
            /* the noise for this SNR against the frame's tones as rendered (each about -1.5 dB off the peak) */
            double a = spl_amp(84.0) * std::pow(10.0, -1.5 / 20.0);
            double bin = (a * 256) * (a * 256) / std::pow(10.0, snr / 10.0);   /* noise energy in a bin = 512 sigma^2 */
            double sigma = std::sqrt(bin / 512.0);
            std::normal_distribution<double> g(0.0, sigma);
            std::vector<int16_t> pcm(y.size());
            for (size_t i = 0; i < y.size(); ++i) pcm[i] = (int16_t)std::max(-32768.0, std::min(32767.0, std::round(y[i] + g(rng))));
            auto got = decode_all(pcm, 1024);
            bool any = false;
            for (const auto &f : got)
                if (!memcmp(f.payload, p.data(), SKEY_PAYLOAD)) any = true;
                else CHECK(false, "a wrong frame came out at %d dB", snr);
            ok += any;
        }
        at[snr] = ok;
        printf(" %d:%d", snr, ok);
    }
    printf("\n");
    CHECK(at[8] >= 57, "8 dB: %d/60", at[8]);
    CHECK(at[10] == 60 && at[12] == 60, "10/12 dB: %d %d", at[10], at[12]);
}

/* A speech-like sound: voiced stretches (a pitch gliding over 90-260 Hz with its harmonics through
 * three formants) and hisses (noise above 3 kHz), in turns of 60-400 ms, as loud as the frame. */
static std::vector<double> babble(double secs, double amp, std::mt19937 &rng)
{
    std::vector<double> y((size_t)(secs * FS), 0.0);
    std::uniform_real_distribution<double> u(0.0, 1.0);
    std::normal_distribution<double> g(0.0, 1.0);
    size_t n = 0;
    double ph = 0;
    while (n < y.size()) {
        size_t len = (size_t)((0.06 + 0.34 * u(rng)) * FS);
        int kind = (int)(u(rng) * 3);   /* 0 voiced, 1 hiss, 2 pause */
        double f0 = 90 + 170 * u(rng), f1 = f0 * (0.8 + 0.4 * u(rng));
        double fm[3] = { 300 + 600 * u(rng), 900 + 1600 * u(rng), 2300 + 1500 * u(rng) };
        double lp = 0, hp_prev = 0;
        for (size_t i = 0; i < len && n < y.size(); ++i, ++n) {
            double t = (double)i / len, f = f0 + (f1 - f0) * t, env = std::sin(PI * t);
            if (kind == 0) {
                ph += 2 * PI * f / FS;
                double s = 0;
                for (int h = 1; h * f < 7000; ++h) {
                    double hf = h * f, w = 0;
                    for (double c : fm) w += 1.0 / (1.0 + std::pow((hf - c) / 120.0, 2));
                    s += w * std::sin(h * ph) / std::sqrt((double)h);
                }
                y[n] = amp * 0.5 * env * s;
            } else if (kind == 1) {
                double w = g(rng);
                lp += 0.6 * (w - lp);   /* (w - lp): above about 3 kHz */
                double hiss = w - lp;
                y[n] = amp * 0.7 * env * (hiss + 0.3 * hp_prev);
                hp_prev = hiss;
            }
        }
    }
    return y;
}

/* Minutes of noise, of speech-like sound and of a pure tone sweep: no frame out of any of them. */
static void test_false(std::mt19937 &rng)
{
    auto t0 = std::chrono::steady_clock::now();
    skey_rx_t rx;
    skey_rx_init(&rx);
    /* 10 minutes of white noise */
    std::normal_distribution<double> g(0.0, 3000.0);
    std::vector<int16_t> blk(1024);
    int frames = 0;
    skey_frame_t f[4];
    for (int b = 0; b < 600 * SKEY_RATE / 1024; ++b) {
        for (auto &v : blk) v = (int16_t)std::max(-32768.0, std::min(32767.0, std::round(g(rng))));
        frames += skey_rx_feed(&rx, blk.data(), 1024, f, 4);
    }
    double secs = 600;
    printf("false: 10 min of white noise: %u starts (%.2f a minute), %d frames\n", rx.syncs, rx.syncs / (secs / 60), frames);
    CHECK(frames == 0, "frames out of noise: %d", frames);
    CHECK(rx.syncs / (secs / 60) < 3.0, "starts in noise: %.1f a minute", rx.syncs / (secs / 60));
    double perSec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() / secs;
    printf("false: the receiver took %.3f ms of this host's time per second of sound\n", perSec * 1000);

    /* 5 minutes of speech-like sound, loud */
    skey_rx_init(&rx);
    auto y = babble(300, 8000, rng);
    auto pcm = to_pcm(y, 30, rng);
    auto got = decode_all(pcm, 1024, &rx);
    printf("false: 5 min of speech-like sound: %u starts, %zu frames\n", rx.syncs, got.size());
    CHECK(got.empty(), "frames out of speech: %zu", got.size());

    /* tones walking through the band, 20 ms each, like a frame but random: never a frame */
    skey_rx_init(&rx);
    std::vector<uint8_t> walk(SKEY_SYMS * 40);
    for (auto &t : walk) t = (uint8_t)(rng() % SKEY_TONES);
    std::vector<std::vector<uint8_t>> chunks;
    for (size_t i = 0; i < walk.size(); i += SKEY_SYMS) chunks.emplace_back(walk.begin() + i, walk.begin() + i + SKEY_SYMS);
    Play pl;
    auto yy = render(chunks, pl, rng, 0.0);
    auto pcm2 = to_pcm(yy, 20, rng);
    auto got2 = decode_all(pcm2, 1024, &rx);
    printf("false: %zu s of random tones of the plan: %u starts, %zu frames\n", walk.size() * SKEY_SYM_MS / 1000, rx.syncs, got2.size());
    CHECK(got2.empty(), "frames out of random tones: %zu", got2.size());
}

/* What the room and the timer do to a frame: a burst of noise, a whistle on one tone, jitter, a
 * pitch off, clipping, frames back to back. */
static void test_hard(std::mt19937 &rng)
{
    Env office = { "office", 39.0, 0.6, 80.0 };
    auto p = payload_of(rng);
    /* a burst: 160 ms (8 symbols) of broadband noise 25 dB over the frame (in its bins about as loud as
     * its tones: those symbols are lost), mid-frame */
    {
        int ok = 0;
        for (int r = 0; r < 20; ++r) {
            Play pl;
            auto y = render({ tones_of(p) }, pl, rng);
            std::normal_distribution<double> g(0.0, spl_amp(84.0) * std::pow(10.0, 25.0 / 20.0) / std::sqrt(2.0));
            size_t at = (size_t)((pl.start + 0.6 + 0.02 * r) * FS);
            for (size_t i = at; i < at + (size_t)(0.16 * FS); ++i) y[i] += g(rng);
            auto pcm = to_pcm(convolve(y, room_ir(0.3, office, rng)), office.band4k, rng);
            ok += has(decode_all(pcm, 1024), p);
        }
        printf("hard: a 160 ms burst 25 dB over the frame, mid-frame: %d/20\n", ok);
        CHECK(ok >= 19, "burst: %d/20", ok);
    }
    /* a steady whistle on one of the tones, 6 dB under the frame */
    {
        int ok = 0;
        for (int r = 0; r < 16; ++r) {
            Play pl;
            auto y = render({ tones_of(p) }, pl, rng);
            double f = skey_tone_hz(r), a = spl_amp(84.0) / 2.0;
            for (size_t i = 0; i < y.size(); ++i) y[i] += a * std::sin(2 * PI * f * i / FS + r);
            auto pcm = to_pcm(convolve(y, room_ir(0.3, office, rng)), office.band4k, rng);
            ok += has(decode_all(pcm, 1024), p);
        }
        printf("hard: a whistle on each tone in turn, 6 dB under the frame: %d/16\n", ok);
        CHECK(ok >= 15, "whistle: %d/16", ok);
    }
    /* the timer late by up to 1.5 ms at every switch; the pitch 0.3 % off either way */
    {
        int ok = 0, n = 0;
        for (double pitch : { 0.997, 1.0, 1.003 }) {
            for (int r = 0; r < 10; ++r) {
                Play pl;
                pl.jitterMs = 1.5;
                pl.pitch = pitch;
                pl.start = 0.2 + (rng() % 640) / FS;
                auto pcm = to_pcm(convolve(render({ tones_of(p) }, pl, rng), room_ir(0.5, office, rng)), office.band4k, rng);
                ok += has(decode_all(pcm, 1024), p);
                ++n;
            }
        }
        printf("hard: 1.5 ms of switch jitter and the pitch 0.3 %% off: %d/%d\n", ok, n);
        CHECK(ok >= n - 1, "jitter/pitch: %d/%d", ok, n);
    }
    /* boards touching: the frame 20 dB louder than the mic can take, clipped flat */
    {
        Play pl;
        pl.spl10 = 84.0 + 46.0;   /* -26 + 46 - 0.1 m: well over full scale */
        auto pcm = to_pcm(render({ tones_of(p) }, pl, rng), 30, rng);
        int clipped = 0;
        for (auto v : pcm) clipped += v == 32767 || v == -32768;
        auto got = decode_all(pcm, 1024);
        printf("hard: clipped (%.0f %% of samples at full scale): %s\n", 100.0 * clipped / pcm.size(), has(got, p) ? "read" : "lost");
        CHECK(has(got, p) && clipped > (int)pcm.size() / 10, "clipped frame");
    }
    /* three frames, 0.3 s apart, each different */
    {
        auto p2 = payload_of(rng), p3 = payload_of(rng);
        Play pl;
        auto pcm = to_pcm(convolve(render({ tones_of(p), tones_of(p2), tones_of(p3) }, pl, rng, 0.3), room_ir(0.5, office, rng)),
                          office.band4k, rng);
        auto got = decode_all(pcm, 1024);
        CHECK(got.size() == 3 && has(got, p) && has(got, p2) && has(got, p3), "three frames back to back: %zu", got.size());
        printf("hard: three frames 0.3 s apart: %zu read\n", got.size());
    }
}

/* The range: frames played on the buzzer at 84 dB (and the datasheet's least, 75 dB) and heard at
 * d in five places; the farthest where at least 9 in 10 still come through. Writes one WAV a place
 * at 1 m. */
static void test_range(std::mt19937 &rng, const std::string &dir)
{
    const Env envs[] = {
        { "bedroom (NC-20, RT60 0.4 s, 40 m3)", 20.0, 0.4, 40.0 },
        { "office or living room (NC-40, RT60 0.6 s, 80 m3)", 39.0, 0.6, 80.0 },
        { "cafe (NC-50, RT60 0.8 s, 200 m3)", 50.0, 0.8, 200.0 },
        { "outdoors, quiet (30 dB band, no echo)", 30.0, 0.0, 1.0 },
        { "street (60 dB band, no echo)", 60.0, 0.0, 1.0 },
    };
    const double dists[] = { 0.1, 0.3, 0.5, 1.0, 1.5, 2.0, 3.0, 4.0, 6.0, 8.0, 12.0, 16.0, 24.0 };
    const int TRIALS = 10;
    printf("range: frames read of %d at each distance (84 dB SPL at 10 cm; 75 in brackets), the critical distance r_c\n", TRIALS);
    double reach[5][2] = { { 0 } };
    for (int ei = 0; ei < 5; ++ei) {
        const Env &e = envs[ei];
        printf("  %-48s r_c %s:", e.name, e.rt60 > 0 ? (std::to_string(crit_dist(e)).substr(0, 4) + " m").c_str() : "-");
        bool lost[2] = { false, false };
        for (double d : dists) {
            int ok[2] = { 0, 0 };
            for (int lv = 0; lv < 2; ++lv) {
                for (int r = 0; r < TRIALS; ++r) {
                    auto p = payload_of(rng);
                    Play pl;
                    pl.spl10 = lv ? 75.0 : 84.0;
                    pl.jitterMs = 0.5;
                    pl.start = 0.2 + (rng() % 640) / FS;
                    auto y = convolve(render({ tones_of(p) }, pl, rng), room_ir(d, e, rng));
                    auto pcm = to_pcm(y, e.band4k, rng);
                    if (!lv && r == 0 && d == 1.0) {
                        std::string word = std::string(e.name).substr(0, std::string(e.name).find_first_of(" ,"));
                        std::string path = dir + "/frame-1m-" + word + ".wav";
                        wav_write(path, pcm);
                    }
                    auto got = decode_all(pcm, 1024);
                    for (const auto &f : got) CHECK(!memcmp(f.payload, p.data(), SKEY_PAYLOAD), "a wrong frame at %.1f m in %s", d, e.name);
                    ok[lv] += has(got, p);
                }
                if (ok[lv] * 10 < TRIALS * 9) lost[lv] = true;   /* the reach ends at the first distance that fails */
                else if (!lost[lv]) reach[ei][lv] = d;
            }
            printf(" %g:%d(%d)", d, ok[0], ok[1]);
        }
        printf("\n");
    }
    printf("range: the farthest with 9 in 10 read (84 dB / 75 dB):\n");
    for (int ei = 0; ei < 5; ++ei) printf("  %-48s %5.1f m / %5.1f m\n", envs[ei].name, reach[ei][0], reach[ei][1]);
    /* what the design needs: boards side by side, anywhere; arm's length in a room */
    /* a metre everywhere even from the quietest buzzer the data sheet allows, and the length of the
     * test (24 m) out of doors in quiet */
    for (int ei = 0; ei < 5; ++ei) CHECK(reach[ei][1] >= 1.0, "%s: 75 dB reach %.1f m", envs[ei].name, reach[ei][1]);
    CHECK(reach[3][0] >= 24.0 && reach[3][1] >= 24.0, "outdoors reach %.1f / %.1f m", reach[3][0], reach[3][1]);
}

int main(int argc, char **argv)
{
    std::string dir = argc > 1 ? argv[1] : ".";
    std::mt19937 rng(20261208);
    printf("plan: %d tones %.1f-%.1f Hz, %d ms symbols, %d-symbol frames (%d ms): %d bit/s raw, %d coded, %.0f net (%d payload bits)\n",
           SKEY_TONES, skey_tone_hz(0), skey_tone_hz(SKEY_TONES - 1), SKEY_SYM_MS, SKEY_SYMS, SKEY_FRAME_MS, 3 * 1000 / SKEY_SYM_MS,
           3 * 1000 / SKEY_SYM_MS / 2, SKEY_PAYLOAD * 8 * 1000.0 / SKEY_FRAME_MS, SKEY_PAYLOAD * 8);
    /* a second argument picks the parts to run (default all): code,clean,awgn,false,hard,range */
    std::string only = argc > 2 ? std::string(",") + argv[2] + "," : "";
    auto want = [&](const char *name) { return only.empty() || only.find(std::string(",") + name + ",") != std::string::npos; };
    if (want("code")) test_code(rng);
    if (want("clean")) test_clean(rng, dir);
    if (want("awgn")) test_awgn(rng);
    if (want("false")) test_false(rng);
    if (want("hard")) test_hard(rng);
    if (want("range")) test_range(rng, dir);
    printf("%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
