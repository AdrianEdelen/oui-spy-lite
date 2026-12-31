#pragma once
#include "mono_core.h"

// One frame clock for both Grove displays. Never clip a negative x into mono_fill.
struct AlertFlow {
    int kind=-1;
    uint32_t since=0, step=0;
    char text[48]={};
    bool update(uint32_t now) {
        int k=0;
        const char *msg=ui_bar_alert_text(&k);
        if (!msg || !*msg) k=0;
        if (kind!=k || (k && strncmp(text,msg,sizeof text-1))) {
            kind=k;
            strlcpy(text,k?msg:"",sizeof text);
            since=now; step=0;
            return true;
        }
        uint32_t next=(now-since)/(kind?20:145);
        if (step==next) return false;
        step=next;
        return true;
    }
    static int wave(unsigned t) {
        int p=t&63;
        return p<32?p:63-p;
    }
    static void glyph(mono_t &m,int x,int y,int scale,char c,int height=0) {
        if (!height) height=scale;
        uint16_t g=font3x5_glyph(c);
        for(int j=0;j<15;++j) if(g&(1<<(14-j))) {
            int left=x+j%3*scale;
            if(left<m.w && left+scale>0)
                mono_fill(&m,left<0?0:left,y+j/3*height,left<0?left+scale:scale,height);
        }
    }
    void draw(mono_t &m) const {
        memset(m.fb,0,m.w*((m.h+7)/8));
        const bool color=m.w>128;
        if(!kind) {
            const int scale=color?2:1;
            const int breathe=wave(step*2);
            // Cover the full panel with a low-density field. The diagonal ridges
            // travel in opposite directions while the whole field breathes.
            for(int y=0,j=0;y+5*scale<=m.h;y+=6*scale,++j)
                for(int x=0,i=0;x<m.w;x+=4*scale,++i) {
                    int a=wave(i*3+j*5-step*2);
                    int b=wave(i*2-j*4+step+wave(i*4+step)/2);
                    int idx=1+std::min(7,(a+b+breathe)/12);
                    glyph(m,x,y,scale," .:-=+*#@"[idx]);
                }
            return;
        }
        const int scale=color?(strlen(text)>25?5:7):3, height=color?8:3, pitch=4*scale;
        const int period=std::max(m.w+pitch,int(strlen(text)+2)*pitch);
        const int offset=step*(color?2:1)%period;
        for(int x=m.w-pitch-offset;x<m.w;x+=period)
            for(int i=0;text[i] && x+i*pitch<m.w;++i)
                glyph(m,x+i*pitch,(m.h-5*height)/2,scale,text[i],height);
    }
};
