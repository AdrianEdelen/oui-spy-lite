#include <Arduino.h>
#include "apps.h"
#include "shell.h"
#include "ui_kit.h"
#include "sense_store.h"

extern bool cardputerPlot(const char *);
extern void cardputerDrawPlot(unsigned);

namespace {
uint32_t heartbeat, drawn, requested;
uint8_t peer[3];
int page, detail=-1;
char selected[9];
const sense_rec_t *current(){
    uint32_t now=millis();
    if (!heartbeat || now-heartbeat>3500) return nullptr;
    for(int i=0;i<sense_store_count();i++){
        auto r=sense_store_at(i);
        if(!memcmp(peer,r->id,3) && !strcmp(r->kind,"cardputer") &&
           now-r->sense_ms<10500 && isfinite(r->cpz.usb)) return r;
    }
    return nullptr;
}
const char *device(const char *id){
    static const struct { const char *id,*name; } known[]={
        {"0bda8812","RTL8812AU"},{"0e8d7612","MT7612U"},{"0e8d7961","MT7921U"},
        {"0cf39271","AR9271"},{"0bda881a","RTL8812AU"},{"0bda8813","RTL8814AU"},
        {"0456b673","PLUTO SDR"},{"303a1001","ESP32 USB"},{"0fe69900","ETHERNET"},
        {"03e72485","OAK CAMERA"},{"03e7f63b","OAK CAMERA"},{"0bda2838","RTL-SDR"},
        {"0bda2832","RTL-SDR"},{"1a867523","USB SERIAL"},{"10c4ea60","USB SERIAL"}};
    for(auto &d:known) if(!strncmp(id,d.id,8)) return d.name;
    return "USB DEVICE";
}
int dragOrigin;
bool panning;
void clearDetail(){
    detail=-1; requested=0; dragOrigin=0; panning=false;
    shell_drag_area(0,0,0,0);
}
void draw(){
    drawn=millis();
    auto r=current();
    if(!r){
        // Inventory packets can be lost independently of the live RX feed.
        // Only extend the view while this peer still has fresh heartbeats and plots.
        char live[7];
        snprintf(live,sizeof live,"%02X%02X%02X",peer[0],peer[1],peer[2]);
        if(requested && millis()-heartbeat<=3500 && cardputerPlot(live)){
            cardputerDrawPlot(requested);return;
        }
        clearDetail();shell_home();return;
    }
    auto &v=r->cpz;
    int n=strlen(v.ids)/8;
    if(detail>0 && (detail>n || strncmp(selected,v.ids+8*(detail-1),8))) clearDetail();
    char addr[12],txt[42];
    snprintf(addr,sizeof addr,"%02X%02X%02X",peer[0],peer[1],peer[2]);
    ui_canvas_t *c=ui_screen();
    if(!c->px)return;
    if(requested && cardputerPlot(addr)){cardputerDrawPlot(requested);return;}
    uc_fill(c,0,0,LCD_W,LCD_H,C_BLACK);
    if(detail>=0){
        ui_header(c,"BACK",detail?device(selected):"GROVE",addr,C_CYAN);
        if(!detail){
            uc_text_c(c,0,LCD_W,31,isnan(v.i2c)?"UNKNOWN":v.i2c?"I2C":"UART",3,C_CYAN);
            if(isfinite(v.temp) && isfinite(v.rh)){
                snprintf(txt,sizeof txt,"%.1f C   %.1f %%",v.temp,v.rh);
                uc_text_c(c,0,LCD_W,73,"ENV IV",2,C_DIM);
                uc_text_c(c,0,LCD_W,105,txt,3,C_WHITE);
            }else uc_text_c(c,0,LCD_W,83,"NO SENSOR DATA",2,C_DIM);
        }else if(isfinite(v.wifi) && !strncmp(selected,v.ids,8)){
            uc_text_c(c,0,LCD_W,30,"USB WI-FI",3,C_CYAN);
            snprintf(txt,sizeof txt,"%.4s:%.4s",selected,selected+4);
            uc_text_c(c,0,LCD_W,67,txt,2,C_WHITE);
            uc_text_c(c,0,LCD_W,95,v.wifi==1?"LINK UP":"LINK DOWN",2,v.wifi==1?C_CYAN:C_YELLOW);
            uc_text_c(c,0,LCD_W,125,"DRIVER LOADED",2,C_DIM);
        }else if(requested){
            uc_text_c(c,0,LCD_W,48,"PLUTO RX",3,C_CYAN);
            uc_text_c(c,0,LCD_W,86,"WAITING FOR SPECTRUM",2,C_WHITE);
            uc_text_c(c,0,LCD_W,120,"TAP BACK TO STOP",2,C_DIM);
        }else if(!strncmp(selected,"03e7",4) && v.oak==1){
            const float mm[]={v.l,v.c,v.r};
            for(int i=0;i<3;i++){
                uc_text(c,12,36+i*34,i==0?"LEFT":i==1?"CENTER":"RIGHT",2,C_CYAN);
                if(isfinite(mm[i])) snprintf(txt,sizeof txt,"%.0f MM",mm[i]); else strcpy(txt,"--");
                uc_text_r(c,306,34+i*34,txt,3,C_WHITE);
            }
        }else{
            snprintf(txt,sizeof txt,"%.4s:%.4s",selected,selected+4);
            uc_text_c(c,0,LCD_W,49,txt,3,C_CYAN);
            uc_text_c(c,0,LCD_W,95,!strcmp(selected,"303a1001")?"ESP32 USB SERIAL":"USB CONNECTED",2,C_WHITE);
        }
    }else{
        int pages=(n+4)/4;
        if(page>=pages)page=0;
        ui_header(c,"CARDPUTER","LR",addr,C_CYAN);
        for(int i=0;i<4;i++){
            int k=page*4+i,y=26+24*i;
            if(k>n)break;
            const char *name="GROVE";
            if(k==0) strcpy(txt,isfinite(v.temp)?"ENV IV":isnan(v.i2c)?"UNKNOWN":v.i2c?"I2C":"UART");
            else{
                auto id=v.ids+8*(k-1); name=device(id);
                if(k==1 && isfinite(v.wifi)){name="USB WI-FI";strcpy(txt,v.wifi==1?"LINK UP":"LINK DOWN");}
                else if(!strncmp(id,"0456b673",8)) strcpy(txt,"OPEN RX >");
                else if(!strncmp(id,"03e7",4)&&v.oak==1) strcpy(txt,"DEPTH >");
                else snprintf(txt,sizeof txt,"%.4s:%.4s",id,id+4);
            }
            uc_fill(c,6,y-5,308,1,C_DARK);
            uc_text(c,10,y,name,2,C_WHITE);uc_text_r(c,309,y,txt,2,C_CYAN);
        }
        snprintf(txt,sizeof txt,"USB %.0f",v.usb);
        if(isfinite(v.bat)) snprintf(txt+strlen(txt),sizeof txt-strlen(txt),"  BAT %.0f%%",v.bat);
        if(isfinite(v.cpu)) snprintf(txt+strlen(txt),sizeof txt-strlen(txt),"  %.0fC",v.cpu);
        uc_text(c,9,128,txt,2,C_DIM);
        if(pages>1){snprintf(txt,sizeof txt,"%d/%d",page+1,pages);uc_text_r(c,310,128,txt,2,C_CYAN);}
    }
    ui_push_all();
}
void enter(){page=0;clearDetail();draw();}
void leave(){clearDetail();}
void tick(){
    int x0,y0,x,y;
    if(requested && shell_drag(&x0,&y0,&x,&y)){
        const int dx=x-x0;
        if(!dragOrigin)dragOrigin=requested;
        if(abs(dx)>=SHELL_DRAG_TAP && abs(dx)>abs(y-y0))panning=true;
        if(panning){
            // The bridge captures 4 MHz across the 288 pixel plot.
            const int center=dragOrigin-dx*4000/288;
            requested=constrain(center,70000,6000000);
            if(center!=int(requested))dragOrigin=requested+dx*4000/288;
            shell_hurry();
            if(millis()-drawn>=28)draw();
            return;
        }
    }else if(dragOrigin){
        dragOrigin=0;panning=false;draw();return;
    }
    if(millis()-drawn>=250)draw();
}
bool back(){if(detail<0)return false;clearDetail();draw();return true;}
bool touch(touch_event_t ev,int x,int y){

    if(detail>=0){
        if(ev==TOUCH_TAP && (!requested || y<26))back();
        else if(requested && ev==TOUCH_TAP && y>=123){
            int delta=x<80?-1000:x<160?-100:x<240?100:1000;
            int next=int(requested)+delta;
            if(next>=70000 && next<=6000000)requested=next;
        }
        return true;
    }
    auto r=current();if(!r)return true;
    int n=strlen(r->cpz.ids)/8;
    if(ev==TOUCH_SWIPE_LEFT && (page+1)*4<=n)page++;
    else if(ev==TOUCH_SWIPE_RIGHT && page)page--;
    else if(ev==TOUCH_TAP && y>=21 && y<117){
        int k=page*4+(y-21)/24;
        if(k>n)return true;
        detail=k;
        if(k){
            memcpy(selected,r->cpz.ids+8*(k-1),8);selected[8]=0;
            if(!strcmp(selected,"0456b673")){
                requested=100000;
                shell_drag_area(16,22,288,101);
            }
        }
    }else return false;
    draw();return true;
}
}
extern unsigned cellMeshLease();
const sense_rec_t *meshPluto(){
    auto r=current();
    return r && r->cpz.pluto>0 ? r : nullptr;
}
static uint32_t airRequest;
void cardputerAir(bool on) { airRequest=on?millis():0; }
uint32_t cardputerHeartbeat(const uint8_t *id,bool ping){
    if(memcmp(peer,id,3)){
        if(current())return 0;
        clearDetail();memcpy(peer,id,3);
    }
    heartbeat=millis();
    // A Ping reply carries only an RX lease. Focus/edit grants remain keyboard-only.
    if(ping && shell_active_app()==APP_IDX_cell && meshPluto()) return cellMeshLease();
    if(ping && airRequest && millis()-airRequest<5500 && meshPluto() &&
       !(requested && shell_active_app()==APP_IDX_cardputer && shell_screen_on())) return 0xA7000000u;
    return ping && requested && current() && shell_active_app()==APP_IDX_cardputer &&
        shell_screen_on() ? 0xA5000000u|requested : 0;
}
const char *cardputerLink(){return current()?"LR MESH":nullptr;}
const App k_app_cardputer={"CARDPUTER",enter,leave,tick,touch,nullptr,false,true,nullptr,back};
