/**
 * app_blue.cpp - Unified Blue on the Recon display.
 *
 * The selected mode runs as a background service (shell_service_tick), so
 * FPV, settings and the launcher stay usable while it scans; its own AP and
 * web UI come up exactly as on a bare XIAO. This app is one firmware's own
 * screen (opened from its home tile): what it does, what it is doing, its
 * SETUP pages (blue_setup.cpp: what its web page did, with no AP; the AP
 * and web page only with `webui 1`), and START / STOP.
 *
 * Switching modes reboots into the new one. Unified Blue's modes do not tear
 * down what their setup() acquired (their stop() hooks are empty), so a live
 * switch would leak radios and web servers; the bare XIAO firmware reboots
 * per mode for the same reason. The choice is kept in NVS "recon-blue".
 *
 * With sky-spy-c5 on the C5, its 5 GHz drone reports come in over the link
 * (shell_link_line) and are printed on this USB serial.
 *
 * Hold USR2 while powering up to boot with no mode running (escape hatch
 * for a mode that crashes on start).
 */
#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "rb_capture.h"
#include "apps.h"
#include "rb_ble.h"
#include "rb_out.h"
#include "launcher.h"
#include "shell.h"
#include "rb_piezo.h"  /* RB_PIEZO_HZ: notices by the piezo's resonance */
#include "ui_kit.h"
#include "ui_bar.h"
#include "rb_crash.h"
#include "mode_iface.h"
#include "rb_dash.h"
#include "rb_mesh.h"
#include "skey_link.h"
#include "c5_coscan.h"
#include "mode_ctl.h"
#include "rb_modectl.h"
#include "ui_pages.h"
#include "blue_setup.h"
#include "blue_live.h"
#include "det_menu.h"
#include "fox_hunt.h"
#include "fox_probe.h"
#include "fox_track.h"
#include "fox_sweep.h"
#include "feedback.h"
#include "haptic.h"
#include "hdg.h"
#include "neo_led.h"
#include "sd_log.h"
#include "sd_fmt.h"
#include "car_mode.h"
#include "rb_wardrive.h"

extern bool fox_running(void) __attribute__((weak));

#define RB_NVS      "recon-blue"

static uint32_t s_status_ms;
static bool s_skipped;            /* USR2 held at boot: nothing started */

/* ------------------------------------------------------------- service */
static String saved_mode(void)
{
    Preferences p;
    p.begin(RB_NVS, true);
    String id = p.getString("mode", "");
    p.end();
    return id;
}

static void save_mode(const char *id)
{
    Preferences p;
    p.begin(RB_NVS, false);
    p.putString("mode", id ? id : "");
    p.end();
}

/* Called from setup() after shell_init(), behind the boot clip: the phone's link, then the mode this image
 * runs (single firmware) or the one picked last (unified), then the mesh. What it opens on the screen goes
 * up after the clip (shell.cpp boot_show). */
void blue_begin(void)
{
    ModeManager::begin();
    /* The phone link's GATT server first: NimBLE cannot reset GATT while a
     * scan runs, and a mode (Sky Spy) scans from its setup, so registering
     * the server after it asserted in ble_svc_gap_init and boot-looped. Once
     * NimBLE is up, a mode's NimBLEDevice::init() is a no-op and it scans. */
    rb_ble_begin();
    if (digitalRead(PIN_BTN_B) == LOW) {
        s_skipped = true;
        Serial.println("[RECON-BLUE] USR2 held at boot: no mode started");
        rbmesh_begin("");
        return;
    }
    int idx = -1;
    if (ModeManager::count() == 1) {
        idx = 0;
    } else {
        String id = saved_mode();
        for (int i = 0; i < ModeManager::count(); ++i)
            if (id == ModeManager::at(i).id) idx = i;
    }
    /* Power-up, a flash or a crash: the saved mode does not start. It comes back only after a
     * deliberate restart: START / STOP on its screen, `blue <mode>`, a mesh REBOOT.
     * A power-up with the wardrive on (the switch, a cell or USB put in: ESP_RST_POWERON) starts
     * the Detector next to it, so what the wardrive hears is also checked for detections: the
     * lights, the motor, the Detector's beeps, the alert strip, the app's feed. After a crash or a
     * flash nothing starts, so a mode that fails at its start cannot loop. */
    esp_reset_reason_t why = esp_reset_reason();
    int det = -1;
    if (why == ESP_RST_POWERON && ModeManager::count() > 1 && wdSaved())
        for (int i = 0; i < ModeManager::count(); ++i)
            if (!strcmp(ModeManager::at(i).id, "detector")) det = i;
    if (idx >= 0 && ModeManager::count() > 1 && why != ESP_RST_SW) {
        if (det < 0)
            Serial.printf("[RECON-BLUE] power-up (reset reason %d): no mode started (last was '%s')\n", (int)why,
                          ModeManager::at(idx).id);
        idx = -1;
    }
    if (idx < 0 && det >= 0) {
        idx = det;
        Serial.println("[RECON-BLUE] power-up with the wardrive on: the Detector starts next to it");
    }
    if (idx < 0) {
        Serial.println("[RECON-BLUE] no mode selected (pick one in the BLUE app)");
        rbmesh_begin("");
        return;
    }
    Serial.printf("[RECON-BLUE] starting mode '%s'\n", ModeManager::at(idx).id);
    ModeManager::activate(idx);   /* behind the boot clip, silent (rb_buzz_modes_hold): its start-up beeps are not heard */
    rbmesh_begin(ModeManager::at(idx).id);   /* joins the OUI-SPY Mesh next to the mode */
    /* started from its tile: its screen, not home */
    Preferences p;
    p.begin(RB_NVS, false);
    bool open = p.getBool("open", false);
    if (open) p.putBool("open", false);
    p.end();
    if (open) blue_open(idx);
}

