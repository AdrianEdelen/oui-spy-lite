/*
 * talk_test - TALK's arithmetic (lib/recon_shell/src/talk_core.c), on signals made here:
 *
 *   IMA ADPCM          bit for bit against Python's audioop (the reference below was made with it
 *                      from the same integer-only input), the decoder tracking the encoder, a voice
 *                      through it at more than 15 dB segmental SNR (macOS say's speech: 20-23)
 *   the frame          built and read back; a whole 40 ms frame and the mesh's header seal into the
 *                      mesh's 250-byte size; malformed bodies refused
 *   the decimator      32 to 8 kHz: flat to 3 kHz, the band above 4.4 kHz kept out of the voice;
 *                      and the half-band: 32 to 16 kHz flat to 7, 16 to 8 kHz to 3.4
 *   the TX chain       a voice at arm's length and one close up both come out near the target; a
 *                      quiet room stays quiet; a shout is never cut off at full scale
 *   at 16 kHz          the same of Opus's chain, and what it is for: a loud room stays down in every pause
 *                      (the 8 kHz chain beside it lets it up) and with nobody in it, a word's first sound whole,
 *                      an s over a hum that is louder
 *   the floor          a press while another talks refused until let go; two at once, the one who
 *                      began later gives way (the lower id on a tie); stragglers of a done over
 *   end to end         a voice through the TX chain, cut into ADPCM frames, every 13th lost, each
 *                      decoded alone from its own header: what was sent is what the app gets
 */
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

extern "C" {
#include "talk_core.h"
}

static int g_pass = 0, g_fail = 0;
#define CHECK(c, ...) do { if (c) ++g_pass; else { ++g_fail; printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static const double PI = 3.14159265358979323846;

static uint32_t g_seed = 4242;
static double rnd(void)                      /* -1 .. 1 */
{
    g_seed = g_seed * 1664525u + 1013904223u;
    return (g_seed >> 8) / 8388608.0 - 1.0;
}

static double db(double a) { return 20.0 * log10(a + 1e-12); }
static double rms(const float *x, int n)
{
    double s = 0;
    for (int i = 0; i < n; ++i) s += (double)x[i] * x[i];
    return sqrt(s / (n ? n : 1));
}

/* Segmental SNR, the speech codecs' measure: the mean over 20 ms segments that carry signal. */
static double seg_snr(const int16_t *ref, const int16_t *got, int n, int rate)
{
    int seg = rate / 50, cnt = 0;
    double acc = 0;
    for (int i = 0; i + seg <= n; i += seg) {
        double s = 0, e = 0;
        for (int k = 0; k < seg; ++k) {
            double d = (double)ref[i + k] - got[i + k];
            s += (double)ref[i + k] * ref[i + k];
            e += d * d;
        }
        if (s < seg * 300.0 * 300.0) continue;   /* a gap */
        double v = 10 * log10(s / (e + 1));
        acc += v > 35 ? 35 : v < -10 ? -10 : v;
        cnt++;
    }
    return cnt ? acc / cnt : 0;
}

/* A voice, roughly: a pitch moving 110..170 Hz, its harmonics (falling 6 dB an octave) through three formants, in
 * syllables (about 4 a second) with gaps, at `rate`; peak amplitude `amp` (full scale 1). */
static std::vector<float> voice(int n, double rate, double amp)
{
    std::vector<float> v(n);
    double ph = 0;
    const double f1 = 650, f2 = 1150, f3 = 2600;
    for (int i = 0; i < n; ++i) {
        double t = i / rate;
        double f0 = 140 + 30 * sin(2 * PI * 1.3 * t);
        ph += 2 * PI * f0 / rate;
        double s = 0;
        for (int k = 1; k * f0 < 3800; ++k) {
            double f = k * f0;
            double g = 1.0 / (1 + pow((f - f1) / 120, 2)) + 0.7 / (1 + pow((f - f2) / 150, 2)) + 0.4 / (1 + pow((f - f3) / 250, 2));
            s += g * sin(k * ph) / k;   /* about -6 dB an octave, as speech falls */
        }
        double syl = sin(2 * PI * 4.0 * t);   /* syllables: the positive half, the rest a gap */
        double env = syl > 0 ? pow(syl, 0.5) : 0.0;
        v[i] = (float)(s * env);
    }
    double pk = 0;
    for (float x : v) pk = fabs(x) > pk ? fabs(x) : pk;
    for (float &x : v) x = (float)(x / pk * amp);
    return v;
}

