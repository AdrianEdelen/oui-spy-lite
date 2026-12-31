/* clip_jpg.c - the boot clip's frames, decoded (clip_jpg.h). */
#include "clip_jpg.h"

#include <string.h>

#include "s3_vec.h"

#define LOOK CLIP_JPG_LOOK
#define ALIGNED __attribute__((aligned(16)))

/* v: the next n bits, from the top down; none: bytes there were not. */
typedef struct { const uint8_t *p, *end; uint32_t v; int n, none; } bits_t;

static inline void fill(bits_t *b)                      /* 25 bits at least; zeros after the end */
{
    while (b->n <= 24) {
        uint32_t c = 0;
        if (b->p < b->end) {
            c = *b->p++;
            if (c == 0xff) {
                if (b->p < b->end && *b->p == 0) ++b->p;        /* (an FF of the data is followed by 00) */
                else b->p = b->end, c = 0, ++b->none;           /* a marker: the data is over */
            }
        } else ++b->none;
        b->v |= c << (24 - b->n);
        b->n += 8;
    }
}

static inline void drop(bits_t *b, int n) { b->v <<= n; b->n -= n; }

/* The n bits (1 .. 11) that follow a code, as the number they stand for. */
static inline int number(bits_t *b, int n)
{
    const int v = (int)(b->v >> (32 - n));
    drop(b, n);
    return v < 1 << (n - 1) ? v - (1 << n) + 1 : v;
}

/* The next code's symbol; -1: there is no such code. (16 bits at least in b.) */
static inline int symbol(const clip_jpg_t *j, int t, bits_t *b)
{
    const unsigned e = j->look[t][b->v >> (32 - LOOK)];
    if (e) {
        drop(b, (int)(e & 15));
        return (int)(e >> 4);
    }
    const uint32_t code = b->v >> 16;
    int n = LOOK + 1;
    while (n <= 16 && code >= j->past[t][n]) ++n;
    if (n > 16) return -1;
    const int i = (int)(code >> (16 - n)) + j->at[t][n];
    drop(b, n);
    return i >= 0 && i < 256 ? j->sym[t][i] : -1;
}

/* One Huffman table: how many codes of each length 1 .. 16, then their symbols. */
static bool codes(clip_jpg_t *j, int t, const uint8_t *count, const uint8_t *sym, int n)
{
    uint32_t code = 0;
    int k = 0;
    memset(j->look[t], 0, sizeof j->look[t]);
    memset(j->sym[t], 0, sizeof j->sym[t]);
    memcpy(j->sym[t], sym, (size_t)n);
    for (int len = 1; len <= 16; ++len, code <<= 1) {
        j->at[t][len] = k - (int)code;
        for (int i = 0; i < count[len - 1]; ++i, ++k, ++code) {
            if (code >> len) return false;                      /* more codes than there are */
            if (len > LOOK) continue;
            const int wide = 1 << (LOOK - len), from = (int)code << (LOOK - len);
            for (int w = 0; w < wide; ++w) j->look[t][from + w] = (uint16_t)(sym[k] << 4 | len);
        }
        j->past[t][len] = code << (16 - len);
    }
    if (t < 2) return true;
    for (int i = 0; i < 1 << LOOK; ++i) {
        const int e = j->look[t][i], len = e & 15, bits = e >> 4 & 15, zeros = e >> 8;
        int16_t to = 0;
        if (e && bits && len + bits <= LOOK) {
            const int v = i >> (LOOK - len - bits) & ((1 << bits) - 1);
            const int num = v < 1 << (bits - 1) ? v - (1 << bits) + 1 : v;          /* (-127 .. 127: 7 bits at most) */
            if (bits < 8) to = (int16_t)(num * 256 + zeros * 16 + len + bits);
        }
        j->quick[t - 2][i] = to;
    }
    return true;
}

