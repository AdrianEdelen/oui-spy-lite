#pragma once
#include "mono_core.h"
#include <stdio.h>

// Native Glass list: two 25px rows below the heading. Pixel clipping keeps
// long SSIDs inside the panel, with a pause before the name starts moving.
struct GlassRow {
    char name[49], tag[9];
    int rssi;
    uint32_t seen;
};
struct GlassList {
    const char *title;
    int count;
    GlassRow rows[2];
};
static inline void glass_line(mono_t &m, const char *text, int y, int offset=0) {
    for (int i=0; text[i]; ++i) {
        int x=8*i-offset;
        if (x>=128) break;
        if (x+6<=0) continue;
        uint16_t bits=font3x5_glyph(text[i]);
        for (int j=0; j<15; ++j) if (bits & (1u<<(14-j))) {
            int left=x+2*(j%3);
            if (left>=0) mono_fill(&m,left,y+2*(j/3),2,2);
            else if (left==-1) mono_fill(&m,0,y+2*(j/3),1,2);
        }
    }
}
static inline void glass_list_draw(mono_t &m, const GlassList &list, uint32_t now) {
    static char previous[2][49];
    static uint32_t since[2];
    memset(m.fb,0,1024);
    char buf[32];
    snprintf(buf,sizeof buf,"%-11.11s%5d",list.title,list.count);
    glass_line(m,buf,0);
    mono_fill(&m,0,12,128,1);
    if (!list.count) {
        glass_line(m,"WAITING",34,-37);
        return;
    }
    for (int i=0;i<2;++i) {
        const GlassRow &row=list.rows[i];
        if (!row.name[0]) continue;
        if (strcmp(previous[i],row.name)) {
            memcpy(previous[i],row.name,sizeof row.name);
            since[i]=now;
        }
        const int over=mono_width((int)strlen(row.name),2)-128;
        int offset=0;
        if (over>0) {
            int step=(int)(((now-since[i])/40)%(over+50))-25;
            offset=step<0 ? 0 : step>over ? over : step;
        }
        int y=15+26*i;
        glass_line(m,row.name,y,offset);
        unsigned age=(now-row.seen)/1000;
        char signal[8]="";
        if (row.rssi) snprintf(signal,sizeof signal,"%d",row.rssi);
        snprintf(buf,sizeof buf,"%-7.7s%4.4s%4u%c",row.tag,signal,
                 age<60?age:age<3600?age/60:age/3600,age<60?'S':age<3600?'M':'H');
        glass_line(m,buf,y+12);
    }
}

struct DashNode;
void glass_node_row(GlassRow &, const DashNode &);
bool dash_glass_list(GlassList &);
bool mesh_glass_list(GlassList &);
bool wardrive_glass_list(GlassList &);