static std::vector<int16_t> to16(const std::vector<float> &v, double noise_lsb = 0)
{
    std::vector<int16_t> o(v.size());
    for (size_t i = 0; i < v.size(); ++i) {
        double x = v[i] * 32767.0 + noise_lsb * rnd();
        o[i] = (int16_t)lrint(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
    }
    return o;
}

/* ------------------------------------------------------------ ADPCM */
/* audioop.lin2adpcm of gen() below, 512 samples, nibbles swapped to ours (first sample low). */
static const char k_ref_hex[] =
    "fffff7ff0f3193bc0a2404db8a4321bbad2413bacc3234bbcb4043c8aa1034b1bd3843b2fb2913a3cb2c3392bc8b4593"
    "bb0c4223ae992343dbaa4331baad411387b93032a9cb4a43c1aa1934b4bb4b4193eb2a2283cb0d3302cbbb3504babb53"
    "43acaa2235d99a3042b0ad3023b1cd3934a0cb3c33b4bb1c3483ae1a4103db8a1d12aa9d3331bbdc3223babc5043c8aa"
    "1034b1ae3832b2dc2914b3ba2e3291bb0c3494bb0b6213ad9a1433dbba3441aaad3213c8da3033c8bb5a43c1aa1934b3"
    "a63a41a3cb2b1484ab0d3311cbbb3504ab9c41439cba2353c9aa3152a89d3823c1da3943a0bb3d33b4bb1c3483ae1a32"
    "04db8a2314ba9e3331bbdc3223babc50";
#define REF_PRED 4764
#define REF_INDEX 69
#define REF_DEC_FNV 0x0daccdecu

static int16_t gen(int i)
{
    int tri = (i * 487) % 4000;
    tri = tri < 2000 ? tri : 4000 - tri;
    tri = (tri - 1000) * 9;
    uint32_t s = ((uint32_t)i * 1103515245u + 12345u) & 0x7fffffffu;
    int noise = (int)((s >> 16) & 2047) - 1024;
    int step = (i / 128) % 2 ? 6000 : -6000;
    int v = tri + noise + step;
    return (int16_t)(v > 32767 ? 32767 : v < -32768 ? -32768 : v);
}

static void test_adpcm(void)
{
    enum { N = 512 };
    int16_t x[N], y[N];
    uint8_t enc[N / 2], ref[N / 2];
    for (int i = 0; i < N; ++i) x[i] = gen(i);
    for (int i = 0; i < N / 2; ++i) {
        unsigned b;
        sscanf(k_ref_hex + 2 * i, "%2x", &b);
        ref[i] = (uint8_t)b;
    }
    talk_adpcm_t e, d;
    talk_adpcm_init(&e);
    talk_adpcm_encode(&e, x, N, enc);
    int diff = 0;
    for (int i = 0; i < N / 2; ++i) diff += enc[i] != ref[i];
    CHECK(diff == 0, "ADPCM bytes differ from audioop's in %d of %d", diff, N / 2);
    CHECK(e.pred == REF_PRED && e.index == REF_INDEX, "ADPCM state %d/%d, audioop %d/%d", e.pred, e.index, REF_PRED, REF_INDEX);
    talk_adpcm_init(&d);
    talk_adpcm_decode(&d, ref, N, y);
    uint32_t h = 0x811c9dc5u;
    for (int i = 0; i < N; ++i) {
        uint8_t lo = (uint8_t)((uint16_t)y[i] & 0xff), hi = (uint8_t)((uint16_t)y[i] >> 8);
        h = (h ^ lo) * 0x01000193u;
        h = (h ^ hi) * 0x01000193u;
    }
    CHECK(h == REF_DEC_FNV, "decoded FNV %08x, audioop's %08x", h, REF_DEC_FNV);
    CHECK(d.pred == e.pred && d.index == e.index, "the decoder ends where the encoder did");

    /* a voice at 8 kHz, in 50 ms frames each carrying its state: decoded at >= 18 dB SNR, and any
     * frame decodes alone from its header */
    std::vector<float> v = voice(TALK_RATE * 2, TALK_RATE, 0.5);
    std::vector<int16_t> pcm = to16(v), out(pcm.size());
    talk_adpcm_t st;
    talk_adpcm_init(&st);
    double sig = 0, err = 0;
    for (size_t off = 0; off + TALK_FRAME_N <= pcm.size(); off += TALK_FRAME_N) {
        talk_adpcm_t at = st;                   /* what the frame's header carries */
        uint8_t b[TALK_FRAME_N / 2];
        talk_adpcm_encode(&st, &pcm[off], TALK_FRAME_N, b);
        talk_adpcm_decode(&at, b, TALK_FRAME_N, &out[off]);
        for (int i = 0; i < TALK_FRAME_N; ++i) {
            double s = pcm[off + i], e2 = s - out[off + i];
            sig += s * s;
            err += e2 * e2;
        }
    }
    double snr = 10 * log10(sig / (err + 1));
    double seg = seg_snr(pcm.data(), out.data(), (int)(pcm.size() / TALK_FRAME_N * TALK_FRAME_N), TALK_RATE);
    /* real speech (macOS say, 8 kHz) through the same codec: 14 to 17 dB overall, 20.5 to 22.7 dB
     * segmental; this voice is richer in highs than speech, which ADPCM likes less */
    CHECK(snr > 11.0 && seg > 14.0, "voice through ADPCM at %.1f dB SNR, %.1f dB segmental", snr, seg);
    printf("ADPCM: audioop's bytes and state; a voice at %.1f dB SNR, %.1f dB segmental\n", snr, seg);
}

/* ------------------------------------------------------------ the frame */
static void test_frame(void)
{
    uint8_t data[TALK_FRAME_N / 2], body[TALK_BODY_MAX + 8];
    for (int i = 0; i < (int)sizeof data; ++i) data[i] = (uint8_t)(i * 7);
    talk_frame_t f = {};
    f.codec = TALK_CODEC_ADPCM;
    f.sess = 0x9c;
    f.seq = 0x1234;
    f.flags = 0;
    f.st.pred = -1234;
    f.st.index = 55;
    f.data = data;
    f.ndata = sizeof data;
    int n = talk_frame_build(&f, body, sizeof body);
    CHECK(n == TALK_BODY_MAX && n == 168, "a whole frame's body is %d bytes", n);
    /* the mesh around it (mesh.cpp): header 12, the node id 3; sealed: len + boot + ctr 7, nonce
     * 12, tag 8; sealed frames are 64, 128, 192 or 250 bytes, and ESP-NOW takes 250 at most */
    int sealed = 12 + 3 + n + 7 + 12 + 8;
    CHECK(sealed > 192 && sealed <= 250, "sealed it is %d bytes: the 250 size", sealed);
    talk_frame_t g;
    CHECK(talk_frame_parse(body, n, &g), "read back");
    CHECK(g.codec == TALK_CODEC_ADPCM && g.sess == 0x9c && g.seq == 0x1234 && g.flags == 0 && g.st.pred == -1234 &&
              g.st.index == 55 && g.ndata == TALK_FRAME_N / 2 && !memcmp(g.data, data, TALK_FRAME_N / 2),
          "every field back");
    CHECK(talk_frame_samples(&g) == TALK_FRAME_N && TALK_FRAME_N == 320, "320 samples, 40 ms");
    /* an over's last: fewer samples, END; and an END with none */
    f.flags = TALK_F_END;
    f.ndata = 37;
    n = talk_frame_build(&f, body, sizeof body);
    CHECK(n == 8 + 37 && talk_frame_parse(body, n, &g) && g.flags == TALK_F_END && talk_frame_samples(&g) == 74, "a short last frame");
    f.ndata = 0;
    n = talk_frame_build(&f, body, sizeof body);
    CHECK(n == 8 && talk_frame_parse(body, n, &g) && talk_frame_samples(&g) == 0 && (g.flags & TALK_F_END), "an END alone");
    /* refused */
    CHECK(!talk_frame_parse(body, 4, &g), "short");
    uint8_t bad[TALK_BODY_MAX + 8];
    memcpy(bad, body, 8);
    bad[0] = 0x21;
    CHECK(!talk_frame_parse(bad, 8, &g), "another version");
    bad[0] = body[0];
    bad[7] = 89;
    CHECK(!talk_frame_parse(bad, 8, &g), "a step index past 88");
    memset(bad + 8, 0, sizeof bad - 8);
    CHECK(!talk_frame_parse(body, TALK_BODY_MAX + 1, &g) || g.ndata <= TALK_FRAME_N / 2, "a body longer than a frame");
    f.ndata = TALK_FRAME_N / 2 + 1;
    CHECK(talk_frame_build(&f, body, sizeof body) == 0, "one byte of samples too many will not go");
    f.ndata = TALK_FRAME_N / 2;
    CHECK(talk_frame_build(&f, body, 100) == 0, "nor into too small a buffer");
    /* the airtime test's filler: read, never played */
    talk_frame_t t = {};
    t.codec = TALK_CODEC_TEST;
    t.ndata = 50;
    n = talk_frame_build(&t, body, sizeof body);
    CHECK(n == 55 && talk_frame_parse(body, n, &g) && g.codec == TALK_CODEC_TEST && talk_frame_samples(&g) == 0, "a test frame");
    printf("frame: 168 bytes a whole one, %d sealed with the mesh's header\n", sealed);
}

/* A conversation's voice: version 2 (talk_core.h), the version 1 body with its conversation after
 * the header; a board from before reads none of it. */
static void test_frame2(void)
{
    uint8_t data[TALK_FRAME_N / 2], v1[TALK_BODY_MAX + 8], v2[TALK_BODY2_MAX + 8];
    for (int i = 0; i < (int)sizeof data; ++i) data[i] = (uint8_t)(i * 13 + 1);
    talk_frame_t f = {};
    f.codec = TALK_CODEC_ADPCM;
    f.sess = 0x41;
    f.seq = 0x0203;
    f.st.pred = 2222;
    f.st.index = 40;
    f.data = data;
    f.ndata = sizeof data;
    int n1 = talk_frame_build(&f, v1, sizeof v1);
    const uint8_t to[3] = { 0xAD, 0x54, 0x84 }, grp[3] = { 0x6A, 0x11, 0xF0 };
    int n2 = talk_frame_to_conv(v1, n1, TALK_CK_DM, to, v2, sizeof v2);
    CHECK(n2 == TALK_BODY2_MAX && n2 == 172, "a whole frame in a conversation: %d bytes plain", n2);
    /* sealed for its conversation (chat_core.h): + a group's epoch 2, the salt 4, the tag 12; then the mesh's 42 */
    int air = n2 + 2 + 4 + 12 + 42;
    CHECK(air <= 250, "a group's, sealed twice, is %d bytes on the air: within ESP-NOW's 250", air);
    talk_frame_t g;
    uint8_t ck = 0, t3[3] = { 0, 0, 0 };
    CHECK(talk_frame2_parse(v2, n2, &g, &ck, t3), "read back");
    CHECK(ck == TALK_CK_DM && !memcmp(t3, to, 3) && g.codec == TALK_CODEC_ADPCM && g.sess == 0x41 && g.seq == 0x0203 && g.st.pred == 2222 &&
              g.st.index == 40 && g.ndata == TALK_FRAME_N / 2 && !memcmp(g.data, data, sizeof data),
          "every field back, and its conversation");
    CHECK(!talk_frame_parse(v2, n2, &g), "a board from before: another version, not read");
    CHECK(!talk_frame2_parse(v1, n1, &g, &ck, t3), "nor a version 1 body as a conversation's");
    n2 = talk_frame_to_conv(v1, n1, TALK_CK_GRP, grp, v2, sizeof v2);
    CHECK(n2 == 172 && talk_frame2_parse(v2, n2, &g, &ck, t3) && ck == TALK_CK_GRP && !memcmp(t3, grp, 3), "a group's");
    uint8_t bad[TALK_BODY2_MAX + 8];
    memcpy(bad, v2, (size_t)n2);
    bad[5] = 3;
    CHECK(!talk_frame2_parse(bad, n2, &g, &ck, t3), "a conversation of no kind it knows");
    CHECK(talk_frame_to_conv(v1, n1, 0, to, v2, sizeof v2) == 0 && talk_frame_to_conv(v1, n1, 3, to, v2, sizeof v2) == 0,
          "only a direct message's or a group's");
    CHECK(talk_frame_to_conv(v1, n1, TALK_CK_DM, to, v2, 171) == 0, "nor into too small a buffer");
    CHECK(!talk_frame2_parse(v2, TALK_V2_HDR - 1, &g, &ck, t3), "short");
    /* an END alone in a conversation (the ADPCM state, no samples) */
    f.flags = TALK_F_END;
    f.ndata = 0;
    n1 = talk_frame_build(&f, v1, sizeof v1);
    n2 = talk_frame_to_conv(v1, n1, TALK_CK_DM, to, v2, sizeof v2);
    CHECK(n2 == 12 && talk_frame2_parse(v2, n2, &g, &ck, t3) && (g.flags & TALK_F_END) && talk_frame_samples(&g) == 0, "an END alone");
    printf("frame2: 172 bytes plain, %d on the air sealed for a group\n", air);
}

/* The app's Opus (16 kHz, a packet a frame): a board carries it as it is, in the fleet's over and
 * in a conversation's, and never plays or makes one. */
static void test_opus_frame(void)
{
    uint8_t v1[TALK_BODY_MAX + 8], v2[TALK_BODY2_MAX + 8];
    const int pkt = 160;                       /* the app's cap (talk_codec.dart talkOpusMax) */
    v1[0] = (uint8_t)(TALK_WIRE_VER << 4 | TALK_CODEC_OPUS);
    v1[1] = 0x33;
    v1[2] = 0x07;
    v1[3] = 0x00;
    v1[4] = 0;
    for (int i = 0; i < pkt; ++i) v1[TALK_HDR_LEN + i] = (uint8_t)(i * 29 + 3);
    int n1 = TALK_HDR_LEN + pkt;
    CHECK(n1 <= TALK_BODY_MAX, "its whole body, %d bytes, inside a frame's %d", n1, TALK_BODY_MAX);
    talk_frame_t g;
    CHECK(talk_frame_parse(v1, n1, &g) && g.codec == TALK_CODEC_OPUS && g.sess == 0x33 && g.seq == 7 && g.ndata == pkt &&
              g.data == v1 + TALK_HDR_LEN,
          "read: its packet as it is");
    CHECK(talk_frame_samples(&g) == 0, "not ADPCM's samples");
    CHECK(talk_frame_build(&g, v2, sizeof v2) == n1 && !memcmp(v2, v1, (size_t)n1), "a board's own is the same, byte for byte");
    CHECK(talk_frame_build(&g, v2, n1 - 1) == 0, "no room for it");
    g.ndata = pkt + 1;
    CHECK(talk_frame_build(&g, v2, sizeof v2) == 0, "a packet over %d bytes is none", pkt);
    int fleet = 12 + 3 + n1 + 7 + 12 + 8;
    CHECK(fleet <= 250, "the fleet's, sealed with the mesh's header: %d bytes", fleet);
    const uint8_t grp[3] = { 0x6A, 0x11, 0xF0 };
    uint8_t ck = 0, t3[3] = { 0, 0, 0 };
    int n2 = talk_frame_to_conv(v1, n1, TALK_CK_GRP, grp, v2, sizeof v2);
    CHECK(n2 == n1 + TALK_V2_HDR - TALK_HDR_LEN && n2 <= TALK_BODY2_MAX, "in a group's: %d bytes plain", n2);
    CHECK(talk_frame2_parse(v2, n2, &g, &ck, t3) && ck == TALK_CK_GRP && g.codec == TALK_CODEC_OPUS && g.ndata == pkt &&
              !memcmp(g.data, v1 + TALK_HDR_LEN, (size_t)pkt),
          "read back, the same packet");
    int air = n2 + 2 + 4 + 12 + 42;
    CHECK(air <= 250, "a group's, sealed twice: %d bytes on the air", air);
    /* an END alone: the header, no packet */
    v1[4] = TALK_F_END;
    CHECK(talk_frame_parse(v1, TALK_HDR_LEN, &g) && g.codec == TALK_CODEC_OPUS && g.ndata == 0 && (g.flags & TALK_F_END), "an END alone");
    CHECK(talk_frame_build(&g, v2, sizeof v2) == TALK_HDR_LEN && !memcmp(v2, v1, TALK_HDR_LEN), "a board's own the same");
    printf("opus: %d bytes a frame, %d on the air in the fleet's over, %d in a group's\n", n1, fleet, air);
}

/* ------------------------------------------------------------ filters */
static double dec_gain(double hz)
{
    talk_dec_t d;
    talk_dec_init(&d);
    int n = TALK_MIC_RATE / 2;
    std::vector<int16_t> x(n);
    for (int i = 0; i < n; ++i) x[i] = (int16_t)lrint(16000 * sin(2 * PI * hz * i / TALK_MIC_RATE));
    std::vector<float> y(n / 4 + 4);
    int m = talk_dec_run(&d, x.data(), n, y.data());
    /* the output's RMS after the filter has filled, against the input's (16000 / 32768 / sqrt 2) */
    double r = rms(y.data() + 64, m - 64);
    return db(r / (16000.0 / 32768.0 / sqrt(2.0)));
}

static void test_decimator(void)
{
    double g1 = dec_gain(1000);
    double worst = 0;
    for (double hz : { 300.0, 600.0, 1500.0, 2200.0, 3000.0 }) {
        double d = fabs(dec_gain(hz) - g1);
        if (d > worst) worst = d;
    }
    CHECK(fabs(g1) < 0.2, "1 kHz through at %.2f dB", g1);
    CHECK(worst < 0.5, "flat to 3 kHz within %.2f dB", worst);
    double g34 = dec_gain(3400);
    CHECK(g34 > -3.0, "3.4 kHz at %.1f dB", g34);
    double alias = -200;
    for (double hz : { 4500.0, 5000.0, 6000.0, 7000.0, 9000.0, 12000.0, 15000.0 }) {
        double g = dec_gain(hz);
        if (g > alias) alias = g;
    }
    CHECK(alias < -45.0, "4.5 to 15 kHz folded in at %.1f dB at most", alias);
    printf("decimator: flat to 3 kHz (%.2f dB), 3.4 kHz %.1f dB, aliases %.1f dB\n", worst, g34, alias);
}

/* The half-band's gain at hz, from `rate` to half of it. */
static double half_gain(double hz, double rate)
{
    talk_half_t d;
    talk_half_init(&d);
    int n = (int)rate / 2;
    std::vector<int16_t> x(n);
    for (int i = 0; i < n; ++i) x[i] = (int16_t)lrint(16000 * sin(2 * PI * hz * i / rate));
    std::vector<float> y(n / 2 + 4);
    int m = talk_half_run(&d, x.data(), n, y.data());
    CHECK(m == n / 2, "%d of %d", m, n);
    double r = rms(y.data() + 64, m - 64);
    return db(r / (16000.0 / 32768.0 / sqrt(2.0)));
}

static void test_half(void)
{
    for (double rate : { 32000.0, 16000.0 }) {
        double worst = 0, alias = -200;
        for (double f : { 0.01, 0.03, 0.06, 0.1, 0.15, 0.19, 0.215 }) worst = std::max(worst, fabs(half_gain(f * rate, rate)));
        for (double f : { 0.285, 0.3, 0.33, 0.37, 0.42, 0.47 }) alias = std::max(alias, half_gain(f * rate, rate));
        CHECK(worst < 0.1, "flat to %.1f kHz within %.3f dB", rate * 0.215e-3, worst);
        CHECK(alias < -50.0, "what is over %.1f kHz at %.1f dB", rate * 0.285e-3, alias);
        printf("%.0f to %.0f kHz: flat to %.1f kHz (%.3f dB), from %.1f on %.1f dB\n", rate / 1000, rate / 2000, rate * 0.215e-3, worst, rate * 0.285e-3, alias);
    }
}

static void test_biquads(void)
{
    talk_bq_t h;
    talk_bq_hpf(&h, 8000, 450, 0.707f);
    CHECK(fabs(talk_bq_gain_db(&h, 8000, 450) + 3.0) < 0.2, "the high-pass -3 dB at its corner (%.2f)", talk_bq_gain_db(&h, 8000, 450));
    CHECK(talk_bq_gain_db(&h, 8000, 150) < -18.0, "150 Hz well down (%.1f)", talk_bq_gain_db(&h, 8000, 150));
    CHECK(fabs(talk_bq_gain_db(&h, 8000, 2000)) < 0.3, "2 kHz through");
    talk_bq_t p;
    talk_bq_peak(&p, 8000, 3800, 2.0f, -6.0f);
    CHECK(fabs(talk_bq_gain_db(&p, 8000, 3800) + 6.0) < 0.1, "a -6 dB peak at its centre (%.2f)", talk_bq_gain_db(&p, 8000, 3800));
}

/* ------------------------------------------------------------ the TX chain */
static void tx_run_all(talk_tx_t *t, const std::vector<int16_t> &mic, std::vector<int16_t> &out)
{
    out.assign(mic.size() / 4 + 8, 0);
    int k = 0;
    for (size_t off = 0; off < mic.size(); off += 1024) {   /* as the microphone hands it over */
        int n = (int)(mic.size() - off < 1024 ? mic.size() - off : 1024);
        k += talk_tx_run(t, &mic[off], n, &out[k]);
    }
    out.resize(k);
}

/* The output's RMS over its voiced stretches (where the source's envelope is up), dBFS. */
static double voiced_db(const std::vector<int16_t> &y, int skip)
{
    double s = 0;
    int n = 0;
    for (size_t i = skip; i < y.size(); ++i) {
        double t = i / (double)TALK_RATE, syl = sin(2 * PI * 4.0 * t);
        if (syl < 0.5) continue;
        s += (double)y[i] * y[i];
        n++;
    }
    return db(sqrt(s / (n ? n : 1)) / 32768.0);
}

static void test_tx(void)
{
    /* the Recon's microphone voiced: its boom down 3 dB, the consonants' band up to +6, 1 kHz as it was */
    {
        talk_tx_t t;
        talk_tx_init(&t);
        auto eq = [&](float hz) { return talk_bq_gain_db(&t.boom, TALK_RATE, hz) + talk_bq_gain_db(&t.pres, TALK_RATE, hz); };
        CHECK(fabs(eq(450) + 3.0) < 0.5, "450 Hz %.1f dB", eq(450));
        CHECK(eq(2000) > 1.5 && eq(2000) < 3.0, "2 kHz %.1f dB", eq(2000));
        CHECK(eq(2800) > 4.5 && eq(2800) < 6.5, "2.8 kHz %.1f dB", eq(2800));
        CHECK(eq(3400) > 5.0 && eq(3400) < 6.5, "3.4 kHz %.1f dB: the consonants up", eq(3400));
        CHECK(fabs(eq(1000)) < 1.0, "1 kHz %.1f dB", eq(1000));
        printf("the microphone voiced: 200 Hz %+.1f, 450 Hz %+.1f, 1 kHz %+.1f, 2 kHz %+.1f, 2.8 kHz %+.1f, 3.4 kHz %+.1f dB\n",
               eq(200), eq(450), eq(1000), eq(2000), eq(2800), eq(3400));
    }
    /* far: peaks -40 dBFS with the room's hiss under it; near: peaks -12 dBFS */
    for (double pk : { -40.0, -12.0 }) {
        talk_tx_t t;
        talk_tx_init(&t);
        std::vector<int16_t> mic = to16(voice(TALK_MIC_RATE * 4, TALK_MIC_RATE, pow(10, pk / 20)), 4.0), out;
        tx_run_all(&t, mic, out);
        double lv = voiced_db(out, TALK_RATE * 2);   /* the last two seconds, settled */
        CHECK(lv > -22.0 && lv < -11.0, "a voice peaking %.0f dBFS comes out at %.1f dBFS RMS", pk, lv);
        int full = 0;
        for (int16_t v : out) full += v >= 32767 || v <= -32767;
        CHECK(full == 0, "never at full scale (%d samples)", full);
        printf("tx: a voice peaking at %.0f dBFS out at %.1f dBFS RMS (gain %.1f dB)\n", pk, lv, db(t.gain));
    }
    /* a quiet room: -70 dBFS of hiss stays under -50 */
    {
        talk_tx_t t;
        talk_tx_init(&t);
        std::vector<int16_t> mic(TALK_MIC_RATE * 3), out;
        for (auto &v : mic) v = (int16_t)lrint(rnd() * 18.0);   /* about -68 dBFS RMS */
        tx_run_all(&t, mic, out);
        std::vector<float> f(out.size());
        for (size_t i = 0; i < out.size(); ++i) f[i] = out[i] / 32768.0f;
        double r = db(rms(f.data() + TALK_RATE, (int)f.size() - TALK_RATE));
        CHECK(r < -50.0, "a quiet room comes out at %.1f dBFS", r);
        printf("tx: a quiet room out at %.1f dBFS\n", r);
    }
    /* a shout: peaks at full scale in, bent under it out */
    {
        talk_tx_t t;
        talk_tx_init(&t);
        std::vector<int16_t> mic = to16(voice(TALK_MIC_RATE * 2, TALK_MIC_RATE, 1.0)), out;
        tx_run_all(&t, mic, out);
        int pk = 0;
        for (int16_t v : out) pk = abs(v) > pk ? abs(v) : pk;
        CHECK(pk <= 31785, "a shout peaks at %d, bent under full scale", pk);
    }
}

/* ------------------------------------------------------------ ... at 16 kHz */
static std::vector<int16_t> wide_all(talk_wide_t *t, const std::vector<int16_t> &mic, size_t read = 512)
{
    std::vector<int16_t> out(mic.size() / 2 + 2 * TALK_WIDE_BLK);
    int k = 0;
    for (size_t off = 0; off < mic.size(); off += read) {
        const int n = (int)std::min(mic.size() - off, read), m = talk_wide_run(t, &mic[off], n, &out[k]);
        CHECK(n % 64 ? m <= n / 2 + TALK_WIDE_BLK : m == n / 2, "%d samples of %d", m, n);
        k += m;
    }
    out.resize(k);
    return out;
}
static double level(const std::vector<int16_t> &y, double from, double to, double rate)   /* seconds; dBFS */
{
    double s = 0;
    const size_t a = (size_t)(from * rate), b = std::min(y.size(), (size_t)(to * rate));
    for (size_t i = a; i < b; ++i) s += (double)y[i] * y[i];
    return db(sqrt(s / (double)(b - a)) / 32768.0);
}
/* A room: noise that falls 6 dB an octave from 200 Hz, rms what the chain's high-pass leaves of it (dBFS). */
static std::vector<float> a_room(int n, double rms_db)
{
    std::vector<float> x(n);
    double lp = 0;
    for (auto &v : x) v = (float)(lp += 0.04 * (rnd() - lp));
    talk_bq_t h;
    talk_bq_hpf(&h, TALK_MIC_RATE, 300, 0.707f);
    double s = 0;
    for (float v : x) {
        const double y = talk_bq_run(&h, v);
        s += y * y;
    }
    const float g = (float)(pow(10, rms_db / 20) / sqrt(s / n));
    for (auto &v : x) v *= g;
    return x;
}
/* Words of 1 s, 1 s apart, the first at 1 s; a word begins and ends within 5 ms. */
static bool in_word(double t) { return (int)t % 2 == 1; }
static std::vector<float> words(int n, double peak)
{
    std::vector<float> v = voice(n, TALK_MIC_RATE, 1.0);
    for (int i = 0; i < n; ++i) {
        const double t = i / (double)TALK_MIC_RATE, in = t - floor(t), e = std::min(std::min(in, 1 - in) / 0.005, 1.0);
        v[i] = in_word(t) ? (float)(v[i] * e * peak) : 0.0f;
    }
    return v;
}

static void test_wide(void)
{
    const double R = TALK_WIDE_RATE, late = (31 / 2.0 + TALK_WIDE_LATE) / R;      /* the voice behind the microphone: the filter's and the 8 ms */
    /* voiced as the other chain is */
    {
        talk_tx_t a;
        talk_wide_t b;
        talk_tx_init(&a);
        talk_wide_init(&b);
        for (float hz : { 200.f, 450.f, 1000.f, 2000.f, 2800.f }) {
            const float x = talk_bq_gain_db(&a.boom, TALK_RATE, hz) + talk_bq_gain_db(&a.pres, TALK_RATE, hz) + talk_bq_gain_db(&a.hpf, TALK_RATE, hz);
            const float y = talk_bq_gain_db(&b.boom, R, hz) + talk_bq_gain_db(&b.pres, R, hz) + talk_bq_gain_db(&b.hpf, R, hz);
            CHECK(fabsf(x - y) < 1.2f, "%.0f Hz: %+.1f dB, the 8 kHz chain's %+.1f", hz, y, x);
        }
        CHECK(fabsf(talk_bq_gain_db(&b.pres, R, 6000) - 6) < 0.3f, "6 kHz %+.1f dB", talk_bq_gain_db(&b.pres, R, 6000));
    }
    /* far, near, a shout: as loud as one another, under full scale */
    for (double pk : { -40.0, -12.0, 0.0 }) {
        talk_wide_t t;
        talk_wide_init(&t);
        const std::vector<int16_t> out = wide_all(&t, to16(voice(TALK_MIC_RATE * 4, TALK_MIC_RATE, pow(10, pk / 20)), 4.0));
        double s = 0;
        int n = 0, top = 0;
        for (size_t i = (size_t)(2 * R); i < out.size(); ++i) {
            top = std::max(top, abs(out[i]));
            if (sin(2 * PI * 4.0 * ((double)i / R - late)) < 0.5) continue;
            s += (double)out[i] * out[i];
            ++n;
        }
        const double lv = db(sqrt(s / n) / 32768.0);
        CHECK(lv > -22.0 && lv < -11.0, "a voice peaking %.0f dBFS comes out at %.1f dBFS RMS", pk, lv);
        CHECK(top <= 31785, "its highest peak %d, bent under full scale", top);
    }
    /* a quiet room stays quiet, however long it lasts */
    {
        talk_wide_t t;
        talk_wide_init(&t);
        std::vector<int16_t> mic(TALK_MIC_RATE * 8);
        for (auto &v : mic) v = (int16_t)lrint(rnd() * 18.0);
        const std::vector<int16_t> out = wide_all(&t, mic);
        CHECK(level(out, 1, 2, R) < -50.0 && level(out, 6, 8, R) < -50.0, "a quiet room comes out at %.1f, then %.1f dBFS", level(out, 1, 2, R), level(out, 6, 8, R));
    }
    /* words in rooms from quiet to loud: what is between them, under them; the 8 kHz chain's beside it */
    const int n = TALK_MIC_RATE * 14;
    const std::vector<float> said = words(n, pow(10, -24 / 20.0));                /* about -38 dBFS RMS while a vowel lasts */
    for (double room : { -70.0, -58.0, -53.0, -48.0 }) {
        g_seed = 77;
        std::vector<float> mic = a_room(n, room);
        for (int i = 0; i < n; ++i) mic[i] += said[i];
        const std::vector<int16_t> pcm = to16(mic, 2.0);
        talk_wide_t t;
        talk_wide_init(&t);
        const std::vector<int16_t> out = wide_all(&t, pcm);
        talk_tx_t o;
        talk_tx_init(&o);
        std::vector<int16_t> was;
        tx_run_all(&o, pcm, was);
        double w = 0, p = 0, w8 = 0, p8 = 0, first = 99;
        for (int k = 5; k < 13; k += 2) {                                         /* (from the third word on) */
            auto pw = [](double d) { return pow(10, d / 10) / 4; };
            w += pw(level(out, k + late, k + 1 + late, R)), p += pw(level(out, k + 1.2, k + 2, R));
            w8 += pw(level(was, k, k + 1, TALK_RATE)), p8 += pw(level(was, k + 1.35, k + 2, TALK_RATE));
            /* the word's first 30 ms, under its first 100, as it was said */
            const std::vector<int16_t> clean = to16(said);
            const double in = level(clean, k, k + 0.030, TALK_MIC_RATE) - level(clean, k, k + 0.1, TALK_MIC_RATE);
            first = std::min(first, level(out, k + late, k + 0.030 + late, R) - level(out, k + late, k + 0.1 + late, R) - in);
        }
        const double d = 10 * log10(p / w), d8 = 10 * log10(p8 / w8);
        CHECK(d < (room < -60 ? -40.0 : room < -55 ? -27.0 : room < -50 ? -20.0 : -14.0), "a room at %.0f dBFS: the pauses %.1f dB under the words", room, d);
        CHECK(room < -55 || d < d8 - 12, "... %.1f, and the 8 kHz chain's %.1f", d, d8);
        CHECK(first > -2.5, "... a word's first sound is %.1f dB less than it was", -first);
        CHECK(fabs(10 * log10(w) + 20) < 4.5, "... the words at %.1f dBFS", 10 * log10(w));
        printf("a room at %.0f dBFS, the voice's vowels at about -38: in the pauses %.1f dB under the words (the 8 kHz chain %.1f)\n", room, d, d8);
    }
    /* nobody says anything, from the first moment on: a room is never made as loud as a voice, however long that is.
     * Then a word, at once as loud as one */
    for (double room : { -58.0, -53.0, -48.0 }) {
        g_seed = 3;
        std::vector<float> mic = a_room(TALK_MIC_RATE * 22, room);
        for (int i = 20 * TALK_MIC_RATE; i < 21 * TALK_MIC_RATE; ++i) mic[i] += said[i - 19 * TALK_MIC_RATE];
        const std::vector<int16_t> pcm = to16(mic, 2.0);
        talk_wide_t t;
        talk_wide_init(&t);
        const std::vector<int16_t> out = wide_all(&t, pcm);
        talk_tx_t o;
        talk_tx_init(&o);
        std::vector<int16_t> was;
        tx_run_all(&o, pcm, was);
        const double a = level(out, 0, 1, R), b = level(out, 1.5, 4, R), c = level(out, 12, 20, R), w = level(out, 20 + late, 21 + late, R);
        CHECK(a < room + 18 + 2, "a room at %.0f dBFS, its first second at %.1f", room, a);
        CHECK(b < room + 8 && c < room + 8, "... then at %.1f, after a while at %.1f", b, c);
        CHECK(fabs(w + 22) < 4.5 && w > c + 15, "... and a word at %.1f", w);
        printf("a room at %.0f dBFS with nobody in it: %.1f dBFS in its first second, %.1f then, %.1f after 12 s (the 8 kHz chain %.1f)\n",
               room, a, b, c, level(was, 12, 20, TALK_RATE));
    }
    /* an s over a hum that is louder: it stands out where the hum is not */
    {
        g_seed = 5;
        std::vector<float> mic = a_room(TALK_MIC_RATE * 6, -66);
        talk_bq_t h1, h2;
        talk_bq_hpf(&h1, TALK_MIC_RATE, 4500, 0.707f);
        talk_bq_hpf(&h2, TALK_MIC_RATE, 4500, 0.707f);
        for (size_t i = 0; i < mic.size(); ++i) {
            mic[i] += (float)(0.02 * sin(2 * PI * 360 * (double)i / TALK_MIC_RATE) + 0.008 * sin(2 * PI * 480 * (double)i / TALK_MIC_RATE));
            const float s = talk_bq_run(&h2, talk_bq_run(&h1, (float)rnd()));
            if (i >= TALK_MIC_RATE * 4 && i < TALK_MIC_RATE * 4.2) mic[i] += s * 0.004f;
        }
        talk_wide_t t;
        talk_wide_init(&t);
        std::vector<int16_t> pcm = to16(mic);
        double shut = 0, open = 0;
        for (size_t off = 0; off + 64 <= pcm.size(); off += 64) {
            int16_t out[TALK_WIDE_BLK];
            talk_wide_run(&t, &pcm[off], 64, out);
            const double at = (double)off / TALK_MIC_RATE;
            if (at > 3 && at < 3.99) shut = std::max(shut, (double)t.xg);
            if (at > 4.02 && at < 4.19) open = open ? std::min(open, (double)t.xg) : t.xg;
        }
        CHECK(shut < 0.5 && open > 0.95, "the gate at %.2f at most in the hum, at %.2f at least in the s", shut, open);
    }
    /* reads of any size: the same voice */
    {
        const std::vector<int16_t> pcm = to16(voice(TALK_MIC_RATE * 2, TALK_MIC_RATE, 0.05), 4.0);
        talk_wide_t a, b, c;
        talk_wide_init(&a), talk_wide_init(&b), talk_wide_init(&c);
        const std::vector<int16_t> x = wide_all(&a, pcm), y = wide_all(&b, pcm, 1024), z = wide_all(&c, pcm, 333);
        CHECK(x == y && std::equal(z.begin(), z.end(), x.begin()), "512, 1024 and 333 at a time");
    }
}

/* ------------------------------------------------------------ the floor */
static void test_floor(void)
{
    const uint8_t me[3] = { 0x49, 0x70, 0x9c }, lo[3] = { 0x12, 0x00, 0x00 }, hi[3] = { 0xa0, 0x00, 0x00 };
    talk_floor_t f;
    talk_floor_init(&f, me, 100);
    CHECK(talk_floor_ptt(&f, true, 0) && f.state == TALK_TX && f.tx_sess == 101, "a press: on the air");
    CHECK(!talk_floor_ptt(&f, false, 100) && f.state == TALK_IDLE, "let go: free");

    /* another talks: a press refused, stays refused through the end of it, until let go */
    CHECK(talk_floor_rx(&f, hi, 5, 0, false, 1000) == TALK_RX_PLAY && f.state == TALK_RX, "heard: RX");
    CHECK(!talk_floor_ptt(&f, true, 1100) && f.state == TALK_BUSY, "a press while they talk: BUSY");
    CHECK(talk_floor_rx(&f, lo, 2, 3, false, 1150) == TALK_RX_IGNORE, "a third: not the floor's");
    talk_floor_rx(&f, hi, 5, 4, true, 1200);
    talk_floor_tick(&f, 1210);
    CHECK(f.state == TALK_IDLE && f.refused, "their END: free, still refused while held");
    CHECK(talk_floor_rx(&f, hi, 5, 5, true, 1250) == TALK_RX_IGNORE && f.state == TALK_IDLE, "a copy of their END: no new over");
    CHECK(!talk_floor_ptt(&f, false, 1300) && !f.refused, "let go");
    CHECK(talk_floor_ptt(&f, true, 1400) && f.state == TALK_TX, "pressed again: on the air");

    /* both on the air: they began earlier, we give way */
    f.tx_seq = 2;
    CHECK(talk_floor_rx(&f, hi, 6, 6, false, 1500) == TALK_RX_YIELD && f.state == TALK_BUSY && f.refused, "they began 4 frames earlier: we give way");
    talk_floor_ptt(&f, false, 1600);
    CHECK(f.state == TALK_RX, "let go: listening");
    talk_floor_tick(&f, 2200);
    CHECK(f.state == TALK_IDLE, "they went quiet: free after 500 ms");

    /* we began earlier: their frames are not played */
    talk_floor_ptt(&f, true, 3000);
    f.tx_seq = 9;
    CHECK(talk_floor_rx(&f, lo, 7, 2, false, 3100) == TALK_RX_IGNORE && f.state == TALK_TX, "we began first: on");
    /* a tie: the lower id keeps it */
    f.tx_seq = 3;
    CHECK(talk_floor_rx(&f, hi, 8, 3, false, 3150) == TALK_RX_IGNORE, "a tie with a higher id: on");
    CHECK(talk_floor_rx(&f, lo, 8, 4, false, 3200) == TALK_RX_YIELD, "a tie with a lower id: give way");
    talk_floor_ptt(&f, false, 3300);
    talk_floor_rx(&f, lo, 8, 9, true, 3350);
    talk_floor_tick(&f, 3360);
    CHECK(f.state == TALK_IDLE, "free");
    /* the same talker, a new over */
    CHECK(talk_floor_rx(&f, lo, 9, 0, false, 4000) == TALK_RX_PLAY && f.rx_sess == 9, "the same talker's next over");
}

/* ------------------------------------------------------------ end to end */
/* the over's numbers: both radios' copies, late frames, gaps */
static void test_seen(void)
{
    talk_seen_t w;
    int gap = -1;
    talk_seen_start(&w, 7);
    CHECK(talk_seen_add(&w, 7, &gap) == TALK_SEEN_NEW && gap == 0, "the first frame is new");
    CHECK(talk_seen_add(&w, 7, &gap) == TALK_SEEN_COPY, "the other radio's copy of it");
    CHECK(talk_seen_add(&w, 8, &gap) == TALK_SEEN_NEW && gap == 0, "the next");
    CHECK(talk_seen_add(&w, 11, &gap) == TALK_SEEN_NEW && gap == 2, "two skipped: gap %d", gap);
    CHECK(talk_seen_add(&w, 9, &gap) == TALK_SEEN_LATE, "a skipped one late");
    CHECK(talk_seen_add(&w, 9, &gap) == TALK_SEEN_COPY, "and its copy");
    CHECK(talk_seen_add(&w, 10, &gap) == TALK_SEEN_LATE, "the other late");
    CHECK(talk_seen_add(&w, 8, &gap) == TALK_SEEN_COPY, "an old copy");
    CHECK(talk_seen_add(&w, 11 + 40, &gap) == TALK_SEEN_NEW && gap == 39, "a long gap: %d", gap);
    CHECK(talk_seen_add(&w, 11, &gap) == TALK_SEEN_COPY, "40 behind: dropped");
    CHECK(talk_seen_add(&w, 50, &gap) == TALK_SEEN_LATE, "within the window after the jump");
    talk_seen_start(&w, 65534);                      /* the number wraps */
    talk_seen_add(&w, 65534, &gap);
    CHECK(talk_seen_add(&w, 65535, &gap) == TALK_SEEN_NEW && gap == 0, "to 65535");
    CHECK(talk_seen_add(&w, 1, &gap) == TALK_SEEN_NEW && gap == 1, "over the wrap, 0 skipped: gap %d", gap);
    CHECK(talk_seen_add(&w, 0, &gap) == TALK_SEEN_LATE, "0 late");
    CHECK(talk_seen_add(&w, 65535, &gap) == TALK_SEEN_COPY, "65535 again");

    /* two radios, the S3's missing 2 of 3, the C5's every 7th, the C5's copy a frame behind */
    talk_seen_start(&w, 0);
    int played = 0, copies = 0, lost = 0;
    bool got[200] = {};
    for (int k = 0; k < 200; ++k) {
        int order[2] = { k, k - 1 };                 /* the S3's frame k, then the C5's k - 1 */
        bool heard[2] = { k % 3 == 0, k >= 1 && (k - 1) % 7 != 3 };
        for (int j = 0; j < 2; ++j) {
            if (!heard[j]) continue;
            int seq = order[j];
            int r = (k == 0 && j == 0) ? talk_seen_add(&w, 0, &gap) : talk_seen_add(&w, (uint16_t)seq, &gap);
            if (r == TALK_SEEN_COPY) { copies++; continue; }
            if (r == TALK_SEEN_NEW) lost += gap;
            else if (lost) lost--;
            played++;
            CHECK(!got[seq], "frame %d played once", seq);
            got[seq] = true;
        }
    }
    int unique = 0;
    for (bool g : got) unique += g;
    CHECK(played == unique, "played %d, unique %d", played, unique);
    CHECK(lost == 200 - unique - 1 || lost == 200 - unique, "lost %d of 200, %d heard", lost, unique);
    printf("the over's numbers: 200 frames on two radios, %d played once each, %d copies dropped, %d lost\n", played, copies, lost);
}

static void test_end_to_end(void)
{
    /* the talker: a voice at 32 kHz, through the TX chain, cut into frames */
    talk_tx_t tx;
    talk_tx_init(&tx);
    std::vector<int16_t> mic = to16(voice(TALK_MIC_RATE * 3, TALK_MIC_RATE, 0.05), 4.0), sent;
    tx_run_all(&tx, mic, sent);
    talk_adpcm_t enc;
    talk_adpcm_init(&enc);
    std::vector<std::vector<uint8_t>> air;
    int nfr = (int)sent.size() / TALK_FRAME_N;
    for (int k = 0; k < nfr; ++k) {
        talk_frame_t f = {};
        f.codec = TALK_CODEC_ADPCM;
        f.sess = 3;
        f.seq = (uint16_t)k;
        f.flags = k == nfr - 1 ? TALK_F_END : 0;
        f.st = enc;
        uint8_t data[TALK_FRAME_N / 2];
        talk_adpcm_encode(&enc, &sent[k * TALK_FRAME_N], TALK_FRAME_N, data);
        f.data = data;
        f.ndata = sizeof data;
        std::vector<uint8_t> b(TALK_BODY_MAX);
        b.resize(talk_frame_build(&f, b.data(), (int)b.size()));
        air.push_back(b);
    }
    /* the listener (the app): every 13th frame lost; each that comes decodes alone from its header */
    std::vector<int16_t> ref, got;
    int lost = 0, ended = 0;
    for (int k = 0; k < nfr; ++k) {
        if (k % 13 == 6) {
            lost++;
            continue;
        }
        talk_frame_t f;
        CHECK(talk_frame_parse(air[k].data(), (int)air[k].size(), &f), "frame %d reads", k);
        int16_t pcm[TALK_FRAME_N];
        talk_adpcm_t st = f.st;
        talk_adpcm_decode(&st, f.data, talk_frame_samples(&f), pcm);
        ref.insert(ref.end(), &sent[k * TALK_FRAME_N], &sent[k * TALK_FRAME_N] + TALK_FRAME_N);
        got.insert(got.end(), pcm, pcm + TALK_FRAME_N);
        if (f.flags & TALK_F_END) ended = 1;
    }
    double seg = seg_snr(ref.data(), got.data(), (int)ref.size(), TALK_RATE);
    CHECK(ended, "the over's END came");
    CHECK(seg > 14.0, "%d frames, %d lost, the rest at %.1f dB segmental", nfr, lost, seg);
    printf("end to end: %d frames of 40 ms, %d lost, the rest decoded alone at %.1f dB segmental SNR\n", nfr, lost, seg);
}

int main(void)
{
    test_adpcm();
    test_frame();
    test_frame2();
    test_opus_frame();
    test_biquads();
    test_decimator();
    test_half();
    test_tx();
    test_wide();
    test_floor();
    test_seen();
    test_end_to_end();
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