/* ---------------------------------------------------------------- cosines
 * Eight rows of eight, all eight columns at once, the rows transposed and that again (Arai, Agui and Nakajima's way, five
 * multiplications a column: what is left of the cosines is in the quantizers already, k_scale). A block's numbers come
 * turned, a column after the other (k_place), so that they end up as they are read. In 8ths, so a level is 64. */
#define LEVEL  64                           /* one level of light */
#define ZERO   16384                        /* ... the darkest: the lightest, 255, ends where 16 bits do */

static const int16_t k_cos[4] = { 11585, 15137, 8867, 21407 };      /* 1.4142, 1.8478, 1.0824, 2.6131 in 8192ths */
#define MIDDLE (ZERO + 128 * LEVEL + LEVEL / 2)         /* (the half: cut off after it, it is rounded) */
static const int16_t k_to[8] = { MIDDLE, ZERO, MIDDLE, ZERO, MIDDLE, ZERO, MIDDLE, ZERO };

/* From the rows at d: the even ones' four sums, put by at t; the odd ones' in q1, q2, q4 and q0: rows 0 and 7, 1 and 6, 2
 * and 5 are a sum and the difference of such two, 4 and 3 likewise. */
#define COSINES                                                                                       \
    LOAD(q0, d, 64) LOAD(q1, d, -32) LOAD(q2, d, 64) LOAD(q3, d, -80)              /* rows 0 4 2 6 */ \
    ADD(q4, q0, q1) SUB(q5, q0, q1) ADD(q6, q2, q3) SUB(q7, q2, q3)                                   \
    SPREAD(q0, k, 0) BY(13) MUL(q7, q7, q0) SUB(q7, q7, q6)                                           \
    ADD(q0, q4, q6) SUB(q1, q4, q6) ADD(q2, q5, q7) SUB(q3, q5, q7)                                   \
    STORE(q0, t, 16) STORE(q2, t, 16) STORE(q3, t, 16) STORE(q1, t, -48)                              \
    LOAD(q4, d, 96) LOAD(q7, d, -32) LOAD(q6, d, -32) LOAD(q5, d, -48)             /* rows 1 7 5 3 */ \
    ADD(q3, q6, q5) SUB(q2, q6, q5) ADD(q1, q4, q7) SUB(q0, q4, q7)                                   \
    SUB(q6, q1, q3) ADD(q1, q1, q3)                                                                   \
    SPREAD(q7, k, 2) MUL(q6, q6, q7)                                                                  \
    ADD(q4, q2, q0) SPREAD(q7, k, 2) MUL(q4, q4, q7)                                                  \
    SPREAD(q7, k, 2) MUL(q0, q0, q7) SUB(q0, q0, q4)                                                  \
    SPREAD(q7, k, 0) MUL(q2, q2, q7) SUB(q2, q4, q2)                                                  \
    SUB(q2, q2, q1) SUB(q4, q6, q2) ADD(q0, q0, q4)

#define TWO(x, to, a, b)                    /* two of the first pass's rows, back to where they came from */ \
    LOAD(q3, t, 16) ADD(q5, q3, x) SUB(q6, q3, x) STORE(q5, to, a) STORE(q6, to, b)
#define TWO_OUT(x, a, b)                    /* ... of the second's: as levels, held at the darkest and the lightest */ \
    LOAD(q3, t, 16) ADD(q5, q3, x) SUB(q6, q3, x) SPREAD(q7, g, 2) ADDTOP(q5, q5, q7) ADDTOP(q6, q6, q7) \
    SPREAD(q7, g, 2) MAX(q5, q5, q7) MAX(q6, q6, q7) STORE(q5, o, a) STORE(q6, o, b)

