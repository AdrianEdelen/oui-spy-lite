#include "../src/adsb.h"
#include <assert.h>
#include <stdio.h>

// Place one known Mode S frame in a noisy IQ burst, with a non-aligned start.
int main(void) {
    const uint8_t packet[] = {0x8d,0x40,0x62,0x1d,0x58,0xc3,0x82,0xd6,0x90,0xc8,0xac,0x28,0x63,0xa7};
    int16_t iq[2048];
    uint32_t power[1024];
    uint8_t out[14];
    for(int i=0;i<2048;i++) iq[i]=(i*3217)%41-20;
    assert(adsb_decode(iq,1024,power,out,1)==0);
    const int start=117;
    for(int i=0;i<32;i++) if ((i/2)==0 || (i/2)==2 || (i/2)==7 || (i/2)==9)
        iq[2*(start+i)]+=850;
    for(int j=0;j<112;j++) {
        int n=start+32+4*j+((packet[j/8]&(128>>(j%8)))?0:2);
        iq[2*n+1]+=930;
        iq[2*n+3]+=930;
    }
    assert(adsb_decode(iq,start+477,power,out,1)==0);
    assert(adsb_decode(iq,1024,power,out,1)==1 && !memcmp(packet,out,14));
    for(int i=0;i<4;i++) iq[2*(start+32+88+i)+1]=i<2?0:1800;
    if(adsb_decode(iq,1024,power,out,1)) {
        for(int i=0;i<4;i++) iq[2*(start+32+88+i)+1]=i<2?1800:0;
    }
    assert(adsb_decode(iq,1024,power,out,1)==0);
    puts("DF17 IQ, truncation, noise and bad CRC passed");
}
