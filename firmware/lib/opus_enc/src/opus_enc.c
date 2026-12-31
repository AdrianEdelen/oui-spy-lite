/**
 * opus_enc.c - Opus's encoder for a voice (opus_enc.h): SILK, and round it what opus_encoder.c does for a call's speech
 * at these settings, nothing else of that. With doubles (opus_enc_float.h) it makes the apps' packets bit for bit
 * (test/host/opus_enc_test.cpp). The block: SILK's state, the second channel's left out, and after it this file's.
 */
#include "opus_enc.h"

#include "API.h"
#include "main_FLP.h"
#include "tuning_parameters.h"

#define MS    (1000 * OPUS_ENC_N / OPUS_ENC_HZ)
#define SHARE (OPUS_ENC_RATE / 1000 * MS - 8)        /* a packet's bits, on the whole, its first byte not among them */
#define MOST  (8 * (OPUS_ENC_BYTES - 1))             /* ... at the most */
#define FIRST 0x50                                   /* that byte: SILK wideband, 40 ms, one channel, one frame in it */

typedef struct {
    silk_EncControlStruct set;
    opus_int32 low;                  /* the high-pass's corner, which follows the voice's pitch: log2 Hz, Q15 */
    float z[2];
} enc_t;

static size_t silk_size(void)
{
    opus_int n;
    silk_Get_Encoder_Size(&n, 1);
    return ((size_t)n + 7) & ~(size_t)7;
}

static enc_t *own(void *mem) { return (enc_t *)((char *)mem + silk_size()); }

size_t opus_enc_size(void) { return silk_size() + sizeof(enc_t); }

void opus_enc_start(void *mem)
{
    enc_t *e = own(mem);
    silk_EncControlStruct *s = &e->set;
    memset(e, 0, sizeof *e);
    silk_InitEncoder(mem, 1, 0, s);
    s->nChannelsAPI = s->nChannelsInternal = 1;
    s->API_sampleRate = s->maxInternalSampleRate = s->minInternalSampleRate = s->desiredInternalSampleRate = OPUS_ENC_HZ;
    s->payloadSize_ms = MS;
    s->bitRate = SHARE * (1000 / MS);
    s->maxBits = MOST;
    s->packetLossPercentage = OPUS_ENC_LOSS;
    s->useInBandFEC = s->LBRR_coded = 1;
    e->low = silk_LSHIFT(silk_lin2log(VARIABLE_HP_MIN_CUTOFF_HZ), 8);
}

/* opus_encoder.c's hp_cutoff: what is under a voice goes, hz the corner. */
static void high_pass(enc_t *e, opus_int32 hz, const int16_t *pcm, float *x)
{
    const opus_int32 fc = silk_DIV32_16(silk_SMULBB(SILK_FIX_CONST(1.5 * 3.14159 / 1000, 19), hz), OPUS_ENC_HZ / 1000);
    const opus_int32 r = SILK_FIX_CONST(1.0, 28) - silk_MUL(SILK_FIX_CONST(0.92, 9), fc), q = silk_RSHIFT(r, 6);
    const float one = 1.f / ((opus_int32)1 << 28);
    const float b0 = r * one, b1 = silk_LSHIFT(-r, 1) * one;
    const float a0 = silk_SMULWW(q, silk_SMULWW(fc, fc) - SILK_FIX_CONST(2.0, 22)) * one, a1 = silk_SMULWW(q, q) * one;
    for (int i = 0; i < OPUS_ENC_N; ++i) {
        const float in = pcm[i] * (1 / 32768.f), out = e->z[0] + b0 * in;
        e->z[0] = e->z[1] - out * a0 + b1 * in;
        e->z[1] = -out * a1 + b0 * in + VERY_SMALL;
        x[i] = out;
    }
}

int opus_enc_run(void *mem, const int16_t *pcm, uint8_t *out, int complexity)
{
    enc_t *e = own(mem);
    const silk_encoder_state_FLP *silk = ((silk_encoder *)mem)->state_Fxx;
    float x[OPUS_ENC_N];
    ec_enc bits;
    opus_int32 n = OPUS_ENC_BYTES - 1;
    int any = 0;
    for (int i = 0; i < OPUS_ENC_N; ++i) any |= pcm[i];
    e->low = silk_SMLAWB(e->low, silk->sCmn.variable_HP_smth1_Q15 - e->low, SILK_FIX_CONST(VARIABLE_HP_SMTH_COEF2, 16));
    high_pass(e, silk_log2lin(silk_RSHIFT(e->low, 8)), pcm, x);

    e->set.complexity = complexity < 0 ? 0 : complexity > 10 ? 10 : complexity;
    ec_enc_init(&bits, out + 1, OPUS_ENC_BYTES - 1);
    if (silk_Encode(mem, &e->set, x, OPUS_ENC_N, &bits, &n, 0, any ? VAD_NO_DECISION : VAD_NO_ACTIVITY)) return 0;
    const int used = ec_tell(&bits);
    ec_enc_done(&bits);
    out[0] = FIRST;
    if (used > MOST) {                               /* (too much to say: a packet that says nothing) */
        out[1] = 0;
        return 2;
    }
    n = (used + 7) >> 3;
    while (n > 2 && !out[n]) --n;                    /* (zeros at its end go without saying) */
    return n + 1;
}
