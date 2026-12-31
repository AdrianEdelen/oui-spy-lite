#pragma once
#include <stdint.h>
#include <string.h>

// One UART line per key. A zero byte is a heartbeat, never a keystroke.
struct GroveKeys {
    uint32_t seen = 0;
    int last = -1;
    bool armed = false;
    bool connected(uint32_t now) const { return last >= 0 && now - seen < 2500; }

    int read(const char *line, int len, uint32_t now) {
        if (len != 11 || memcmp(line,"UCPZ ",5)) return -1;
        unsigned v = 0;
        for (int i=5;i<len;++i) {
            char c = line[i];
            int d = c>='0' && c<='9' ? c-'0' : c>='A' && c<='F' ? c-'A'+10 : -1;
            if (d < 0) return -1;
            v = (v<<4) | d;
        }
        int seq=v>>16, key=(v>>8)&255;
        if ((seq ^ key ^ 0xA5) != (v&255) || (key && key!=8 && (key<32 || key>126))) return -1;
        if (!connected(now)) { last=-1; armed=false; }
        if (last==seq || (key && last<0)) return -1;
        seen=now;
        last=seq;
        return armed ? key : 0;
    }
};