/* The running mode's id for the crash record ("none" when no mode runs). */
const char *blue_running_id(void)
{
    int i = ModeManager::activeIndex();
    return i >= 0 && i < ModeManager::count() ? ModeManager::at(i).id : "none";
}

void shell_service_tick(void)
{
    /* each step names itself for the crash record (rb_crash.cpp): a watchdog or a panic
     * then says which step the loop was in */
    rb_crash_phase("service: mode");
    ModeManager::tick();
    rb_crash_phase("service: mesh");
    rbmesh_hurry(shell_hurrying());
    rbmesh_tick();
    rb_crash_phase("service: C5");
    coscan_tick();               /* the C5: FPV or the second scanner (c5_coscan.cpp) */
    rb_crash_phase("service: capture");
    rb_cap_tick();               /* every radio at once: PKT lines and the capture file (rb_capture.cpp) */
    rb_crash_phase("service: mode files");
    modectl_tick();              /* captures to the card, capget transfers (mode_ctl.cpp) */
    rb_crash_phase("service: fox probe");
    fox_probe_service();         /* a probe hunt's name as Foxhunter has it (fox_probe.cpp) */
    rb_crash_phase("service: fox hunt");
    fox_hunt_service();          /* the fox's signal history and VIBE pulses (fox_hunt.cpp) */
    rb_crash_phase("service: fox track");
    fox_track_service();         /* the hunt's signal where it was heard, a point a second (fox_track.cpp) */
    {
        extern void live_service(void);
        rb_crash_phase("service: live tables");
        live_service();          /* LIVE's per-radio device tables (app_live.cpp) */
    }
    rb_crash_phase("service: fox sweep");
    fsw_tick();                  /* the Foxhunter's spin sweep ends after a full turn; north, in every mode (fox_sweep.cpp) */
    rb_crash_phase("service: heading");
    hdg_tick();                  /* which way the Recon points, once a second while a console listens (hdg.cpp) */
    rb_crash_phase("service: card log");
    sdlog_tick();                /* everything found, onto the card a piece at a time (sd_log.cpp) */
    rb_crash_phase("service: card format");
    sdfmt_tick();                /* FORMAT CARD: the slot looked at while its page is open, a format's progress (sd_fmt.cpp) */
    rb_crash_phase("service: car mode");
    car_mode_tick();             /* CAR MODE: plugged in again until a car's radio opens the app (car_mode.cpp) */
    rb_crash_phase("service: sound key");
    skl_tick();                  /* the fleet key by sound: its radio, its tones, its screen's state (skey_link.cpp) */
    rb_crash_phase("service: feedback");
    feedback_tick();             /* the lights' look, a light and buzz for each new alert (feedback.cpp) */
    rb_crash_phase("service: lights");
    neo_led_tick();              /* the lights' brightness to the C5 again now and then (neo_led.cpp) */
    {
        extern void usblink_tick(void);
        rb_crash_phase("service: usb link");
        usblink_tick();          /* a mesh detect on the display's USB-C, once `usblink on` (usb_host_link.cpp) */
    }
}

/* ------------------------------------------------- C5 drones (5 GHz) */
/* With sky-spy-c5 on the C5, every 5 GHz Remote ID report arrives here as
 * a Sky Spy JSON line. It goes out on this USB serial next to the S3's own
 * 2.4 GHz / BLE reports (the dashboard reads both the same way), and a
 * drone not heard for a minute beeps and shows a toast. */
#define C5_DRONES 8
static struct { char mac[18]; uint32_t ms; } s_c5[C5_DRONES];
static uint32_t s_c5_lines, s_c5_last_ms;

