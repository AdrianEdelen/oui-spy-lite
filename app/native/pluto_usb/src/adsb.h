// 1090 MHz extended squitter. Four complex samples per microsecond.
// Decode only complete DF17 messages with an unmodified, valid Mode S parity.
#pragma once
#include <stdint.h>
#include <string.h>

static int mode_s_valid(const uint8_t *msg) {
    uint32_t crc = 0;
    for (int i = 0; i < 14; i++) {
        crc ^= (uint32_t)msg[i] << 16;
        for (int j = 0; j < 8; j++)
            crc = (crc << 1) ^ ((crc & 0x800000) ? 0xfff409 : 0);
    }
    return !(crc & 0xffffff);
}

static int adsb_decode(const int16_t *iq, int n, uint32_t *power, uint8_t *out, int cap) {
    for (int i = 0; i < n; i++) {
        int a = iq[2*i], b = iq[2*i+1];
        power[i] = (uint32_t)(a*a) + (uint32_t)(b*b);
    }
    int count = 0;
    for (int i = 0; i + 480 <= n && count < cap; ++i) {
        const uint32_t *p = power+i;
        // AD936x samples are signed 12 bit. Compare paired pulse energies.
        if (p[0]+p[1] <= p[2]+p[3] || p[4]+p[5] <= p[6]+p[7]) continue;
        uint64_t high = 0, low = 0;
        for (int k=0; k<32; k+=2) {
            uint32_t e = p[k]+p[k+1];
            if (k==0 || k==4 || k==14 || k==18) high+=e;
            else low+=e;
        }
        if (high <= low || high < 16) continue;
        uint8_t msg[14] = {0};
        for (int j=0; j<112; j++) {
            const uint32_t *v = p+32+j*4;
            if (v[0]+v[1] > v[2]+v[3]) msg[j/8] |= 128u >> (j%8);
        }
        if ((msg[0] >> 3) != 17 || !mode_s_valid(msg)) continue;
        memcpy(out+14*count++,msg,14);
        i += 479;
    }
    return count;
}
