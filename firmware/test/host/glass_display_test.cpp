// The real shell's dual-display transitions with a fake panel and link.
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstdint>
#include <cstring>

struct App { const char *name; void (*exit)(); void (*tick)(); void (*enter)()=nullptr; };
static constexpr int LCD_W=320, LCD_H=172, SENSORS_HUB_CHS=6, LINK_T_CMD=1, LINK_CMD_GROVE_CTL=2,
    MALLOC_CAP_SPIRAM=1, MALLOC_CAP_8BIT=2, C_WHITE=1, UI_OV_PIN=1;
static bool s_glassDrawing, s_keypad, s_sink, s_behind, s_dragging, pin, hub;
static const App *s_active;
static bool lcdDirty[2][LCD_H];
static uint16_t *s_shadow;
static struct Canvas { uint16_t *px; } screen;
static Canvas *ui_screen() { return &screen; }
static void (*s_linkHook)();
static int mountCmd=-1;
static int s_drag_x, s_drag_y, s_drag_w, s_drag_h, s_screenSeq, ticks, exits, pages, stops;
static uint8_t frame[1024], lcd[135][240];
static uint32_t ms;
static uint32_t micros() { return ms * 1000; }
static uint32_t millis() { return ms; }
static const char *unit = "";
static bool sensors_heard() { return true; }
static bool sensors_uart() { return false; }
static bool sensors_hub() { return hub; }
static const char *sensors_hub_unit(int ch) { return ch == 2 ? "GLASS2" : ""; }
static int spanBytes;
static bool maps=false;
static int mapPages;
static bool sensors_lcd_maps(){ return maps; }
static bool spans=true;
static bool sensors_lcd_spans(){ return spans; }
static const char *sensors_unit() { return unit; }
static bool ui_overlay_hits(int,int y,int,int) { return y >= 170; }
static void ui_overlay_compose(int,int,int,uint16_t *p) { std::fill_n(p, 320, 0xffff); }
static bool ui_kb_active() { return false; }
static bool ui_overlay_shown(int) { return pin; }
static void *heap_caps_calloc(int n, int size, int) { return calloc(n,size); }
static void shell_toast(const char *, int, int) {}
static void shell_lcd_repaint(int,int,int,int) {}
static void ui_bar_exchange(bool *,int *,int *) {}
static void bar_fresh() {}
static void launcher_show() { assert(!s_active); }
#ifndef __APPLE__
#define strlcpy(d,s,n) snprintf(d,n,"%s",s)
#endif
static void shell_link_send(int type, int cmd, int, const uint8_t *p, int n) {
    if (p[0]==0xf5) {
        assert(maps && n==131 && p[2]==mapPages%8);
        ++mapPages;
        memcpy(frame+p[2]*128,p+3,128);
        return;
    }
    if (p[0]==0xf4) {
        assert(spans && n>=4 && p[1]<135 && p[2]+n-3<=240);
        spanBytes+=n-3;
        memcpy(lcd[p[1]]+p[2],p+3,n-3);
        return;
    }
    if (p[0]==0xf3) {
        assert(n==242 && p[1]<135);
        memcpy(lcd[p[1]],p+2,240);
        return;
    }
    assert(type == LINK_T_CMD && cmd == LINK_CMD_GROVE_CTL && p[0] == 0xF2);
    if (n == 2) { mountCmd=p[1]; return; }
    if (n == 1) { ++stops; return; }
    assert(n == 154 && p[2] == pages % 8);
    memcpy(frame + 128 * p[2], p + 3, 128);
    ++pages;
}
static uint8_t saved = 255, savedMode = 255;
static char pinId[48];
static const App *testB, *testDetections;
static int enters;
static void menu_glass_exchange(bool) {}
static void glass_id(const App *a,char *out,size_t n) { strlcpy(out,a?a->name:"",n); }
static const App *glass_lookup(const char *id) { return !strcmp(id,"B") ? testB : !strcmp(id,"detections") ? testDetections : nullptr; }
struct Preferences {
    void putString(const char *,const char *v) { strlcpy(pinId,v,sizeof pinId); }
    void getString(const char *,char *v,size_t n) { strlcpy(v,pinId,n); }
    bool begin(const char *, bool) { return true; }
    void end() {}
    uint8_t getUChar(const char *key, uint8_t def) {
        uint8_t value=!strcmp(key,"glassMode") ? savedMode : saved;
        return value==255 ? def : value;
    }
    void putUChar(const char *key, uint8_t value) {
        (!strcmp(key,"glassMode") ? savedMode : saved) = value;
    }
};
static int alertKind=2;
static const char *ui_bar_alert_text(int *kind) { *kind = alertKind; return alertKind?"TEST":""; }
#include <string>
using String = std::string;
using ui_canvas_t = Canvas;
static constexpr int C_CYAN=2, C_DIM=3, C_DARK=4, C_BLACK=0;
static void uc_text(...) {}
static void uc_text_r(...) {}
static void uc_text_c(...) {}
static void uc_fill(...) {}
static void ui_push_all() {}
static uint8_t sharedPlot[78];
bool meshSendPluto(const uint8_t *p) { memcpy(sharedPlot,p,78); return true; }
static constexpr int APP_IDX_sdr=10;
static void shell_launch(int idx) { assert(idx==APP_IDX_sdr); }
using std::max;
#define ARDUINO 1
#include "phone_spectrum.inc"
#undef ARDUINO
static bool glass_radio_slot(){return false;}
static bool glass_direct(){return false;}
static bool video_glass_frame(uint8_t*){return false;}
static bool sdr_glass_plot(uint8_t*){return false;}
static bool sdr_glass_frame(const uint8_t*,uint8_t){return false;}
static bool txRoom=true;
static bool glass_boot_room() { return txRoom; }
#include "glass_cards.h"
bool mesh_glass_list(GlassList &out) { out.title="MESH"; return true; }
bool wardrive_glass_list(GlassList &out) { out.title="WARDRIVE"; return true; }
int glass_settings_page(bool pinned) { return pinned ? 4 : 5; }
bool glass_sensor_card(mono_t &m) {glass_card(m,"DISTANCE","350 MM","TOF");return true;}
void glass_status_card(mono_t &m,int mode) {glass_card(m,mode==4?"GPS":mode==5?"BATTERY":"MESSAGES","TEST","READING");}
bool dash_glass_list(GlassList &out) { out.title="DETECTIONS"; return true; }
bool live_glass_list(GlassList &out) {
    out={"LIVE",2,{{"A long network name extending past the edge","WIFI",-57,0},
                   {"Network 2","WIFI",-81,0}}};
    return true;
}
#define RB_DOOM 1
static int gameChoice;
static bool levelAvailable=true;
bool app_game_open(){ return gameChoice!=0; }
int app_game_display(){ return gameChoice; }
bool app_game_map(uint8_t *out) {
    if (!levelAvailable) return false;
    memset(out,0,1024);
    out[9]=4;
    out[4*128+64]=1;
    return true;
}
#include "glass_display.inc"

