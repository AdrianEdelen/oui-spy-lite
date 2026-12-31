/**
 * macros_lx7.h - Opus's own place (silk/macros.h, OPUS_XTENSA_LX7) for what an LX7 does quicker: its 32 by 16 bit
 * products. MULSH gives the upper half of 32 by 32 in one instruction: with the 16 bits moved up that is the product
 * the macro asks for, to the bit, in two instructions instead of seven. Most of what the encoder does is these.
 */
#pragma once

#define OPUS_ENC_HIGH(a, b) ((opus_int32)(((opus_int64)(opus_int32)(a) * (opus_int32)(b)) >> 32))
#undef silk_SMULWB
#undef silk_SMLAWB
#undef silk_SMULWT
#undef silk_SMLAWT
#define silk_SMULWB(a32, b32)      OPUS_ENC_HIGH(a32, (opus_uint32)(b32) << 16)
#define silk_SMLAWB(a32, b32, c32) ((a32) + OPUS_ENC_HIGH(b32, (opus_uint32)(c32) << 16))
#define silk_SMULWT(a32, b32)      OPUS_ENC_HIGH(a32, (opus_uint32)(b32) & 0xFFFF0000u)
#define silk_SMLAWT(a32, b32, c32) ((a32) + OPUS_ENC_HIGH(b32, (opus_uint32)(c32) & 0xFFFF0000u))
