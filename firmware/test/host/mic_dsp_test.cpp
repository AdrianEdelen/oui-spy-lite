/*
 * mic_dsp_test - the MIC module's signal processing (lib/recon_shell/src/mic_dsp.c), on signals
 * made here at the Recon's 48 kHz:
 *
 *   the 2048-point real FFT against a plain windowed DFT, bin for bin
 *   a -20 dBFS sine: in its bin at -20 dBFS (centred: to 0.05 dB; between bins: to 1.5 dB, and
 *   the peak refined to where it really is)
 *   a rotor-like harmonic comb (a 180 Hz blade-pass and seven harmonics, in noise): every line a
 *   peak standing over the floor
 *   silence and a 1 LSB hiss: the floor where it should be
 *   the DC blocker: an offset gone, a tone through
 *   the scope's trigger: a tone stands still, noise does not trigger it
 *   folding bins to columns: the max, the right column, narrow spans
 */
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

extern "C" {
#include "mic_dsp.h"
}

static int g_pass = 0, g_fail = 0;
#define CHECK(c, ...) do { if (c) ++g_pass; else { ++g_fail; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static const double RATE = 48000.0, BIN_HZ = RATE / MIC_FFT_N;
static const double PI = 3.14159265358979323846;

static uint32_t g_seed = 12345;
static double rnd(void)            /* -1 .. 1 */
{
    g_seed = g_seed * 1664525u + 1013904223u;
    return (g_seed >> 8) / 8388608.0 - 1.0;
}

static std::vector<int16_t> tone(double hz, double dbfs, double phase = 0.3, double noise_lsb = 0)
{
    std::vector<int16_t> s(MIC_FFT_N);
    double a = pow(10.0, dbfs / 20.0) * 32767.0;
    for (int i = 0; i < MIC_FFT_N; ++i) {
        double v = a * sin(2 * PI * hz * i / RATE + phase) + noise_lsb * rnd();
        s[i] = (int16_t)lrint(v);
    }
    return s;
}

static void *alloc(size_t n) { return calloc(1, n); }

static void test_fft_vs_dft(mic_fft_t *f)
{
    std::vector<int16_t> x(MIC_FFT_N);
    for (int i = 0; i < MIC_FFT_N; ++i)
        x[i] = (int16_t)lrint(6000 * sin(2 * PI * 1234.5 * i / RATE) + 2500 * sin(2 * PI * 7777 * i / RATE + 1) + 800 * rnd());
    std::vector<float> db(MIC_BINS);
    mic_fft_db(f, x.data(), db.data());
    double worst = 0;
    int checked = 0;
    for (int k = 0; k < MIC_BINS; ++k) {
        double re = 0, im = 0;
        for (int n = 0; n < MIC_FFT_N; ++n) {
            double w = 0.5 - 0.5 * cos(2 * PI * n / MIC_FFT_N), v = x[n] / 32768.0 * w;
            re += v * cos(2 * PI * k * n / MIC_FFT_N);
            im -= v * sin(2 * PI * k * n / MIC_FFT_N);
        }
        double p = (re * re + im * im) * 16.0 / ((double)MIC_FFT_N * MIC_FFT_N);
        double want = 10 * log10(p);
        if (want < -130) continue;
        double e = fabs(db[k] - want);
        if (e > worst) worst = e;
        ++checked;
    }
    CHECK(checked > MIC_BINS / 2, "only %d bins checked", checked);
    CHECK(worst < 0.02, "the FFT is %.4f dB off the plain DFT somewhere", worst);
    printf("fft: %d bins against the DFT, worst %.5f dB\n", checked, worst);
}

