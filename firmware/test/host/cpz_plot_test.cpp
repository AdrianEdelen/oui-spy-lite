#include "cpz_plot.h"
#include <cassert>
#include <cstdio>
#include <string>
int main() {
    uint8_t payload[78]={};
    auto parse=[&](const std::string &line) { return cpzplot::parse(line.data(), line.size(),payload); };
    std::string bins="z"+std::string(70,'0')+"b";
    assert(parse("6000000 61440 "+bins));
    assert(payload[0]==0x80 && payload[1]==0x8d && payload[2]==0x5b && !payload[3]);
    assert(!payload[4] && payload[5]==240);
    assert(payload[6]==35 && payload[77]==11);
    for (int i=7;i<77;i++) assert(payload[i]==0);
    for (auto bad:{"0 100 ","6000001 1 ","1 0 ","1 61441 ","-3 25 ","1 2  "})
        assert(!parse(bad+bins));
    assert(!parse("1 2 "+bins+"0"));
    assert(!parse("1 2 "+bins.substr(1)));
    assert(!parse("1 2 !"+bins.substr(1)));
    assert(!parse("1 2 A"+bins.substr(1)));
    assert(!parse("1 2 "+std::string(72,'\0')));
    puts("PASS cpz_plot_test");
}
