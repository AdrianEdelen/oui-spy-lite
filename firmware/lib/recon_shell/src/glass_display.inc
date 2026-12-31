#include "mono_core.h"
#include "glass_cards.h"
#include "alert_flow.h"
extern bool live_glass_list(GlassList &);
extern bool dash_glass_list(GlassList &);
#include "glass_preview.h"
/* Included by shell.cpp alongside the foreground app lifecycle. Both apps run
 * on the UI task. Only the foreground gets input and the shell's overlays. */
struct GlassView {
    const App *app;
    uint16_t *shadow, *canvas;
    void (*hook)();
    int x, y, w, h;
    bool bar;
    int dots, current;
};
static GlassView glass;
const char *shell_glass_app()
{
    const App *app = s_glassDrawing ? s_active : glass.app;
    return app ? app->name : nullptr;
}
static uint32_t glassSent, glassTick, glassSeen;
static uint8_t glassSeq;
static bool glassRetry;
static uint32_t glassFrames, glassRenderUs;
uint32_t shell_glass_frames() { return glassFrames; }
uint32_t shell_glass_render_us() { return glassRenderUs; }

static const char *glass_unit()
{
    static bool direct;
    if (direct && (s_sink || glass_radio_slot())) return "GLASS2";
    if (!sensors_heard() || sensors_uart()) return nullptr;
    direct = glass_direct();
    for (int ch = -1; ch < (sensors_hub() ? SENSORS_HUB_CHS : 0); ++ch) {
        const char *u = ch < 0 ? sensors_unit() : sensors_hub_unit(ch);
        if (!strcmp(u, "LCD") || !strcmp(u, "OLED") || !strcmp(u, "GLASS") || !strcmp(u, "GLASS2") || !strcmp(u, "MINI / GLASS2")) return u;
    }
    return nullptr;
}

const char *shell_game_display_label() {
    const char *unit=glass_unit();
    if (!unit) return nullptr;
    return !strcmp(unit,"LCD") ? "LCD" : !strcmp(unit,"OLED") ? "OLED" : "GLASS";
}

static void glass_exchange(bool reset = false)
{
    std::swap(s_drag_x, glass.x); std::swap(s_drag_y, glass.y);
    std::swap(s_drag_w, glass.w); std::swap(s_drag_h, glass.h);
    menu_glass_exchange(reset);
    std::swap(s_shadow, glass.shadow);
    std::swap(ui_screen()->px, glass.canvas);
    std::swap(s_active, glass.app);
    std::swap(s_linkHook, glass.hook);
}

