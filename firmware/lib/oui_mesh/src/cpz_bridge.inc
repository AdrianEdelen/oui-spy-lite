// Local USB only. Never forward raw USB streams, shell commands or typed text
// to a phone console. The fleet envelope authenticates every radio packet.
#include "cpz_link.h"
#pragma push_macro("Serial")
#undef Serial
extern bool meshCpzHome(uint8_t*);
extern bool meshCpzSend(const cpzlink::Frame&);
extern bool meshSendPluto(const uint8_t*);
static bool cpzRadioUp() {
    return s_state==RBM_UP && meshCfg.enabled && meshKeySet() && meshSealed() &&
           !meshOtaBusy() && !strcmp(meshTxRateName(),"lr250k");
}
#if defined(BOARD_OUISPY_XIAO) && !defined(RB_MESH_BRIDGE)
#define CPZ_USB_BRIDGE
#include "cpz_plot.h"
static bool cpzEnabled;
static uint32_t cpzLastAck, cpzLastSend, cpzLastData;
static cpzlink::Frame cpzPending;
static uint8_t cpzPeer[3];
static void cpzClear() {
    cpzLastAck=cpzLastSend=cpzLastData=0;
    cpzPending={};
}
static void cpzLoad() {
    Preferences p;
    if (p.begin("cpzbridge",true)) {
        cpzEnabled=p.getBool("on",false);
        p.end();
    }
}
static bool cpzRemote() {
    return cpzEnabled && Serial && !meshCfg.home && cpzRadioUp() && meshHomeHeard() && meshLinkFresh();
}
static bool cpzOnline() {
    uint8_t id[3];
    return cpzRemote() && cpzLastAck && millis()-cpzLastAck<3000 &&
           meshCpzHome(id) && !memcmp(id,cpzPeer,3);
}
void cpzReceive(const uint8_t *id,const cpzlink::Frame &f) {
    if (!cpzRemote() || f.op!=cpzlink::Reply || !cpzPending.session ||
        memcmp(cpzPending.target,id,3) || f.session!=cpzPending.session ||
        f.seq!=cpzPending.seq || millis()-cpzLastSend>=2000) return;
    cpzLastAck=millis();
    memcpy(cpzPeer,id,3);
    cpzPending={};
    Serial.printf("CPZACK %08lX %lu %u %08lX %02X%02X%02X\n",
        (unsigned long)f.session,(unsigned long)f.seq,f.value,(unsigned long)f.grant,id[0],id[1],id[2]);
}
static void cpzDownlink(const uint8_t *body,uint8_t len) {
    uint8_t self[3];
    if (!cpzOnline() || len<SENSE_HDR) return;
    meshSelfId(self);
    if (!memcmp(self,body,3)) return;
    char line[SENSE_LINE_MAX];
    if (sense_line(line,sizeof line,body,len)>0)
        Serial.printf("CPZ%s\n",line);
}
static bool cpzNumber(const char *name,int v) {
    if (!strcmp(name,"cpu")) return v>=-450 && v<=1300;
    if (!strcmp(name,"bat")) return v>=0 && v<=100;
    if (!strcmp(name,"temp")) return v>=-450 && v<=1300;
    if (!strcmp(name,"rh")) return v>=0 && v<=1000;
    if (!strcmp(name,"l") || !strcmp(name,"c") || !strcmp(name,"r")) return v>=0 && v<=10000;
    if (!strcmp(name,"usb")) return v>=0 && v<=255;
    if (!strcmp(name,"pluto")) return v>=0 && v<=2;
    return (!strcmp(name,"oak") || !strcmp(name,"wifi") || !strcmp(name,"bt") ||
            !strcmp(name,"i2c") || !strcmp(name,"ir")) && (v==0 || v==1);
}
static bool cpzData(const String &rest) {
    static uint16_t seq;
    if ((cpzLastData && millis()-cpzLastData<900) || rest.length()>200) return false;
    JsonDocument doc;
    if (deserializeJson(doc,rest) || !doc.is<JsonObject>()) return false;
    JsonObject obj=doc.as<JsonObject>();
    if (!obj.size()) return false;
    for (JsonPair kv:obj) {
        const bool cell=!strcmp(kv.key().c_str(),"lte");
        if (!strcmp(kv.key().c_str(),"air")) {
            if (!kv.value().is<const char*>()) return false;
            JsonString frames=kv.value().as<JsonString>();
            if (!frames.size() || frames.size()>84 || frames.size()%28 ||
                strspn(frames.c_str(),"0123456789abcdef")!=frames.size()) return false;
            continue;
        }
        if (cell || !strcmp(kv.key().c_str(),"ids")) {
            if (!kv.value().is<const char*>()) return false;
            JsonString ids=kv.value().as<JsonString>();
            if ((cell ? (ids.size()!=16 && (ids.size()<40 || ids.size()>70 || (ids.size()-40)%6)) : (ids.size()>128 || ids.size()%8)) || strspn(ids.c_str(),"0123456789abcdef")!=ids.size()) return false;
            continue;
        }
        if (!kv.value().is<int>() || !cpzNumber(kv.key().c_str(),kv.value().as<int>())) return false;
    }
    obj["kind"]="cardputer";
    char text[SENSE_TEXT_MAX+3];
    size_t n=serializeJson(doc,text,sizeof text);
    if (n<3 || n>sizeof(text)-1 || text[n-1]!='}') return false;
    text[n-1]=0;
    uint8_t id[3],body[SENSE_HDR+SENSE_TEXT_MAX];
    meshSelfId(id);
    size_t count=sense_pack(body,sizeof body,id,++seq,0,text+1,n-2);
    if (!count || !meshSendSense(body,count)) return false;
    cpzLastData=millis();
    meshOnSense(id,body,count);
    return true;
}
static void cpzUsbCommand(const String &verb,const String &rest) {
    if (verb=="cpzbridge") {
        if (rest=="on" || rest=="off") {
            Preferences p;
            if (!p.begin("cpzbridge",false) || !p.putBool("on",rest=="on")) {
                Serial.println("ERR cpzbridge save"); return;
            }
            p.end();
            cpzEnabled=rest=="on";
            cpzClear();
        } else if (rest.length() && rest!="status") {
            Serial.println("ERR cpzbridge on|off|status"); return;
        }
        Serial.printf("OK cpzbridge v=2 on=%d role=%s rate=%s ch=%u encrypted=%d home=%d linked=%d\n",
          cpzEnabled,meshCfg.home?"home":"remote",cpzRadioUp()?"lr250k":"off",meshCfg.channel,
          meshSealed(),meshHomeHeard(),cpzOnline());
        return;
    }
    if (verb=="cpzplot") {
        uint8_t plot[78];
        if (!cpzOnline()) Serial.println("ERR cpzplot offline");
        else if (!cpzplot::parse(rest.c_str(),rest.length(),plot)) Serial.println("ERR cpzplot format");
        else if ((cpzPending.session && cpzPending.op==cpzlink::Edit) || !meshSendPluto(plot)) Serial.println("ERR cpzplot busy");
        else Serial.println("OK cpzplot queued");
        return;
    }
    if (verb=="cpzdata") {
        Serial.println(cpzOnline() && cpzData(rest)?"OK cpzdata queued":"ERR cpzdata unavailable");
        return;
    }
    if (!cpzRemote()) { Serial.println("ERR cpzlink offline"); return; }
    unsigned session,seq,op,grant,key;
    int used=0;
    if (sscanf(rest.c_str(),"%8x %10u %1u %8x %3u%n",&session,&seq,&op,&grant,&key,&used)!=5 ||
        used!=(int)rest.length() || key>126 || op>cpzlink::Edit) {
        Serial.println("ERR cpzlink format"); return;
    }
    cpzlink::Frame f={1,(uint8_t)op,{},session,seq,grant,(uint8_t)key};
    if (!f.valid() || !meshCpzHome(f.target) || (op==cpzlink::Edit && !cpzOnline()) ||
        (cpzLastSend && millis()-cpzLastSend<35) || !meshCpzSend(f)) {
        Serial.println("ERR cpzlink busy"); return;
    }
    // Stay on the fleet channel for the reply even if a local scan is due.
    meshHoldRadio(95);
    cpzPending=f;
    cpzLastSend=millis();
}
#elif !defined(BOARD_OUISPY_XIAO)
#define CPZ_HOME_REPLY
// A second, independently sealed copy reduces loss on the broadcast link.
// Only the newest reply is retained. No key or UI callback is replayed.
static cpzlink::Frame cpzRepeat;
static uint32_t cpzReplyAt;
static void cpzReplyTick() {
    if (!cpzRepeat.session) return;
    uint32_t age=millis()-cpzReplyAt;
    if (age<43) return;
    if (age<140 && meshCfg.home && cpzRadioUp()) meshCpzSend(cpzRepeat);
    cpzRepeat={};
}
extern bool cpzUiReceive(const uint8_t*,const cpzlink::Frame&,cpzlink::Frame&) __attribute__((weak));
void cpzReceive(const uint8_t *id,const cpzlink::Frame &f) {
    if (!meshCfg.home || !cpzRadioUp() || f.op==cpzlink::Reply || !cpzUiReceive) return;
    cpzlink::Frame reply={1,cpzlink::Reply,{},f.session,f.seq,0,0};
    memcpy(reply.target,id,3);
    if (cpzUiReceive(id,f,reply)) {
        meshHoldRadio(65);
        meshCpzSend(reply);
        cpzRepeat=reply;
        cpzReplyAt=millis();
    }
}
#endif
#pragma pop_macro("Serial")
