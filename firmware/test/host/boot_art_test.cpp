// boot_art_test.cpp - the boot clip (lib/recon_shell/src/boot_art_data.h, tools/make_boot_art.py): every frame a whole
// baseline JPEG of the panel's size, 4:2:0, 8-bit quantizer tables, Huffman tables 0 and 1, no restart interval,
// byte-stuffed data up to its EOI, the frames back to back, in order. (Also within what the S3's ROM decoder takes,
// TJpgDec R0.01b, which played it once: no segment over 512 bytes, its work area within BOOT_ART_POOL.)
// And its decoder (clip_jpg.h): every pixel of every frame against a slow, exact one here, frames cut short and with
// bytes wrong in them.
//
//   test/host/run_tests.sh
#include "boot_art_data.h"
#include "clip_jpg.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <span>
#include <vector>

static int checks, fails;
#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        ++checks;                                                          \
        if (!(cond)) {                                                     \
            ++fails;                                                       \
            printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond);         \
            printf(__VA_ARGS__);                                           \
            printf("\n");                                                  \
        }                                                                  \
    } while (0)

static unsigned be16(const uint8_t *p) { return (unsigned)p[0] << 8 | p[1]; }
static unsigned align4(unsigned n) { return (n + 3) & ~3u; }

/* One frame: the work area it needs, 0 if the decoder would refuse it. */
static unsigned frame(int f, const uint8_t *j, unsigned n)
{
    CHECK(n > 4 && j[0] == 0xFF && j[1] == 0xD8, "frame %d: no SOI", f);
    CHECK(n > 4 && j[n - 2] == 0xFF && j[n - 1] == 0xD9, "frame %d: does not end in EOI", f);
    unsigned need = align4(512), i = 2, ny = 0;
    for (;;) {
        if (i + 4 > n || j[i] != 0xFF) { CHECK(0, "frame %d: no marker at %u", f, i); return 0; }
        unsigned m = j[i + 1], len = be16(j + i + 2) - 2;
        const uint8_t *s = j + i + 4;
        if (i + 4 + len > n) { CHECK(0, "frame %d: segment %02X runs past the end", f, m); return 0; }
        if (m == 0xC0 || m == 0xC4 || m == 0xDB || m == 0xDA)
            CHECK(len <= 512, "frame %d: segment %02X is %u bytes", f, m, len);
        if (m == 0xC0) {
            CHECK(be16(s + 3) == BOOT_ART_W && be16(s + 1) == BOOT_ART_H, "frame %d: %ux%u", f, be16(s + 3), be16(s + 1));
            CHECK(s[5] == 3, "frame %d: %u components", f, s[5]);
            CHECK(s[7] == 0x22 && s[10] == 0x11 && s[13] == 0x11, "frame %d: not 4:2:0", f);
            CHECK(s[8] <= 3 && s[11] <= 3 && s[14] <= 3, "frame %d: a quantizer table id over 3", f);
            ny = 4;
        } else if ((m >= 0xC1 && m <= 0xCF) && m != 0xC4 && m != 0xC8 && m != 0xCC) {
            CHECK(0, "frame %d: SOF%u, not baseline", f, m - 0xC0);
            return 0;
        } else if (m == 0xDD) {
            CHECK(0, "frame %d: a restart interval", f);
            return 0;
        } else if (m == 0xDB) {
            CHECK(len % 65 == 0, "frame %d: a quantizer table that is not 8-bit", f);
            for (unsigned t = 0; t + 65 <= len; t += 65) {
                CHECK(!(s[t] & 0xF0), "frame %d: a 16-bit quantizer table", f);
                need += 64 * 4;
            }
        } else if (m == 0xC4) {
            for (unsigned p = 0; p + 17 <= len;) {
                CHECK(!(s[p] & 0xEE), "frame %d: Huffman table %02X", f, s[p]);
                unsigned k = 0;
                for (int b = 1; b <= 16; ++b) k += s[p + b];
                need += align4(16) + align4(2 * k) + align4(k);
                p += 17 + k;
            }
        } else if (m == 0xDA) {
            CHECK(ny, "frame %d: SOS before SOF0", f);
            CHECK(s[0] == 3 && s[2] == 0x00 && s[4] == 0x11 && s[6] == 0x11, "frame %d: scan tables", f);
            need += align4(ny * 64 * 2 + 64 > 256 ? ny * 64 * 2 + 64 : 256) + align4((ny + 2) * 64);
            /* the data to EOI: every FF stuffed (FF 00) */
            unsigned d = i + 4 + len, bad = 0;
            for (; d + 2 < n; ++d)
                if (j[d] == 0xFF && j[d + 1] != 0x00) ++bad;
            CHECK(!bad, "frame %d: %u markers inside the scan", f, bad);
            return need;
        }
        i += 4 + len;
    }
}

