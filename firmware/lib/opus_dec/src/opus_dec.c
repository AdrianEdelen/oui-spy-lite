/**
 * opus_dec.c - Opus's decoder for a voice (opus_dec.h). The block: the scratch, then the decoder's state.
 */
#include "opus_dec.h"

#include "opus.h"

extern char *scratch_ptr, *global_stack;             /* (celt/stack_alloc.h: where the scratch is, and its next free byte) */

static OpusDecoder *state(void *mem)
{
    scratch_ptr = global_stack = (char *)mem;
    return (OpusDecoder *)((char *)mem + OPUS_DEC_SCRATCH);
}

size_t opus_dec_size(void) { return OPUS_DEC_SCRATCH + (size_t)opus_decoder_get_size(1); }

void opus_dec_start(void *mem) { opus_decoder_init(state(mem), OPUS_DEC_HZ, 1); }

int opus_dec_run(void *mem, const uint8_t *data, int n, int16_t *pcm, int room, bool fec)
{
    if (!data || n <= 0) data = 0, n = 0, fec = false;
    return opus_decode(state(mem), data, n, pcm, room, fec);
}