void shell_link_line(uint8_t kind, const char *text, int len)
{
    if (len <= 0) return;
    if (kind == LINK_LINE_DRONEX) {
        rbmesh_c5_dronex((const uint8_t *)text, len);   /* the next drone line's fix time and the rest */
        return;
    }
    if (kind != LINK_LINE_DRONE) {
        coscan_line(kind, text, len);   /* the C5 scanner's hits, frames, devices, state */
        return;
    }
    /* USB only, as before, but whole or not at all: written raw, a host that had
     * stopped reading held the shell loop on this line (rb_out.cpp) */
    rb_out_usb_line("", text, (size_t)len);
    rbmesh_c5_drone(text, len);   /* into the mesh's Remote ID table too */
    s_c5_lines++;
    uint32_t now = millis();
    s_c5_last_ms = now;

    char mac[18] = "";
    const char *k = (const char *)memmem(text, (size_t)len, "\"mac\":\"", 7);
    if (!k || k + 7 + 17 > text + len) return;
    memcpy(mac, k + 7, 17);
    int slot = -1, oldest = 0;
    for (int i = 0; i < C5_DRONES; ++i) {
        if (!strcmp(s_c5[i].mac, mac)) { slot = i; break; }
        if (s_c5[i].ms < s_c5[oldest].ms) oldest = i;
    }
    bool fresh = slot < 0 || now - s_c5[slot].ms > 60000;
    if (slot < 0) {
        slot = oldest;
        strcpy(s_c5[slot].mac, mac);
    }
    s_c5[slot].ms = now;
    if (fresh) {
        char t[40];
        snprintf(t, sizeof(t), "%s DRONE %s", memmem(text, (size_t)len, "2.4GHz", 6) ? "2G" : "5G", mac);
        shell_toast(t, C_ACCENT, 3000);
        shell_beep(RB_PIEZO_HZ, 150);             /* a drone: long, on the piezo's resonance (it was 1 kHz) */
    }
}

static int c5_active(void)
{
    int n = 0;
    for (int i = 0; i < C5_DRONES; ++i)
        if (s_c5[i].mac[0] && millis() - s_c5[i].ms < 60000) n++;
    return n;
}

/* ----------------------------------------------------------------- draw */
/* One firmware's own screen, opened from its home tile: what it does, its
 * state, what it is doing now (its hits, or drones, the fox's signal,
 * peers), the AP and address of its web UI while it runs, and one big
 * START / STOP block (two taps: switching reboots into the firmware).
 * Built in ui_screen(), sent in one write; the once-a-second refresh sends
 * only what changed. Everything ends above the bottom bar (ui_bar.h). */
#define ARM_MS 4000
#define DESC_Y (UI_HDR_H + 3)
#define DESC_H 34
#define TILE_Y (DESC_Y + DESC_H + 3)
#define TILE_H 46
#define ACT_Y  (TILE_Y + TILE_H + 3)
#define ACT_H  (UI_BODY_H - ACT_Y)        /* to the bar */
#define TILE_W ((LCD_W - 16) / 3)

static int s_mode = -1;           /* the firmware on screen */
static bool s_armed;              /* START / STOP waiting for its second tap */
static uint32_t s_armed_ms;
static char s_shown[160];

static void start_or_stop(int i);
static bool s_onScreen;            /* this app is the one on screen */
static void draw_all(void);
static bool live_first(void);
static void save_open(bool on)
{
    Preferences p;
    p.begin(RB_NVS, false);
    p.putBool("open", on);
    p.end();
}

/* A firmware's tile: going in means wanting it running. Not running: it
 * starts now (saved, restart) and its screen is what comes up after. */
void blue_open(int i)
{
    if (i >= 0 && i < ModeManager::count() && i != ModeManager::activeIndex())
        start_or_stop(i);              /* starts it in place, no restart */
    s_mode = i;
    shell_launch(APP_IDX_blue);
}

/* This node's own detections since boot (the dashboard's ring keeps them), of the kind firmware
 * `id` lists (blue_live_det_shows: AXEOFF's Axon devices, ...), so the count matches its list. */
static int own_hits(const char *id, uint32_t *last)
{
    char self[7];
    rbmesh_self_id(self);
    int n = 0;
    *last = 0;
    for (int i = 0; i < dash_det_count(); ++i) {
        const DashDet *d = dash_det_at(i);
        if (!d || strcmp(d->node, self) || !blue_live_det_shows(id, *d)) continue;
        if (!n) *last = d->ms;
        n++;
    }
    return n;
}

static void ago(char *o, size_t n, uint32_t ms)
{
    uint32_t s = (millis() - ms) / 1000;
    if (s < 60) snprintf(o, n, "%luS AGO", (unsigned long)s);
    else if (s < 3600) snprintf(o, n, "%luM AGO", (unsigned long)(s / 60));
    else snprintf(o, n, "%luH AGO", (unsigned long)(s / 3600));
}

/* t in at most max lines of w px at size 2, never cut: at its spaces and after a ':' '.' '-' '/'
 * '_' (ui_wrap), else split where a line is full. The line count, 0 when it needs more. */