/* ------------------------------------------------------------------ the decoder */

/* The same JPEG as the standard has it, bit by bit and in doubles: r, g, b of each pixel (a colour to every four). */
struct Exact {
    const uint8_t *j;
    unsigned n, at = 2, bit = 0;
    uint8_t q[4][64] = {}, count[4][17] = {}, sym[4][256] = {};
    double cosines[8][8];
    std::vector<double> rgb = std::vector<double>(BOOT_ART_W * BOOT_ART_H * 3);

    Exact(const uint8_t *j, unsigned n) : j(j), n(n)
    {
        for (int x = 0; x < 8; ++x)
            for (int u = 0; u < 8; ++u) cosines[x][u] = cos((2 * x + 1) * u * M_PI / 16) * (u ? 0.5 : sqrt(0.125));
    }
    int one()
    {
        const int v = j[at] >> (7 - bit) & 1;
        if (++bit == 8) bit = 0, at += j[at] == 0xff ? 2 : 1;
        return v;
    }
    int bits(int k) { int v = 0; while (k--) v = v * 2 + one(); return v; }
    int number(int k) { const int v = bits(k); return k && v < 1 << (k - 1) ? v - (1 << k) + 1 : v; }
    int symbol(int t)
    {
        int code = 0, first = 0, i = 0;
        for (int len = 1; len <= 16; ++len) {
            code = code * 2 + one();
            if (code - first < count[t][len]) return sym[t][i + code - first];
            i += count[t][len], first = (first + count[t][len]) * 2;
        }
        return 0;
    }
    void block(int t, const uint8_t *q, int *dc, double *o)
    {
        static const uint8_t zig[64] = {
            0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6, 7, 14, 21, 28,
            35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
        };
        double d[64] = {}, w[64];
        *dc += number(symbol(t));
        d[0] = *dc * q[0];
        for (int k = 1; k < 64; ++k) {
            const int s = symbol(2 + t);
            if (!s) break;
            k += s >> 4;
            if (s & 15) d[zig[k]] = number(s & 15) * q[k];
        }
        for (int y = 0; y < 8; ++y)
            for (int u = 0; u < 8; ++u) { w[y * 8 + u] = 0; for (int v = 0; v < 8; ++v) w[y * 8 + u] += d[v * 8 + u] * cosines[y][v]; }
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 8; ++x) {
                double p = 128;
                for (int u = 0; u < 8; ++u) p += w[y * 8 + u] * cosines[x][u];
                o[y * 8 + x] = p < 0 ? 0 : p > 255 ? 255 : p;
            }
    }
    void run()
    {
        for (;;) {
            const unsigned m = j[at + 1], len = be16(j + at + 2);
            const uint8_t *s = j + at + 4, *end = j + at + 2 + len;
            at += 2 + len;
            if (m == 0xDB) for (; s < end; s += 65) memcpy(q[s[0]], s + 1, 64);
            if (m == 0xC4)
                while (s < end) {
                    const int t = (s[0] >> 4) * 2 + (s[0] & 15);
                    int k = 0;
                    for (int l = 1; l <= 16; ++l) k += count[t][l] = s[l];
                    memcpy(sym[t], s + 17, (size_t)k);
                    s += 17 + k;
                }
            if (m == 0xDA) break;
        }
        int dc[3] = {};
        for (int top = 0; top < BOOT_ART_H; top += 16)
            for (int left = 0; left < BOOT_ART_W; left += 16) {
                double y[4][64], c[2][64];
                for (int k = 0; k < 4; ++k) block(0, q[0], &dc[0], y[k]);
                for (int k = 0; k < 2; ++k) block(1, q[1], &dc[1 + k], c[k]);
                for (int r = 0; r < 16 && top + r < BOOT_ART_H; ++r)
                    for (int x = 0; x < 16; ++x) {
                        const double l = y[r / 8 * 2 + x / 8][(r & 7) * 8 + (x & 7)];
                        const double b = c[0][r / 2 * 8 + x / 2] - 128, v = c[1][r / 2 * 8 + x / 2] - 128;
                        const double to[3] = { l + 1.402 * v, l - 0.344136 * b - 0.714136 * v, l + 1.772 * b };
                        for (int k = 0; k < 3; ++k) rgb[(size_t)(((top + r) * BOOT_ART_W + left + x) * 3 + k)] = to[k] < 0 ? 0 : to[k] > 255 ? 255 : to[k];
                    }
            }
    }
};

