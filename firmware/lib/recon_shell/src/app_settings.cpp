/**
 * app_settings.cpp - SETTINGS, as pages of big buttons (ui_menu.h): the main
 * page holds eight a screen, two screens; every level under it six.
 *   BUZZER, VIBRATE, LED  one tap each: buzzer on / muted; the vibration motor
 *            and the lights off, low, medium, high (haptic.h, neo_led.h); the
 *            lights' OFF is every light (the LED switch, the top button twice)
 *   GPS      source (auto, phone, onboard), fix, accuracy, satellites
 *   LOGS     the card log: on / off, what goes in, the session's files, the card
 *   REMOTE ID  the FAA lookup and what it found
 *   MAPS     the map's layer and options, the card's tiles
 *   MESH     status, setup, key and name, link, fleet (app_mesh.cpp's rows)
 *   PHONE    the Bluetooth console for the phone app (rb_ble.h)
 *   MCP      the MCP server and what it may do
 *   DISPLAY  screen orientation, colour theme, FPV beeper, the motion tracker's sound, smoothing,
 *            picture mode
 *   MODES    the running Unified Blue mode, its AP, the USB feed, FOXHUNTER's sweep (CONTINUOUS
 *            or ONE TURN)
 *   DEVICE   node ID, firmware, memory, uptime, Wi-Fi update, about, reboot
 *   RESET    stop the mode, factory reset
 *   ABOUT, CODE
 * Swipe left / right between pages, tap a button to change it or open it; a
 * tap on the header or a swipe right on a first page goes back up.
 */
#include "shell.h"
#include "rb_piezo.h"  /* RB_PIEZO_HZ: notices by the piezo's resonance */

#include <Preferences.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <nvs_flash.h>
#include <stdio.h>
#include <string.h>

#include "apps.h"
#include "ble_pin_core.h"
#include "launcher.h"
#include "mode_iface.h"
#include "offensive.h"
#include "rb_ble.h"
#include "rb_mcp.h"
#include "mcp_grants.h"
#include "rb_mesh.h"
#include "tracker_view.h"
#include "ui_pages.h"
#include "ui_menu.h"
#include "map_tiles.h"
#include "rb_gps.h"
#include "c5_coscan.h"
#include "rb_dash.h"
#include "rid_faa.h"
#include "sd_log.h"
#include "sd_fmt.h"
#include "app_stick.h"
#include "car_mode.h"
#include "fox_sweep.h"
#include "haptic.h"
#include "neo_led.h"
#include "clock_city.h"

static int cityIndex;

void shell_clock_load()
{
    Preferences p;
    String saved = "UTC";
    if (p.begin("shell", true)) {
        saved = p.getString("clockCity", "UTC");
        p.end();
    }
    for (unsigned i=0; i<sizeof(clockCities)/sizeof(clockCities[0]); ++i) {
        if (saved == clockCities[i].name) { cityIndex=i; break; }
    }
    clock_apply_city(clockCities[cityIndex]);
    Serial.printf("[CLOCK] %s\n", clockCities[cityIndex].name);
}

static void city_value(char *out, size_t n)
{
    snprintf(out, n, "%s", clockCities[cityIndex].name);
}

static void city_time(char *out, size_t n)
{
    time_t now=time(nullptr);
    struct tm local;
    if (now < 1600000000 || !localtime_r(&now, &local)) snprintf(out,n,"NO SYNC");
    else strftime(out,n,"%H:%M %Z",&local);
}

static void choose_city()
{
    const int index = ui_menu_index();
    Preferences p;
    if (!p.begin("shell", false) || !p.putString("clockCity",clockCities[index].name)) {
        shell_toast("CITY NOT SAVED", C_WHITE, 1200);
        return;
    }
    p.end();
    cityIndex=index;
    clock_apply_city(clockCities[index]);
    char t[24];
    city_time(t,sizeof t);
    Serial.printf("[CLOCK] %s %s\n",clockCities[index].name,t);
    shell_toast(t,C_CYAN,1200);
}

static bool city_row(int i, ui_mrow_t *row)
{
    if ((unsigned)i >= sizeof(clockCities)/sizeof(clockCities[0])) return false;
    *row = {clockCities[i].name, i==cityIndex ? city_time : nullptr, choose_city, nullptr};
    if (i==cityIndex) row->mark=UI_MARK_LIT;
    return true;
}
static const ui_menu_t cityMenu = {"CLOCK CITY", nullptr, 0, nullptr, 0, city_row};


/* --------------------------------------------------------------- DISPLAY */
static void v_flip(char *o, size_t n) { snprintf(o, n, "%s", shell_flipped() ? "FLIPPED" : "NORMAL"); }
static void t_flip(void)
{
    shell_set_flipped(!shell_flipped());
    shell_toast(shell_flipped() ? "FLIPPED" : "NORMAL", C_CYAN, 1200);
}
/* The next theme, round: through the console verb, so the phone sees it, and
 * the screen is drawn again in it at once (ui_theme.cpp). */
static void v_theme(char *o, size_t n) { snprintf(o, n, "%s", ui_theme_name(ui_theme())); }
static void t_theme(void)
{
    char line[16];
    snprintf(line, sizeof line, "theme %d", (ui_theme() + 1) % UI_THEMES + 1);
    rbmesh_console_line(line);
}
static void v_prox(char *o, size_t n) { snprintf(o, n, "%s", shell_proximity() ? "ON" : "OFF"); }
static void t_prox(void) { shell_set_proximity(!shell_proximity()); }
/* The motion tracker's own sound (SENSORS with the radar kit, PRESENCE's tracker view; its top button
 * does the same), under the Buzzer switch. */
static void v_trk(char *o, size_t n) { snprintf(o, n, "%s", tracker_view_sound() ? "ON" : "MUTED"); }
static void t_trk(void) { tracker_view_sound_toggle(); }
static bool smoothing(void) { return shell_have_info && (shell_info[LINK_INFO_FLAGS] & LINK_F_SMOOTHING); }
static void v_smooth(char *o, size_t n) { snprintf(o, n, "%s", shell_have_info ? (smoothing() ? "ON" : "OFF") : "NO C5VRX"); }
static void t_smooth(void)
{
    bool on = !smoothing();
    shell_link_command(LINK_CMD_SMOOTHING, on ? 1 : 0);
    shell_toast(on ? "SMOOTHING ON" : "SMOOTHING OFF", C_ACCENT, 1500);
}
static void v_mode(char *o, size_t n)
{
    uint8_t m = shell_picture_mode();
    snprintf(o, n, "%s", m == LINK_MODE_AUTO ? "AUTO" : m == LINK_MODE_FINE ? "FINE" : "RAW");
}
static void t_mode(void) { shell_link_command(LINK_CMD_MODE, (uint8_t)((shell_picture_mode() + 1u) % LINK_MODE_COUNT)); }