#include "fpv_lock.h"
#include "grove_keys.h"
int main() {
    assert(!fpv_synced(true,false,168,1));
    assert(!fpv_synced(true,true,168,0));
    assert(!fpv_synced(true,false,0,0));
    assert(fpv_synced(true,false,168,0));
    FpvLockCounter lock;
    assert(!lock.update(0) && !lock.update(0) && lock.update(1));
    assert(!lock.update(255) && lock.update(0));
    GroveKeys keys;
    assert(keys.read("UCPZ 0000A5",11,10)==0);
    keys.armed=true;
    assert(keys.read("UCPZ 0141E5",11,20)==65);
    assert(keys.read("UCPZ 0141E5",11,22)<0);
    assert(keys.read("UCPZ 0208AF",11,25)==8);
    assert(keys.read("UCPZ 0341FF",11,30)<0);
    assert(keys.read("UCPZ 0000A5",11,3000)==0 && !keys.armed);
    App a = {"A", [] { ++exits; }, [] { assert(s_glassDrawing); ++ticks; }};
    App b = {"B", [] { ++exits; }, nullptr};
    testB=&b;
    b.enter=[] { assert(s_glassDrawing); ++enters; };
    s_active = &a;
    s_shadow = (uint16_t *)calloc(LCD_W*LCD_H,2);
    screen.px = (uint16_t *)calloc(LCD_W*LCD_H,2);
    std::fill_n(s_shadow, 2*LCD_W, 0xffff);
    screen.px[7] = 1234;
    s_drag_w = 187;
    glass_switch();
    assert(s_active == &a && !glass.app);
    unit = "MINI / GLASS2";
    pin = true;
    glass_switch();
    assert(s_active == &a && !glass.app);
    glass_service(ms = 200);
    assert(!pages);
    pin = false;
    s_shadow[0] = s_shadow[1] = s_shadow[LCD_W] = s_shadow[LCD_W+1] = 0;
    glass_load();
    assert(glassFlip == 2);
    for (int turn=0;turn<4;++turn) {
        shell_glass_orientation_set(turn);
        assert(mountCmd==turn);
        glassFlip=255;
        glass_load();
        assert(glassFlip==turn);
        glassMode=1;
        glass_send(true,s_shadow);
        int y=turn>=2?63:0;
        int x=turn==1||turn==2?0:127;
        assert((frame[y/8*128+x] & (1<<(y%8))) && !(frame[y/8*128+127-x] & (1<<(y%8))));
    }
    pages=0;
    shell_glass_mode_set(0);
    glassFlip = 0;
    glass_service(ms = 300);
    assert(frame[0] == 0 && frame[127] == 1 && (frame[896] & 128));
    pages = 0;
    shell_glass_orientation_set(1);
    glass_service(ms = 400);
    assert(pages == 8 && frame[0] == 1 && frame[127] == 0 && (frame[896] & 128));
    shell_glass_orientation_set(2);
    glassFlip = 0;
    glass_load();
    assert(glassFlip == 2);
    shell_glass_mode_set(0);
    glass_service(ms = 500);
    assert((frame[896] & 128) && !(frame[1023] & 128));
    const int before = pages;
    glass_service(ms = 550);
    assert(pages == before);
    glass_service(ms = 650);
    assert(pages == before + 8);
    glass_service(ms = 800);
    assert(pages == before + 8);
    glassFlip = 1;
    std::fill_n(s_shadow, 2*LCD_W, 0xffff);
    pages = 0;
    glass_switch();
    assert(!s_active && glass.app == &a);
    s_active = &b;
    screen.px[7] = 4321;
    glass_service(ms = 1000);
    assert(ticks == 1 && pages == 8 && s_active == &b && screen.px[7] == 4321);
    assert(frame[0] == 1 && frame[127] == 1 && !frame[128]);
    glass_switch();
    assert(s_active == &a && glass.app == &b && screen.px[7] == 1234 && s_drag_w == 187);
    s_active = nullptr; // Home closes the foreground app
    glass_switch();
    assert(s_active == &b && !glass.app && stops == 0 && screen.px[7] == 4321);
    hub = true;
    unit = "PAHUB";
    glass_switch();
    assert(glass.app == &b);
    hub = false;
    glass_service(ms = 2000);
    assert(!exits);
    glass_service(ms = 5000);
    assert(exits == 1 && !glass.app && !glass.shadow);
    unit = "OLED";
    glassPin[0]=0;
    saved=0;
    glass_load();
    assert(!strcmp(glassPin,"B"));
    s_active=&b;
    glass_service(ms=5200);
    assert(!glass.app);
    s_active=nullptr;
    glass_service(ms=5400);
    glass_service(ms=5500);
    assert(glass.app==&b && enters==1 && !s_active);
    glass_switch();
    assert(!*pinId && !glass.app);
    s_active=nullptr;
    shell_glass_mode_set(2);
    glass_service(ms = 6000);
    assert(std::any_of(frame, frame+1024, [](uint8_t b){ return b != 0; }));
    shell_glass_mode_set(3);
    glass_service(ms = 7000);
    assert(stops == 1);
    App scope = {"SDR", nullptr, nullptr};
    s_active = &scope;
    unit = "GLASS2";
    glassFlip = 0;
    glassMode = 0;
    phoneView = true;
    phone_spectrum_line("101250 10000 " + String(143, '0') + "z");
    glass_service(ms = 7200);
    assert(phoneDrawn == 0);
    assert(frame[2*128+127] == 255 && frame[2*128] == 0);
    assert(std::any_of(frame, frame+256, [](uint8_t b){return b;}));
    assert(std::any_of(frame+768, frame+1024, [](uint8_t b){return b;}));
    phone_spectrum_line("1 2 bad");
    assert(phonePlot.center == 101250);
    phoneDraw();
    assert(phoneDrawn == 7000);
    glass_service(ms = 9200);
    assert(!phoneFresh() && frame[2*128+127] != 255);
    plutoShare("101250 10000 " + String(143, '0') + "z");
    assert(sharedPlot[77]==35 && sharedPlot[6]==0);
    uint8_t peer[] = {1,2,3};
    plutoMeshReceive(peer,sharedPlot);
    assert(!phonePlot.peer[0]);  // direct wins
    ms+=1900;
    plutoMeshReceive(peer,sharedPlot);
    assert(!strcmp(phonePlot.peer,"010203") && phonePlot.level[143]==35 && phonePlot.center==101250);
    ms+=7000;
    sharedPlot[6]=36;
    plutoMeshReceive(peer,sharedPlot);
    assert(!plutoAvailable());  // expired, invalid levels cannot revive it
    alertKind=0;
    AlertFlow anim;
    uint8_t first[1024], second[1024];
    mono_t one={first,128,64}, two={second,128,64};
    for (int kind : {0,2}) {
        alertKind=kind;
        assert(anim.update(0)); anim.draw(one);
        assert(anim.update(320)); anim.draw(two);
        assert(memcmp(first,second,sizeof first));
    }
    ms=9200;
    phonePlot={};
    unit="LCD";
    for(int j=0;j<45;++j) glass_service(ms+=32);
    int logo=0;
    for(auto &line:lcd) for(auto x:line) if(x) ++logo;
    assert(logo>800 && logo<12000);
    ms+=1100;
    s_active=&a;
    memset(lcdDirty,1,sizeof lcdDirty);
    std::fill_n(s_shadow,LCD_W*LCD_H,0x00f8);
    for(int j=0;j<25;++j) glass_service(ms+=50);
    assert(lcd[0][0]==0xe0 && lcd[134][239]==0xff);
    // Change the source halfway through a scan. All unsent rows still
    // belong to the first snapshot, even if every source pixel changes.
    memset(lcdDirty,1,sizeof lcdDirty);
    std::fill_n(s_shadow,LCD_W*LCD_H,0xe007);
    glass_service(ms+=16);
    memset(lcdDirty,1,sizeof lcdDirty);
    std::fill_n(s_shadow,LCD_W*LCD_H,0x1f00);
    for(int j=1;j<23;j++) glass_service(ms+=16);
    assert(lcd[0][0]==0x1c && lcd[130][239]==0x1c);
    for(int j=0;j<23;j++) glass_service(ms+=16);
    assert(lcd[0][0]==3 && lcd[130][239]==3);
    spanBytes=0;
    lcdDirty[0][0]=true;
    s_shadow[0]=0xffff;
    glass_service(ms+=16);
    assert(lcd[0][0]==255 && spanBytes==1);
    spans=false;
    lcdDirty[0][0]=true;
    s_shadow[0]=0;
    glass_service(ms+=16);
    assert(!lcd[0][0]);
    spans=true;
    memset(lcdDirty,1,sizeof lcdDirty);
    std::fill_n(s_shadow,LCD_W*LCD_H,0x00f8);
    glassMode=2;
    for(int j=0;j<50;++j) glass_service(ms+=50);
    assert(lcd[0][0]==0 && lcd[134][239]==0);
    int white=0;
    for(auto &line:lcd) for(auto x:line) if(x==255) ++white;
    assert(white>20);
    bool blue=false,purple=false,pink=false;
    for(int i=0;i<240;++i) {
        blue|=lcd[47][i]==0x0b;
        purple|=lcd[73][i]==0x87;
        pink|=lcd[86][i]==0xf3;
    }
    assert(blue && purple && pink);
    assert(!strcmp(shell_game_display_label(),"LCD"));
    gameChoice=1;
    for(int j=0;j<25;++j) glass_service(ms+=50);
    assert(lcd[11][17]==0x1f && lcd[67][120]==0xfc && !lcd[0][0] && !lcd[134][239]);
    maps=true;
    glass_service(ms+=20);
    assert(mapPages==8 && frame[9]==4 && frame[4*128+64]==1);
    glass_service(ms+=20);
    assert(mapPages==8);
    maps=false;
    gameChoice=2;
    for(int j=0;j<25;++j) glass_service(ms+=50);
    assert(lcd[67][120]==0xfc); // MIRROR on Glass2 becomes MAP on LCD
    gameChoice=0;
    for(int j=0;j<25;++j) glass_service(ms+=50);
    assert(glassMode==2 && lcd[0][0]==0 && lcd[134][239]==0);
    s_active=nullptr;
    unit="MINI / GLASS2";
    glassMode=0;
    glassFlip=3;
    unit=""; // no Grove report yet, including in clock and alerts modes
    for (int turn=0;turn<4;++turn) {
        glassBootTurn=turn;
        glassMode=turn;
        glassBootLast=-3;
        glassBootSent=0;
        int start=pages;
        for (int i=0;i<111;++i) {
            glass_boot_frame(i);
            if (i%3) continue;
            for (int y=0;y<64;++y) for (int x=0;x<128;++x) {
                int dy=turn>=2?63-y:y, dx=(turn==1||turn==2)?127-x:x;
                assert(((frame[(dy/8)*128+dx]>>(dy%8))&1)==((glassPreview[i][y/8*128+x]>>(y%8))&1));
            }
        }
        assert(glassBootSent==37 && pages==start+37*8);
    }
    glassBootLast=-3;
    txRoom=false;
    glass_boot_frame(0);
    assert(glassBootLast==-3);
    txRoom=true;
    glass_boot_frame(41);
    assert(glassBootLast==41);
    glass_boot_frame(42);
    assert(glassBootLast==41);
    glass_boot_frame(111);
    assert(glassBootLast==41);
    unit="GLASS2";
    glassMode=0;
    glass_service(ms=12000);
    assert(glassBootLast==41);
    App networks={"LIVE",nullptr,nullptr};
    s_active=&networks;
    glassFlip=0;
    glass_service(ms=12100);
    uint8_t firstPage[1024];
    memcpy(firstPage,frame,sizeof frame);
    glass_service(ms=12500);
    assert(!memcmp(firstPage,frame,sizeof frame));
    glass_service(ms=14100);
    assert(memcmp(firstPage,frame,sizeof frame));
    assert(!memcmp(firstPage,frame,128));  // heading stays put
    assert(!memcmp(firstPage+640,frame+640,128)); // second name fits
    s_active=nullptr;
    glassTick=0;
    App live={"DASH",nullptr,nullptr};
    testDetections=&live;
    savedMode=0;
    s_active=nullptr;
    glass_load();
    glass_service(ms=12500);
    assert(!glass.app && glassMode==2 && !s_active && !*pinId);
    glass_switch();
    assert(!glass.app && !s_active);
    s_active=nullptr;
    glass_service(ms=12600);
    assert(!glass.app);
    strlcpy(pinId,"B",sizeof pinId);
    glass_load();
    glass_service(ms=13000);
    assert(!s_active && glass.app==&b);
    glass_switch();
    s_active=nullptr;
    strlcpy(pinId,"unavailable",sizeof pinId);
    glass_load();
    glass_service(ms=13500);
    assert(!glass.app && glassMode==2 && !s_active);
    glass_switch();
    s_active=nullptr;
    for (int previous=0;previous<=6;++previous) for (const char *pinName : {"B","","unavailable"}) {
        savedMode=previous;
        strlcpy(pinId,pinName,sizeof pinId);
        glass_load();
        glass_service(ms+=100);
        assert(glassMode==(!strcmp(pinName,"B")?0:2) && !s_active && !strcmp(pinId,pinName));
        assert(glass.app==(!strcmp(pinName,"B") ? &b : nullptr));
        glass_switch();
        s_active=nullptr;
    }
    shell_glass_mode_set(3);
    glass_service(ms+=100);
    assert(!glass.app && !s_active);
    unit="LCD";
    for (int previous=0;previous<=6;++previous) for (const char *name : {"","unavailable","B"}) {
        savedMode=previous;
        strlcpy(pinId,name,sizeof pinId);
        glass_load();
        glass_service(ms+=100);
        if (!strcmp(name,"B")) {
            assert(glassMode==0 && glass.app==&b);
            glass_switch();
            s_active=nullptr;
        } else assert(!glass.app && glassMode==2);
    }
    unit="MINI / GLASS2";
    strlcpy(glassPin,"B",sizeof glassPin);
    for (int mode : {4,5,6}) {
        shell_glass_mode_set(mode);
        glass_service(ms+=100);
        assert(savedMode==mode && !glass.app);
        assert(std::any_of(frame,frame+1024,[](uint8_t v){return v!=0;}));
    }
    shell_glass_mode_set(7);
    glass_service(ms+=100);
    assert(glass.app==&b);
    shell_glass_mode_set(0);
    glass_service(ms+=100);
    glass_service(ms+=100);
    assert(!glass.app && !strcmp(glassPin,"B"));
    shell_glass_mode_set(7);
    glass_service(ms+=100);
    assert(glass.app==&b);
    unit="LCD";
    s_active=&a;
    memset(lcdDirty,1,sizeof lcdDirty);
    std::fill_n(s_shadow,LCD_W*LCD_H,0x00f8);
    gameChoice=1;
    levelAvailable=false;
    for(int j=0;j<25;++j) glass_service(ms+=50);
    assert(lcd[67][120]!=0xe0 && glass.app==&b); // no game pixels while loading
    levelAvailable=true;
    for(int j=0;j<50;++j) glass_service(ms+=50);
    assert(lcd[67][120]==0xfc && glass.app==&b);
    gameChoice=0;
    for(int j=0;j<25;++j) glass_service(ms+=50);
    assert(lcd[67][120]!=0xfc && glass.app==&b && !strcmp(glassPin,"B"));
    s_active=nullptr;
    unit="MINI / GLASS2";
    // A game view must never replace the independent pinned app, even on a swipe.
    gameChoice=1;
    for(int turn=0;turn<4;turn++) {
        glassFlip=turn;
        glass_service(ms+=100);
        int x=turn==1 || turn==2 ? 118 : 9, y=turn>=2 ? 61 : 2;
        assert(frame[x+(y/8)*128]==(1<<(y&7)));
        glass_switch();
        assert(glass.app==&b && !strcmp(glassPin,"B"));
    }
    gameChoice=2;
    memset(s_shadow,255,320*172*2);
    glass_service(ms+=100);
    assert(frame[500]==255 && glass.app==&b);
    gameChoice=0;
    glass_service(ms+=100);
    assert(glass.app==&b && !strcmp(glassPin,"B"));
    glass_switch();
    uint8_t samples[32*24],pixels[1024];
    mono_t mono={pixels,128,64};
    memset(samples,0,sizeof samples);
    glass_heat(mono,samples,32,24,"-4.2 C","25.1 C");
    assert(!mono_px(&mono,64,24));
    memset(samples,255,sizeof samples);
    glass_heat(mono,samples,32,24,"0 C","99 C");
    assert(mono_px(&mono,64,24) && !mono_px(&mono,1,24));
    glass_card(mono,"GPS  SAT --","NO FIX","SPEED --");
    glass_card(mono,"BATTERY","2%","3.10V ON CELL");
    char text[181]; memset(text,'X',180); text[180]=0;
    for (int t=0;t<65000;t+=40) glass_card(mono,"FLEET",text,"MESH CHAT",t);
    free(s_shadow);
    free(screen.px);
    puts("Glass app swap, frame, input isolation and unplug passed");
}
