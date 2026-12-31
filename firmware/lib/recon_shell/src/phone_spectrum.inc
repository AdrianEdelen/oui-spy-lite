// Display data only. A complete frame replaces the previous frame. No RF commands.
struct PhonePlot {
    unsigned center, span;
    uint32_t at;
    uint8_t level[144];
    char peer[7];
};
static PhonePlot phonePlot;
static bool phoneView;
static uint32_t phoneDrawn;
static bool phoneFresh() { return phonePlot.at && millis() - phonePlot.at < (phonePlot.peer[0] ? 6200u : 1800u); }

static bool parsePlot(const String &rest)
{
    if (rest.length() > 163) return false;
    PhonePlot f = {};
    int offset = 0;
    if (sscanf(rest.c_str(), "%7u %5u %n", &f.center, &f.span, &offset) != 2 ||
        !offset || rest.length() != offset + sizeof f.level ||
        f.center < 1 || f.center > 6000000 || !f.span || f.span > 61440) return false;
    for (unsigned i = 0; i < sizeof f.level; ++i) {
        char c = rest[offset + i];
        if (c >= '0' && c <= '9') f.level[i] = c - '0';
        else if (c >= 'a' && c <= 'z') f.level[i] = c - 'a' + 10;
        else return false;
    }
    f.at = millis();
    phonePlot = f;
    return true;
}
void phone_spectrum_line(const String &rest) { parsePlot(rest); }

#ifdef ARDUINO
bool plutoAvailable() { return phoneFresh(); }
bool cardputerPlot(const char *peer) {
    return phoneFresh() && !strcmp(phonePlot.peer,peer);
}
void plutoOpen() { if (phoneFresh()) { phoneView=true; shell_launch(APP_IDX_sdr); } }

void plutoShare(const String &rest) {
    if (!parsePlot(rest)) return;
    uint8_t plot[78];
    memcpy(plot,&phonePlot.center,4);
    memcpy(plot+4,&phonePlot.span,2);
    for (int i=0;i<72;++i) plot[i+6]=max(phonePlot.level[2*i],phonePlot.level[2*i+1]);
    extern bool meshSendPluto(const uint8_t *);
    meshSendPluto(plot);
}
void plutoMeshReceive(const uint8_t *id, const uint8_t *plot) {
    PhonePlot f={};
    snprintf(f.peer,sizeof f.peer,"%02X%02X%02X",id[0],id[1],id[2]);
    if (phoneFresh() && strcmp(phonePlot.peer,f.peer)) return;
    memcpy(&f.center,plot,4);
    memcpy(&f.span,plot+4,2);
    if (!f.center || f.center>6000000 || !f.span || f.span>61440) return;
    for (int i=0;i<72;++i) {
        if (plot[6+i]>35) return;
        f.level[i*2]=f.level[i*2+1]=plot[6+i];
    }
    f.at=millis();
    phonePlot=f;
}
#endif

static void phoneDraw(unsigned target=0)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    const bool remote=target!=0;
    uc_text(c, 12, 4, remote?"BACK":"C5", 2, C_CYAN);
    uc_text(c, 62, 4, "PLUTO", 2, C_WHITE);
    if (phoneFresh()) {
        char label[40];
        const unsigned center=remote?target:phonePlot.center;
        const int shift=int((int64_t(phonePlot.center)-center)*288/phonePlot.span);
        snprintf(label, sizeof label, "%u.%03u MHz", center/1000, center%1000);
        uc_text_r(c, LCD_W-8, 5, label, 2, center==phonePlot.center?C_WHITE:C_CYAN);
        for (int y = 22; y <= 122; y += 25) uc_fill(c, 16, y, 288, 1, C_DARK);
        for (int x = 0; x < 144; ++x) {
            int h = 1 + phonePlot.level[x] * 100 / 35;
            const int px=16+2*x+shift;
            if(px>=16 && px<=302)uc_fill(c, px, 123-h, 2, h, C_CYAN);
        }
        snprintf(label, sizeof label, "SPAN %u.%03u MHz", phonePlot.span/1000, phonePlot.span%1000);
        if(remote){
            const char *steps[]={"-1M","-100K","+100K","+1M"};
            for(int i=0;i<4;i++)uc_text_c(c,i*80,80,130,steps[i],2,C_CYAN);
        }else{
        uc_text(c, 8, 130, label, 2, C_DIM);
        uc_text_r(c, LCD_W-8, 130, phonePlot.peer[0] ? phonePlot.peer : "APP RX", 2, C_WHITE);
        }
        phoneDrawn = phonePlot.at;
    } else {
        uc_text_c(c, 0, LCD_W, 60, "WAITING FOR PLUTO", 3, C_WHITE);
        uc_text_c(c, 0, LCD_W, 90, "RESUME IN APP OR TAP C5", 2, C_DIM);
        phoneDrawn = 0;
    }
    ui_push_all();
}

#ifdef ARDUINO
void cardputerDrawPlot(unsigned target) { phoneDraw(target); }
#endif
// Native OLED text and peak-preserving columns. The phone remains the USB host.
#include "mono_core.h"
bool phone_spectrum_oled(uint8_t *fb)
{
    if (!phoneView) return false;
    mono_t panel = {fb, 128, 64};
    if (!phoneFresh()) {
        mono_render(&panel, "PLUTO|WAITING");
        return true;
    }
    mono_t header = {fb,128,16}, footer = {fb+768,128,16};
    memset(fb, 0, 1024);
    char label[32];
    snprintf(label, sizeof label, "%u.%03u MHZ", phonePlot.center/1000, phonePlot.center%1000);
    mono_render(&header, label);
    snprintf(label, sizeof label, "SPAN %u.%03u MHZ", phonePlot.span/1000, phonePlot.span%1000);
    mono_render(&footer, label);
    for (int x = 0; x < 128; x++) {
        unsigned peak = 0;
        for (int i = x*144/128; i < (x+1)*144/128; i++)
            if (phonePlot.level[i] > peak) peak = phonePlot.level[i];
        int h = 1 + peak*31/35;
        mono_fill(&panel,x,48-h,1,h);
    }
    return true;
}
