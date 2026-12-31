// Standalone, passive C5 LTE FDD cell search. A PCI is local to a carrier,
// never a unique site ID. Log receiver fixes only through the SD log policy.
#include <Arduino.h>
#include "apps.h"
#include "lte_identity.h"
#include "plmn_names.h"
#include "sense_store.h"
extern const sense_rec_t *meshPluto();
#include "sdr_link.h"
#include "ui_kit.h"
#include "shell.h"
#include "rb_wardrive.h"
#include "sd_log.h"
#include "rb_gps.h"
#include "launcher.h"
#include "rb_out_redirect.h"

namespace {
struct Range { const char *label; unsigned first,last; };
const Range bands[]={{"B1/4/66",2110500,2199500},{"B30",2350500,2359500},{"B7",2620500,2689500}};
struct Hit { unsigned khz; int pci,p,s; uint32_t seen; unsigned count; uint32_t first; int peakP,peakS,trim; double lat,lon; float accuracy; GpsUse source; unsigned mib; char sib[55]; };
Hit hits[32];
int used,page,selected=-1,band,filter,pass,failure;
unsigned khz;
uint32_t drawn;
bool owned,held,remote,focused,linkFailed;
uint32_t sampleAt;
uint32_t retryAt,phoneAt;
bool phoneOwned;
int cursor;
unsigned probes,repeatCount,hunt,master;
int bestP,bestS;
// Try the crystal correction observed on the bench first, then cover the full range.
const int offsets[]={-2,0,-1,1,2,-3,3,-4,4};
const int raster[]={0,2,1,3,4};
void restart(){
    focused=false;
    band=filter?filter-1:0;
    pass=0;master=hunt=0;repeatCount=probes=0;bestP=bestS=0;
    khz=bands[band].first+4500;
    failure=0;
}
void advance(){
    if(focused){pass=(pass+1)%9;return;}
    // Cover the full 100 kHz raster
    // in interleaved 500 kHz sweeps. Revisit with crystal error hypotheses.
    // Try common 5 MHz centers first. Later passes fill the gaps.
    if (pass<9) {
        khz+=5000;
        if(khz<=bands[band].last) return;
        if(filter || ++band==3){band=filter?filter-1:0; ++pass;}
        khz=bands[band].first+(pass<9?4500:0);
        return;
    }
    khz+=500;
    if(khz<=bands[band].last) return;
    if(filter || ++band==3){
        band=filter?filter-1:0;
        pass=(pass+1)%54;
    }
    khz=bands[band].first+(pass<9?4500:100*raster[(pass-9)/9]);

}

void record(int pci,int p,int s,unsigned mib,const char *sib){
    char line[256];
    int n=snprintf(line,sizeof line,R"({"unit":"%s","s":"lte","khz":%u,"pci":%d,"pss":%d,"sss":%d,"wardrive":%d,"trim_khz":%d,"mib":%u,"sib":"%s"})",
                   remote?"Pluto":"C5",khz,pci,p,s,int(wdOn()),remote?0:offsets[pass%9]*10,mib,sib);
    if(n>0 && n<(int)sizeof line) sdlog_sensor(line,n);
    int i=0;
    while(i<used && (hits[i].khz!=khz || hits[i].pci!=pci)) ++i;
    if(i==used){
        if(used<32) ++used;
        else {
            i=0;
            for(int j=1;j<32;j++)
                if(millis()-hits[j].seen>millis()-hits[i].seen) i=j;
        }
        hits[i]={khz,pci,0,0,0,0,millis(),0,0,0};
    }
    auto &h=hits[i];
    if(mib && h.mib && ((h.mib^mib)&0x1cfc0000))h.sib[0]=0;
    if(mib) h.mib=mib;
    if(*sib)strcpy(h.sib,sib);
    h.peakP=max(h.peakP,p);h.peakS=max(h.peakS,s);h.trim=remote?0:offsets[pass%9];
    h.p=p;h.s=s;h.seen=millis();++h.count;
    // Store the receiver fix at the observation, never at poll time.
    uint32_t fix=0;
    if(remote || !gpsFix(h.lat,h.lon,h.accuracy,&h.source,&fix) || millis()-fix>5000)
        h.source=GPS_USE_NONE;
}
void draw(){
    drawn=millis();
    ui_canvas_t *c=ui_screen();
    if(!c->px) return;
    uc_fill(c,0,0,LCD_W,LCD_H,C_BLACK);
    char t[64];
    snprintf(t,sizeof t,"%d HITS",used);
    ui_header(c,"CELL",held?"HOLD":remote?"PLUTO > C5":meshPluto()?"C5 > PLUTO":"LTE RX",t,C_CYAN);
    if(remote && !held && (!sampleAt || millis()-sampleAt>5000)){
        uc_text_c(c,0,LCD_W,66,meshPluto()?"WAITING FOR PLUTO":"MESH OFFLINE",2,C_YELLOW);
    } else if(!remote && (!owned || sdr_phase()!=SDRP_RUN || failure<0)){
        const char *msg=linkFailed?"C5 LINK DOWN":!owned?"C5 BUSY":failure==-1?"UPDATE C5 SDR":failure==-2?"NO CELL REPLY":sdr_phase_text();
        uc_text_c(c,0,LCD_W,54,msg,2,C_YELLOW);
        uc_text_c(c,0,LCD_W,85,!owned?"WAITING FOR C5":failure==-1?"CELL FIRMWARE NEEDED":sdr_phase()==SDRP_NOIMAGE?"INSTALL C5 SDR":"AUTO LTE SEARCH",2,C_DIM);
    } else if(selected>=0){
        const auto &h=hits[selected];
        snprintf(t,sizeof t,"%u.%u MHZ   PCI %d",h.khz/1000,(h.khz%1000)/100,h.pci);
        uc_text_c(c,0,LCD_W,23,t,2,C_WHITE);
        const char *range=h.khz<2200000?(h.khz<2155000?"B1/4/66":h.khz<2170000?"B1/66":"B66"):h.khz<2400000?"B30":"B7";
        snprintf(t,sizeof t,"%s NID1 %d NID2 %d",range,h.pci/3,h.pci%3);
        if(*h.sib){
            const char *net=h.sib+18;
            snprintf(t,sizeof t,"%.3s-%.*s %.15s",net,net[5]=='f'?2:3,net+3,plmn_name(net));
        }
        uc_text_c(c,0,LCD_W,44,t,2,C_CYAN);
        snprintf(t,sizeof t,"PSS %d%%    SSS %d%%",h.p,h.s);
        uc_text_c(c,0,LCD_W,65,t,2,C_WHITE);
        snprintf(t,sizeof t,"PEAK %d / %d%%",h.peakP,h.peakS);
        if(*h.sib)snprintf(t,sizeof t,"TAC %.4s ECI %.7s",h.sib,h.sib+5);
        uc_text_c(c,0,LCD_W,86,t,2,C_CYAN);
        snprintf(t,sizeof t,"%u HITS   %lus AGO",h.count,(unsigned long)((millis()-h.seen)/1000));
        if(*h.sib){
            char hex[3]={h.sib[12],h.sib[13],0};
            snprintf(t,sizeof t,"B%u  %s  %u PLMN",(unsigned)strtoul(hex,nullptr,16),(h.sib[15]&4)?"OPEN":"BARRED",(unsigned)(strlen(h.sib)-18)/6);
        }
        uc_text_c(c,0,LCD_W,107,t,2,C_WHITE);
        if(h.mib){
            const char *bw[]={"1.4","3","5","10","15","20"};
            snprintf(t,sizeof t,"%s MHZ %u PORT SFN %u",bw[(h.mib>>21)&7],h.mib>>26,((h.mib>>8)&1020)|((h.mib>>24)&3));
        }else snprintf(t,sizeof t,"TRIM %+d KHZ  TAP BACK",h.trim*10);
        uc_text_c(c,0,LCD_W,130,t,2,C_DIM);
    } else {
        snprintf(t,sizeof t,"%s  %u.%u  %s",bands[band].label,khz/1000,khz%1000/100,held?"HOLD":"MHZ");

        uc_text_c(c,0,LCD_W,23,t,2,C_CYAN);
        uc_fill(c,8,40,LCD_W-16,2,C_DARK);
        uc_fill(c,8,40,1+(LCD_W-18)*(khz-bands[band].first)/(bands[band].last-bands[band].first),2,C_CYAN);
        if(!used) {
            snprintf(t,sizeof t,"%u CHECKS",probes);
            uc_text_c(c,0,LCD_W,60,t,2,C_WHITE);
            uc_text_c(c,0,LCD_W,86,held?"TAP RUN TO SCAN":"SEARCHING FOR LTE",2,C_DIM);
        }
        for(int j=0;j<3 && page*3+j<used;j++){
            auto &h=hits[page*3+j];
            snprintf(t,sizeof t,"%u.%u  PCI %3d  %lus",h.khz/1000,h.khz%1000/100,h.pci,(unsigned long)((millis()-h.seen)/1000));
            uc_text(c,9,50+22*j,t,2,h.count>1?C_CYAN:C_WHITE);
        }
        ui_button(c,4,116,103,28,UI_NORMAL,focused?"SWEEP":filter?bands[filter-1].label:"ALL",C_TITLE,NULL,0);
        ui_button(c,110,116,99,28,UI_NORMAL,held?"RUN":"HOLD",C_TITLE,NULL,0);
        snprintf(t,sizeof t,"%d / %d",page+1,used?(used+2)/3:1);
        ui_button(c,212,116,104,28,UI_NORMAL,t,C_TITLE,NULL,0);
    }
    ui_push_all();
}
void startScan(){
    linkFailed=false;
    owned=remote || sdr_cell_begin();
    sampleAt=0;
    retryAt=millis()+2000;
    filter=page=0;
    held=false;
    restart();
    Serial.printf("[CELL] foreground=%d wardrive=%d history=%d\n",owned,wdOn(),used);
}
void source(bool mesh){
    if(mesh!=remote){
        if(owned && !remote) sdr_cell_end();
        remote=mesh;
        used=cursor=0;
        selected=-1;
    }
    startScan();
}
void enter(){
    if(!ui_theme_redrawing()){
        page=0;selected=-1;held=false;
        source(meshPluto()!=nullptr);
    }
    draw();
}
void leave(){
    phoneOwned=false;
    if(owned && !remote) sdr_cell_end();
    owned=held=false;
    selected=-1;
}
void probe(){
    if(held || failure<0) return;
    int pci,p,s,mib;char sib[55];
    int rc=sdr_cell_poll(khz,offsets[pass%9],&pci,&p,&s,&mib,sib);
    if(rc<0) failure=rc;
    if(rc!=1) return;
    linkFailed=false;
    ++probes;
    if(p>bestP) bestP=p;
    if(s>bestS) bestS=s;
    if(pci>=0) record(pci,p,s,mib,sib);
    if (pci>=0)
        Serial.printf("[CELL] samples=%u khz=%u trim=%d peak=%d/%d pci=%d cells=%d\n",
                      probes,khz,offsets[pass%9],bestP,bestS,pci,used);
    // The first sync hit can be in subframe 5 or too near the end of
    // the dump for PBCH. Revisit this frequency with the same trim.
    if(mib)master=0;
    if(*sib)hunt=0;
    else if(hunt){if(--hunt)return;repeatCount=0;advance();return;}
    else if((mib>>26)==2 && ((mib>>21)&7)>=2 && ((mib>>21)&7)<=3 && !(mib&(1<<20))){
        hunt=64;repeatCount=0;return;
    }
    else if(!mib && master){
        if(--master)return;
        repeatCount=0;advance();return;
    }else if(!mib && pci>=0){
        master=24;return;
    }
    // A burst covers 0.8 ms of the 5 ms synchronization interval.
    if(pci>=0 || ++repeatCount>=(pass<9?5u:2u)){
        repeatCount=0;
        advance();
    }
}
void readMesh(){
    auto r=meshPluto();
    if(!r || held || r->sense_ms==sampleAt || !r->cpz.lte[0] || millis()-r->sense_ms>3000) return;
    unsigned freq,pci,p,s,mib=0;
    char packed[17]={};memcpy(packed,r->cpz.lte,16);
    const char *sib=r->cpz.lte+16;
    uint64_t value=strtoull(packed,nullptr,16);
    if(*sib && (!(value>>63) || !valid_sib(sib)))return;
    if(value>>63){
        unsigned f=(value>>52)&2047;
        if(f>=1673)return;
        freq=f<891?2110500+100*f:f<982?2350500+100*(f-891):2620500+100*(f-982);
        pci=(value>>43)&511;p=(value>>36)&127;s=(value>>29)&127;
        mib=value&0x1fffffff;
        unsigned ports=mib>>26;
        if((ports!=1 && ports!=2 && ports!=4) || ((mib>>21)&7)>5 || pci>503)return;
    }else{
        freq=value>>32;pci=(value>>16)&65535;p=(value>>8)&255;s=value&255;
    }
    if(p>100 || s>100 || (pci>503 && pci!=65535))return;
    for(int i=0;i<3;i++){
        if((!filter || filter==i+1) && freq>=bands[i].first && freq<=bands[i].last){
            sampleAt=r->sense_ms;
            band=i;khz=freq;++probes;
            if(pci<=503)record(pci,p,s,mib,sib);
            break;
        }
    }
}
void tick(){
    if(phoneOwned && millis()-phoneAt>8000 && shell_active_app()==APP_IDX_cell){
        shell_home();
        return;
    }
    if(remote){readMesh();if(millis()-drawn>=180)draw();return;}
    if((int32_t)(millis()-retryAt)>=0){
        if(!owned) startScan();
        else if(sdr_phase()==SDRP_FAIL){linkFailed=true;sdr_retry();}
        else if(failure==-2) failure=0;
        retryAt=millis()+2000;
    }
    if(owned) probe();
    if(millis()-drawn>=180) draw();
}
bool back(){
    if(selected<0) return false;
    selected=-1;draw();return true;
}
bool touch(touch_event_t ev,int x,int y){
    if(ev!=TOUCH_TAP) return false;
    phoneOwned=false;
    if(back()) return true;
    if(y<23 && (remote || meshPluto())) {source(!remote);draw();return true;}
    if(!remote && (!owned || failure<0 || sdr_phase()!=SDRP_RUN)){
        return true;
    } else if(y>=112){
        if(x<108){filter=focused?0:(filter+1)%4;restart();held=false;}
        else if(x<211) held=!held;
        else if(used) page=(page+1)%((used+2)/3);
    } else if(y>=46){
        int index=page*3+(y-46)/22;
        if(index<used) selected=index;
    }
    draw();return true;
}
}
unsigned cellMeshLease(){return remote && owned && !held ? 0xA6000000u|filter : 0;}
const App k_app_cell={"CELL",enter,leave,tick,touch,nullptr,false,true,nullptr,back};

