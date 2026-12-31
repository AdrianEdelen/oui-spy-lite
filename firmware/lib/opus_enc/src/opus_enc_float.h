/**
 * opus_enc_float.h - read before every file of the encoder (build.py's -include): how Opus is set here, and all of its
 * arithmetic in single precision. The S3 does that in hardware; a double it works out a hundred instructions at a
 * time. What SILK measures of a voice with doubles comes out as good in floats (README.md has the numbers), and
 * everything that is in a packet's bits is whole numbers either way. The system's own headers first: they mean double.
 *
 * OPUS_ENC_DOUBLE: doubles after all, for the test that has the app's packets to compare with.
 */
#pragma once

#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __aarch64__
#include <arm_neon.h>                       /* (a Mac's: float_cast.h) */
#endif

#define OPUS_BUILD
#define OPUS_EXPORT
#define VAR_ARRAYS                          /* its scratch is on the caller's stack (opus_enc.h OPUS_ENC_STACK) */
#define HAVE_LRINT
#define HAVE_LRINTF
#define celt_pitch_xcorr_c opus_enc_xcorr   /* in floats (opus_enc_pitch.c); the decoder has its own, in whole numbers */

#ifdef __XTENSA__
#define OPUS_XTENSA_LX7                     /* Opus's hook for this processor: src/s3 */
static inline int32_t opus_enc_round(float x)
{
    int32_t n;
    __asm__("round.s %0, %1, 0" : "=a"(n) : "f"(x));
    return n;
}
#define lrintf(x) opus_enc_round(x)         /* one instruction; the C library takes it apart in whole numbers */
#endif

#ifndef OPUS_ENC_DOUBLE
#define double float
#undef sqrt
#undef pow
#undef exp
#undef log10
#undef fabs
#undef floor
#define sqrt  sqrtf
#define pow   powf
#define exp   expf
#define log10 log10f
#define fabs  fabsf
#define floor floorf
#endif