static void pixels(clip_jpg_t *j, int16_t *o)           /* 8 x 8, from j->d, in rows */
{
    {
        const int16_t *d = j->d, *k = k_cos;
        int16_t *t = j->t, *to = j->d;
        VEC4(d, k, t, to, COSINES
             TWO(q1, to, 112, -96) TWO(q2, to, 80, -64) TWO(q4, to, 48, -16)            /* rows 0 7, 1 6, 2 5, */
             TWO(q0, to, -16, 0));                                                      /* ... 4 3 */
    }
    {
        const int16_t *a = j->d;                        /* rows to columns */
        int16_t *b = j->d;
        VEC2(a, b,
             LOAD(q0, a, 16) LOAD(q1, a, 16) LOAD(q2, a, 16) LOAD(q3, a, 16) LOAD(q4, a, 16) LOAD(q5, a, 16) LOAD(q6, a, 16) LOAD(q7, a, 16)
             ZIP(q0, q4) ZIP(q1, q5) ZIP(q2, q6) ZIP(q3, q7)
             ZIP(q0, q2) ZIP(q1, q3) ZIP(q4, q6) ZIP(q5, q7)
             ZIP(q0, q1) ZIP(q2, q3) ZIP(q4, q5) ZIP(q6, q7)
             STORE(q0, b, 16) STORE(q1, b, 16) STORE(q2, b, 16) STORE(q3, b, 16) STORE(q4, b, 16) STORE(q5, b, 16) STORE(q6, b, 16) STORE(q7, b, 16));
    }
    {
        const int16_t *d = j->d, *k = k_cos, *g = k_to;
        int16_t *t = j->t;
        VEC5(d, k, t, g, o, COSINES
             TWO_OUT(q1, 112, -96) TWO_OUT(q2, 80, -64) TWO_OUT(q4, 48, -16) TWO_OUT(q0, -16, 0));
    }
}

/* The next block of the data, its pixels into o. dc: its colour's last level, kept for the next one. */
static bool block(clip_jpg_t *j, bits_t *from, int second, const int32_t *q, int *dc, int16_t *o)
{
    static const uint8_t k_place[64] = {                        /* where in d each goes, in the order they come */
        0, 8, 1, 2, 9, 16, 24, 17, 10, 3, 4, 11, 18, 25, 32, 40, 33, 26, 19, 12, 5, 6, 13, 20, 27, 34, 41, 48, 56, 49, 42, 35,
        28, 21, 14, 7, 15, 22, 29, 36, 43, 50, 57, 58, 51, 44, 37, 30, 23, 31, 38, 45, 52, 59, 60, 53, 46, 39, 47, 54, 61, 62, 55, 63,
    };
    bits_t here = *from, *const b = &here;                      /* (in registers while it lasts) */
    int16_t *const d = j->d;
    memset(d, 0, sizeof j->d);
    fill(b);
    int s = symbol(j, second, b), k = 1;
    if (s < 0 || s > 11) return false;
    if (s) {
        fill(b);
        *dc += number(b, s);
    }
    d[0] = (int16_t)((int32_t)((uint32_t)*dc * (uint32_t)q[0] + 128) >> 8);
    const int16_t *const quick = j->quick[second];
    while (k < 64) {
        fill(b);
        const int f = quick[b->v >> (32 - LOOK)];
        if (f) {
            k += f >> 4 & 15;
            if (k > 63) return false;
            drop(b, f & 15);
            d[k_place[k]] = (int16_t)(((f >> 8) * q[k] + 128) >> 8);
            ++k;
            continue;
        }
        s = symbol(j, 2 + second, b);
        if (s < 0) return false;
        const int bits = s & 15, zeros = s >> 4;
        if (!bits) {
            if (zeros < 15) break;                              /* the rest of it is zero */
            k += 16;
            continue;
        }
        k += zeros;
        if (k > 63 || bits > 10) return false;
        if (b->n < bits) fill(b);
        d[k_place[k]] = (int16_t)((number(b, bits) * q[k] + 128) >> 8);
        ++k;
    }
    *from = here;
    if (k > 1) pixels(j, o);
    else {                                                      /* one level all over */
        const int v = d[0] + MIDDLE;
        int16_t *t = j->t;
        *t = (int16_t)(v < ZERO ? ZERO : v > 32767 ? 32767 : v);
        VEC2(t, o, SPREAD(q0, t, 0)
             STORE(q0, o, 16) STORE(q0, o, 16) STORE(q0, o, 16) STORE(q0, o, 16) STORE(q0, o, 16) STORE(q0, o, 16) STORE(q0, o, 16) STORE(q0, o, 16));
    }
    return true;
}