static void test_sine(mic_fft_t *f)
{
    std::vector<float> db(MIC_BINS);
    std::vector<uint8_t> codes(MIC_BINS);
    /* centred in bin 43 (1007.8 Hz) */
    auto s = tone(43 * BIN_HZ, -20);
    mic_fft_db(f, s.data(), db.data());
    CHECK(fabs(db[43] - -20.0) < 0.05, "a centred -20 dBFS sine reads %.3f dBFS", db[43]);
    CHECK(db[43] > db[42] && db[43] > db[44], "not the peak");
    /* 1000 Hz, between bins 42 and 43 */
    s = tone(1000.0, -20);
    mic_fft_codes(f, s.data(), codes.data());
    float bin = 0;
    int pk = mic_peak(codes.data(), 2, MIC_BINS - 1, &bin);
    double hz = bin * BIN_HZ;
    CHECK(fabs(hz - 1000.0) < 3.0, "the peak refined to %.1f Hz", hz);
    CHECK(fabs(mic_code_db(pk) - -20.0) < 1.5, "a 1 kHz -20 dBFS sine peaks at %.1f dBFS", mic_code_db(pk));
    /* the level readouts */
    s = tone(1000.0, 0);
    CHECK(fabs(mic_rms_db(s.data(), MIC_FFT_N)) < 0.1, "a full-scale sine's RMS is %.2f dBFS", mic_rms_db(s.data(), MIC_FFT_N));
    CHECK(fabs(mic_peak_db(s.data(), MIC_FFT_N)) < 0.1, "its peak is %.2f dBFS", mic_peak_db(s.data(), MIC_FFT_N));
    s = tone(1000.0, -40);
    CHECK(fabs(mic_rms_db(s.data(), MIC_FFT_N) - -40) < 0.2, "a -40 dBFS sine's RMS is %.2f", mic_rms_db(s.data(), MIC_FFT_N));
    printf("sine: centred %.3f dBFS, 1 kHz at %.1f Hz %.1f dBFS\n", db[43], hz, mic_code_db(pk));
}

static void test_comb(mic_fft_t *f)
{
    /* a quad's blade-pass at 180 Hz and harmonics falling 4 dB each, in hiss */
    std::vector<int16_t> s(MIC_FFT_N);
    for (int i = 0; i < MIC_FFT_N; ++i) {
        double v = 0;
        for (int h = 1; h <= 8; ++h) v += pow(10.0, (-30.0 - 4.0 * (h - 1)) / 20.0) * 32767 * sin(2 * PI * 180.0 * h * i / RATE + h);
        s[i] = (int16_t)lrint(v + 20 * rnd());
    }
    std::vector<uint8_t> codes(MIC_BINS);
    mic_fft_codes(f, s.data(), codes.data());
    int floor = mic_floor(codes.data(), 4, MIC_BINS * 9 / 10, 20);
    for (int h = 1; h <= 8; ++h) {
        float want = 180.0f * h / (float)BIN_HZ, bin = 0;
        int lo = (int)want - 2, hi = (int)want + 3;
        int pk = mic_peak(codes.data(), lo, hi, &bin);
        CHECK(fabs(bin - want) < 0.6, "harmonic %d at bin %.2f, wanted %.2f", h, bin, want);
        CHECK(pk - floor > 40, "harmonic %d only %d codes over the floor", h, pk - floor);
    }
    printf("comb: 8 lines over a floor of %.1f dBFS\n", mic_code_db(floor));
}

static void test_silence(mic_fft_t *f)
{
    std::vector<int16_t> s(MIC_FFT_N, 0);
    std::vector<uint8_t> codes(MIC_BINS);
    mic_fft_codes(f, s.data(), codes.data());
    int nz = 0;
    for (int k = 0; k < MIC_BINS; ++k) nz += codes[k] != 0;
    CHECK(nz == 0, "digital silence: %d bins not 0", nz);
    CHECK(mic_floor(codes.data(), 4, MIC_BINS, 20) == 0, "silence's floor");
    CHECK(mic_rms_db(s.data(), MIC_FFT_N) <= -139.9f, "silence's RMS");
    /* a hiss of about 1 LSB: white, so each bin holds 6 / N of it (Hann's noise bandwidth) */
    for (int i = 0; i < MIC_FFT_N; ++i) s[i] = (int16_t)lrint(1.7 * rnd());
    mic_fft_codes(f, s.data(), codes.data());
    double rms = pow(10.0, mic_rms_db(s.data(), MIC_FFT_N) / 20.0) / sqrt(2.0);
    double per_bin = 20 * log10(rms) + 10 * log10(6.0 / MIC_FFT_N);
    int fl = mic_floor(codes.data(), 4, MIC_BINS, 50);
    CHECK(fabs(mic_code_db(fl) - per_bin) < 4.0, "a 1 LSB hiss: median bin %.1f dBFS, expected about %.1f", mic_code_db(fl), per_bin);
    printf("silence: 0 everywhere; a 1 LSB hiss's median bin %.1f dBFS (expected %.1f)\n", mic_code_db(fl), per_bin);
}

