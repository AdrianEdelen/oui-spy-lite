/**
 * opus_dec.h - Opus's decoder for a voice: 16 kHz, one channel, what the apps' microphones send over TALK (talk_core.h
 * TALK_CODEC_OPUS). Xiph's own source (src/opus, README.md) behind three plain functions.
 *
 * All it needs is one block of memory of the caller's, of any kind (PSRAM will do); nothing else is taken, nothing is
 * kept beside it. One at a time, whoever calls it: Opus finds its scratch memory through a global.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OPUS_DEC_HZ 16000

/* The block's bytes: the decoder's state, 18 KB, and its scratch. */
#define OPUS_DEC_SCRATCH (24 * 1024)    /* the most any packet takes is 14 KB (test/host/piezo_voice_test.cpp) */
size_t opus_dec_size(void);
/* A voice begins: what was heard before is forgotten. */
void opus_dec_start(void *mem);
/* A packet, n bytes, into room samples at most: how many came of it, or < 0: it cannot be read. fec: not this one but
 * the one before it, which did not come: room samples, from what this one carries of it. data NULL: room samples of a
 * stand-in, from what was heard so far. */
int opus_dec_run(void *mem, const uint8_t *data, int n, int16_t *pcm, int room, bool fec);

#ifdef __cplusplus
}
#endif
