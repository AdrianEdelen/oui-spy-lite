#pragma once
#include "lcd_logo.h"
// RGB332. Illuminate the wordmark in front of two layers of stars.
static uint8_t lcd_start_pixel(int x,int y,uint32_t ms) {
    // Keep all letters visible. Only the thin traveling glint and stars
    // need new spans, rather than rewriting the full mark on every pass.
    int u=x-4, v=y-43;
    if(x>=4 && x<236 && y>=43 && y<91) {
        int a=(lcdLogo[v][u/4]>>(2*(u%4)))&3;
        if(a) {
            static constexpr uint8_t metal[]={0x46,0x8f,0xb7,0xff,0xfb,0xb7,0x93,0xdb,0xff,0xb7,0x8f,0x6b};
            int shine=int((ms/7)%300)-x;
            if(shine>=0 && shine<18) return a==1?0x8f:0xff;
            return a==3 ? metal[v/4] : a==2 ? 0x6b : 0x25;
        }
    }
    if (y%9!=3 || (y>=41 && y<=93)) return 0;
    unsigned h=(x+ms/(y&1?58:105))+y*1021u;
    h=(h^(h>>7))*2654435761u;
    return (h>>26)==1 ? ((h&1)?0xb7:0x47) : 0;
}