static const ui_row_t k_display[] = {
    { "SCREEN", v_flip, t_flip },
    { "THEME", v_theme, t_theme },
    { "FPV BEEPER", v_prox, t_prox },
    { "TRACKER SOUND", v_trk, t_trk },
    { "SMOOTHING", v_smooth, t_smooth },
    { "PIC MODE", v_mode, t_mode },
};

/* ---------------------------------------------------- BUZZER, VIBRATE, LED */
/* One tap each, on the main page: the buzzer on / muted, live at once for every sound of the piezo, the
 * shell's and a running mode's (lib/oui_mesh/src/rb_buzz.h); the vibration motor and the lights round
 * OFF, LOW, MED, HIGH, through the `vib` and `led` verbs, so the phone sees the change. The buzzer on
 * beeps once; a new vibration level buzzes once at it. The lights' OFF is the board's LED switch, every
 * light (lib/oui_mesh/src/rb_led.h): the top button twice turns it off and on again anywhere, the phone's
 * LED switch too, and this button says it within half a second (ui_menu_tick); a level turns it on. */
static void v_buzzer(char *o, size_t n) { snprintf(o, n, "%s", rbmesh_buzzer_on() ? "ON" : "MUTED"); }
static void t_buzzer(void)
{
    bool saved = rbmesh_set_buzzer(!rbmesh_buzzer_on());
    if (rbmesh_buzzer_on()) shell_beep(RB_PIEZO_HZ, 120);   /* as loud as a notice */
    if (!saved) shell_toast("NOT SAVED (NVS FULL?): HOLDS TILL A RESTART", C_RED, 3000);
}
static void level_text(char *o, size_t n, int l, const char *name)
{
    if (l) snprintf(o, n, "ON %s", name);
    else snprintf(o, n, "OFF");
}
static void v_vib(char *o, size_t n) { level_text(o, n, haptic_level(), haptic_level_name(haptic_level())); }
static void t_vib(void)
{
    char c[12];
    snprintf(c, sizeof c, "vib %d", (haptic_level() + 1) % HAPTIC_LEVELS);
    rbmesh_console_line(c);
}
static void v_lights(char *o, size_t n) { level_text(o, n, neo_led_level(), neo_led_level_name(neo_led_level())); }
static void t_lights(void)
{
    char c[12];
    snprintf(c, sizeof c, "led %d", (neo_led_level() + 1) % NEO_LEVELS);
    rbmesh_console_line(c);
}

/* BRIGHT: the screen round 100, 70, 45, 25, 12 %; SAVER: BATTERY SAVE on / off (the screen 25 % at most,
 * the lights off), both through the `screen` verb so the phone sees the change. */
static void v_bright(char *o, size_t n) { snprintf(o, n, "%d%%", shell_bright_pct()); }
static void t_bright(void)
{
    char c[24];
    snprintf(c, sizeof c, "screen bright %d", (shell_bright() + 1) % SHELL_BRIGHT_LEVELS);
    rbmesh_console_line(c);
}
static void v_bsave(char *o, size_t n) { snprintf(o, n, "%s", shell_batt_save() ? "ON" : "OFF"); }
static void t_bsave(void)
{
    rbmesh_console_line(shell_batt_save() ? "screen save off" : "screen save on");
    shell_toast(shell_batt_save() ? "BATTERY SAVE: SCREEN 25%, LIGHTS OFF" : "BATTERY SAVE OFF", C_ACCENT, 2000);
}

/* ------------------------------------------------------------------ BLUE */
static void v_running(char *o, size_t n)
{
    int i = ModeManager::activeIndex();
    snprintf(o, n, "%s", i >= 0 ? ModeManager::at(i).name : "NONE");
}
static void v_ap(char *o, size_t n)
{
    String s = WiFi.softAPSSID();
    snprintf(o, n, "%s", s.length() ? s.c_str() : "NONE");
}
static void v_apip(char *o, size_t n)
{
    String s = WiFi.softAPSSID();
    snprintf(o, n, "%s", s.length() ? WiFi.softAPIP().toString().c_str() : "-");
}
static void v_feed(char *o, size_t n) { snprintf(o, n, "%s", rbmesh_feed_always() ? "ALWAYS" : "WITH MESH"); }
static void t_feed(void) { rbmesh_set_feed_always(!rbmesh_feed_always()); }

/* FOXHUNTER's sweep: CONTINUOUS (turn after turn until STOP or WALK) or ONE TURN (ends after a
 * full turn, holding what it found); `fox sweep mode`, so the phone sees it, kept in NVS. */
static void v_foxsweep(char *o, size_t n) { snprintf(o, n, "%s", fsw_one_turn() ? "ONE TURN" : "CONTINUOUS"); }
static void t_foxsweep(void) { rbmesh_console_line(fsw_one_turn() ? "fox sweep mode continuous" : "fox sweep mode once"); }

static const ui_row_t k_blue[] = {
    { "RUNNING", v_running, NULL },
    { "MODE AP", v_ap, NULL },
    { "AP ADDRESS", v_apip, NULL },
    { "USB FEED", v_feed, t_feed },
    { "FOX SWEEP", v_foxsweep, t_foxsweep },
};

