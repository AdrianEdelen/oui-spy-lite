/*
 * opus_shim.c - TALK's voice through Xiph's Opus (third_party/opus, built here from its source):
 * an encoder and a decoder for 16 kHz mono speech, behind a few plain functions the app calls over
 * FFI (lib/opus_codec.dart). These are the library's only exported symbols: Opus's own are hidden
 * (built with OPUS_EXPORT empty and hidden visibility), so a system copy loaded by the toolkit
 * (Linux's) is never mixed with this one.
 */
#include <stdint.h>
#include <stdlib.h>

#include "opus.h"

#define OZ_EXPORT __attribute__((visibility("default"))) __attribute__((used))

/* A voice encoder: rate (8, 12, 16, 24 or 48 kHz), bitrate (bps), complexity (0 to 10), the loss
 * (percent) its in-band error correction is sized for (0: none). Null when it could not be made. */
OZ_EXPORT void *oz_enc_new(int32_t rate, int32_t bitrate, int32_t complexity, int32_t loss)
{
    int err = 0;
    OpusEncoder *e = opus_encoder_create(rate, 1, OPUS_APPLICATION_VOIP, &err);
    if (err != OPUS_OK || !e) return NULL;
    opus_encoder_ctl(e, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
    opus_encoder_ctl(e, OPUS_SET_BITRATE(bitrate));
    opus_encoder_ctl(e, OPUS_SET_COMPLEXITY(complexity));
    opus_encoder_ctl(e, OPUS_SET_VBR(1));
    opus_encoder_ctl(e, OPUS_SET_VBR_CONSTRAINT(1));   /* each packet near the bitrate: a frame's size stays bounded */
    opus_encoder_ctl(e, OPUS_SET_INBAND_FEC(loss > 0 ? 1 : 0));
    opus_encoder_ctl(e, OPUS_SET_PACKET_LOSS_PERC(loss));
    opus_encoder_ctl(e, OPUS_SET_DTX(0));               /* a walkie: every frame goes */
    return e;
}

/* n samples (2.5, 5, 10, 20, 40 or 60 ms of them) into one packet of cap bytes at most: its
 * length, or a negative Opus error. */
OZ_EXPORT int32_t oz_enc(void *e, const int16_t *pcm, int32_t n, uint8_t *out, int32_t cap)
{
    if (!e || !pcm || !out) return OPUS_BAD_ARG;
    return opus_encode((OpusEncoder *)e, pcm, n, out, cap);
}

OZ_EXPORT void oz_enc_free(void *e)
{
    if (e) opus_encoder_destroy((OpusEncoder *)e);
}

/* A voice decoder at rate. Null when it could not be made. */
OZ_EXPORT void *oz_dec_new(int32_t rate)
{
    int err = 0;
    OpusDecoder *d = opus_decoder_create(rate, 1, &err);
    return err == OPUS_OK ? d : NULL;
}

/* A packet (len bytes) into n samples at most: how many came, or a negative Opus error.
 * len 0: a frame lost, n samples of the decoder's stand-in for it (n a whole frame: 40 ms is
 * 640 at 16 kHz). fec 1: the frame BEFORE pkt, recovered from the redundancy pkt carries (the
 * stand-in when it carries none). */
OZ_EXPORT int32_t oz_dec(void *d, const uint8_t *pkt, int32_t len, int16_t *pcm, int32_t n, int32_t fec)
{
    if (!d || !pcm) return OPUS_BAD_ARG;
    return opus_decode((OpusDecoder *)d, len > 0 ? pkt : NULL, len > 0 ? len : 0, pcm, n, fec ? 1 : 0);
}

OZ_EXPORT void oz_dec_free(void *d)
{
    if (d) opus_decoder_destroy((OpusDecoder *)d);
}
