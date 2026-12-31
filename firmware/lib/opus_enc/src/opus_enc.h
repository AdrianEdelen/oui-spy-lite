/**
 * opus_enc.h - Opus's encoder for a voice: 16 kHz, one channel, 40 ms a packet, SILK wideband, what the apps'
 * microphones send over TALK (talk_core.h TALK_CODEC_OPUS), so that whatever plays theirs plays these. Xiph's own
 * source (src/opus, README.md) behind three plain functions.
 *
 * All it needs is one block of memory of the caller's and OPUS_ENC_STACK of its stack, both of any kind (PSRAM will
 * do). Nothing is kept beside them: it may run beside the decoder, and more than one of it at a time.
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OPUS_ENC_HZ    16000
#define OPUS_ENC_N     640           /* samples a packet */
#define OPUS_ENC_BYTES 160           /* the most a packet is: a frame of TALK's has room for no more */
#define OPUS_ENC_RATE  24000         /* bits a second, on the whole. (At 20000 the apps' leaves out what is over 6 kHz) */
#ifndef OPUS_ENC_LOSS
#define OPUS_ENC_LOSS  10            /* each packet carries the one before it again, smaller: made for so many of 100 lost */
#endif
#define OPUS_ENC_STACK (36 * 1024)  /* 32 KB of it used */

/* How hard it tries, Opus's own scale, 0 .. 10 (4 and 5 are the same, 8 to 10 too): README.md has what each takes. */
#define OPUS_ENC_COMPLEXITY 1

/* The block's bytes. */
size_t opus_enc_size(void);
/* A voice begins: what went before is forgotten. */
void opus_enc_start(void *mem);
/* OPUS_ENC_N samples into out, OPUS_ENC_BYTES at most: the packet's bytes. The complexity may be another one from packet
 * to packet. 0: no packet, which no sound does. */
int opus_enc_run(void *mem, const int16_t *pcm, uint8_t *out, int complexity);

#ifdef __cplusplus
}
#endif