/* ----------------------------------------------------------------- PHONE */
static void v_ble(char *o, size_t n) { snprintf(o, n, "%s", rb_ble_enabled() ? "ON" : "OFF"); }
static void t_ble(void)
{
    rb_ble_set_enabled(!rb_ble_enabled());
    shell_toast("APPLIES AFTER A REBOOT", C_CYAN, 2500);
}
static void v_blestate(char *o, size_t n)
{
    int phones = rb_ble_phones();
    if (rb_ble_pin()) snprintf(o, n, "PIN %06lu", (unsigned long)rb_ble_pin());
    else if (phones) snprintf(o, n, "%d PHONE%s CONNECTED", phones, phones == 1 ? "" : "S");
    else {
        String s(rb_ble_state());
        s.toUpperCase();
        snprintf(o, n, "%s", s.c_str());
    }
}
/* The paired phones by address: the first has the console. */
static void v_phone1(char *o, size_t n) { const char *a = rb_ble_peer(0); snprintf(o, n, "%s", *a ? a : "-"); }
static void v_phone2(char *o, size_t n) { const char *a = rb_ble_peer(1); snprintf(o, n, "%s", *a ? a : "-"); }
static void t_drop(void)
{
    if (!rb_ble_links()) { shell_toast("NO PHONE CONNECTED", C_CYAN, 2000); return; }
    rb_ble_drop();
    shell_toast("PHONES DROPPED (THEY CAN RECONNECT)", C_TITLE, 2500);
}
static void v_blename(char *o, size_t n)
{
    String s(rb_ble_name());
    s.toUpperCase();
    snprintf(o, n, "%s", s.length() ? s.c_str() : "-");
}
/* The name in other people's scans (rb_ble.h): HIDDEN, SHOWN for a pairing window, or ALWAYS; a tap steps
 * HIDDEN > SHOWN 3:00 > ALWAYS > HIDDEN. */
static void v_bleair(char *o, size_t n)
{
    uint32_t left = rb_ble_name_window_left() / 1000;
    if (rb_ble_name_always()) snprintf(o, n, "ALWAYS SHOWN");
    else if (left) snprintf(o, n, "SHOWN %lu:%02lu", (unsigned long)(left / 60), (unsigned long)(left % 60));
    else snprintf(o, n, "HIDDEN");
}
static void t_bleair(void)
{
    if (rb_ble_name_always()) {
        rb_ble_set_name_always(false);
        shell_toast("NAME HIDDEN FROM SCANNERS", C_TITLE, 2500);
    } else if (rb_ble_name_window_left()) {
        rb_ble_set_name_always(true);
        shell_toast("NAME ALWAYS SHOWN", C_CYAN, 2500);
    } else {
        rb_ble_name_window();
        shell_toast("NAME SHOWN 3 MIN: PAIR NOW", C_CYAN, 2500);
    }
}
/* The PIN a phone types to pair (ble_pin_core.h): a new one each time on the screen, or the owner's
 * own, typed here on the number pad and not shown again. With one set a tap, and another on "TAP
 * AGAIN", goes back to a new one each time. */
static void v_blepin(char *o, size_t n)
{
    snprintf(o, n, "%s", !rb_ble_own_pin() ? "NEW EACH TIME" : rb_ble_own_pin_held() ? "HELD: 3 WRONG" : "YOUR OWN");
}
static void blepin_done(const char *text, bool ok)
{
    ui_menu_draw();
    if (!ok || !text || !text[0]) return;
    const uint32_t pin = ble_pin_parse(text);
    if (!pin) shell_toast("6 DIGITS, NOT STARTING WITH 0", C_RED, 3000);
    else if (!rb_ble_set_own_pin(pin)) shell_toast("PIN NOT SAVED", C_RED, 3000);
    else shell_toast("YOUR OWN PIN SET", C_TITLE, 2500);
}
static void t_blepin(void)
{
    if (!rb_ble_own_pin()) { ui_numpad_open("YOUR OWN PIN: 6 DIGITS", "", 6, blepin_done); return; }
    if (!ui_confirm("NEW EACH TIME")) return;
    if (rb_ble_set_own_pin(0)) shell_toast("A NEW PIN EACH TIME", C_TITLE, 2500);
    else shell_toast("PIN NOT SAVED", C_RED, 3000);
}
static void t_forget(void)
{
    if (!ui_confirm("FORGET PAIRED PHONES")) return;
    rb_ble_forget();
    shell_toast("PHONES FORGOTTEN", C_TITLE, 2000);
}

static const ui_row_t k_phone[] = {
    { "BLUETOOTH", v_ble, t_ble },
    { "STATE", v_blestate, NULL },
    { "CONSOLE PHONE", v_phone1, NULL },
    { "SECOND PHONE", v_phone2, NULL },
    { "NAME", v_blename, NULL },
    { "NAME IN SCANS", v_bleair, t_bleair },
    { "PAIRING PIN", v_blepin, t_blepin },
    { "DROP PHONES", NULL, t_drop },
    { "FORGET PHONES", NULL, t_forget },
};

/* ---------------------------------------------------------------- DEVICE */
static void v_id(char *o, size_t n) { char id[7]; rbmesh_self_id(id); snprintf(o, n, "%s", id); }
extern "C" const char FW_BUILD[];   /* rb_mesh.cpp: this build */
static void v_fw(char *o, size_t n)
{
    String s(FW_BUILD);                    /* "Nov 15 2026 21:44:07": in capitals, as everything here */
    s.toUpperCase();
    snprintf(o, n, "%s", s.c_str());
}
static void v_mem(char *o, size_t n)
{
    snprintf(o, n, "%uK INT  %uK PSRAM", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
}
static void v_up(char *o, size_t n)
{
    uint32_t s = millis() / 1000;
    snprintf(o, n, "%luH %02luM %02luS", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60), (unsigned long)(s % 60));
}
static void t_reboot(void)
{
    if (!ui_confirm("REBOOT")) return;
    shell_toast("REBOOTING", C_TITLE, 2000);
    delay(300);
    ESP.restart();
}

static void t_about(void) { shell_launch(APP_IDX_about); }
extern bool ota_wifi_active(void);
extern const char *ota_wifi_state(void);
static void v_otaw(char *o, size_t n) { snprintf(o, n, "%s", ota_wifi_state()); }
static void t_otaw(void)
{
    if (ota_wifi_active()) { rbmesh_console_line("otawifi off"); return; }
    if (!map_wifi_ssid()[0]) { shell_toast("SET WI-FI FIRST", C_TITLE, 2000); return; }
    rbmesh_console_line("otawifi 5");
}

static const ui_row_t k_device[] = {
    { "NODE ID", v_id, NULL },
    { "FIRMWARE", v_fw, NULL },
    { "FREE MEM", v_mem, NULL },
    { "UPTIME", v_up, NULL },
    { "WI-FI UPDATE", v_otaw, t_otaw },
    { "ABOUT", NULL, t_about },
    { "REBOOT", NULL, t_reboot },
};