static int lines2(const char *t, int w, char out[][UI_WRAP_LEN], int max)
{
    int n = ui_wrap(t, 2, w, out, max);
    if (n) return n;
    int per = (w + 2) / 8;
    if (per > UI_WRAP_LEN - 1) per = UI_WRAP_LEN - 1;
    for (n = 0; *t; ++n) {
        if (n == max || per < 1) return 0;
        int len = (int)strlen(t), k = len < per ? len : per;
        memcpy(out[n], t, (size_t)k);
        out[n][k] = 0;
        t += k;
        while (*t == ' ') ++t;                   /* no line starts with a space */
    }
    return n;
}

/* A tile's label over its value (vn lines of size vs), centred in what the label leaves; three
 * lines of size 2 take the whole tile, without the label. Every word whole: ui_tile's value box
 * holds one line of size 2 at this height and makes a longer one size 1. */
static void tile_lines(ui_canvas_t *c, int x, int y, int w, int h, const char *label, uint16_t lcol,
                       char v[][UI_WRAP_LEN], int vn, int vs, uint16_t vcol)
{
    int top = y + 17, room = h - 20;
    if (vn > 2) top = y + 3, room = h - 6;
    else uc_text_c(c, x, w, y + 5, label, 2, lcol);
    const int pitch = 6 * vs, th = vn * pitch - (pitch - 5 * vs), ty = top + (room - th) / 2;
    for (int i = 0; i < vn; ++i) uc_text_c(c, x, w, ty + i * pitch, v[i], vs, vcol);
}
static void tile_text(ui_canvas_t *c, int x, int y, int w, int h, const char *label, uint16_t lcol,
                      const char *value, uint16_t vcol)
{
    char v[3][UI_WRAP_LEN];
    int n = 1, s = 3;
    if (shell_text_w(value, 3) <= w - 8) strlcpy(v[0], value, sizeof v[0]);
    else {
        s = 2;
        n = lines2(value, w - 8, v, 2);
        if (!n) n = lines2(value, w - 8, v, 3);
    }
    tile_lines(c, x, y, w, h, label, lcol, v, n, s, vcol);
}

/* The first tile: what this firmware is doing now. */
static void live_tile(bool run, char *label, size_t ln, char *value, size_t vn, uint16_t *col)
{
    const char *id = ModeManager::at(s_mode).id;
    *col = C_WHITE;
    if (!strcmp(id, "skyspy")) {
        int n = dash_drones_live() + c5_active();
        snprintf(label, ln, "DRONES LIVE");
        snprintf(value, vn, "%d", n);
        if (n) *col = C_RED;
        return;
    }
    if (!strcmp(id, "foxhunter")) {
        snprintf(label, ln, "FOX SIGNAL");
        char t[18] = "";
        if (run && fox_running && fox_running()) fox_hunt_id(t);   /* a MAC, or a probe hunt's key */
        if (!t[0]) { snprintf(value, vn, "%s", run ? "NO TARGET" : "-"); if (run) *col = C_TITLE; return; }
        uint32_t ago = 0;
        int r = fox_signal(&ago);
        if (fox_tracking()) { snprintf(value, vn, "%d DBM", r); *col = C_ACCENT; }
        else if (r && fox_probe_on()) snprintf(value, vn, "%luS AGO", (unsigned long)(ago / 1000));   /* a probe hunt's requests come seconds apart */
        else snprintf(value, vn, "%s", r ? "LOST" : "NOT HEARD");
        return;
    }
    if (!strcmp(id, "pcap") || !strcmp(id, "blesniff")) {   /* the capture: what comes in */
        RbCapStatus st;
        snprintf(label, ln, "%s", id[0] == 'p' ? "FRAMES" : "ADVERTS");
        if (run && cap_status(id[0] == 'p' ? 0 : 1, &st)) snprintf(value, vn, "%lu/S", (unsigned long)st.pps);
        else snprintf(value, vn, "-");
        return;
    }
    if (!strcmp(id, "mesh")) {
        RbMeshStats ms;
        rbmesh_stats(ms);
        snprintf(label, ln, "MESH PEERS");
        snprintf(value, vn, "%u", rbmesh_state() == RBM_UP ? ms.peers : 0);
        return;
    }
    uint32_t last;
    int n = own_hits(id, &last);
    snprintf(label, ln, n ? "HITS" : "HITS");
    if (n) {
        char a[12];
        ago(a, sizeof(a), last);
        snprintf(value, vn, "%d  %s", n, a);
        *col = millis() - last < 60000 ? C_RED : C_WHITE;
    } else {
        snprintf(value, vn, "%s", run ? "NONE" : "-");
    }
}

/* A tap on the first tile or the block at the top opens something (open_live): its list or hunt
 * while it runs, MESH NODE's list and a DASH list even when it does not. */
static bool live_ok(bool run, const char *id)
{
    if (run) return true;
    if (fox_hunt_has(id)) return false;
    return !blue_live_has(id) || !strcmp(id, "mesh");
}