// The transparent panel can be viewed through either face. Never flip the SH1107.
static uint8_t glassFlip = 2; // Same segment and page order as the clock on the shared 0x3C panel.
static uint8_t glassMode; // 0 fit, 1 native pixels, 2 ticker, 3 clock, 4 GPS, 5 battery, 6 messages
static int focusX = LCD_W/2, focusY = LCD_H/2;
static char glassPin[48];
// Apply the startup choice once, after display discovery.
static bool glassStartPending;
static bool glassMirrorOnly;  // temporarily suspend the pin without losing it
static void glass_remember(const App *app) {
    char id[sizeof glassPin];
    glass_id(app,id,sizeof id);
    if (!strcmp(id,glassPin)) return;
    strlcpy(glassPin,id,sizeof glassPin);
    Preferences p;
    if (p.begin("shell",false)) {
        p.putString("glassPin",glassPin);
        p.end();
    }
}
int shell_glass_mode() { return glassMode; }
void shell_glass_mode_set(int mode)
{
    if (mode < 0 || mode > 7) return;
    // AUTO returns to the saved app, or Alerts on Glass and LCD when there is no pin.
    glassMirrorOnly = mode == 0;
    glassStartPending = mode == 7;
    if (mode == 7) mode=0;
    glassMode = mode;
    glassSent = 0;
    Preferences p;
    if (p.begin("shell", false)) {
        p.putUChar("glassMode", mode);
        p.end();
    }
}
static void glass_load()
{
    glassMirrorOnly = false;
    glassStartPending = true;
    Preferences p;
    if (p.begin("shell", true)) {
        p.getString("glassPin",glassPin,sizeof glassPin);
        glassFlip = p.getUChar("glassMount", 2) & 3;
        glassMode = p.getUChar("glassMode", 0);
        if (glassMode > 6) glassMode=0;
        p.end();
    }
}
// Keep the scanner's early boot text and clock in sync even after a C5-only reset.
static void glass_sync_mount(bool force=false)
{
    static uint32_t last;
    if (s_sink || (!force && last && millis()-last < 5000)) return;
    const uint8_t cmd[] = {0xF2, glassFlip};
    shell_link_send(LINK_T_CMD, LINK_CMD_GROVE_CTL, 0, cmd, sizeof cmd);
    last = millis();
}
int shell_glass_orientation() { return glassFlip; }
void shell_glass_orientation_set(int n)
{
    if (n < 0 || n > 3) return;
    glassFlip = n;
    Preferences p;
    if (p.begin("shell", false)) {
        p.putUChar("glassMount", glassFlip);
        p.end();
    }
    static const char *const labels[] = {"NORMAL", "FLIP X", "ROTATE 180", "FLIP Y"};
    glass_sync_mount(true);
    shell_toast(labels[glassFlip], C_WHITE, 950);
    glassSent = 0;
}

