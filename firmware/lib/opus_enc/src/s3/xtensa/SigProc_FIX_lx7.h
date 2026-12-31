/**
 * SigProc_FIX_lx7.h - as macros_lx7.h, the place in silk/SigProc_FIX.h: moving a history up. The C library's memmove
 * does that a byte at a time; every one of SILK's is whole words, down to a lower address or onto itself.
 */
#pragma once

static OPUS_INLINE void opus_enc_move(void *to, const void *from, size_t n)
{
    if (((uintptr_t)to | (uintptr_t)from | n) & 3 || (uintptr_t)to > (uintptr_t)from) {
        memmove(to, from, n);
        return;
    }
    opus_int32 *d = (opus_int32 *)to;
    const opus_int32 *s = (const opus_int32 *)from;
    for (n >>= 2; n; --n) *d++ = *s++;
}
#undef silk_memmove
#define silk_memmove(dest, src, size) opus_enc_move((dest), (src), (size))
