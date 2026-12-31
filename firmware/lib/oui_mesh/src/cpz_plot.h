#pragma once
#include <stdint.h>
#include <stddef.h>

// Center and span in kHz followed by 72 peak levels. Match MESH_T_PLUTO.
namespace cpzplot {
inline bool number(const char *&p,const char *end,unsigned max,uint32_t &v) {
    v=0;
    while (p<end && *p>='0' && *p<='9') {
        v=v*10+(*p++-'0');
        if (v>max) return false;
    }
    return v && p<end && *p++==' ';
}
inline bool parse(const char *p,size_t n,uint8_t (&out)[78]) {
    if (!p || n>86) return false;
    const char *end=p+n;
    uint32_t center,span;
    if (!number(p,end,6000000,center) || !number(p,end,61440,span) || end-p!=72) return false;
    for (unsigned i=0;i<4;i++) out[i]=uint8_t(center>>(8*i));
    out[4]=uint8_t(span);
    out[5]=uint8_t(span>>8);
    for (unsigned i=0;i<72;i++) {
        char c=p[i];
        if (c>='0' && c<='9') out[6+i]=c-'0';
        else if (c>='a' && c<='z') out[6+i]=c-'a'+10;
        else return false;
    }
    return true;
}
}
