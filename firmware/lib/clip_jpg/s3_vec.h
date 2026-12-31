/* s3_vec.h - the few vector instructions of the ESP32-S3 (its PIE) that clip_jpg.c is written in: eight registers,
 * q0 .. q7, of eight 16-bit numbers each. On the S3 each line is one instruction, a whole VEC2, VEC4 or VEC5 one piece
 * of assembly. Anywhere else it is the same thing in C, a lane after the other, so that the host test runs the very
 * program the board does, and sees whether a number ever outgrows its 16 bits where none should (vec_over).
 * p is a pointer, one of those the VEC begins with; it moves on by `step` bytes after each use (SPREAD's forward only). */
#pragma once
#include <stdint.h>
#include <string.h>

#ifdef __XTENSA__

#define VEC2(a, b, ...) \
    __asm__ volatile(__VA_ARGS__ : [a] "+r"(a), [b] "+r"(b) : : "memory")
#define VEC4(a, b, c, d, ...) \
    __asm__ volatile(__VA_ARGS__ : [a] "+r"(a), [b] "+r"(b), [c] "+r"(c), [d] "+r"(d) : : "memory")
#define VEC5(a, b, c, d, e, ...) \
    __asm__ volatile(__VA_ARGS__ : [a] "+r"(a), [b] "+r"(b), [c] "+r"(c), [d] "+r"(d), [e] "+r"(e) : : "memory")

#define LOAD(z, p, step)   "ee.vld.128.ip " #z ", %[" #p "], " #step "\n"     /* 16 bytes, from a multiple of 16 */
#define STORE(z, p, step)  "ee.vst.128.ip " #z ", %[" #p "], " #step "\n"
#define SPREAD(z, p, step) "ee.vldbc.16.ip " #z ", %[" #p "], " #step "\n"    /* one number, to all lanes */
#define COPY(z, x)         "mv.qr " #z ", " #x "\n"
#define ADD(z, x, y)       "ee.vadds.s16 " #z ", " #x ", " #y "\n"
#define ADDTOP(z, x, y)    ADD(z, x, y)                                       /* ... one that is meant to stop at 32767 */
#define SUB(z, x, y)       "ee.vsubs.s16 " #z ", " #x ", " #y "\n"
#define MAX(z, x, y)       "ee.vmax.s16 " #z ", " #x ", " #y "\n"
#define AND(z, x, y)       "ee.andq " #z ", " #x ", " #y "\n"
#define OR(z, x, y)        "ee.orq " #z ", " #x ", " #y "\n"
#define ZIP(x, y)          "ee.vzip.16 " #x ", " #y "\n"                      /* x0 y0 x1 y1 .. into x, the rest into y */
#define BY(n)              "ssai " #n "\n"                                    /* how far these three shift */
#define MUL(z, x, y)       "ee.vmul.s16 " #z ", " #x ", " #y "\n"             /* x * y, shifted right */
#define RIGHT(z, x)        "ee.vsr.32 " #z ", " #x "\n"                       /* (two lanes as one number) */
#define LEFT(z, x)         "ee.vsl.32 " #z ", " #x "\n"

#else

typedef union { int16_t h[8]; int32_t w[4]; uint32_t u[4]; } vec_t;

static long vec_over, vec_askew;            /* numbers that did not fit; addresses that were no multiple of 16 */

static inline vec_t vec_load(const void *p) { vec_t z; vec_askew += ((uintptr_t)p & 15) != 0; memcpy(&z, p, 16); return z; }
static inline void vec_store(void *p, vec_t x) { vec_askew += ((uintptr_t)p & 15) != 0; memcpy(p, &x, 16); }
static inline vec_t vec_spread(const int16_t *p) { vec_t z; for (int i = 0; i < 8; ++i) z.h[i] = *p; return z; }
static inline vec_t vec_add(vec_t x, vec_t y, int sign, int top)
{
    for (int i = 0; i < 8; ++i) {
        const int v = x.h[i] + sign * y.h[i];
        vec_over += v < -32768 || (v > 32767 && !top);
        x.h[i] = (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v);
    }
    return x;
}
static inline vec_t vec_mul(vec_t x, vec_t y, int by)
{
    for (int i = 0; i < 8; ++i) {
        const int v = (x.h[i] * y.h[i]) >> by;
        vec_over += v != (int16_t)v;
        x.h[i] = (int16_t)v;
    }
    return x;
}
static inline vec_t vec_max(vec_t x, vec_t y) { for (int i = 0; i < 8; ++i) if (y.h[i] > x.h[i]) x.h[i] = y.h[i]; return x; }
static inline void vec_zip(vec_t *x, vec_t *y)
{
    vec_t a, b;
    for (int i = 0; i < 4; ++i) a.h[2 * i] = x->h[i], a.h[2 * i + 1] = y->h[i], b.h[2 * i] = x->h[4 + i], b.h[2 * i + 1] = y->h[4 + i];
    *x = a, *y = b;
}

#define VEC_RUN(...) do { vec_t q0 = {{0}}, q1 = q0, q2 = q0, q3 = q0, q4 = q0, q5 = q0, q6 = q0, q7 = q0; int by = 0; __VA_ARGS__ \
    (void)by, (void)q1, (void)q2, (void)q3, (void)q4, (void)q5, (void)q6, (void)q7; } while (0)
#define VEC2(a, b, ...) VEC_RUN(__VA_ARGS__)
#define VEC4(a, b, c, d, ...) VEC_RUN(__VA_ARGS__)
#define VEC5(a, b, c, d, e, ...) VEC_RUN(__VA_ARGS__)
#define VEC_ON(p, step)    p = (__typeof__(p))((uintptr_t)p + (uintptr_t)(intptr_t)(step));

#define LOAD(z, p, step)   z = vec_load(p); VEC_ON(p, step)
#define STORE(z, p, step)  vec_store(p, z); VEC_ON(p, step)
#define SPREAD(z, p, step) z = vec_spread(p); VEC_ON(p, step)
#define COPY(z, x)         z = x;
#define ADD(z, x, y)       z = vec_add(x, y, 1, 0);
#define ADDTOP(z, x, y)    z = vec_add(x, y, 1, 1);
#define SUB(z, x, y)       z = vec_add(x, y, -1, 0);
#define MAX(z, x, y)       z = vec_max(x, y);
#define AND(z, x, y)       for (int i = 0; i < 4; ++i) z.u[i] = x.u[i] & y.u[i];
#define OR(z, x, y)        for (int i = 0; i < 4; ++i) z.u[i] = x.u[i] | y.u[i];
#define ZIP(x, y)          vec_zip(&x, &y);
#define BY(n)              by = (n);
#define MUL(z, x, y)       z = vec_mul(x, y, by);
#define RIGHT(z, x)        for (int i = 0; i < 4; ++i) z.w[i] = x.w[i] >> by;
#define LEFT(z, x)         for (int i = 0; i < 4; ++i) z.u[i] = x.u[i] << by;

#endif