/* ----------------------------------------------------------------- RESET */
static void t_nomode(void)
{
    if (!ui_confirm("STOP THE MODE")) return;
    Preferences p;
    p.begin("recon-blue", false);
    p.putString("mode", "");
    p.end();
    ESP.restart();
}
static void t_factory(void)
{
    if (!ui_confirm("ERASE ALL + FLEET KEY")) return;
    shell_toast("ERASING", C_RED, 2000);
    nvs_flash_deinit();
    nvs_flash_erase();
    delay(200);
    ESP.restart();
}
static void v_warn(char *o, size_t n) { snprintf(o, n, "KEYS MESH MODES"); }

static const ui_row_t k_reset[] = {
    { "STOP MODE", NULL, t_nomode },
    { "RESET ALL", v_warn, t_factory },
};

#define N(a) (int)(sizeof(a) / sizeof(a[0]))

/* ================================================================ the tree */
/* Each level a list; rows that open a submenu end in ">". A setting with a
 * console verb runs that verb (rbmesh_console_line), so the phone and the
 * screen stay in step. */

/* ------------------------------------------------------------------ CARD */
/* The Recon never joins Wi-Fi (map_tiles.cpp): on the radio it shares with Bluetooth
 * and the mesh, a join left the Bluetooth controller unable to send to the phone. The
 * map takes its tiles from the card, drone lookups come from the phone. */
static void v_wcard(char *o, size_t n) { snprintf(o, n, "%s", map_sd_state()); }

/* -------------------------------------------------------------------- GPS */
static void v_gsrc(char *o, size_t n)
{
    String s(gpsSrcName(gpsSrc()));
    s.toUpperCase();
    snprintf(o, n, "%s", s.c_str());
}
static void t_gsrc(void)
{
    GpsSrc g = gpsSrc();
    const char *next = !strcmp(gpsSrcName(g), "auto") ? "phone" : !strcmp(gpsSrcName(g), "phone") ? "onboard" : "auto";
    char line[24];
    snprintf(line, sizeof line, "gps src %s", next);
    rbmesh_console_line(line);
}
static void v_guse(char *o, size_t n)
{
    String s(gpsUseName(gpsUse()));
    s.toUpperCase();
    snprintf(o, n, "%s", s.c_str());
}
static void v_gfix(char *o, size_t n)
{
    double la, lo;
    float acc;
    if (gpsFix(la, lo, acc)) snprintf(o, n, "%.5f %.5f", la, lo);
    else snprintf(o, n, "NO FIX");
}
static void v_gacc(char *o, size_t n)
{
    double la, lo;
    float acc;
    if (gpsFix(la, lo, acc)) snprintf(o, n, "%.0f M", acc);
    else snprintf(o, n, "-");
}
/* The onboard receiver as its last line says (gps_core.h), whether or not its fix is in use: its
 * satellites, its best signal, and what it is doing. The satellites one number (the user,
 * 2026-12-10: "just a number", not used and heard): those in its fix, or while it searches the ones
 * it hears, so the number grows as it locks. */
static void v_gsats(char *o, size_t n)
{
    GpsLine l;
    bool taken = false;
    if (!gpsOnboardRx(l, &taken) || !l.present) snprintf(o, n, "-");
    else {
        snprintf(o, n, "%d", l.sats > 0 ? l.sats : l.trk > 0 ? l.trk : 0);
        ui_menu_value_color(taken ? C_GREEN : C_YELLOW);   /* lime: in the fix in use; amber: searching */
    }
}
static void v_gsig(char *o, size_t n)
{
    GpsLine l;
    if (!gpsOnboardRx(l) || !l.present || l.cn0 < 0) snprintf(o, n, "-");
    else if (l.cn0 == 0) snprintf(o, n, "NONE");
    else snprintf(o, n, "%d DBHZ", l.cn0);
}
static void v_gonb(char *o, size_t n)
{
    GpsLine l;
    bool taken = false;
    if (!gpsOnboardRx(l, &taken)) {           /* no line for 5 s: the C5 is away from its scanner */
        int img = coscan_c5_image();
        snprintf(o, n, "%s", img == COSCAN_IMG_VRX ? "C5 ON FPV" : img == COSCAN_IMG_SDR ? "C5 ON SDR"
                             : img == COSCAN_IMG_UNKNOWN ? "C5 STARTING" : "NOT HEARD");
    } else if (!l.present) snprintf(o, n, "NOT HEARD");
    else if (taken) {
        snprintf(o, n, "%s", l.dim == 3 ? "3D FIX" : l.dim == 2 ? "2D FIX" : "FIX");
        ui_menu_value_color(C_GREEN);
    } else {
        snprintf(o, n, "%s", l.fix ? "SETTLING" : "SEARCHING");
        ui_menu_value_color(C_YELLOW);
    }
}

static const ui_mrow_t k_gps[] = {
    { "SOURCE", v_gsrc, t_gsrc, NULL },
    { "IN USE", v_guse, NULL, NULL },
    { "POSITION", v_gfix, NULL, NULL },
    { "ACCURACY", v_gacc, NULL, NULL },
    { "ONBOARD GPS", v_gonb, NULL, NULL },
    { "SATELLITES", v_gsats, NULL, NULL },
    { "SIGNAL", v_gsig, NULL, NULL },
};
static const ui_menu_t k_mgps = { "GPS", k_gps, N(k_gps) };

/* ------------------------------------------------------------------- MAPS */
static void v_morder(char *o, size_t n) { snprintf(o, n, "THE CARD"); }

/* The map's layer (the phone app's layers) and its options (map_tiles.h);
 * each row runs the console verb, so the app and USB see the change. */
static void v_mlayer(char *o, size_t n) { snprintf(o, n, "%s", map_layer_name(map_layer())); }
template <int L> static void v_layerOn(char *o, size_t n) { snprintf(o, n, "%s", map_layer() == L ? "SHOWN" : ""); }
static bool d_layers(int i, ui_mrow_t *r)
{
    if (i >= MT_SHOWN) return false;               /* only the layers that load (map_tiles.h) */
    static const char *lab[MT_LAYERS];
    static char buf[MT_LAYERS][16];
    snprintf(buf[i], sizeof buf[i], "%s", map_layer_name(i));
    lab[i] = buf[i];
    r->label = lab[i];
    static void (*const on[])(char *, size_t) = { v_layerOn<0>, v_layerOn<1>, v_layerOn<2>, v_layerOn<3>, v_layerOn<4>, v_layerOn<5> };
    static_assert(sizeof on / sizeof on[0] == MT_LAYERS, "a value per layer");
    r->value = on[i];
    r->action = [] {
        char c[24];
        snprintf(c, sizeof c, "maplayer %d", ui_menu_index());
        rbmesh_console_line(c);
    };
    r->sub = NULL;
    return true;
}
static const ui_menu_t k_mlayers = { "MAP LAYER", NULL, 0, NULL, 0, d_layers };

