#!/bin/bash
# opus_voice/packets.h made again: the made-up talker (talker.h) through the app's own Opus as the app sets it
# (app/native/opus_codec: 20 kbit/s, sized for 15 % lost, 40 ms a packet), which leaves out what is over 4 or 6 kHz; and
# at 24 kbit/s, which has it all, to 8. Only when that changes: the tests read the file.
set -e
cd "$(dirname "$0")"
C=../../../../../app/native/opus_codec; O=$C/third_party/opus; T=$(mktemp -d)
cat >"$T/make.c" <<'E'
#include "talker.h"
#include <stdio.h>
void *oz_enc_new(int32_t rate, int32_t bitrate, int32_t complexity, int32_t loss);
int32_t oz_enc(void *e, const int16_t *pcm, int32_t n, uint8_t *out, int32_t cap);
int main(void)
{
    static const char k[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    static int16_t pcm[100 * 640];
    talker(pcm, 100 * 640);
    void *e = 0;
    printf("/* opus_voice/make.sh made this: 4 s of talker.h's voice as the app sends it, Opus, 40 ms a packet, base64; then the\n * same at 24 kbit/s. */\n#pragma once\nstatic const char *const k_opusVoice[200] = {\n");
    for (int k200 = 0; k200 < 200; ++k200) {
        const int f = k200 % 100;
        if (!f) e = oz_enc_new(16000, k200 ? 24000 : 20000, 6, 15);
        uint8_t b[164] = { 0 };
        const int n = oz_enc(e, pcm + 640 * f, 640, b, 160);
        printf("    \"");
        for (int i = 0; i < n; i += 3) {
            const uint32_t v = (uint32_t)b[i] << 16 | (uint32_t)b[i + 1] << 8 | b[i + 2];
            putchar(k[v >> 18]), putchar(k[v >> 12 & 63]), putchar(i + 1 < n ? k[v >> 6 & 63] : '='), putchar(i + 2 < n ? k[v & 63] : '=');
        }
        printf("\",\n");
    }
    printf("};\n");
    return 0;
}
E
# shellcheck disable=SC2046
cc -O2 -w -DOPUS_BUILD -DUSE_ALLOCA -DHAVE_ALLOCA_H -DHAVE_LRINT -DHAVE_LRINTF -DOPUS_EXPORT= -I . -I "$O/include" -I "$O/src" -I "$O/celt" \
    -I "$O/silk" -I "$O/silk/float" "$T/make.c" "$C/src/opus_shim.c" $(sed "s|^|$O/|" "$O/sources.txt") -lm -o "$T/make"
"$T/make" >packets.h
wc -c packets.h
