#include "lcd_start.h"
static uint32_t lcdStartMs;
static bool lcd_starting(uint32_t now) {
    if(!lcdStartMs) lcdStartMs=now ? now : 1;
    return now-lcdStartMs<2350;
}
// Unit LCD in landscape. Bound each pass so touches and link parsing keep running.
// One RGB332 scanline per link packet, refreshed periodically after dropped packets.
static void lcd_send(const uint16_t *source, bool pinned, bool boot, int gameView) {
    // One immutable scan and the last transmitted pixels in PSRAM. A changing
    // foreground cannot replace rows halfway down a scan.
    static uint8_t *frames;
    if (!frames) frames=(uint8_t *)heap_caps_calloc(1,2*240*135+1024,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT);
    if (!frames) return;
    static uint32_t sent[135];
    static bool pending[135];
    static unsigned repair;
    static uint32_t lastRepair;
    static uint8_t row;
    static uint16_t line[LCD_W];
    static uint8_t alert[240*17];
    static AlertFlow flow;
    static uint32_t started;
    const uint32_t now=millis();
    // Keep one level snapshot for the entire scan. The game can keep moving
    // while the C5 receives rows. Menus never replace a map with game pixels.
    static int previousView;
    const int view=gameView+8*glassMode+64*pinned+128*boot;
    static const uint16_t *lastSource;
    static int fx,fy;
    static uint32_t checked;
    static bool direct;
    const bool sendMap=gameView==1 && sensors_lcd_maps();
    const bool reset=direct!=sendMap || view!=previousView || !glassSent || now-glassSent>500 || source!=lastSource;
    if (reset) {
        if (direct && !sendMap) memset(sent,0,sizeof sent);
        direct=sendMap;
        lastSource=source;
        if (!glassSent || now-glassSent>500) memset(sent,0,sizeof sent);
        previousView=view;
        row=0;
    }
    const bool ticker=!boot && !gameView && glassMode==2;
    if (reset && boot) started=now;
#if defined(RB_DOOM) && RB_DOOM
    static uint8_t level[1024];
    static bool mapped;
    const uint32_t mapStart=micros();
    bool mapChanged=false;
    if (!row && gameView) {
        uint8_t *lastMap=frames+2*240*135;
        if (!app_game_map(level)) {
            memset(level,0,sizeof level);
            mono_t waiting={level,128,64};
            mono_render(&waiting,"MAP");
        }
        mapChanged=!mapped || memcmp(level,lastMap,1024)!=0;
        if (mapChanged) memcpy(lastMap,level,1024);
    }
    mapped=gameView!=0;
    if (direct) {
        static uint32_t lastTx;
        static uint8_t seq;
        if (reset || mapChanged || now-lastTx>=500) {
            // A partial transfer never reaches the panel. Refresh even a
            // stationary map periodically so a lost update repairs itself.
            uint8_t packet[131]={0xf5,++seq,0};
            for (uint8_t page=0;page<8;++page) {
                packet[2]=page;
                memcpy(packet+3,level+128*page,128);
                shell_link_send(LINK_T_CMD,LINK_CMD_GROVE_CTL,0,packet,sizeof packet);
            }
            lastTx=now;
            ++glassFrames;
        }
        glassRenderUs=micros()-mapStart;
        glassSent=now;
        return;
    }
#else
    constexpr bool mapped=false,mapChanged=false;
#endif
    bool tickChanged=false;
    if (!row && ticker) {
        tickChanged=flow.update(now);
        if (reset || tickChanged) {
            mono_t panel={alert,240,135};
            flow.draw(panel);
        }
    }
    const bool zoom=!gameView && glassMode==1;
    if (!row) {
      const uint32_t start=micros();
      const bool redraw=reset || boot || tickChanged || (zoom && (fx!=focusX || fy!=focusY)) || now-checked>=1000;
      if (redraw) { fx=focusX; fy=focusY; checked=now; }
      for (int y=0;y<135;++y) {
        uint8_t *pixels=frames+240*y;
        const int x0=zoom ? std::max(0,std::min(LCD_W-240,focusX-120)):0;
        const int sy=zoom ? std::max(0,std::min(LCD_H-135,focusY-67))+y : (2*y+1)*LCD_H/270;
        pending[y]=false;
        if (sent[y] && !redraw && !(mapped ? mapChanged : !ticker && lcdDirty[pinned][sy])) continue;
        if (!boot && !ticker && !mapped) {
            lcdDirty[pinned][sy]=false;
            memcpy(line,source+sy*LCD_W+x0,(zoom?240:LCD_W)*2);
            if (!pinned && !boot && ui_overlay_hits(x0,sy,zoom?240:LCD_W,1))
                ui_overlay_compose(x0,sy,zoom?240:LCD_W,line);
        }

        if (ticker) {
            // RGB332 from blue through white and violet to pink. Pairs of
            // identical scanlines let the C5 combine writes to the panel.
            static constexpr uint8_t ink[20]={
                0x0b,0x0f,0x33,0x57,0x7b,0x9f,0xdf,0xff,0xff,0xdb,
                0xb7,0xaf,0x8b,0x87,0xa7,0xc7,0xe7,0xeb,0xef,0xf3};
            static constexpr uint8_t ramp[]={0x25,0x46,0x4b,0x0f,0x17,0x1f,0x7f,0xff};
            const int index=(y-47)/2;
            const uint8_t color=index>=0 && index<20?ink[index]:0;
            const uint8_t *page=alert+y/8*240;
            const uint8_t mask=1<<(y&7);
            for (int x=0;x<240;++x)
                pixels[x]=!(page[x]&mask)?0:flow.kind?color:ramp[AlertFlow::wave(x/5-flow.step*2)/4];
        } else for (int x=0;x<240;++x) {
            uint8_t pixel;
#if defined(RB_DOOM) && RB_DOOM
            if (mapped) {
                // Fit the full 2:1 map into the 240x135 landscape panel.
                const int mx=(2*x+1)*128/480, my=(2*(y-7)+1)*64/240;
                const bool lit=y>=7 && y<127 && (level[128*(my/8)+mx] & (1u<<(my&7)));
                const int dx=mx-64, dy=my-32;
                pixel=!lit ? 0 : dx*dx+dy*dy<=25 ? 0xfc : 0x1f;
            } else
#endif
            if (boot) pixel=lcd_start_pixel(x,y,now-started);
            else {
                uint16_t rgb=__builtin_bswap16(line[zoom?x:(2*x+1)*LCD_W/480]);
                pixel=((rgb>>8)&0xE0)|((rgb>>6)&0x1C)|((rgb>>3)&3);
            }
            pixels[x]=pixel;
        }
        pending[y]=!sent[y] || memcmp(pixels,pixels+240*135,240)!=0;
      }
      glassRenderUs=micros()-start;
    }
    // Prefer visible changes. Repair stationary content in the background,
    // one row at a time, instead of scheduling a periodic full-screen burst.
    const bool spans=sensors_lcd_spans();
    const unsigned budget=std::min(1554u,std::max(260u,(now-glassSent)*30u));
    unsigned cost=0,writes=0;
    while(row<135) {
        const int y=row;
        if(!pending[y]) { ++row; continue; }
        uint8_t *pixels=frames+240*y, *old=pixels+240*135;
        int lo=0,hi=239;
        if(spans && sent[y]) {
            while(lo<hi && pixels[lo]==old[lo]) ++lo;
            while(hi>lo && pixels[hi]==old[hi]) --hi;
        }
        int runs=1;
        // The C5 sends rectangles, then count/color pairs up to 60 runs,
        // then raw pixels. Pace by bus bytes rather than UART packet length.
        for(int x=lo+1;x<=hi && runs<=60;++x) runs+=pixels[x]!=pixels[x-1];
        unsigned bytes=hi-lo+25;
        if(spans && runs<=4) bytes=10*runs+12;
        else if(spans && runs<=60) bytes=std::min(bytes,unsigned(2*runs+24));
        if(writes && (cost+bytes>budget || writes>=6)) break;
        uint8_t packet[243]={0xF3,row};
        int header=2;
        if(lo || hi!=239) { packet[0]=0xF4; packet[2]=lo; header=3; }
        memcpy(packet+header,pixels+lo,hi-lo+1);
        shell_link_send(LINK_T_CMD,LINK_CMD_GROVE_CTL,0,packet,header+hi-lo+1);
        pending[y]=false;
        memcpy(old+lo,pixels+lo,hi-lo+1);
        sent[y]=now ? now : 1;
        cost+=bytes;
        ++writes; ++row;
    }
    if(row==135) {
        row=0;
        if(writes) ++glassFrames;
        if(cost<260 && writes<5 && now-lastRepair>=32) {
            if(now-sent[repair]>=1500) {
                uint8_t packet[242]={0xF3,uint8_t(repair)};
                memcpy(packet+2,frames+240*repair,240);
                shell_link_send(LINK_T_CMD,LINK_CMD_GROVE_CTL,0,packet,sizeof packet);
                sent[repair]=now;
                lastRepair=now;
            }
            repair=(repair+1)%135;
        }
    }
    glassSent=now;
}