static void optSet(int o, int v)
{
    char c[32];
    snprintf(c, sizeof c, "mapopt %s %d", map_opt_name(o), v);
    rbmesh_console_line(c);
}
static void optToggle(int o) { optSet(o, map_opt(o) ? 0 : 1); }
static void onOff(char *o, size_t n, int opt) { snprintf(o, n, "%s", map_opt(opt) ? "ON" : "OFF"); }
static void v_obright(char *o, size_t n)
{
    static const char *const b[] = { "AS IS", "+1", "+2", "+3", "+4" };
    snprintf(o, n, "%s", b[map_opt(MO_BRIGHT)]);
}
static void v_owd(char *o, size_t n)
{
    static const char *const w[] = { "OFF", "ALL", "WI-FI", "BLE", "ZIGBEE" };
    snprintf(o, n, "%s", w[map_opt(MO_WD)]);
}
static const ui_mrow_t k_mopts[] = {
    { "LAYER", v_mlayer, NULL, &k_mlayers },
    { "SAT BRIGHTNESS", v_obright, [] { optSet(MO_BRIGHT, (map_opt(MO_BRIGHT) + 1) % 5); }, NULL },
    { "FOLLOW ME", [](char *o, size_t n) { onOff(o, n, MO_FOLLOW); }, [] { optToggle(MO_FOLLOW); }, NULL },
    { "WARDRIVE", v_owd, [] { optSet(MO_WD, (map_opt(MO_WD) + 1) % 5); }, NULL },
    { "OPEN WI-FI ONLY", [](char *o, size_t n) { onOff(o, n, MO_OPEN); }, [] { optToggle(MO_OPEN); }, NULL },
    { "DRONES", [](char *o, size_t n) { onOff(o, n, MO_DRONES); }, [] { optToggle(MO_DRONES); }, NULL },
    { "DRONE TRAILS", [](char *o, size_t n) { onOff(o, n, MO_TRACKS); }, [] { optToggle(MO_TRACKS); }, NULL },
    { "PILOTS", [](char *o, size_t n) { onOff(o, n, MO_PILOTS); }, [] { optToggle(MO_PILOTS); }, NULL },
    { "NODES", [](char *o, size_t n) { onOff(o, n, MO_NODES); }, [] { optToggle(MO_NODES); }, NULL },
    { "LABELS", [](char *o, size_t n) { onOff(o, n, MO_LABELS); }, [] { optToggle(MO_LABELS); }, NULL },
    { "GPS ACCURACY", [](char *o, size_t n) { onOff(o, n, MO_ACC); }, [] { optToggle(MO_ACC); }, NULL },
    { "SCALE BAR", [](char *o, size_t n) { onOff(o, n, MO_SCALE); }, [] { optToggle(MO_SCALE); }, NULL },
    { "OPEN THE MAP", NULL, [] { dash_open(DV_MAP); }, NULL },
};
static const ui_menu_t k_mmapopt = { "MAP OPTIONS", k_mopts, N(k_mopts) };

static const ui_mrow_t k_maps[] = {
    { "MAP OPTIONS", NULL, NULL, &k_mmapopt },
    { "LAYER", v_mlayer, NULL, &k_mlayers },
    { "CARD", v_wcard, NULL, NULL },
    { "TILES FROM", v_morder, NULL, NULL },
    { "FORMAT CARD", NULL, NULL, &k_msdfmt },
};
static const ui_menu_t k_mmaps = { "MAPS", k_maps, N(k_maps) };

/* -------------------------------------------------------------- REMOTE ID */
static void v_faa(char *o, size_t n) { snprintf(o, n, "%s", faa_auto() ? "AUTO" : "OFF"); }
static void t_faa(void) { rbmesh_console_line(faa_auto() ? "faa auto 0" : "faa auto 1"); }
static void v_ffound(char *o, size_t n) { snprintf(o, n, "%d", faa_count(FAA_FOUND)); }
static void v_fmiss(char *o, size_t n) { snprintf(o, n, "%d", faa_count(FAA_MISSING)); }
static void v_fwait(char *o, size_t n)
{
    int w = faa_count(FAA_WAIT);
    snprintf(o, n, "%d%s", w, w && !rb_ble_phones() ? " NEEDS THE PHONE" : "");
}
static void v_ffail(char *o, size_t n) { snprintf(o, n, "%d", faa_count(FAA_FAIL)); }
static const ui_mrow_t k_rid[] = {
    { "FAA LOOKUP", v_faa, t_faa, NULL },
    { "FOUND", v_ffound, NULL, NULL },
    { "NOT LISTED", v_fmiss, NULL, NULL },
    { "WAITING", v_fwait, NULL, NULL },
    { "FAILED", v_ffail, NULL, NULL },
};
static const ui_menu_t k_mrid = { "REMOTE ID", k_rid, N(k_rid) };

/* ------------------------------------------------------------------- LOGS */
/* The card log (sd_log.h): on or off, what goes in, this session's files and the card.
 * Each switch runs the `log` verb, so the phone sees it change. Values come from memory:
 * the menu asks for them twice a second. */
static void v_lcard(char *o, size_t n) { sdlog_ui_state(o, n); }
static void t_lcard(void) { rbmesh_console_line(sdlog_on() ? "log off" : "log on"); }
static void v_lkinds(char *o, size_t n) { sdlog_ui_kinds(o, n); }
template <int K> static void v_lkind(char *o, size_t n) { sdlog_ui_kind(K, o, n); }
static bool d_lkinds(int i, ui_mrow_t *r)
{
    if (i < 0 || i >= LK_N) return false;
    static void (*const v[])(char *, size_t) = { v_lkind<0>, v_lkind<1>, v_lkind<2>, v_lkind<3>,
                                                 v_lkind<4>, v_lkind<5>, v_lkind<6>, v_lkind<7> };
    static_assert(sizeof v / sizeof v[0] == LK_N, "a value per kind");
    r->label = sdlog_kind_label(i);
    r->value = v[i];
    r->action = [] {
        int k = ui_menu_index();
        char c[32];
        snprintf(c, sizeof c, "log %s %s", sdlog_kind_name(k), sdlog_kind_on(k) ? "off" : "on");
        rbmesh_console_line(c);
    };
    r->sub = NULL;
    return true;
}
static const ui_menu_t k_mlkinds = { "WHAT TO LOG", NULL, 0, NULL, 0, d_lkinds };