static void draw_state(bool force)
{
    if (s_mode < 0 || s_mode >= ModeManager::count()) return;
    ui_canvas_t *c = ui_screen();
    if (!c->px) return;
    int running = ModeManager::activeIndex();
    bool run = s_mode == running;
    char l1[16], v1[24], web[56], c5[16], key[sizeof(s_shown)];
    uint16_t c1, c5col;
    live_tile(run, l1, sizeof(l1), v1, sizeof(v1), &c1);
    coscan_summary(c5, sizeof(c5), &c5col);
    /* the third tile: the firmware's SETUP (its web page's settings, on the
     * screen), or its list on DASH; the AP only with `webui 1` */
    const char *id = ModeManager::at(s_mode).id;
    /* softAPSSID() names the stored AP even in STA mode: only an AP that is up */
    wifi_mode_t wm = WIFI_MODE_NULL;
    bool apUp = run && esp_wifi_get_mode(&wm) == ESP_OK && (wm == WIFI_MODE_AP || wm == WIFI_MODE_APSTA);
    String ssid = apUp ? WiFi.softAPSSID() : String(), ip;
    const char *l3;
    uint16_t c3 = C_WHITE;
    if (ssid.length()) {
        l3 = "WEB UI";
        ip = WiFi.softAPIP().toString();
        snprintf(web, sizeof(web), "%s %s", ssid.c_str(), ip.c_str());
    } else if (fox_hunt_has(id)) {                /* FOXHUNTER: its spin sweep */
        l3 = "SWEEP";
        if (run) fox_hunt_sweep_text(web, sizeof(web), &c3);
        else { snprintf(web, sizeof(web), "START FIRST"); c3 = C_DIM; }
    } else if (det_menu_has(id)) {                /* DETECTOR: what it watches for (its menu) */
        l3 = "WATCH FOR";
        if (run) det_watch_summary(web, sizeof(web), &c3);
        else { snprintf(web, sizeof(web), "START FIRST"); c3 = C_DIM; }
    } else if (blue_setup_has(id)) {
        l3 = "SETUP";
        if (run) blue_setup_summary(id, web, sizeof(web), &c3);
        else { snprintf(web, sizeof(web), "START FIRST"); c3 = C_DIM; }
    } else {
        l3 = !strcmp(id, "skyspy") ? "DRONES" : !strcmp(id, "mesh") ? "FLEET" : "ALERTS";
        snprintf(web, sizeof(web), "OPEN LIST");
        c3 = C_CYAN;
    }
    snprintf(key, sizeof(key), "%d%d%d|%s|%s|%s|%s|%04x%04x%04x", run, running, s_armed, l1, v1, c5, web, c1, c5col, c3);
    if (!force && !strcmp(key, s_shown)) return;
    strcpy(s_shown, key);

    const char *name = ModeManager::at(s_mode).name;
    ui_header(c, name, NULL, run ? "RUNNING" : s_skipped && s_mode == 0 ? "NOT STARTED" : "OFF",
              run ? C_ACCENT : C_DIM);
    /* the first and third tiles are buttons (their lists, its SETUP), dim while a tap only says
     * START IT FIRST; the C5's is a reading */
    const int x2 = 8 + TILE_W, x3 = 12 + 2 * TILE_W, w3 = LCD_W - 16 - 2 * TILE_W;
    bool ok1 = live_ok(run, id), ok3 = run || !(blue_setup_has(id) || fox_hunt_has(id) || det_menu_has(id));
    ui_button_block(c, 4, TILE_Y, TILE_W, TILE_H, run ? UI_LIVE : ok1 ? UI_NORMAL : UI_OFF);
    tile_text(c, 4, TILE_Y, TILE_W, TILE_H, l1, ok1 ? C_TITLE : C_DIM, v1, c1);
    /* the C5: scanning with this firmware (which bands), or FPV */
    ui_block(c, x2, TILE_Y, TILE_W, TILE_H, UI_NORMAL);
    tile_text(c, x2, TILE_Y, TILE_W, TILE_H, "C5 RADIO", C_DIM, c5, c5col == C_DIM ? C_DIM : c5col == C_RED ? C_RED : C_ACCENT);
    ui_button_block(c, x3, TILE_Y, w3, TILE_H, ok3 ? UI_NORMAL : UI_OFF);
    if (ssid.length()) {
        /* the AP's name, then its address: a name too long for two lines alone (192.168.4.1, the
         * AP's own, is the one left out) */
        char v[3][UI_WRAP_LEN];
        int n = lines2(ssid.c_str(), w3 - 8, v, 2);
        if (n) strlcpy(v[n++], ip.c_str(), sizeof v[0]);
        else n = lines2(ssid.c_str(), w3 - 8, v, 3);
        tile_lines(c, x3, TILE_Y, w3, TILE_H, l3, ok3 ? C_TITLE : C_DIM, v, n, 2, c3);
    } else {
        tile_text(c, x3, TILE_Y, w3, TILE_H, l3, ok3 ? C_TITLE : C_DIM, web, c3);
    }

    /* the action: START, or STOP for the one running */
    ui_button_block(c, 4, ACT_Y, LCD_W - 8, ACT_H, s_armed ? UI_ARMED : UI_NORMAL);
    char t[40], sub[48];
    if (s_armed) {
        snprintf(t, sizeof(t), "TAP AGAIN TO %s", run ? "STOP" : "START");
        snprintf(sub, sizeof(sub), run ? "STOPS IT HERE" : running >= 0 ? "STOPS THE OTHER" : "STARTS IT HERE");
    } else if (run) {
        snprintf(t, sizeof(t), "STOP");
        snprintf(sub, sizeof(sub), "TAP TWICE");
    } else {
        snprintf(t, sizeof(t), "START");
        if (running >= 0) snprintf(sub, sizeof(sub), "TAP TWICE  STOPS %s", ModeManager::at(running).name);
        else snprintf(sub, sizeof(sub), "TAP TWICE");
    }
    uint16_t ink = s_armed ? C_YELLOW : run ? C_TITLE : C_ACCENT;
    if (shell_text_w(sub, 2) > LCD_W - 24 && running >= 0)   /* a long name: the line without TAP TWICE */
        snprintf(sub, sizeof(sub), "STOPS %s", ModeManager::at(running).name);
    uc_text_c(c, 4, LCD_W - 8, ACT_Y + 5, t, shell_text_w(t, 3) <= LCD_W - 24 ? 3 : 2, ink);
    uc_text_c(c, 4, LCD_W - 8, ACT_Y + ACT_H - 15, sub, 2, C_DIM);
    ui_push(0, 0, LCD_W, UI_HDR_H);
    ui_push(0, TILE_Y, LCD_W, UI_BODY_H - TILE_Y);
}