/* ---------------------------------------------------------------- colours
 * 16 pixels each of two rows, to the panel: rrrrrggg gggbbbbb, the high byte first, so ggg in the low one's lowest bits. A level
 * has its eight bits in 13 .. 6. */
static const int16_t k_mix[5] = { MIDDLE, 11485, 14516, -2819, -5850 };         /* 1.402, 1.772, -0.344, -0.714 in 8192ths */
#define MASKS ZERO, 0x00f8, 0x1f00, 0x0007, (int16_t)0xe000
static const int16_t k_mask[20] = { MASKS, MASKS, MASKS, MASKS };

#define EIGHT(next, colour, o)              /* eight pixels: their light, what red, blue and green are more or less than that */ \
    LOAD(q0, l, next) LOAD(q1, t, 16) LOAD(q2, t, 16) LOAD(q3, t, colour)                                        \
    ADDTOP(q1, q0, q1) ADDTOP(q2, q0, q2) ADDTOP(q3, q0, q3)                                                     \
    SPREAD(q7, m, 2) MAX(q1, q1, q7) MAX(q2, q2, q7) MAX(q3, q3, q7)                                             \
    BY(6) RIGHT(q1, q1) SPREAD(q7, m, 2) AND(q1, q1, q7)                                                         \
    BY(1) RIGHT(q2, q2) SPREAD(q7, m, 2) AND(q2, q2, q7) OR(q1, q1, q2)                                          \
    BY(11) RIGHT(q4, q3) SPREAD(q7, m, 2) AND(q4, q4, q7) OR(q1, q1, q4)                                         \
    BY(5) LEFT(q3, q3) SPREAD(q7, m, 2) AND(q3, q3, q7) OR(q1, q1, q3) STORE(q1, o, 16)

static void colours(clip_jpg_t *j, uint16_t *out, int w, int rows)
{
    for (int y = 0; y < rows; y += 2, out += 2 * w) {
        {
            const int16_t *u = j->c[0] + y / 2 * 8, *v = j->c[1] + y / 2 * 8, *k = k_mix;
            int16_t *t = j->t;
            VEC4(u, v, k, t,
                 LOAD(q0, u, 16) LOAD(q1, v, 16) SPREAD(q7, k, 2) SUB(q0, q0, q7) SUB(q1, q1, q7) BY(13)
                 SPREAD(q7, k, 2) MUL(q2, q1, q7)
                 SPREAD(q7, k, 2) MUL(q3, q0, q7)
                 SPREAD(q7, k, 2) MUL(q4, q0, q7) SPREAD(q7, k, 2) MUL(q5, q1, q7) ADD(q4, q4, q5)
                 COPY(q5, q2) ZIP(q2, q5) COPY(q6, q3) ZIP(q3, q6) COPY(q7, q4) ZIP(q4, q7)             /* each for two pixels */
                 STORE(q2, t, 16) STORE(q3, t, 16) STORE(q4, t, 16) STORE(q5, t, 16) STORE(q6, t, 16) STORE(q7, t, 16));
        }
        const int16_t *l = j->y[y / 8 * 2] + (y & 7) * 8, *t = j->t, *m = k_mask;                       /* (the block to the right: 128 bytes on) */
        uint16_t *o0 = out, *o1 = out + w;
        VEC5(l, t, m, o0, o1, EIGHT(128, 16, o0) EIGHT(-112, -80, o0) EIGHT(128, 16, o1) EIGHT(-112, -80, o1));
    }
}

static inline unsigned be16(const uint8_t *p) { return (unsigned)p[0] << 8 | p[1]; }