template <int I> static void v_lfile(char *o, size_t n) { sdlog_ui_file_value(sdlog_ui_file(I), o, n); }
static bool d_lfiles(int i, ui_mrow_t *r)
{
    static void (*const v[])(char *, size_t) = { v_lfile<0>, v_lfile<1>, v_lfile<2>, v_lfile<3>, v_lfile<4>, v_lfile<5>,
                                                 v_lfile<6>, v_lfile<7>, v_lfile<8>, v_lfile<9>, v_lfile<10> };
    int f = i >= 0 && i < (int)(sizeof v / sizeof v[0]) ? sdlog_ui_file(i) : -1;
    if (f < 0) return false;
    r->label = sdlog_ui_file_label(f);
    r->value = v[i];
    r->action = NULL;
    r->sub = NULL;
    return true;
}
static const ui_menu_t k_mlfiles = { "SESSION", NULL, 0, NULL, 0, d_lfiles, NULL, "NOTHING WRITTEN YET" };

static void t_leject(void) { rbmesh_console_line("log eject"); }
static void t_lmount(void) { rbmesh_console_line("log mount"); }
static void t_lnew(void)
{
    if (!ui_confirm("NEW SESSION")) return;
    rbmesh_console_line("log new");
}
static const ui_mrow_t k_lcardRows[] = {
    { "STATE", v_lcard, NULL, NULL },
    { "FREE SPACE", sdlog_ui_space, NULL, NULL },
    { "WRITTEN", sdlog_ui_written, NULL, NULL },
    { "WAITING", sdlog_ui_waiting, NULL, NULL },
    { "DROPPED", sdlog_ui_dropped, NULL, NULL },
    { "EJECT CARD", NULL, t_leject, NULL },
    { "MOUNT CARD", NULL, t_lmount, NULL },
    { "NEW SESSION", NULL, t_lnew, NULL },
    { "FORMAT CARD", NULL, NULL, &k_msdfmt },
};
static const ui_menu_t k_mlcard = { "CARD", k_lcardRows, sizeof k_lcardRows / sizeof k_lcardRows[0], NULL, 0, NULL, NULL, NULL, 8 };

static void v_lalerts(char *o, size_t n) { snprintf(o, n, "%lu TODAY", (unsigned long)dash_dets_24h()); }
static void v_ldevs(char *o, size_t n)
{
    DashDev *d[DASH_DEVS];
    snprintf(o, n, "%d LIVE", dash_devs(d, true));
}
static void v_ldrones(char *o, size_t n) { snprintf(o, n, "%d UP", dash_drones_live()); }
static void t_lalerts(void) { dash_open(DV_ALERTS); }
static void t_ldevs(void) { dash_open(DV_DEVICES); }
static void t_ldrones(void) { dash_open(DV_DRONES); }
static void t_lstats(void) { dash_open(DV_OVERVIEW); }

static const ui_mrow_t k_logs[] = {
    { "CARD LOG", v_lcard, t_lcard, NULL },
    { "WHAT TO LOG", v_lkinds, NULL, &k_mlkinds },
    { "SESSION", sdlog_ui_session, NULL, &k_mlfiles },
    { "CARD", sdlog_ui_space, NULL, &k_mlcard },
    { "ALERTS", v_lalerts, t_lalerts, NULL },
    { "DEVICES", v_ldevs, t_ldevs, NULL },
    { "DRONES", v_ldrones, t_ldrones, NULL },
    { "STATS", NULL, t_lstats, NULL },
};
static const ui_menu_t k_mlogs = { "LOGS", k_logs, N(k_logs), NULL, 0, NULL, NULL, NULL, 8 };

/* ------------------------------------------------------------------- MESH */
extern void (*mesh_redraw_hook)(void);
void mesh_settings_load(void);
const ui_row_t *mesh_settings_rows(int which, int *n);
static ui_menu_t s_mstatus = { "STATUS" }, s_mlink = { "LINK" }, s_msetup = { "SETUP" }, s_msec = { "KEY AND NAME" },
                 s_mfleet = { "FLEET" };
static void mesh_open(void)
{
    mesh_settings_load();
    ui_menu_t *m[5] = { &s_mstatus, &s_mlink, &s_msetup, &s_msec, &s_mfleet };
    for (int i = 0; i < 5; ++i) m[i]->flat = mesh_settings_rows(i, &m[i]->nflat);
}
static void v_mstate(char *o, size_t n)
{
    snprintf(o, n, "%s CH %u", rbmesh_enabled() ? (rbmesh_home() ? "HOME" : "REMOTE") : "OFF", rbmesh_channel());
}
static void v_mkey(char *o, size_t n) { snprintf(o, n, "%s", rbmesh_key_set() ? "SET" : "NO KEY"); }
static const ui_mrow_t k_mesh[] = {
    { "STATUS", v_mstate, NULL, &s_mstatus },
    { "SETUP", NULL, NULL, &s_msetup },
    { "KEY AND NAME", v_mkey, NULL, &s_msec },
    { "LINK", NULL, NULL, &s_mlink },
    { "FLEET", NULL, NULL, &s_mfleet },
};
static const ui_menu_t k_mmesh = { "MESH", k_mesh, N(k_mesh), NULL, 0, NULL, mesh_open };

/* --------------------------------------------------------- the old pages */
static const ui_menu_t k_mdisplay = { "DISPLAY", NULL, 0, k_display, N(k_display) };
static const ui_menu_t k_mblue = { "MODES", NULL, 0, k_blue, N(k_blue) };
static const ui_menu_t k_mphone = { "PHONE", NULL, 0, k_phone, N(k_phone) };
static const ui_menu_t k_mdevice = { "DEVICE", NULL, 0, k_device, N(k_device) };
static const ui_menu_t k_mreset = { "RESET", NULL, 0, k_reset, N(k_reset) };

static void v_rgps(char *o, size_t n) { v_guse(o, n); }
static void v_rmesh(char *o, size_t n)
{
    String s(rbmesh_state_word());
    s.toUpperCase();
    snprintf(o, n, "%s", s.c_str());
}
static void v_rphone(char *o, size_t n) { int p = rb_ble_phones(); snprintf(o, n, "%s", p ? "LINKED" : rb_ble_enabled() ? "ON" : "OFF"); }

