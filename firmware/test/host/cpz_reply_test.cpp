// Exercise the actual home handler with a lossy mock radio.
#include <cassert>
#include <cstdio>
#include "cpz_link.h"
static unsigned now, sent, applied, hold;
static bool sealed=true, ota;
static struct { bool enabled,home; } meshCfg{true,true};
static const int RBM_UP=1, s_state=1;
static bool meshKeySet() { return true; }
static bool meshSealed() { return sealed; }
static bool meshOtaBusy() { return ota; }
static const char *meshTxRateName() { return "lr250k"; }
static unsigned millis() { return now; }
static void meshHoldRadio(unsigned ms) { hold=ms; }
static cpzlink::Frame last;
bool meshCpzSend(const cpzlink::Frame& f) { last=f; ++sent; return sent%2==0; }
#include "cpz_bridge.inc"
static cpzlink::Receiver rx{};
bool cpzUiReceive(const uint8_t* id,const cpzlink::Frame& f,cpzlink::Frame& reply) {
    if (!rx.accept(id,f,now,[](uint8_t){ ++applied; return true; })) return false;
    reply.value=rx.result;
    reply.grant=rx.grant;
    return true;
}
int main() {
    using namespace cpzlink;
    uint8_t id[]={1,2,3};
    Frame f={1,Focus,{},12,1,0,0};
    sealed=false; cpzReceive(id,f); assert(!sent);
    sealed=true; cpzReceive(id,f); assert(sent==1 && hold>=43);
    now=42; cpzReplyTick(); assert(sent==1);
    now=43; cpzReplyTick(); assert(sent==2 && last.value==Ready);
    rx.grant=123;
    f={1,Edit,{},12,2,123,'z'};
    cpzReceive(id,f); now+=45; cpzReplyTick();
    assert(sent==4 && applied==1 && last.value==Applied && !memcmp(id,last.target,3));
    cpzReceive(id,f); assert(applied==1 && sent==5);
    now+=150; cpzReplyTick(); assert(sent==5);
    f.seq++; cpzReceive(id,f); now+=45; ota=true; cpzReplyTick();
    assert(sent==6 && applied==2);
    puts("PASS cpz_reply_test");
}