static double decoder()
{
    static clip_jpg_t w;                                /* (the board's is not cleared either) */
    memset(&w, 0xa5, sizeof w);
    alignas(16) static uint16_t picture[BOOT_ART_W * BOOT_ART_H];
    const std::span<uint16_t> out(picture);
    double worst = 0;
    for (int f = 0; f < BOOT_ART_FRAMES; ++f) {
        const unsigned a = k_boot_art_at[f], n = k_boot_art_at[f + 1] - a;
        const std::vector<uint8_t> jpg(k_boot_art_jpg + a, k_boot_art_jpg + a + n);      /* (nothing is read past its end) */
        CHECK(clip_jpg(&w, jpg.data(), n, out.data(), BOOT_ART_W, BOOT_ART_H), "frame %d does not decode", f);
        Exact e(jpg.data(), n);
        e.run();
        double most = 0;
        for (size_t i = 0; i < out.size(); ++i) {
            const unsigned c = (unsigned)(out[i] << 8 | out[i] >> 8) & 0xffff;
            const double got[3] = { (double)(c >> 11 << 3), (double)((c >> 5 & 63) << 2), (double)((c & 31) << 3) };
            for (int k = 0; k < 3; ++k) {               /* how far the exact one lies outside what this pixel stands for */
                const double v = e.rgb[i * 3 + (size_t)k], wide = k == 1 ? 4 : 8;
                const double off = v < got[k] ? got[k] - v : v > got[k] + wide ? v - got[k] - wide : 0;
                if (off > most) most = off;
            }
        }
        CHECK(most < 2.5, "frame %d: %.2f of 255 off", f, most);
        if (most > worst) worst = most;
    }
    CHECK(!clip_jpg_wrong(), "%ld numbers of the clip's outgrow their 16 bits, or addresses are none of 16's", clip_jpg_wrong());
    /* not whole, or wrong: it says so or decodes something, reads nothing outside the frame, writes nothing outside the picture */
    srand(1);
    for (int i = 0; i < 3000; ++i) {
        const int f = rand() % BOOT_ART_FRAMES;
        const unsigned a = k_boot_art_at[f], n = k_boot_art_at[f + 1] - a;
        std::vector<uint8_t> jpg(k_boot_art_jpg + a, k_boot_art_jpg + a + n);
        if (i % 3 == 0) jpg.resize((size_t)(rand() % (int)n));
        else for (int k = rand() % 6; k >= 0; --k) jpg[(size_t)(rand() % (i % 3 == 1 ? 700 : (int)n))] = (uint8_t)rand();
        jpg.shrink_to_fit();
        const bool ok = clip_jpg(&w, jpg.data(), (uint32_t)jpg.size(), out.data(), BOOT_ART_W, BOOT_ART_H);
        if (i % 3 == 0 && jpg.size() < 600) CHECK(!ok, "%u bytes of frame %d decode", (unsigned)jpg.size(), f);
    }
    return worst;
}

int main()
{
    CHECK(BOOT_ART_FRAMES > 0 && BOOT_ART_FPS > 0, "no frames");
    double secs = (double)BOOT_ART_FRAMES / BOOT_ART_FPS;
    CHECK(secs >= 1 && secs <= 6, "the clip is %.2f s", secs);
    CHECK(k_boot_art_at[0] == 0, "the first frame does not start the data");
    CHECK(k_boot_art_at[BOOT_ART_FRAMES] <= sizeof(k_boot_art_words), "the frames run past the data");
    CHECK(sizeof(k_boot_art_words) - k_boot_art_at[BOOT_ART_FRAMES] < 4, "data after the last frame");
    unsigned most = 0;
    for (int f = 0; f < BOOT_ART_FRAMES; ++f) {
        unsigned a = k_boot_art_at[f], b = k_boot_art_at[f + 1];
        CHECK(b > a, "frame %d is empty", f);
        if (b <= a) continue;
        unsigned need = frame(f, k_boot_art_jpg + a, b - a);
        if (need > most) most = need;
        /* the NeoPixels' colour: at full value (the display scales it to its LED level) */
        const uint8_t *c = k_boot_led[f];
        int top = c[0] > c[1] ? (c[0] > c[2] ? c[0] : c[2]) : (c[1] > c[2] ? c[1] : c[2]);
        CHECK(top == 255, "frame %d: LED colour %u,%u,%u is not at full value", f, c[0], c[1], c[2]);
    }
    CHECK(most && most <= BOOT_ART_POOL, "a frame needs %u bytes of work area, over %u", most, BOOT_ART_POOL);
    const double off = decoder();
    printf("%d checks, %d failed: %d frames, %.2f s, %u KB, decoded within %.1f of 255, the work area %u bytes\n", checks, fails,
           BOOT_ART_FRAMES, secs, (unsigned)(k_boot_art_at[BOOT_ART_FRAMES] / 1024), off, (unsigned)sizeof(clip_jpg_t));
    return fails ? 1 : 0;
}