// Only a phone-launched session expires. A local tap takes over ownership.
// Rotate through retained rows in small packets for the BLE console.
void cell_console(const String &rest){
    if(rest=="open" && shell_active_app()!=APP_IDX_cell){
        shell_launch(APP_IDX_cell, LaunchTone::Silent);
        phoneOwned=shell_active_app()==APP_IDX_cell;
        cursor=0;
    }
    if(rest=="close" && phoneOwned && shell_active_app()==APP_IDX_cell) shell_home();
    const bool active=shell_active_app()==APP_IDX_cell;
    if(active && (rest=="poll" || rest=="open")) phoneAt=millis();
    if(active && ((rest=="pluto" && meshPluto() && !remote) || (rest=="c5" && remote))){
        source(!remote);phoneAt=millis();draw();
    }
    if(active && !remote && owned && rest.startsWith("tune ")){
        unsigned f;char extra;
        if(sscanf(rest.c_str(),"tune %u%c",&f,&extra)==1 && f%100==0){
            for(int i=0;i<3;i++)if(f>=bands[i].first && f<=bands[i].last){
                filter=i+1;restart();focused=true;khz=f;
                selected=-1;held=false;phoneAt=millis();break;
            }
        }
    }
    if(active && !remote && rest=="sweep"){filter=0;restart();held=false;phoneAt=millis();}
    const char *state=!active?"closed":remote?(held?"hold":sampleAt && millis()-sampleAt<=5000?"rx":"waiting"):!owned?"busy":failure==-1?"update":failure==-2?"retry":
        sdr_phase()==SDRP_NOIMAGE?"missing":linkFailed?"offline":sdr_phase()!=SDRP_RUN?"starting":held?"hold":"rx";
    Serial.printf("CELL {\"state\":\"%s\",\"khz\":%u,\"checks\":%u,\"total\":%d,\"pass\":%d,\"trim\":%d,\"mesh\":%d,\"pluto\":%d,\"focus\":%d}\n",
                  state,khz,probes,used,pass,remote?0:offsets[pass%9]*10,int(remote),int(meshPluto()!=nullptr),remote?-1:int(focused));
    for(int j=0;j<used && j<4;j++){
        const int i=cursor++%used;
        cursor%=used;
        const Hit &h=hits[i];
        const uint32_t now=millis();
        char position[88]={};
        if(h.source!=GPS_USE_NONE && isfinite(h.accuracy))
            snprintf(position,sizeof position,",\"fix\":[%.6f,%.6f,%.1f,%d]",h.lat,h.lon,h.accuracy,int(h.source));
        Serial.printf("CELL {\"row\":[%d,%u,%d,%d,%d,%u,%u,%u,%d,%d,%d],\"mib\":%u,\"sib\":\"%s\"%s}\n",
                      i,h.khz,h.pci,h.p,h.s,h.count,(unsigned)(now-h.first),(unsigned)(now-h.seen),h.peakP,h.peakS,h.trim*10,h.mib,h.sib,position);
    }
}