static bool glass_allocate() {
    if (!glass.shadow) {
        glass.shadow = (uint16_t *)heap_caps_calloc(LCD_W * LCD_H, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        glass.canvas = (uint16_t *)heap_caps_calloc(LCD_W * LCD_H, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!glass.shadow || !glass.canvas || !ui_screen()->px) {
            free(glass.shadow); free(glass.canvas);
            glass = {};
            shell_toast("GLASS: NO MEMORY", C_WHITE, 1500);
            return false;
        }
    }
    return true;
}

static void glass_restore(const char *unit) {
    if (glass.app || glassMirrorOnly || ui_kb_active() || s_keypad) return;
    if (glassStartPending) {
        glassStartPending = false;
        if (!strcmp(unit,"LCD") || strstr(unit,"GLASS")) {
            const App *saved=*glassPin ? glass_lookup(glassPin) : nullptr;
            glassMode=saved && saved!=s_active ? 0 : 2;
            glassSent=0;
        }
    }
    if (glassMode>=2 || !*glassPin) return;
    const App *app=glass_lookup(glassPin);
    if (!app || app==s_active) return;
    if (!glass_allocate()) {
        if (!strcmp(unit,"LCD") || strstr(unit,"GLASS")) glassMode=2;
        return;
    }
    glass.app = app;
    glass.bar = true;
    s_glassDrawing = true;
    glass_exchange(true);
    if (s_active->enter) s_active->enter();
    glass_exchange();
    s_glassDrawing = false;
    glassSent = 0;
}

/* Move the current view intact, without re-entering an app or losing its submenu. */
static void glass_switch()
{
#if defined(RB_DOOM) && RB_DOOM
    if (app_game_open()) return; // game input and its worker always stay on Recon
#endif
    if (s_glassDrawing || s_keypad || ui_kb_active() || s_behind || !s_shadow ||
        ui_overlay_shown(UI_OV_PIN) || (!s_active && !glass.app)) return;
    if (!glass.app && !glass_unit()) return;
    if (!glass_allocate()) return;
    if (glassMode >= 2) shell_glass_mode_set(0);
    ++s_screenSeq;
    s_dragging = false;
    glass_exchange();
    glassMirrorOnly = glassStartPending = false;
    glass_remember(glass.app);
    ui_bar_exchange(&glass.bar, &glass.dots, &glass.current);
    if (s_active) shell_lcd_repaint(0, 0, LCD_W, LCD_H);
    else { bar_fresh(); launcher_show(); }
    glassSent = 0;
    glassSeen = millis();
    if (!glass.app) {
        free(glass.shadow);
        free(glass.canvas);
        glass = {};
    }
}

/* Text is rasterised on the external panel grid, never resized from Recon. */
extern bool phone_spectrum_oled(uint8_t *fb);
static bool glass_native(uint8_t *dest, int turn, bool spectrum, bool video, const GlassList *list, int card)
{
    static uint8_t native[1024];
    mono_t m = {native, 128, 64};
    if (list) glass_list_draw(m,*list,millis());
    else if (card==1) { if (!glass_sensor_card(m)) return false; }
    else if (card>=4) glass_status_card(m,card);
    else if (video) {
        if (!video_glass_frame(native)) return false;
    } else if (spectrum) {
        if (!phone_spectrum_oled(native) && !sdr_glass_plot(native)) return false;
    } else {
        static AlertFlow flow;
        flow.update(millis());
        flow.draw(m);
    }
    if (!turn) { memcpy(dest, native, sizeof native); return true; }
    for (int y=0; y<64; ++y) for (int x=0; x<128; ++x) if (mono_px(&m,x,y)) {
        int dx = turn == 1 || turn == 2 ? 127-x : x, dy = turn >= 2 ? 63-y : y;
        dest[128*(dy/8)+dx] |= 1u << (dy & 7);
    }
    return true;
}

static inline unsigned glass_luma(uint16_t raw)
{
    const unsigned v = __builtin_bswap16(raw);
    const unsigned r = v >> 11, g = (v >> 5) & 63, b = v & 31;
    return std::max(r*3 + g*2 + b*2, std::max(r,b)*5);
}

/* Downsample the app's RGB565 (wire byte order) to vertical, low-bit-first
 * OLED pages. Preserve bright thin strokes as well as solid colour blocks. */
#include "lcd_display.inc"
// Called from the clip task before the matching LCD frame, before Grove discovery.
// No app state, allocation or I2C here. The C5 only paints a recognized display.
static int glassBootLast = -3;
static uint8_t glassBootTurn;
static unsigned glassBootSent;
static void glass_boot_frame(int frame)
{
    if (frame < 0 || frame >= (int)(sizeof glassPreview / sizeof *glassPreview) ||
        frame - glassBootLast < 3 || s_sink || !glass_boot_room()) return;
    const bool flipX = glassBootTurn == 1 || glassBootTurn == 2;
    const bool flipY = glassBootTurn >= 2;
    uint8_t packet[154] = {0xF2, (uint8_t)frame};
    memcpy(packet+131,"BOOT",5);
    for (int page=0;page<8;++page) {
        packet[2]=page;
        const uint8_t *src=glassPreview[frame]+128*(flipY ? 7-page : page);
        for (int x=0;x<128;++x) {
            uint8_t v=src[flipX ? 127-x : x];
            if (flipY) {
                v=(v>>4)|(v<<4);
                v=((v&0xcc)>>2)|((v&0x33)<<2);
                v=((v&0xaa)>>1)|((v&0x55)<<1);
            }
            packet[3+x]=v;
        }
        shell_link_send(LINK_T_CMD,LINK_CMD_GROVE_CTL,0,packet,sizeof packet);
    }
    glassBootLast=frame;
    ++glassBootSent;
}

static void glass_send(bool transparent, const uint16_t *boot=nullptr, int gameView=0)
{
    const bool pinned = !gameView && glass.app != nullptr;
    const uint16_t *source = boot ? boot : pinned ? glass.shadow : s_shadow;
    const char *selected=glass_unit();
    if (selected && !strcmp(selected,"LCD")) {
        lcd_send(source,pinned,boot!=nullptr,gameView);
        return;
    }
    if (boot && transparent) glass_sync_mount();
    const uint8_t turn = transparent ? glassFlip : 0;
    static uint16_t row[LCD_W];
    static uint8_t image[1024], previous[1024];
    static char lastTitle[23];
    const char *title = boot ? "BOOT" : glassMode == 2 ? "ALERTS" : pinned ? glass.app->name : "MIRROR";
    const uint32_t start = micros();
    memset(image, 0, sizeof image);
    const bool zoom = !gameView && !boot && glassMode == 1;
    const int x0 = zoom ? std::max(0, std::min(LCD_W-128, focusX-64)) : 0;
    const int y0 = zoom ? std::max(0, std::min(LCD_H-64, focusY-32)) : 0;
    const int width = zoom ? 128 : LCD_W;
    const App *shown = boot ? nullptr : pinned ? glass.app : s_active;
    const bool spectrum = !zoom && glassMode == 0 && shown && !strcmp(shown->name, "SDR");
    const bool video = glassMode == 0 && shown && !strcmp(shown->name,"FPV");
    GlassList list={};
    const bool readable = transparent && !boot && glassMode==0 && shown &&
        ((!strcmp(shown->name,"LIVE") && live_glass_list(list)) ||
         (!strcmp(shown->name,"DASH") && dash_glass_list(list)) ||
         (!strcmp(shown->name,"WARDRIVE") && wardrive_glass_list(list)) ||
         (!strcmp(shown->name,"MESH") && mesh_glass_list(list)));
    int card=0;
    if (!gameView && transparent && !boot) {
        if (glassMode>=4) card=glassMode;
        else if (glassMode==0 && shown) {
            if (!strcmp(shown->name,"SENSORS")) card=1;
            else if (!strcmp(shown->name,"SETTINGS")) card=glass_settings_page(pinned);
        }
    }
    if (card>=4) title=card==4?"GPS":card==5?"BATTERY":"MESSAGES";
    if (readable) title=list.title;
    bool native = !gameView && !boot && (card || readable || glassMode == 2 || spectrum || video) &&
        glass_native(image, turn, spectrum, video, readable ? &list : nullptr, card);
#if defined(RB_DOOM) && RB_DOOM
    if (gameView) {
        title="GAME";
        static uint8_t level[1024];
        if (gameView==1 && app_game_map(level)) {
            title="LEVEL MAP";
            native=true;
            for (int y=0;y<64;++y) for (int x=0;x<128;++x) {
                if (!(level[(y/8)*128+x] & (1u<<(y&7)))) continue;
                int dx=turn==1 || turn==2 ? 127-x : x, dy=turn>=2 ? 63-y : y;
                image[(dy/8)*128+dx] |= 1u<<(dy&7);
            }
        }
    }
#endif
    if (!native) for (int y = 0; y < 64; ++y) {
        // Exact area filter. Each cell spans 5 half-columns by 43 sixteenth-rows.
        const int top = zoom ? y0+y : y*43/16;
        const int end = zoom ? top+1 : ((y+1)*43+15)/16;
        uint16_t totals[128] = {}, peaks[128] = {};
        for (int r = top; r < end; ++r) {
            memcpy(row, source + r * LCD_W + x0, width * sizeof(*row));
            if (!boot && !pinned && ui_overlay_hits(x0, r, width, 1)) ui_overlay_compose(x0, r, width, row);
            if (zoom) {
                for (int x=0; x<128; ++x) totals[x] = peaks[x] = glass_luma(row[x]);
                continue;
            }
            const int w = std::min((y+1)*43,(r+1)*16) - std::max(y*43,r*16);
            for (int x=0,c=0; x<128; x+=2,c+=5) {
                const unsigned a=glass_luma(row[c]), b=glass_luma(row[c+1]), mid=glass_luma(row[c+2]);
                const unsigned d=glass_luma(row[c+3]), e=glass_luma(row[c+4]);
                totals[x] += w*(2*(a+b)+mid);
                totals[x+1] += w*(2*(d+e)+mid);
                peaks[x] = std::max<unsigned>(peaks[x],std::max(mid,std::max(a,b)));
                peaks[x+1] = std::max<unsigned>(peaks[x+1],std::max(mid,std::max(d,e)));
            }
        }
        const int outY = turn >= 2 ? 63 - y : y;
        for (int x = 0; x < 128; ++x) {
            const int count = zoom ? 1 : 215;
            if (totals[x] >= count * 86 || (peaks[x] >= 150 && totals[x] >= count * 60)) {
                int outX = turn == 1 || turn == 2 ? 127 - x : x;
                image[(outY / 8) * 128 + outX] |= 1u << (outY & 7);
            }
        }
    }
    if (ui_overlay_shown(UI_OV_PIN)) return;
    glassRenderUs = micros() - start;
    // The receiver can be busy painting the previous frame. Repeat the final
    // change once after motion stops, then fall back to an idle heartbeat.
    const bool changed = !glassSent || strcmp(title, lastTitle) || memcmp(image, previous, sizeof image);
    if (!changed && millis() - glassSent < (glassRetry ? 120u : 600u)) return;
    glassRetry = changed;
    if (s_sink) {
        if (sdr_glass_frame(image,++glassSeq)) {
            ++glassFrames;
            memcpy(previous,image,sizeof image);
            strlcpy(lastTitle,title,sizeof lastTitle);
            glassSent=millis();
        }
        return;
    }
    ++glassFrames;
    memcpy(previous, image, sizeof image);
    strlcpy(lastTitle, title, sizeof lastTitle);
    uint8_t packet[154] = {0xF2, ++glassSeq};
    strlcpy((char *)packet + 131, title, 23);
    for (int page = 0; page < 8; ++page) {
        packet[2] = page;
        memcpy(packet + 3, image + 128 * page, 128);
        shell_link_send(LINK_T_CMD, LINK_CMD_GROVE_CTL, 0, packet, sizeof packet);
    }
    glassSent = millis();
}

static void glass_service(uint32_t now)
{
    if (now - glassTick < 8 || !s_shadow || s_behind || ui_overlay_shown(UI_OV_PIN)) return;
    const char *unit = glass_unit();
    if (now-glassTick<50 && (!unit || strcmp(unit,"LCD"))) return;
    glassTick=now;
    if (unit && !strcmp(unit,"LCD") && lcd_starting(now)) {
        lcd_send(nullptr,false,true,0);
        return;
    }
    if (unit) { glassSeen = now; glass_restore(unit); }
    const bool transparent = unit && strcmp(unit, "OLED");
    if (transparent && strcmp(unit,"LCD")) glass_sync_mount();
    int gameView=0;
#if defined(RB_DOOM) && RB_DOOM
    if (unit) gameView=app_game_display();
    // Never mirror game pixels on the slower color panel, even after a hot swap.
    if (unit && !strcmp(unit,"LCD") && app_game_open() && (gameView || !glass.app))
        gameView=1;
#endif
    if (!gameView && !glass.app && unit && glassMode == 3) {
        if (!glassSent || now - glassSent > 2000) {
            uint8_t stop = !strcmp(unit,"LCD") ? 0xF3 : 0xF2;
            shell_link_send(LINK_T_CMD, LINK_CMD_GROVE_CTL, 0, &stop, 1);
            glassSent = now;
        }
        return;
    }
    if (!glass.app) {
        if (unit && !ui_kb_active() && !s_keypad) glass_send(transparent,nullptr,gameView);
        return;
    }
    bool close = (!unit && now - glassSeen >= 3000) || glassMode >= 2 || glassMirrorOnly;
    if ((!unit && !close) || ui_kb_active() || s_keypad) return;
    s_glassDrawing = true;
    glass_exchange();
    if (close) {
        if (s_active->exit) s_active->exit();
        s_active = nullptr;
        s_linkHook = nullptr;
    } else {
        if (s_linkHook) s_linkHook();
        if (s_active->tick) s_active->tick();
    }
    glass_exchange();
    s_glassDrawing = false;
    if (close) {
        free(glass.shadow); free(glass.canvas);
        glass = {};
    } else glass_send(transparent,nullptr,gameView);
}