/* The block at the top: what the firmware does, or while it runs and has
 * something, the newest thing it caught (blue_live_peek), as it arrives.
 * A tap on it opens the live list. */
static uint32_t s_descHash;
static void draw_desc(bool force)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px || s_mode < 0) return;
    const ModeDef &m = ModeManager::at(s_mode);
    char l1[64] = "", l2[64] = "";
    uint16_t c1 = C_WHITE, c2 = C_WHITE;
    bool run = s_mode == ModeManager::activeIndex();
    bool live = run && blue_live_peek(m.id, l1, sizeof(l1), &c1, l2, sizeof(l2), &c2);
    bool ok = live_ok(run, m.id);
    uint32_t h = 2166136261u;
    for (const char *p = l1; *p; ++p) h = (h ^ (uint8_t)*p) * 16777619u;
    for (const char *p = l2; *p; ++p) h = (h ^ (uint8_t)*p) * 16777619u;
    h = (h ^ c1 ^ ((uint32_t)c2 << 16) ^ (live ? 7 : 0) ^ (ok ? 0x100 : 0) ^ (uint32_t)s_mode) * 16777619u;
    if (!force && h == s_descHash) return;
    s_descHash = h;
    uc_fill(c, 0, DESC_Y, LCD_W, DESC_H, C_BLACK);
    /* a button: its list (dim while a tap only says START IT FIRST); no bar down the side, the
     * catch's own words say it is live */
    ui_button_block(c, 4, DESC_Y, LCD_W - 8, DESC_H, ok ? UI_NORMAL : UI_OFF);
    if (live) {
        /* blue_live_peek makes each line fit across the block whole */
        uc_text(c, UI_SAFE_X, DESC_Y + 5, l1, 2, c1);
        uc_text(c, UI_SAFE_X, DESC_Y + 19, l2, 2, c2);
    } else {
        char d[80];
        strlcpy(d, m.desc, sizeof(d));
        for (char *p = d; *p; ++p) *p = (char)toupper((unsigned char)*p);   /* the screen's capitals */
        /* size 2 whole, in two lines or else three closer ones (ui_text_box would go to size 1) */
        char ln[3][UI_WRAP_LEN];
        int n = lines2(d, LCD_W - 20, ln, 3);
        const int pitch = n > 2 ? 11 : 14, ty = DESC_Y + (DESC_H - (n * pitch - (pitch - 10))) / 2;
        for (int i = 0; i < n; ++i) uc_text_c(c, 10, LCD_W - 20, ty + i * pitch, ln[i], 2, C_WHITE);
    }
    ui_push(0, DESC_Y, LCD_W, DESC_H);
}

static void draw_all(void)
{
    ui_canvas_t *c = ui_screen();
    if (!c->px || s_mode < 0) return;
    uc_fill(c, 0, 0, LCD_W, LCD_H, C_BLACK);
    ui_push_all();
    draw_desc(true);
    draw_state(true);
}