/* --------------------------------------------------------------------- MCP */
/* The Recon as an MCP server (rb_mcp.h): an AI reads it and drives it over USB or the phone's
 * Bluetooth console. Both switches run the `mcp` verb, so the phone app sees them change. */
/* CAR MODE, through its console verb: the app on a car's radio goes by it (car_mode.h) */
static void v_car(char *o, size_t n) { snprintf(o, n, "%s", car_mode() ? "ON" : "OFF"); }
static void t_car(void) { rbmesh_console_line(car_mode() ? "carmode off" : "carmode on"); }
static void v_mcpOn(char *o, size_t n) { snprintf(o, n, "%s", rb_mcp_on() ? "ON" : "OFF"); }
static void t_mcpOn(void)
{
    if (rb_mcp_on()) { rbmesh_console_line("mcp off"); return; }
    if (!ui_confirm("DATA GOES TO YOUR AI")) return;   /* a cloud or enterprise AI keeps it: MCP.md */
    rbmesh_console_line("mcp on");
}
static void v_mcpDanger(char *o, size_t n) { snprintf(o, n, "%s", rb_mcp_danger() ? "ALLOWED" : "BLOCKED"); }
static void t_mcpDanger(void)
{
    if (rb_mcp_danger()) { rbmesh_console_line("mcp danger off"); return; }
    if (!ui_confirm("LET MCP WIPE + FLASH")) return;   /* wipe, firmware, the mesh key, forgetting phones */
    rbmesh_console_line("mcp danger on");
}
static void v_mcpLoc(char *o, size_t n) { snprintf(o, n, "%s", rb_mcp_loc() ? "SHARED" : "OFF"); }
static void t_mcpLoc(void)
{
    if (rb_mcp_loc()) { rbmesh_console_line("mcp loc off"); return; }
    if (!ui_confirm("SHARE LOCATION OVER MCP")) return;
    rbmesh_console_line("mcp loc on");
}
static void v_mcpOver(char *o, size_t n) { snprintf(o, n, "USB + BLUETOOTH"); }
/* The other grants (mcp_grants.h), the phone app's: what MCP may read and change. Each runs
 * `mcp grant`, so the phone app sees it change; CONTROL asks first, as the app does. */
#define MCP_GRANT_ROW(fn, g, key)                                                                          \
    static void v_mg_##fn(char *o, size_t n) { snprintf(o, n, "%s", (rb_mcp_grants() & MCPG_BIT(g)) ? "ON" : "OFF"); } \
    static void t_mg_##fn(void) { rbmesh_console_line((rb_mcp_grants() & MCPG_BIT(g)) ? "mcp grant " key " off" : "mcp grant " key " on"); }
MCP_GRANT_ROW(devices, MCPG_DEVICES, "devices")
MCP_GRANT_ROW(drones, MCPG_DRONES, "drones")
MCP_GRANT_ROW(wardrive, MCPG_WARDRIVE, "wardrive")
MCP_GRANT_ROW(sensors, MCPG_SENSORS, "sensors")
MCP_GRANT_ROW(mesh, MCPG_MESH, "mesh")
MCP_GRANT_ROW(files, MCPG_FILES, "files")
static void v_mg_control(char *o, size_t n) { snprintf(o, n, "%s", (rb_mcp_grants() & MCPG_BIT(MCPG_CONTROL)) ? "ON" : "OFF"); }
static void t_mg_control(void)
{
    if (rb_mcp_grants() & MCPG_BIT(MCPG_CONTROL)) { rbmesh_console_line("mcp grant control off"); return; }
    if (!ui_confirm("LET MCP CHANGE THINGS")) return;   /* modes, the wardriver, screens, theme, identify */
    rbmesh_console_line("mcp grant control on");
}
static const ui_mrow_t k_mcp[] = {
    { "MCP", v_mcpOn, t_mcpOn, NULL },
    { "DEVICES", v_mg_devices, t_mg_devices, NULL },
    { "DRONES", v_mg_drones, t_mg_drones, NULL },
    { "WARDRIVE", v_mg_wardrive, t_mg_wardrive, NULL },
    { "SENSORS", v_mg_sensors, t_mg_sensors, NULL },
    { "LOCATION", v_mcpLoc, t_mcpLoc, NULL },
    { "MESH", v_mg_mesh, t_mg_mesh, NULL },
    { "CAPTURES", v_mg_files, t_mg_files, NULL },
    { "CONTROL", v_mg_control, t_mg_control, NULL },
    { "WIPE + FLASH", v_mcpDanger, t_mcpDanger, NULL },   /* the irreversible commands: wipe, firmware, key, phones */
    { "OVER", v_mcpOver, NULL, NULL },
};
static const ui_menu_t k_mmcp = { "MCP", k_mcp, N(k_mcp) };

/* CODE: three keys and nothing else (app_offensive.cpp); a swipe right comes back here. */
static void t_code(void) { code_pad_open(); }

/* Eight a screen (4 x 2), so every label here is a short word or two; a value is a word or two
 * that fits a 75 px button at size 2 (PHONE says LINKED, MODES none: FOXHUNTER is too wide). */
static const ui_mrow_t k_root[] = {
    { "BUZZER", v_buzzer, t_buzzer, NULL },
    { "VIBRATE", v_vib, t_vib, NULL },
    { "LED", v_lights, t_lights, NULL },
    { "BRIGHT", v_bright, t_bright, NULL },
    { "SAVER", v_bsave, t_bsave, NULL },
    { "GPS", v_rgps, NULL, &k_mgps },
    { "LOGS", v_lcard, NULL, &k_mlogs },
    { "REMOTE ID", v_faa, NULL, &k_mrid },
    { "MAPS", v_wcard, NULL, &k_mmaps },
    { "MESH", v_rmesh, NULL, &k_mmesh },
    { "PHONE", v_rphone, NULL, &k_mphone },
    { "CAR MODE", v_car, t_car, NULL },    /* the phone app on a car's radio (car_mode.cpp) */
#if RB_APP_STICK
    { "CAR APP", NULL, NULL, &k_mcar },    /* ... given to it, off the card (app_stick.cpp) */
#endif
    { "MCP", v_mcpOn, NULL, &k_mmcp },
    { "DISPLAY", NULL, NULL, &k_mdisplay },
    { "MODES", NULL, NULL, &k_mblue },
    { "DEVICE", NULL, NULL, &k_mdevice },
    { "RESET", NULL, NULL, &k_mreset },
    { "ABOUT", NULL, t_about, NULL },
    { "CODE", NULL, t_code, NULL },
    { "CLOCK", city_value, NULL, &cityMenu },
};
static const ui_menu_t k_mroot = { "SETTINGS", k_root, N(k_root), NULL, 0, NULL, NULL, NULL, 8 };

