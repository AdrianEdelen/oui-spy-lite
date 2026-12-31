#pragma once
#include "glass_list.h"

// The first 16 columns stay still. Longer text pans without a blank interval.
static inline void glass_scroll(mono_t &m,const char *text,int y,uint32_t elapsed) {
    int over=mono_width((int)strlen(text),2)-128;
    int x=0;
    if (over>0) {
        int step=(int)((elapsed/40)%(over+50))-25;
        x=step<0?0:step>over?over:step;
    }
    glass_line(m,text,y,x);
}
static inline void glass_card(mono_t &m,const char *top,const char *value,const char *bottom,uint32_t elapsed=0) {
    memset(m.fb,0,1024);
    glass_scroll(m,top,0,elapsed);
    mono_fill(&m,0,12,128,1);
    int len=(int)strlen(value);
    if (len<=10) {
        mono_t mid={m.fb+2*128,128,32};
        mono_render(&mid,value);
    } else glass_scroll(m,value,27,elapsed);
    glass_scroll(m,bottom,53,elapsed);
}
static inline void glass_heat(mono_t &m,const uint8_t *pixels,int w,int h,const char *cold,const char *hot) {
    memset(m.fb,0,1024);
    if (!pixels || w<=0 || h<=0) { mono_render(&m,"THERMAL|WAITING"); return; }
    // Ordered dithering keeps a stable grayscale pattern on a one-bit panel.
    static const uint8_t threshold[16]={0,8,2,10,12,4,14,6,3,11,1,9,15,7,13,5};
    int dw=52*w/h;
    if (dw>128) dw=128;
    int x0=(128-dw)/2;
    for (int y=0;y<52;++y) for(int x=0;x<dw;++x) {
        const uint8_t v=pixels[(y*h/52)*w+x*w/dw];
        if (v>16*threshold[(y%4)*4+x%4]+7) m.fb[128*(y/8)+x+x0]|=1u<<(y%8);
    }
    glass_line(m,cold,54);
    glass_line(m,hot,54,mono_width((int)strlen(hot),2)-128);
}
bool glass_sensor_card(mono_t &m);
void glass_status_card(mono_t &m,int mode);
int glass_settings_page(bool pinned);
