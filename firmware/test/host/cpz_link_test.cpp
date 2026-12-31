#include "cpz_link.h"
#include "sense_store.h"
#include "sense_core.h"
#include <cassert>
#include <cmath>
#include <cstdio>
using namespace cpzlink;
int main() {
    uint8_t a[]={1,2,3}, b[]={3,2,1};
    Receiver r{};
    int n=0;
    auto apply=[&](uint8_t ch){assert(ch=='a'); ++n; return true;};
    Frame f={1,Focus,{},1,1,0,0};
    assert(r.accept(a,f,1,apply) && !r.grant);
    f={1,Edit,{},1,2,19,'a'};
    assert(r.accept(a,f,2,apply) && r.result==Refused && !n);
    r.grant=19;
    f.seq++;
    assert(!r.accept(b,f,3,apply));
    assert(r.accept(a,f,3,apply) && r.result==Applied);
    assert(r.accept(a,f,300,apply) && n==1 && r.seen==3);
    f.seq++; f.value=13;
    assert(!r.accept(a,f,400,apply));
    f.value=8; f.session++;
    assert(!r.accept(a,f,500,apply));
    f.session--;
    assert(!r.accept(a,f,2503,apply) && !r.grant && n==1);
    f={1,Focus,{},2,1,0,0};
    assert(r.accept(a,f,UINT32_MAX-100,apply) && r.live(10));
    r.grant=8;
    f.op=Ping; f.seq++;
    assert(r.accept(a,f,15,apply) && !r.grant);
    uint8_t body[240];
    const char *s=R"("usb":2,"cpu":435,"temp":212,"rh":500,"pluto":2,"oak":1,"c":432,"kind":"cardputer")";
    size_t len=sense_pack(body,sizeof body,a,1,0,s,strlen(s));
    assert(len && sense_store_put(body,len,100)>=0);
    auto rec=sense_store_at(0);
    assert(rec && rec->cpz.cpu==43.5 && rec->cpz.rh==50 && rec->cpz.c==432 && rec->cpz.pluto==2);
    s=R"("usb":0,"oak":0,"kind":"cardputer")";
    len=sense_pack(body,sizeof body,a,2,0,s,strlen(s));
    sense_store_put(body,len,120);
    assert(rec->cpz.usb==0 && std::isnan(rec->cpz.c));
    puts("PASS cpz_link_test");
}