static void settings_redraw(void) { ui_menu_draw(); }
static bool s_backToMap;                   /* opened from the map (OPT, FORMAT CARD): back returns there */
static void settings_enter(void)
{
    if (ui_theme_redrawing()) {            /* a new theme: this page again, in its colours */
        if (code_pad_active()) code_pad_draw();
        else ui_menu_draw();
        return;
    }
    code_pad_close();
    s_backToMap = false;
    mesh_redraw_hook = settings_redraw;
    ui_menu_open(&k_mroot);
}
static void settings_exit(void)
{
    ui_kb_abort();
    code_pad_close();
    mesh_redraw_hook = NULL;
}
static void settings_tick(void)
{
    if (code_pad_active()) code_pad_tick();
    else if (!ui_kb_active()) ui_menu_tick();
}
static bool settings_touch(touch_event_t ev, int x, int y)
{
    if (code_pad_active()) {               /* CODE: its keys; a swipe right back to the list, as from a submenu */
        if (ev != TOUCH_SWIPE_RIGHT) return code_pad_touch(ev, x, y);
        code_pad_close();
        shell_beep(900, 20);
        ui_menu_draw();
        return true;
    }
    if (ui_kb_active()) return ui_kb_touch(ev, x, y);
    if (s_backToMap && ui_menu_depth() == 1 &&
        ((ev == TOUCH_SWIPE_RIGHT && ui_menu_page() == 0) || (ev == TOUCH_TAP && y < UI_HDR_H))) {
        shell_beep(900, 20);
        dash_open(DV_MAP);
        return true;
    }
    return ui_menu_touch(ev, x, y);
}
static bool settings_button(int btn, bool long_press)
{
    (void)long_press;
    if (ui_kb_active() || code_pad_active()) return true;   /* CODE's keys are touch only */
    return ui_menu_button(btn);
}

/* SETTINGS > MESH, from the MESH tile's SETTINGS row */
void settings_open_mesh(void)
{
    shell_launch(APP_IDX_settings);
    ui_menu_push(&k_mmesh);
}

/* MAP OPTIONS, from the map's OPT block; back goes to the map */
void settings_open_map(void)
{
    shell_launch(APP_IDX_settings);
    ui_menu_push(&k_mmapopt);
    s_backToMap = true;
}

/* FORMAT CARD, from the map's own button when the card in the slot is not FAT32; back goes to the map */
void settings_open_card(void)
{
    shell_launch(APP_IDX_settings);
    ui_menu_push(&k_msdfmt);
    s_backToMap = true;
}

/* Back one level: CODE's pad to the list it came from, MAP OPTIONS to the map (it came from there), a
 * submenu to its menu; the root is SETTINGS' top. */
static bool settings_back(void)
{
    if (code_pad_active()) {
        code_pad_close();
        ui_menu_draw();
        return true;
    }
    if (s_backToMap && ui_menu_depth() == 1) {
        dash_open(DV_MAP);
        return true;
    }
    if (ui_menu_depth() == 0) return false;
    ui_menu_back();
    return true;
}

const App k_app_settings = { "SETTINGS", settings_enter, settings_exit, settings_tick, settings_touch, settings_button,
                             false, false, NULL, settings_back };

#include "glass_cards.h"
#include "c5_coscan.h"
#include "sensors.h"
extern const ui_menu_t *glass_menu(bool pinned);
extern bool glass_fleet_text(char *,char *,size_t,uint32_t &);
int glass_settings_page(bool pinned) {
    const ui_menu_t *page=glass_menu(pinned);
    return page==&k_mgps ? 4 : page==&k_mdevice ? 5 : 0;
}
void glass_status_card(mono_t &m,int mode) {
    char title[32]={},value[32]={},sub[32]={};
    if (mode==4) {
        GpsLine rx={};
        bool has=gpsOnboardRx(rx) && rx.present;
        double lat,lon;
        float acc,mps,course;
        GpsUse use=GPS_USE_NONE;
        bool fix=gpsFix(lat,lon,acc,&use);
        if (use==GPS_USE_PHONE) strcpy(title,"GPS PHONE");
        else if (has && rx.sats>=0) snprintf(title,sizeof title,"GPS  %d SAT",rx.sats);
        else strcpy(title,"GPS  SAT --");
        if (fix && gpsMotion(mps,course) && mps>=0) {
            snprintf(value,sizeof value,"%.0f KM/H",3.6f*mps);
            if (course>=0) snprintf(sub,sizeof sub,"COURSE %03d DEG",(int)lroundf(course)%360);
            else strcpy(sub,"COURSE --");
        } else {
            strcpy(value,fix?"FIX":"NO FIX");
            if (fix && acc>=0) snprintf(sub,sizeof sub,"ACCURACY %.0f M",acc);
            else strcpy(sub,"SPEED --");
        }
    } else if (mode==5) {
        int mv,pct;
        const batt_t *b=coscan_batt();
        strcpy(title,"BATTERY");
        if (coscan_battery(&mv,&pct)) {
            snprintf(value,sizeof value,"%d%%",pct);
            snprintf(sub,sizeof sub,"%.2fV %s",mv/1000.0f,b->state==BATT_FULL?"FULL":b->state==BATT_CHARGING?"CHARGING":"ON CELL");
        } else {
            strcpy(value,b->state==BATT_NO_CELL?"USB":"--");
            strcpy(sub,"NO CELL READING");
        }
    } else {
        char from[7]={},raw[181]={},text[181]={};
        uint32_t at=0;
        if (!glass_fleet_text(from,raw,sizeof raw,at)) {
            glass_card(m,"FLEET MESSAGES","QUIET","NO TEXT YET");
            return;
        }
        sensors_ascii(raw,text,sizeof text);
        for (char *p=text;*p;++p) if (*p<' ' || *p=='|') *p=' ';
        snprintf(title,sizeof title,"FLEET %s",from);
        static uint32_t last,started;
        if (at!=last) {last=at;started=millis();}
        glass_card(m,title,text,"MESH CHAT",millis()-started);
        return;
    }
    glass_card(m,title,value,sub);
}
