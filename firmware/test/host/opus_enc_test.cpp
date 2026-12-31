/*
 * opus_enc_test - Opus's encoder as the Recon has it (lib/opus_enc), read back by the Recon's own decoder
 * (lib/opus_dec). Two builds of it: in single precision, as the board's; and in doubles and set for as many lost
 * packets as the apps are, which makes the apps' own packets.
 *
 *   the apps'  (doubles) 4 s of a made-up talker: byte for byte what the app's encoder made of them (opus_voice)
 *   sound      (floats, as all that follows) that voice through it and back at each complexity: close to what was said,
 *              and its s there, up to 8 kHz, from the first packet on
 *   lost       one packet in seven never comes: made from the one after it, closer to what was said than the decoder's
 *              stand-in
 *   size       a packet is never over 160 bytes, nor without one: noise, clipped and loud, a square wave, clicks,
 *              silence, at each complexity, and each of them a frame for the decoder
 *   changes    another complexity each packet; two voices at a time, each in its own memory; a voice after another in
 *              the same: as alone
 *   memory     its own block, to the byte (the sanitizer looks)
 */
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <random>
#include <vector>

#include "opus_dec.h"
#include "opus_enc.h"
#include "opus_voice/packets.h"
#include "opus_voice/talker.h"

static int g_pass, g_fail;
#define CHECK(c, ...)                                             \
    do {                                                          \
        if (c) {                                                  \
            ++g_pass;                                             \
        } else {                                                  \
            ++g_fail;                                             \
            if (g_fail <= 40) {                                   \
                printf("FAIL %s:%d %s: ", __FILE__, __LINE__, #c); \
                printf(__VA_ARGS__);                              \
                printf("\n");                                     \
            }                                                     \
        }                                                         \
    } while (0)

enum { N = OPUS_ENC_N };
typedef std::vector<uint8_t> packet;
typedef std::vector<int16_t> sound;

/* The encoder in a block of memory no byte too long, full of what was there before. */
struct Coder {
    std::unique_ptr<uint8_t, void (*)(void *)> mem;
    Coder() : mem((uint8_t *)malloc(opus_enc_size()), free)
    {
        memset(mem.get(), 0xA5, opus_enc_size());
        opus_enc_start(mem.get());
    }
    packet run(const int16_t *pcm, int complexity)
    {
        packet p(OPUS_ENC_BYTES);
        const int n = opus_enc_run(mem.get(), pcm, p.data(), complexity);
        CHECK(n > 0 && n <= OPUS_ENC_BYTES, "a packet of %d", n);
        p.resize((size_t)std::max(n, 0));
        return p;
    }
    std::vector<packet> all(const sound &s, int complexity)
    {
        std::vector<packet> v;
        for (size_t k = 0; k + N <= s.size(); k += N) v.push_back(run(&s[k], complexity));
        return v;
    }
};

/* What the Recon's decoder makes of them; lost: 0 none, else of every so many one, from the packet after it (fec), or
 * made up. */
static sound heard(const std::vector<packet> &v, int lost = 0, bool fec = true)
{
    std::vector<uint8_t> mem(opus_dec_size());
    opus_dec_start(mem.data());
    sound s(v.size() * N);
    for (size_t k = 0; k < v.size(); ++k) {
        const bool gone = lost && k % (size_t)lost == (size_t)lost / 2, next = gone && fec && k + 1 < v.size();
        const packet &p = next ? v[k + 1] : v[k];
        const int n = opus_dec_run(mem.data(), gone && !next ? nullptr : p.data(), gone && !next ? 0 : (int)p.size(), &s[k * N], N, next);
        CHECK(n == N, "packet %zu: %d samples", k, n);
    }
    return s;
}

/* How far b is behind a. */
static int behind(const sound &a, const sound &b)
{
    int best = 0;
    double most = -1e30;
    for (int d = 0; d < 400; ++d) {
        double c = 0;
        for (size_t i = 8000; i < 40000; ++i) c += (double)a[i] * b[i + (size_t)d];
        if (c > most) most = c, best = d;
    }
    return best;
}
/* dB of b's error against a, 20 ms at a time where a says something, d samples behind; only: of every so many packets
 * the one that was lost. */
static double close_to(const sound &a, const sound &b, int d, int only = 0)
{
    double sum = 0;
    int n = 0;
    for (size_t o = 0; o + 320 + (size_t)d <= b.size(); o += 320) {
        if (only && (o + (size_t)d) / N % (size_t)only != (size_t)only / 2) continue;
        double s = 0, e = 0;
        for (size_t i = o; i < o + 320; ++i) {
            const double x = a[i], y = b[i + (size_t)d];
            s += x * x, e += (x - y) * (x - y);
        }
        if (s < 320 * 100.0 * 100.0) continue;
        sum += std::min(std::max(10 * log10(s / (e + 1)), -10.0), 35.0), ++n;
    }
    return n ? sum / n : -99;
}
/* What of it is over 4.5 kHz (dB of full scale), from one packet on. */
static double up_there(const sound &a, size_t from, size_t to)
{
    double z[4] = { 0, 0, 0, 0 }, s = 0;
    const double w = tan(M_PI * 4500 / 16000), k = 1 / (1 + w * M_SQRT2 + w * w), a1 = 2 * (w * w - 1) * k, a2 = (1 - w * M_SQRT2 + w * w) * k;
    for (size_t i = from; i < to; ++i) {
        double x = a[i];
        for (int q = 0; q < 4; q += 2) {                                         /* (twice: 24 dB an octave) */
            const double y = k * x + z[q];
            z[q] = -2 * k * x - a1 * y + z[q + 1], z[q + 1] = k * x - a2 * y;
            x = y;
        }
        s += x * x;
    }
    return 10 * log10(s / (double)(to - from) / (32768.0 * 32768.0) + 1e-12);
}

static int at_64(char c)
{
    static const char k[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const char *p = strchr(k, c);
    return c && p ? (int)(p - k) : -1;
}
static packet read_64(const char *s)
{
    packet b;
    uint32_t v = 0;
    int bits = 0;
    for (; *s && *s != '='; ++s) {
        v = v << 6 | (uint32_t)at_64(*s), bits += 6;
        if (bits >= 8) b.push_back((uint8_t)(v >> (bits -= 8)));
    }
    return b;
}

int main(int argc, char **argv)
{
    const bool app = argc > 1 && !strcmp(argv[1], "app");
    sound said(100 * N);
    talker(said.data(), (int)said.size());

    if (app) {                                                                   /* (the build in doubles) */
        const std::vector<packet> v = Coder().all(said, 6);
        int same = 0;
        for (size_t k = 0; k < v.size(); ++k) {
            const packet theirs = read_64(k_opusVoice[100 + k]);
            same += v[k] == theirs;
            CHECK(v[k] == theirs, "packet %zu: %zu bytes, the app's %zu", k, v[k].size(), theirs.size());
        }
        printf("%d of %zu packets are the app's, byte for byte; %d of %d checks passed\n", same, v.size(), g_pass, g_pass + g_fail);
        return g_fail != 0;
    }

    /* its sound */
    double far = 0, last = -99;
    size_t most = 0, bytes = 0;
    const int lag = behind(said, heard(Coder().all(said, 4)));
    for (int c = 0; c <= 10; ++c) {
        const auto t0 = std::chrono::steady_clock::now();
        const std::vector<packet> v = Coder().all(said, c);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / (double)v.size();
        const sound h = heard(v);
        const double is = close_to(said, h, lag), up = up_there(h, 0, h.size()) - up_there(said, 0, said.size());
        size_t sum = 0, top = 0;
        for (const packet &p : v) {
            sum += p.size(), top = std::max(top, p.size());
            CHECK(p[0] == 0x50, "one frame of 40 ms, 8 kHz of band: %02x", p[0]);
        }
        CHECK(is > (c ? 8.5 : 8.0), "complexity %d: %.1f dB", c, is);
        CHECK(up > -4.0 && up < 1.0, "complexity %d: over 4.5 kHz %+.1f dB", c, up);
        if (c == 4 || c == 8) CHECK(is > last - 0.1, "complexity %d is no better: %.1f dB after %.1f", c, is, last);
        if (c == 1 || c == 4 || c == 8) last = is;
        if (c == OPUS_ENC_COMPLEXITY) far = is, bytes = sum, most = top;
        printf("complexity %2d: %5.2f dB from what was said, over 4.5 kHz %+.2f dB, %.1f bytes a packet, %zu at most, %.3f ms each here\n", c, is, up,
               (double)sum / (double)v.size(), top, ms);
    }

    /* one in seven lost */
    for (int c : { OPUS_ENC_COMPLEXITY, 6 }) {
        const std::vector<packet> v = Coder().all(said, c);
        const sound again = heard(v, 7), made = heard(v, 7, false);
        const double a = close_to(said, again, lag, 7), b = close_to(said, made, lag, 7), rest = close_to(said, again, lag);
        CHECK(a > b + 2.5 && a > 4.0, "the lost ones: %.1f dB, the stand-ins %.1f", a, b);
        CHECK(rest > far - 2.5, "all of it %.1f dB, with none lost %.1f", rest, far);
        printf("one in 7 lost, complexity %d: those %.1f dB from what was said (a stand-in %.1f), all of it %.1f\n", c, a, b, rest);
    }

    /* the size of it, and that each can be read */
    std::mt19937 r(7);
    std::vector<std::pair<const char *, sound>> loud;
    auto add = [&](const char *name, auto f) {
        sound s(40 * N);
        for (size_t i = 0; i < s.size(); ++i) s[i] = (int16_t)std::max(-32768.0, std::min(32767.0, (double)f(i)));
        loud.push_back({ name, s });
    };
    std::normal_distribution<double> g;
    add("noise", [&](size_t) { return 9000 * g(r); });
    add("noise, clipped", [&](size_t) { return 60000 * g(r); });
    add("every sample an end of the scale", [&](size_t) { return r() & 1 ? 32767 : -32768; });
    add("a square wave", [&](size_t i) { return i / 37 % 2 ? 32767 : -32768; });
    add("clicks", [&](size_t i) { return i % 211 ? 0 : 32767; });
    add("loud, then nothing", [&](size_t i) { return i / 1000 % 2 ? 0 : 30000 * g(r); });
    add("one level", [&](size_t) { return 32767; });
    add("a hair of noise", [&](size_t) { return 1.2 * g(r); });
    add("silence", [&](size_t) { return 0; });
    for (auto &l : loud) {
        size_t top = 0;
        for (int c = 0; c <= 10; ++c) {
            const std::vector<packet> v = Coder().all(l.second, c);
            for (const packet &p : v) top = std::max(top, p.size());
            heard(v);
        }
        CHECK(top <= OPUS_ENC_BYTES, "%s: %zu bytes", l.first, top);
        printf("%s: %zu bytes at most\n", l.first, top);
    }

    /* complexities mixed, as a voice has them when the board is behind */
    {
        Coder c;
        std::vector<packet> v;
        for (size_t k = 0; k < 100; ++k) v.push_back(c.run(&said[k * N], (int)(r() % 11)));
        const double is = close_to(said, heard(v), lag);
        CHECK(is > 8.0, "mixed: %.1f dB", is);
        v.clear();
        Coder q;
        for (size_t k = 0; k < 100; ++k) v.push_back(q.run(&said[k * N], k / 3 % 2 ? 0 : OPUS_ENC_COMPLEXITY));
        const double qu = close_to(said, heard(v), lag);
        CHECK(qu > far - 0.5, "three quick ones, three others: %.1f dB", qu);
        printf("another complexity each packet %.1f dB, three quick ones and three others %.1f\n", is, qu);
    }
    /* two at a time, and one after another */
    {
        sound other(said.rbegin(), said.rend());
        Coder a, b;
        const std::vector<packet> one = Coder().all(said, 1), two = Coder().all(other, 4);
        bool same = true;
        for (size_t k = 0; k < 100; ++k) {
            const packet x = a.run(&said[k * N], 1), y = b.run(&other[k * N], 4);
            same = same && x == one[k] && y == two[k];
        }
        CHECK(same, "one voice is in the other's");
        opus_enc_start(a.mem.get());
        CHECK(a.all(other, 4) == two, "the voice before is in this one");
    }

    printf("%zu bytes of memory; %.1f dB and %.1f bytes a packet (%zu at most) at complexity %d; %d of %d checks passed\n", opus_enc_size(), far,
           (double)bytes / 100, most, OPUS_ENC_COMPLEXITY, g_pass, g_pass + g_fail);
    return g_fail != 0;
}
