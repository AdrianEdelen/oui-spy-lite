/* The made-up talker of opus_voice/packets.h, 16 kHz: vowels whose pitch falls, an s now and then, 10 ms from one into
 * the next, a rest at the end of every half a second; about -21 dBFS, as the app's leveller leaves a voice. Its noise is
 * its own (no library's), so that it says the same everywhere. */
#pragma once
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define TALKER_HZ 16000
static uint32_t talker_rnd(uint32_t *s) { return (*s = *s * 1664525u + 1013904223u) >> 8; }

/* n samples, full scale 32768 */
static void talker(int16_t *pcm, int n)
{
    static const double F[6][4] = { { 730, 1090, 2440, 3500 }, { 530, 1840, 2480, 3600 }, { 270, 2290, 3010, 3700 }, { 570, 840, 2410, 3400 }, { 300, 870, 2240, 3300 }, { 660, 1720, 2410, 3500 } };
    const double pi = 3.14159265358979;
    const int edge = 160, beat = 8000;
    double *x = (double *)calloc((size_t)(n + 2 * beat), sizeof *x), *s = (double *)malloc((size_t)(beat + edge) * sizeof *s);
    uint32_t r = 12;
    for (int at = 0; at < n;) {
        const int rest = at / beat * beat + beat - 2080 - at, kind = rest < 800 ? 8 : (int)(talker_rnd(&r) % 8);
        int len = kind == 8 ? at / beat * beat + beat - at : 1400 + (int)(talker_rnd(&r) % 1800);
        if (kind != 8 && len > rest) len = rest;
        double ph = 0, lp = 0, y[4][2], last = 0, hz = 105 + talker_rnd(&r) % 110, e = 0;
        memset(y, 0, sizeof y);
        for (int i = 0; i < len + edge; ++i) {
            double v = (double)(talker_rnd(&r) % 65536) / 32768 - 1;
            if (kind == 6 || kind == 7) {                                    /* (an s: over 4 kHz) */
                const double w = v;
                v = w - 1.2 * last + 0.5 * lp;
                lp = last, last = w;
            } else if (kind < 6) {
                ph += hz / TALKER_HZ, hz *= 0.99998;
                v *= 0.01;
                if (ph >= 1) ph -= 1, v += 1;
                v = lp += 0.35 * (v - lp);
                for (int k = 0; k < 4; ++k) {
                    const double q = exp(-pi * (60 + 30 * k) / TALKER_HZ), c = 2 * q * cos(2 * pi * F[kind][k] / TALKER_HZ), u = v + c * y[k][0] - q * q * y[k][1];
                    y[k][1] = y[k][0], v = y[k][0] = u;
                }
            }
            s[i] = v;
            e += v * v;
        }
        const double g = (kind == 8 ? 0.0012 : kind >= 6 ? 0.05 : 0.1) / sqrt(e / (len + edge));
        for (int i = 0; i < len + edge && at + i < n; ++i) {
            double w = (i + 1.0) / edge, z = (double)(len + edge - i) / edge;
            w = w < z ? w : z;
            x[at + i] += s[i] * g * (w < 1 ? w : 1);
        }
        at += len;
    }
    for (int i = 0; i < n; ++i) {
        const double v = x[i] > 0.8 ? 0.8 : x[i] < -0.8 ? -0.8 : x[i];
        pcm[i] = (int16_t)lrint(v * 32767);
    }
    free(x), free(s);
}