bool clip_jpg(clip_jpg_t *j, const uint8_t *jpg, uint32_t n, uint16_t *out, int w, int h)
{
    static const uint16_t k_scale[64] = {                       /* what k_cos leaves out, in 16384ths, in zigzag order */
        16384, 22725, 22725, 21407, 31521, 21407, 19266, 29692, 29692, 19266, 16384, 26722, 27969, 26722, 16384, 12873,
        22725, 25172, 25172, 22725, 12873, 8867, 17855, 21407, 22654, 21407, 17855, 8867, 4520, 12299, 16819, 19266,
        19266, 16819, 12299, 4520, 6270, 11585, 15137, 16384, 15137, 11585, 6270, 5906, 10426, 12873, 12873, 10426,
        5906, 5315, 8867, 10114, 8867, 5315, 4520, 6967, 6967, 4520, 3552, 4799, 3552, 2446, 2446, 1247,
    };
    uint32_t i = 2;
    int qy = -1, qc = -1, tables = 0;
    if (n < 4 || be16(jpg) != 0xffd8) return false;
    for (;;) {                                                              /* the segments up to the picture's data */
        if (i + 4 > n || jpg[i] != 0xff) return false;
        const int m = jpg[i + 1];
        const uint32_t len = be16(jpg + i + 2);
        const uint8_t *s = jpg + i + 4, *const end = jpg + i + 2 + len;
        if (len < 2 || i + 2 + len > n) return false;
        i += 2 + len;
        if (m == 0xdb) {                                                    /* quantizers */
            for (; s + 65 <= end; s += 65) {
                if (s[0] > 1) return false;
                for (int k = 0; k < 64; ++k) j->q[s[0]][k] = (s[1 + k] * k_scale[k] + 4) >> 3;          /* (2048ths) */
            }
        } else if (m == 0xc4) {                                             /* codes */
            while (s + 17 <= end) {
                int k = 0;
                for (int l = 1; l <= 16; ++l) k += s[l];
                const int t = (s[0] >> 4) * 2 + (s[0] & 15);
                if (s[0] & 0xee || k > 256 || s + 17 + k > end || !codes(j, t, s + 1, s + 17, k)) return false;
                tables |= 1 << t;
                s += 17 + k;
            }
        } else if (m == 0xc0) {                                             /* the picture's size and its three colours */
            if (end - s < 15 || s[0] != 8 || (int)be16(s + 1) != h || (int)be16(s + 3) != w || s[5] != 3 ||
                s[7] != 0x22 || s[10] != 0x11 || s[13] != 0x11 || s[8] > 1 || s[11] > 1 || s[14] != s[11]) return false;
            qy = s[8];
            qc = s[11];
        } else if (m == 0xda) {
            if (end - s < 10 || s[0] != 3 || s[2] != 0x00 || s[4] != 0x11 || s[6] != 0x11) return false;
            break;
        } else if (m == 0xdd || (m > 0xc0 && m < 0xd0)) return false;       /* restarts; another kind of JPEG */
    }
    if (qy < 0 || tables != 15 || w & 15 || h & 1) return false;

    bits_t b = { jpg + i, jpg + n, 0, 0, 0 };
    int dy = 0, du = 0, dv = 0;
    for (int top = 0; top < h; top += 16) {
        const int rows = h - top < 16 ? h - top : 16;
        for (int left = 0; left < w; left += 16) {
            for (int k = 0; k < 4; ++k)
                if (!block(j, &b, 0, j->q[qy], &dy, j->y[k])) return false;
            if (!block(j, &b, 1, j->q[qc], &du, j->c[0]) || !block(j, &b, 1, j->q[qc], &dv, j->c[1])) return false;
            colours(j, out + top * w + left, w, rows);
        }
    }
    return b.none * 8 <= b.n;                                               /* (none of it made up) */
}

#ifndef __XTENSA__
long clip_jpg_wrong(void) { return vec_over + vec_askew; }
#endif