/* -------------------------------------------------------------- actions */
/* Starts firmware i in place, or stops it if it is the one running: the last
 * one's tasks, scan and capture end (ModeManager::deactivate), the phone
 * link and the mesh stay up, no restart. The choice is saved for the next
 * deliberate restart (power-up starts nothing). */
static void start_or_stop(int i)
{
    const ModeDef &m = ModeManager::at(i);
    bool stop = i == ModeManager::activeIndex();
    char t[40];
    snprintf(t, sizeof(t), stop ? "STOPPING %s" : "STARTING %s", m.name);
    shell_toast(t, stop ? C_TITLE : C_ACCENT, 1500);
    shell_beep(stop ? 900 : 1800, 60);
    save_mode(stop ? "" : m.id);
    det_menu_close();
    blue_setup_close();
    blue_live_close();
    fox_hunt_close();
    if (stop) ModeManager::deactivate();
    else ModeManager::activate(i);
    rbmesh_set_mode(stop ? "" : m.id);
    s_skipped = false;
    s_armed = false;
    s_shown[0] = 0;
    if (s_onScreen && s_mode >= 0 && !live_first()) draw_all();
}

int blue_mode_count(void) { return ModeManager::count(); }
const char *blue_mode_name(int i) { return i >= 0 && i < ModeManager::count() ? ModeManager::at(i).name : ""; }
const char *blue_mode_id(int i) { return i >= 0 && i < ModeManager::count() ? ModeManager::at(i).id : ""; }
int blue_mode_running(void) { return ModeManager::activeIndex(); }
const char *blue_glass_view(const char *id) {
    if (id) for (int i=0; i<ModeManager::count(); ++i)
        if (!strcmp(id, blue_mode_id(i))) { s_mode = i; break; }
    return blue_mode_id(s_mode);
}
int blue_mode_on_screen(void) { return s_mode; }
void blue_mode_switch(int i)
{
    if (i >= 0 && i < ModeManager::count()) start_or_stop(i);
}

/* `blue <id>` (rb_mesh.cpp console, the app, the mesh): the mode by id, live;
 * "" or "-" stops the running one. False = no such mode. */
bool blue_switch_live(const char *id)
{
    if (!id || !*id || !strcmp(id, "-")) {
        int r = ModeManager::activeIndex();
        if (r >= 0) start_or_stop(r);
        return true;
    }
    for (int i = 0; i < ModeManager::count(); ++i) {
        if (strcmp(ModeManager::at(i).id, id)) continue;
        if (i != ModeManager::activeIndex()) start_or_stop(i);
        return true;
    }
    return false;
}

/* ------------------------------------------------------------------ app */
static void blue_enter(void)
{
    if (ui_theme_redrawing() && s_onScreen) {   /* a new theme: the screen that is open, again in its colours */
        if (fox_hunt_active()) fox_hunt_redraw();
        else if (det_menu_active()) det_menu_redraw();
        else if (blue_setup_active()) blue_setup_redraw();
        else if (blue_live_active()) blue_live_redraw();
        else draw_all();
        return;
    }
    s_onScreen = true;
    s_armed = false;
    if (s_mode < 0 || s_mode >= ModeManager::count())
        s_mode = ModeManager::activeIndex() >= 0 ? ModeManager::activeIndex() : 0;
    if (!live_first()) draw_all();
}

static void blue_exit(void)
{
    fox_hunt_close();
    det_menu_close();
    blue_setup_close();
    blue_live_close();
    s_onScreen = false;
    s_mode = -1;
}

static void setup_back(void)
{
    s_shown[0] = 0;
    s_descHash = 0;
    draw_all();
}

static void open_third(void)
{
    const char *id = ModeManager::at(s_mode).id;
    if (fox_hunt_has(id)) {                       /* FOXHUNTER: straight to its sweep */
        if (s_mode != ModeManager::activeIndex()) {
            shell_toast("START IT FIRST", C_TITLE, 1500);
            return;
        }
        shell_beep(1600, 20);
        fox_hunt_open(setup_back, true);
        return;
    }
    if (det_menu_has(id)) {                       /* DETECTOR: its menu, what it watches for */
        if (s_mode != ModeManager::activeIndex()) {
            shell_toast("START IT FIRST", C_TITLE, 1500);
            return;
        }
        shell_beep(1600, 20);
        det_menu_open(setup_back);
        return;
    }
    if (blue_setup_has(id)) {
        if (!blue_setup_ready(id)) {
            shell_toast("START IT FIRST", C_TITLE, 1500);
            return;
        }
        shell_beep(1600, 20);
        blue_setup_open(id, ModeManager::at(s_mode).name, setup_back);
        return;
    }
    dash_open(!strcmp(id, "skyspy") ? DV_DRONES : !strcmp(id, "mesh") ? DV_FLEET : DV_ALERTS);
}