static void test_dc(void)
{
    mic_dc_t d;
    mic_dc_init(&d, 0.998f);
    std::vector<int16_t> s(48000, 1500), o(48000);
    mic_dc_run(&d, s.data(), o.data(), 48000);
    CHECK(abs(o[47999]) <= 1, "a 1500 LSB offset is still %d after a second", o[47999]);
    mic_dc_init(&d, 0.998f);
    for (int i = 0; i < 48000; ++i) s[i] = (int16_t)lrint(10000 * sin(2 * PI * 200 * i / RATE)) + 900;
    mic_dc_run(&d, s.data(), o.data(), 48000);
    double a = 0, b = 0;
    for (int i = 24000; i < 48000; ++i) { a += (double)(s[i] - 900) * (s[i] - 900); b += (double)o[i] * o[i]; }
    double loss = 10 * log10(b / a);
    CHECK(fabs(loss) < 0.1, "a 200 Hz tone through the DC blocker: %.3f dB", loss);
    /* in place */
    std::vector<int16_t> t(s.begin(), s.begin() + 1000);
    mic_dc_init(&d, 0.998f);
    mic_dc_run(&d, t.data(), t.data(), 1000);
    mic_dc_init(&d, 0.998f);
    mic_dc_run(&d, s.data(), o.data(), 1000);
    CHECK(!memcmp(t.data(), o.data(), 2000), "in place differs");
    printf("dc: offset gone, 200 Hz through at %.3f dB\n", loss);
}

static void test_trigger(void)
{
    const int n = 2048, want = 1024;
    std::vector<int16_t> s(n);
    for (int i = 0; i < n; ++i) s[i] = (int16_t)lrint(8000 * sin(2 * PI * 440 * i / RATE + 2.0));
    int t = mic_trigger(s.data(), n, want, 800);
    CHECK(t >= 1 && t <= n - want, "trigger %d out of range", t);
    CHECK(s[t - 1] < 0 && s[t] >= 0, "trigger %d is not a rising zero crossing (%d, %d)", t, s[t - 1], s[t]);
    CHECK(t > n - want - (int)(RATE / 440) - 2, "trigger %d is not the latest crossing", t);
    /* the same tone a little later: the picture starts at the same phase */
    std::vector<int16_t> s2(n);
    for (int i = 0; i < n; ++i) s2[i] = (int16_t)lrint(8000 * sin(2 * PI * 440 * (i + 333) / RATE + 2.0));
    int t2 = mic_trigger(s2.data(), n, want, 800);
    CHECK(abs(s2[t2] - s[t]) < 700 && s2[t2 + 5] > s2[t2], "the tone does not stand still (%d vs %d)", s2[t2], s[t]);
    /* hiss under the hysteresis: no trigger, the newest window */
    for (int i = 0; i < n; ++i) s[i] = (int16_t)lrint(300 * rnd());
    CHECK(mic_trigger(s.data(), n, want, 800) == n - want, "hiss triggered");
    CHECK(mic_trigger(s.data(), 500, want, 800) == 0, "too short");
    /* scope columns: min and max of each slice and the next one's first sample (so they join) */
    std::vector<int16_t> mn(4), mx(4), r = { 1, -5, 3, 9, -2, 0, 7, -8 };
    mic_scope_cols(r.data(), 8, 4, mn.data(), mx.data());
    CHECK(mn[0] == -5 && mx[0] == 3 && mn[1] == -2 && mx[1] == 9 && mn[2] == -2 && mx[2] == 7 && mn[3] == -8 && mx[3] == 7,
          "scope columns %d %d, %d %d, %d %d, %d %d", mn[0], mx[0], mn[1], mx[1], mn[2], mx[2], mn[3], mx[3]);
    printf("trigger: tone at %d and %d, hiss untriggered\n", t, t2);
}

