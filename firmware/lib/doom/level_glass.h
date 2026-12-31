#pragma once
#include <stdint.h>
#include <math.h>

// 128 x 64 monochrome, page order. Clip along the major axis before stepping.
static inline void lg_pixel(uint8_t *p, int x, int y, int on) {
    if ((unsigned)x >= 128 || (unsigned)y >= 64) return;
    uint8_t *b = p + x + (y >> 3) * 128;
    if (on) *b |= 1u << (y & 7);
    else *b &= ~(1u << (y & 7));
}
static inline void lg_line(uint8_t *p, int x, int y, int u, int v) {
    if ((x<0 && u<0) || (x>=128 && u>=128) || (y<0 && v<0) || (y>=64 && v>=64)) return;
    int dx=u-x, dy=v-y;
    int steep = (dy<0?-dy:dy) > (dx<0?-dx:dx);
    int a=steep?y:x, b=steep?x:y, c=steep?v:u, d=steep?u:v;
    if (a==c) { lg_pixel(p,x,y,1); return; }
    if (a>c) { int t=a;a=c;c=t;t=b;b=d;d=t; }
    int end=steep?63:127;
    if (end>c) end=c;
    for (int i=a<0?0:a; i<=end; ++i) {
        int j=b+(i-a)*(d-b)/(c-a);
        lg_pixel(p,steep?j:i,steep?i:j,1);
    }
}
// Leave a dark halo so the heading stays visible next to a wall.
static inline void lg_player(uint8_t *p, float radians) {
    for(int j=-5;j<=5;++j) for(int i=-5;i<=5;++i)
        if(i*i+j*j<=25) lg_pixel(p,64+i,32+j,0);
    float x=cosf(radians), y=-sinf(radians);
    int a=64+(int)roundf(4*x), b=32+(int)roundf(4*y);
    for(int i=-3;i<=3;++i)
        lg_line(p,a,b,64+(int)roundf(-2*x-i*y),32+(int)roundf(-2*y+i*x));
}