/* The firmware's live list (blue_live.cpp), else its DASH list. */
static void open_live(void)
{
    const ModeDef &m = ModeManager::at(s_mode);
    if (s_armed) s_armed = false;
    if (fox_hunt_has(m.id)) {                     /* FOXHUNTER: its hunt screen */
        if (s_mode != ModeManager::activeIndex()) {
            shell_toast("START IT FIRST", C_TITLE, 1500);
            return;
        }
        shell_beep(1600, 20);
        fox_hunt_open(setup_back, false);
        return;
    }
    if (blue_live_has(m.id)) {
        if (s_mode != ModeManager::activeIndex() && strcmp(m.id, "mesh")) {
            shell_toast("START IT FIRST", C_TITLE, 1500);
            return;
        }
        shell_beep(1600, 20);
        blue_live_open(m.id, m.name, setup_back);
        return;
    }
    dash_open(!strcmp(m.id, "skyspy") ? DV_DRONES : !strcmp(m.id, "mesh") ? DV_FLEET : DV_ALERTS);
}

/* A firmware that runs opens on its live list: the data is the screen.
 * This one (START / STOP, C5, SETUP) is behind it: USR2 or a drag right on
 * the list, and a tap on the block at the top goes back to the list. */
static bool live_first(void)
{
    if (s_mode < 0 || s_mode != ModeManager::activeIndex()) return false;
    const ModeDef &m = ModeManager::at(s_mode);
    s_armed = false;
    if (fox_hunt_has(m.id)) {                     /* FOXHUNTER: its hunt screen (PICK while it has no target) */
        fox_hunt_open(setup_back, false);
        return true;
    }
    if (!blue_live_has(m.id)) return false;
    blue_live_open(m.id, m.name, setup_back);
    return true;
}

static void blue_tick(void)
{
    if (fox_hunt_active()) {
        fox_hunt_tick();
        return;
    }
    if (det_menu_active()) {
        det_menu_tick();
        return;
    }
    if (blue_setup_active()) {
        blue_setup_tick();
        return;
    }
    if (blue_live_active()) {
        blue_live_tick();
        return;
    }
    uint32_t now = millis();
    static uint32_t s_descMs;
    if (now - s_descMs >= 300) {
        s_descMs = now;
        draw_desc(false);
    }
    if (s_armed && now - s_armed_ms >= ARM_MS) {
        s_armed = false;
        draw_state(false);
    }
    if (now - s_status_ms < 1000) return;
    s_status_ms = now;
    draw_state(false);
}

static void act(void)
{
    if (s_armed) {
        start_or_stop(s_mode);
        return;
    }
    s_armed = true;
    s_armed_ms = millis();
    shell_beep(1400, 30);
    draw_state(false);
}

static bool blue_touch(touch_event_t ev, int x, int y)
{
    if (fox_hunt_active()) return fox_hunt_touch(ev, x, y);
    if (det_menu_active()) return det_menu_touch(ev, x, y);
    if (blue_setup_active()) return blue_setup_touch(ev, x, y);
    if (blue_live_active()) return blue_live_touch(ev, x, y);
    if (ev != TOUCH_TAP) return false;
    if (y >= UI_BODY_H) return true;            /* the bar's rows: START / STOP is not armed from there */
    if (y >= ACT_Y - 2) {                       /* the action block, generous */
        act();
    } else if (y >= TILE_Y - 2 && x >= 12 + 2 * TILE_W - 2) {
        if (s_armed) s_armed = false;
        open_third();
    } else if ((y >= TILE_Y && x < 4 + TILE_W + 2) || (y >= DESC_Y && y < DESC_Y + DESC_H && x >= 12 && x < LCD_W - 12)) {
        open_live();                            /* the first tile, or the block at the top */
    } else if (s_armed) {
        s_armed = false;
        draw_state(false);
    }
    return true;
}

static bool blue_button(int btn, bool long_press)
{
    (void)long_press;               /* a long press is the shell's: home */
    if (fox_hunt_active()) return fox_hunt_button(btn);
    if (det_menu_active()) return det_menu_button(btn);
    if (blue_setup_active()) return blue_setup_button(btn);
    if (blue_live_active()) return blue_live_button(btn);
    if (btn == 0) act();                                   /* USR1: START / STOP (twice) */
    else if (btn == 1 && s_mode == ModeManager::activeIndex()) {
        if (live_first()) shell_beep(1600, 20);            /* USR2: back to the live list */
        else open_third();                                 /* (none: SETUP) */
    }
    return true;
}

/* Back one level: whatever is open over the firmware's screen goes back one (each its own back); the
 * firmware's screen (START / STOP, C5, SETUP) is BLUE's top. */
static bool blue_back(void)
{
    if (fox_hunt_active()) return fox_hunt_back();
    if (det_menu_active()) return det_menu_back();
    if (blue_setup_active()) return blue_setup_back();
    if (blue_live_active()) return blue_live_back();
    return false;
}

const App k_app_blue = { "BLUE", blue_enter, blue_exit, blue_tick, blue_touch, blue_button, false, false, NULL,
                         blue_back };