static void test_fold(void)
{
    std::vector<uint8_t> codes(MIC_BINS, 10), cols(288);
    codes[43] = 200;                                  /* 1007.8 Hz */
    codes[44] = 150;
    mic_fold(codes.data(), MIC_BINS, (float)BIN_HZ, 6000.0f, cols.data(), 288);
    int at = -1, m = 0;
    for (int c = 0; c < 288; ++c)
        if (cols[c] > m) { m = cols[c]; at = c; }
    int want = mic_hz_col((float)(43 * BIN_HZ), 6000.0f, 288);
    CHECK(m == 200 && abs(at - want) <= 1, "a 1 kHz line in column %d (%d), wanted %d", at, m, want);
    /* the whole band, 24 kHz over 288 columns: about 3.6 bins a column, each its max */
    mic_fold(codes.data(), MIC_BINS, (float)BIN_HZ, 24000.0f, cols.data(), 288);
    int c43 = mic_hz_col((float)(43 * BIN_HZ), 24000.0f, 288);
    CHECK(cols[c43] == 200 || cols[c43 - 1] == 200 || cols[c43 + 1] == 200, "the line lost at 24 kHz");
    int n200 = 0;
    for (int c = 0; c < 288; ++c) n200 += cols[c] == 200;
    CHECK(n200 == 1, "the line in %d columns at 24 kHz", n200);
    /* 1.5 kHz: 64 bins over 288 columns, every column a bin, the line 4-5 columns wide */
    mic_fold(codes.data(), MIC_BINS, (float)BIN_HZ, 1500.0f, cols.data(), 288);
    n200 = 0;
    int zeros = 0;
    for (int c = 0; c < 288; ++c) { n200 += cols[c] == 200; zeros += cols[c] == 0; }
    CHECK(n200 >= 4 && n200 <= 5, "the line %d columns wide at 1.5 kHz", n200);
    CHECK(!zeros, "%d empty columns at 1.5 kHz", zeros);
    CHECK(mic_hz_col(-1, 6000, 288) == -1 && mic_hz_col(6001, 6000, 288) == -1 && mic_hz_col(6000, 6000, 288) == 287, "hz_col edges");
    /* the map made once per span folds every row as mic_fold does */
    std::vector<int16_t> k0(288), k1(288);
    std::vector<uint8_t> a(288), b(288), rowc(MIC_BINS);
    for (int k = 0; k < MIC_BINS; ++k) rowc[k] = (uint8_t)((k * 37 + (k >> 3) * 11) & 255);
    for (float span : { 1500.0f, 3000.0f, 6000.0f, 12000.0f, 16000.0f, 24000.0f }) {
        for (float bh : { 15.625f, 23.4375f }) {
            mic_fold(rowc.data(), MIC_BINS, bh, span, a.data(), 288);
            mic_fold_map(MIC_BINS, bh, span, 288, k0.data(), k1.data());
            mic_fold_mapped(rowc.data(), k0.data(), k1.data(), b.data(), 288);
            CHECK(a == b, "the mapped fold differs at %.0f Hz, %.3f Hz bins", span, bh);
        }
    }
    /* the floor percentile */
    std::vector<uint8_t> v(100);
    for (int i = 0; i < 100; ++i) v[i] = (uint8_t)i;
    CHECK(mic_floor(v.data(), 0, 100, 20) == 20, "20th percentile %d", mic_floor(v.data(), 0, 100, 20));
    printf("fold: 1 kHz in column %d of 288 at 6 kHz\n", at);
}

int main(void)
{
    mic_fft_t f;
    if (!mic_fft_init(&f, alloc)) { printf("FAIL no memory\n"); return 1; }
    test_fft_vs_dft(&f);
    test_sine(&f);
    test_comb(&f);
    test_silence(&f);
    test_dc();
    test_trigger();
    test_fold();
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
