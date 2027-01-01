/**
 * hl_shell.cpp - the shell with no screen: the OUI-SPY build (BOARD_OUISPY_XIAO, the bare XIAO
 * ESP32-S3 on the OUI SPY board; ouispy/platformio.ini). Built there only, in place of shell.cpp
 * and the Recon's apps (lib/recon_shell/headless.py leaves those out).
 *
 * What the services ask of the shell, without a screen or a C5:
 *  - the buzzer: shell.cpp's tunes, on the OUI SPY's GPIO3 (the Recon's is GPIO40);
 *  - the screen (toasts, redraws, the SPI bus the LCD shares with the card): nothing to do;
 *  - the C5's link (FPV, ESP-SDR, the second scanner, C5 updates): there is none, and the
 *    verbs that need it say so;
 *  - the modes (app_blue.cpp's service half): started, stopped and switched live as on the
 *    Recon (`blue <id>`, the app), the choice kept in NVS "recon-blue". Unlike the Recon, which
 *    starts nothing at power-up (its screen does), the saved mode runs again at power-up: a
 *    board with no screen would otherwise do nothing until a phone linked. Not after a crash, a
 *    watchdog or a brownout: a mode that crashes on start would loop.
 * And its loop (shell_run with no link, no input and no screen): the buzzer, the crash
 * record's heartbeat and the background service every pass, 5 ms apart as the Recon's.
 */
#ifdef BOARD_OUISPY_XIAO

#include <Arduino.h>
#include <Preferences.h>
#include <driver/ledc.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <soc/gpio_struct.h>
#include <soc/ledc_periph.h>
#include <stdlib.h>

#include "ouispy_exp.h"
#if !OUISPY_EXP_PRUNE_SERVICES
#include "fox_probe.h"
#include "fox_track.h"
#endif
#include "mode_ctl.h"
#include "mode_iface.h"
#include "rb_ble.h"
#if !OUISPY_EXP_PRUNE_SERVICES
#include "rb_capture.h"
#endif
#include "rb_crash.h"
#include "rb_dash.h"
#include "rb_buzz.h"
#include "rb_led.h"    /* the LED switch: the board's LED */
#include "mesh_ota.h"
#include "rb_mesh.h"
#include "rb_scan.h"
#include "shell.h"
#if !OUISPY_EXP_PRUNE_SERVICES
#include "skey_link.h"
#endif

void hl_sniff_tick(void);     /* hl_sniff.cpp: the board's own 2.4 GHz Wi-Fi for the wardriver and the capture */
void hl_sniff_status(void);   /* `wifisniff` */

#define HL_BUZZER_PIN 3          /* the OUI SPY's buzzer (D2) */
#define HL_BUZZER_CH  0
static_assert(HL_BUZZER_PIN == RB_BUZZ_PIN && HL_BUZZER_CH == RB_BUZZ_CH, "the gate's pin and channel are this board's");
#define RB_NVS        "recon-blue"

/* ------------------------------------------------------------- buzzer */
/* As shell.cpp: a sequence of notes played from the loop, 0 Hz a rest, {0,0} the end. */
typedef struct { uint16_t hz, ms; } hl_beep_t;
static const hl_beep_t *s_notes;
static int s_note;
static uint32_t s_note_end;

static void buzzer_init(void)
{
    ledcSetup(HL_BUZZER_CH, 2000, 10);
    ledcAttachPin(HL_BUZZER_PIN, HL_BUZZER_CH);
    ledcWrite(HL_BUZZER_CH, 0);
    rb_buzz_load();   /* the BUZZER switch as saved, before any sound */
    rb_led_load();    /* the LED switch as saved, before any light (rb_led.h) */
}

/* Every note through the board's BUZZER gate (lib/oui_mesh/src/rb_buzz.h, as shell.cpp): nothing while it
 * is muted, at once, a tune or a run half played included. At full volume (half on); 0 Hz silent. The pin
 * is put back on the channel if a mode let go of it (as it stops: mode_manager.cpp releaseRadios). */
static void buzzer_tone(uint16_t hz)
{
    rb_buzz_note(hz, 512);
}

/* A run of tones (shell_tones, shell.h: the sound key's frames) on an esp_timer of its own, each step at
 * its own time from the run's start: the loop's 5 ms passes (and a mode's longer ones) would draw 20 ms
 * symbols out. While it plays the loop's notes keep off the buzzer.
 *
 * A new pitch changes only the timer's divider (rb_buzz_note): setting the timer up afresh cuts the wave
 * short at every symbol, a rasp across the band the taker listens to (shell.cpp buzzer_tone). Afresh only
 * at the start, or when a mode beeping meanwhile set the channel up its own way; the pin back on the
 * channel at any step a mode let go of it (its release). */
#define TONES_MAX 96
static struct {
    uint16_t hz[TONES_MAX];
    int n;
    int64_t t0;
    uint32_t step_us;
} s_run;
static volatile bool s_runOn, s_runCut;
static esp_timer_handle_t s_runTimer;

/* A run holds the buzzer till its timer ends it, as its last step is due. One that outlived its own
 * length (its timer lost: never seen, but every beep after it would be dropped) is over. */
static bool run_holds(void)
{
    if (!__atomic_load_n(&s_runOn, __ATOMIC_ACQUIRE)) return false;   /* (s_run as shell_tones set it) */
    if (esp_timer_get_time() < s_run.t0 + (int64_t)s_run.n * s_run.step_us + 200000) return true;
    s_runOn = false;
    return false;
}

static void run_step(void *)
{
    int64_t now = esp_timer_get_time();
    int i = now < s_run.t0 ? 0 : (int)((now - s_run.t0) / s_run.step_us);
    if (i >= s_run.n || s_runCut) {
        buzzer_tone(0);
        s_runOn = false;
        return;
    }
    buzzer_tone(s_run.hz[i]);
    int64_t next = s_run.t0 + (int64_t)(i + 1) * s_run.step_us - now;
    esp_timer_start_once(s_runTimer, next < 50 ? 50 : (uint64_t)next);
}

bool shell_tones(const uint16_t *hz, int n, uint16_t step_ms)
{
    if (run_holds() || n <= 0 || n > TONES_MAX || !step_ms) return false;
    if (!s_runTimer) {
        esp_timer_create_args_t a = {};
        a.callback = run_step;
        a.name = "tones";
        if (esp_timer_create(&a, &s_runTimer) != ESP_OK) return false;
    }
    memcpy(s_run.hz, hz, (size_t)n * sizeof hz[0]);
    s_run.n = n;
    s_run.step_us = (uint32_t)step_ms * 1000u;
    s_notes = NULL;                               /* a tune playing gives way */
    s_run.t0 = esp_timer_get_time() + 1000;
    s_runCut = false;
    __atomic_store_n(&s_runOn, true, __ATOMIC_RELEASE);   /* after s_run: run_holds reads it from any task */
    esp_timer_stop(s_runTimer);
    esp_timer_start_once(s_runTimer, 1000);
    return true;
}

bool shell_tones_busy(void) { return run_holds(); }

void shell_tones_stop(void)
{
    if (!s_runOn || !s_runTimer) return;
    s_runCut = true;
    esp_timer_stop(s_runTimer);
    esp_timer_start_once(s_runTimer, 50);         /* its task ends it: a moment's wait */
    for (int i = 0; i < 50 && s_runOn; ++i) delayMicroseconds(100);
}

static void buzzer_play(const hl_beep_t *notes)
{
    if (run_holds()) return;   /* a run holds the buzzer: a tune meanwhile is dropped */
    s_notes = notes;       /* (each note takes the pin back: buzzer_tone) */
    s_note = 0;
    buzzer_tone(notes[0].hz);
    s_note_end = millis() + notes[0].ms;
}

static void buzzer_update(uint32_t now)
{
    if (run_holds() || !s_notes || (int32_t)(now - s_note_end) < 0) return;
    const hl_beep_t *n = &s_notes[++s_note];
    if (n->ms == 0) {
        s_notes = NULL;
        buzzer_tone(0);
    } else {
        buzzer_tone(n->hz);
        s_note_end = now + n->ms;
    }
}

/* A fleet key given by sound (skey_link.cpp): the Recon's four rising notes (shell.cpp). */
void shell_chime_key(void)
{
    static const hl_beep_t k_key[] = {
        { 1568, 120 }, { 0, 20 }, { 2093, 120 }, { 0, 20 }, { 2637, 120 }, { 0, 20 }, { 3136, 260 }, { 0, 0 },
    };
    buzzer_play(k_key);
}

void shell_chirp_lock(void)
{
    static const hl_beep_t k_lock[] = { { 1400, 70 }, { 0, 20 }, { 2100, 90 }, { 0, 0 } };
    buzzer_play(k_lock);
}

void shell_beep(uint16_t hz, uint16_t ms)
{
    static hl_beep_t one[2];
    one[0].hz = hz;
    one[0].ms = ms;
    one[1].hz = 0;
    one[1].ms = 0;
    buzzer_play(one);
}

/* The detection sounds (shell.h), as the Recon's: caught, still there, lost. */
void shell_sound_arrive(bool threat)
{
    static const hl_beep_t k_arrive[] = { { 1047, 55 }, { 0, 25 }, { 1319, 55 }, { 0, 25 }, { 1568, 55 }, { 0, 25 }, { 2093, 80 }, { 0, 0 } };
    static const hl_beep_t k_threat[] = { { 1047, 55 }, { 0, 25 }, { 1319, 55 }, { 0, 25 }, { 1568, 55 }, { 0, 25 }, { 2093, 55 }, { 0, 25 }, { 2637, 90 }, { 0, 0 } };
    buzzer_play(threat ? k_threat : k_arrive);
}
void shell_sound_beat(void)
{
    static const hl_beep_t k_beat[] = { { 2093, 50 }, { 0, 40 }, { 1568, 95 }, { 0, 0 } };
    buzzer_play(k_beat);
}
void shell_sound_lost(void)
{
    static const hl_beep_t k_lost[] = { { 2093, 140 }, { 0, 70 }, { 1047, 260 }, { 0, 0 } };
    buzzer_play(k_lost);
}

#if OUISPY_EXP_CUSTOM_ALERT_TONES
/* Play a tone from the generated alert catalog or a bounded note sequence (scaled by rb_buzz_vol()). */
static hl_beep_t s_dynNotes[RB_SEQ_MAX_NOTES + 1];

static bool buzzer_play_notes(const RbNote *notes, uint8_t count)
{
    if (!notes || count == 0) return false;
    if (count > RB_SEQ_MAX_NOTES) count = RB_SEQ_MAX_NOTES;
    for (uint8_t i = 0; i < count; ++i) {
        s_dynNotes[i].hz = notes[i].hz;
        s_dynNotes[i].ms = notes[i].ms;
    }
    s_dynNotes[count].hz = 0;
    s_dynNotes[count].ms = 0;
    buzzer_play(s_dynNotes);
    return true;
}

bool shell_sound_seq(const RbNote *notes, uint8_t count)
{
    if (!notes || count == 0 || count > RB_SEQ_MAX_NOTES) return false;
    return buzzer_play_notes(notes, count);
}

void shell_sound_tone(uint8_t toneIdx)
{
    const RbToneDef *t = rb_buzz_tone_def(toneIdx);
    if (!t || t->note_count == 0) return;
    buzzer_play_notes(t->notes, t->note_count);
}

void shell_sound_cat(uint8_t cat)
{
    shell_sound_tone(rb_buzz_cat_tone(cat));
}
#else
/* Distinct hardware piezo alert melodies per detection category (scaled by rb_buzz_vol()). */
void shell_sound_cat(uint8_t cat)
{
    static const hl_beep_t k_flock[]   = { { 1400, 65 }, { 0, 25 }, { 2350, 85 }, { 0, 45 }, { 1400, 65 }, { 0, 25 }, { 2350, 100 }, { 0, 0 } };
    static const hl_beep_t k_police[]  = { { 2150, 75 }, { 0, 25 }, { 1500, 85 }, { 0, 35 }, { 2150, 75 }, { 0, 25 }, { 1500, 95 }, { 0, 0 } };
    static const hl_beep_t k_glasses[] = { { 2400, 45 }, { 0, 30 }, { 2650, 45 }, { 0, 30 }, { 2900, 55 }, { 0, 0 } };
    static const hl_beep_t k_tracker[] = { { 1050, 75 }, { 0, 45 }, { 1050, 95 }, { 0, 0 } };
    static const hl_beep_t k_drone[]   = { { 2200, 60 }, { 0, 25 }, { 1750, 60 }, { 0, 25 }, { 1300, 90 }, { 0, 0 } };
    static const hl_beep_t k_follow[]  = { { 1200, 65 }, { 0, 25 }, { 1600, 65 }, { 0, 25 }, { 2000, 65 }, { 0, 25 }, { 2550, 120 }, { 0, 0 } };
    static const hl_beep_t k_hit[]     = { { 1650, 80 }, { 0, 0 } };
    switch (cat) {
    case RB_CAT_FLOCK:   buzzer_play(k_flock);   break;
    case RB_CAT_POLICE:  buzzer_play(k_police);  break;
    case RB_CAT_GLASSES: buzzer_play(k_glasses); break;
    case RB_CAT_TRACKER: buzzer_play(k_tracker); break;
    case RB_CAT_DRONE:   buzzer_play(k_drone);   break;
    case RB_CAT_FOLLOW:  buzzer_play(k_follow);  break;
    default:             buzzer_play(k_hit);     break;
    }
}
#endif

/* No screen and no status lights here: brightness and BATTERY SAVE are the Recon's. */
int shell_bright(void) { return 0; }
int shell_bright_pct(void) { return 100; }
void shell_set_bright(int) {}
bool shell_batt_save(void) { return false; }
void shell_set_batt_save(bool) {}
bool shell_proximity(void) { return false; }   /* the FPV receiver's beeper: no receiver */
void shell_set_proximity(bool) {}

/* ------------------------------------------------------------- screen */
void shell_toast(const char *, uint16_t, uint32_t) {}
void shell_redraw(void) {}
bool shell_at_home(void) { return true; }
void shell_spi_lock(void) {}
void shell_spi_unlock(void) {}

/* ------------------------------------------------------------- C5 link */
uint8_t shell_info[LINK_INFO_LEN];
bool shell_have_info;
uint32_t shell_info_ms;
uint16_t *shell_fb;
uint32_t shell_last_frame_ms, shell_last_good_ms, shell_link_heard_ms, shell_link_errors;

void shell_link_send(uint8_t, uint8_t, uint8_t, const uint8_t *, int) {}
void shell_link_command(uint8_t, uint8_t) {}
void shell_link_hold_rate(uint32_t) {}
bool shell_link_diverted(void) { return false; }

/* `fpv ...` (the phone's FPV controls): this board has no receiver. */
bool shell_fpv_command(const char *)
{
    Serial.println("ERR fpv: no FPV receiver on this board (it has no C5)");
    return true;
}

/* The C5's firmware updates (c5_ota.cpp, left out): nothing is ever a C5 image to this board,
 * and the console's C5 verbs say there is no C5. */
bool c5OtaIsC5Image(const uint8_t *, uint32_t) { return false; }
bool c5OtaStart(uint8_t *, uint32_t, const uint8_t[32], String &err)
{
    err = "no C5 on this board";
    return false;
}
bool c5OtaBusy() { return false; }
bool c5OtaWouldTake(const uint8_t *, uint32_t, String &err)
{
    err = "no C5 on this board";
    return false;
}
void c5OtaAbort() {}
void c5OtaBoot(uint8_t) { Serial.println("ERR c5boot: no C5 on this board"); }
void c5OtaPrintStatus() { Serial.println("ERR c5: no C5 on this board"); }
void c5OtaTick() {}

/* The screen's theme colours (the mesh's toasts name one): nothing draws them. */
uint16_t ui_accent_px, ui_title_px;

/* ------------------------------------------------------------- no card, no IMU */
/* The card (map_tiles.cpp, sd_log.cpp, left out): there is none, so captures stay in RAM
 * (ring:pcap, ring:sniff, ring:cap) and the card log's verbs say so. */
bool map_sd_ready(void) { return false; }
bool map_console(const String &, const String &) { return false; }
/* No Wi-Fi network of its own either (the Recon's is for map tiles and FAA lookups): the
 * phone looks drones up and shares what it finds (faaput, rid_faa.cpp). */
const char *map_wifi_ssid(void) { return ""; }
bool sdlog_path(const char *, char *, size_t) { return false; }
void sdlog_sync_open(void) {}
bool sdlog_console(const String &verb, const String &)
{
    if (verb != "log" && verb != "logfiles" && verb != "logget" && verb != "logdel") return false;
    Serial.printf("ERR %s: no card on this board (the phone app keeps the log)\n", verb.c_str());
    return true;
}

/* The IMU (imu.cpp), the Foxhunter's spin sweep (fox_sweep.cpp) and the heading (hdg.cpp), left
 * out: no IMU here. mode_ctl.cpp asks imu_ok() before a sweep, north or `hdg` and answers "no IMU
 * on this board"; no HDG line ever goes out from this board. */
bool imu_ok(void) { return false; }
float imu_heading(void) { return 0; }
float imu_rate(void) { return 0; }
float imu_pitch(void) { return 0; }
void imu_gravity(float g[3]) { g[0] = g[1] = g[2] = 0; }
bool imu_still(void) { return false; }
uint8_t imu_addr(void) { return 0; }
uint8_t imu_who(void) { return 0; }
bool fsw_start(void) { return false; }
bool fsw_one_turn(void) { return true; }
void fsw_set_one_turn(bool) {}
void fsw_stop(void) {}
void fsw_clear(void) {}
void fsw_line(void) {}
void fsw_geo_line(void) {}
void fsw_set_north(float) {}
void fsw_clear_north(void) {}
void fsw_log_clear(void) {}
void hdg_print(void) {}

/* ------------------------------------------------------------- modes */
static String saved_mode(void)
{
    Preferences p;
    p.begin(RB_NVS, true);
#ifdef RB_MESH_BRIDGE
    String id = p.getString("mode", "mesh");   /* the mesh detect starts as a mesh node (Remote ID on) */
#else
    String id = p.getString("mode", "detector");
#endif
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

static bool crashed(esp_reset_reason_t why)
{
    return why == ESP_RST_PANIC || why == ESP_RST_INT_WDT || why == ESP_RST_TASK_WDT || why == ESP_RST_WDT ||
           why == ESP_RST_BROWNOUT;
}

/* The phone's Bluetooth console, then the mode picked last (see the top), then the mesh. */
void blue_begin(void)
{
    ModeManager::begin();
    /* The phone link's GATT server first, as on the Recon (app_blue.cpp): NimBLE cannot reset
     * GATT while a scan runs, and a mode may scan from its setup. */
    rb_ble_begin();
    String id = saved_mode();
    int idx = -1;
    for (int i = 0; i < ModeManager::count(); ++i)
        if (id == ModeManager::at(i).id) idx = i;
#if OUISPY_EXP_DETECTOR_ONLY
    if (id.length() > 0 && idx < 0) {
        for (int i = 0; i < ModeManager::count(); ++i)
            if (!strcmp(ModeManager::at(i).id, "detector")) idx = i;
        if (idx >= 0)
            Serial.printf("[OUI-SPY] saved mode '%s' unavailable in this build; defaulting to 'detector'\n",
                          id.c_str());
    }
#endif
    esp_reset_reason_t why = esp_reset_reason();
    if (idx >= 0 && crashed(why)) {
        Serial.printf("[OUI-SPY] the last session ended in a crash (reset reason %d): no mode started (last was '%s')\n",
                      (int)why, ModeManager::at(idx).id);
        idx = -1;
    }
    if (idx < 0) {
        Serial.println("[OUI-SPY] no mode running (pick one in the app, or blue <mode>)");
        rbmesh_begin("");
        return;
    }
    Serial.printf("[OUI-SPY] starting mode '%s'\n", ModeManager::at(idx).id);
    ModeManager::activate(idx);
    rbmesh_begin(ModeManager::at(idx).id);
}

const char *blue_running_id(void)
{
    int i = ModeManager::activeIndex();
    return i >= 0 && i < ModeManager::count() ? ModeManager::at(i).id : "none";
}

/* Starts mode i in place, or stops it if it is the one running (as app_blue.cpp's
 * start_or_stop, less its screen): the phone link and the mesh stay up, no restart. */
static void start_or_stop(int i)
{
    const ModeDef &m = ModeManager::at(i);
    bool stop = i == ModeManager::activeIndex();
    shell_beep(stop ? 900 : 1800, 60);
    save_mode(stop ? "" : m.id);
    if (stop) ModeManager::deactivate();
    else ModeManager::activate(i);
    rbmesh_set_mode(stop ? "" : m.id);
}

int blue_mode_count(void) { return ModeManager::count(); }
const char *blue_mode_name(int i) { return i >= 0 && i < ModeManager::count() ? ModeManager::at(i).name : ""; }
const char *blue_mode_id(int i) { return i >= 0 && i < ModeManager::count() ? ModeManager::at(i).id : ""; }
int blue_mode_running(void) { return ModeManager::activeIndex(); }
void blue_mode_switch(int i)
{
    if (i >= 0 && i < ModeManager::count()) start_or_stop(i);
}

/* `blue <id>` (the console, the app, the mesh): the mode by id, live; "" or "-" stops the
 * running one. False = no such mode. */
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

/* ------------------------------------------------------------- console */
/* The verbs app_live.cpp's recon_console answers on the Recon that mean something here (alias,
 * dash list, MCP, the crash record, FAA records, talk), and this board's own: blescan (the share of
 * the radio a scan gets while a phone is linked). rb_mesh.cpp asks this first, before its own verbs. */
#if !OUISPY_EXP_PRUNE_SERVICES
extern bool rb_mcp_console(const String &verb, const String &rest);
#endif
extern bool rb_crash_console(const String &verb, const String &rest);
#if !OUISPY_EXP_PRUNE_SERVICES
extern bool faa_console(const String &verb, const String &rest);
extern bool talk_console(const String &verb, const String &rest);   /* talk.cpp: TALK, listening (no microphone here) */
extern bool chat_console(const String &verb, const String &rest);   /* chat.cpp: CHAT, encrypted text over the mesh */
extern bool skey_console(const String &verb, const String &rest);   /* skey_link.cpp: the fleet key by sound (giving) */
#endif
extern bool md_console(const String &verb, const String &rest) __attribute__((weak));   /* md_bridge.cpp: the mesh detect */
extern void md_tick(void) __attribute__((weak));

bool recon_console(const String &verb, const String &rest)
{
    if (verb == "alias" && rest == "list") {   /* every name, paced (rb_dash.cpp) */
        dash_alias_list();
        return true;
    }
    if (verb == "dash") {                      /* dash list: the newest catches, paced (rb_dash.cpp) */
        if (rest == "list") dash_det_list();
        else Serial.println("ERR usage: dash list");
        return true;
    }
    if (verb == "alias") {                     /* alias <mac> <name|-> */
        int sp = rest.indexOf(' ');
        String mac = sp > 0 ? rest.substring(0, sp) : rest, name = sp > 0 ? rest.substring(sp + 1) : String("");
        mac.trim();
        name.trim();
        if (mac.length() < 12) { Serial.println("ERR usage: alias <mac> <name> (- clears), alias list"); return true; }
        if (name == "-") name = "";
        if (!dash_set_alias(mac.c_str(), name.c_str())) Serial.println("ERR alias: the list is full");
        return true;
    }
    if (verb == "blescan") {                   /* blescan [<5-100>] [active|passive] */
        uint8_t pct;
        bool passive;
        rb_scan_cap(&pct, &passive);
        if (rest.length()) {
            int sp = rest.indexOf(' ');
            String a = sp > 0 ? rest.substring(0, sp) : rest, b = sp > 0 ? rest.substring(sp + 1) : String("");
            a.trim();
            b.trim();
            if (a == "active" || a == "passive") {
                b = a;
                a = "";
            }
            long v = a.length() ? a.toInt() : pct;
            if (v < 5 || v > 100 || (b.length() && b != "active" && b != "passive")) {
                Serial.println("ERR usage: blescan [5-100] [active|passive] (the share of the radio a scan gets while a phone is linked)");
                return true;
            }
            rb_scan_set_cap((uint8_t)v, b.length() ? b == "passive" : passive);
            rb_scan_cap(&pct, &passive);
        }
        Serial.printf("OK blescan %u %% %s (while a phone is linked; the whole radio otherwise)\n", (unsigned)pct,
                      passive ? "passive" : "active");
        return true;
    }
    if (verb == "wifisniff") {                 /* the board's own Wi-Fi sniffing: on or off, channel, counts */
        hl_sniff_status();
        return true;
    }
#if !OUISPY_EXP_PRUNE_SERVICES
    if (rb_mcp_console(verb, rest)) return true;
#endif
    if (rb_crash_console(verb, rest)) return true;
#if !OUISPY_EXP_PRUNE_SERVICES
    if (talk_console(verb, rest)) return true;
    if (chat_console(verb, rest)) return true;
    if (skey_console(verb, rest)) return true;
#endif
    if (md_console && md_console(verb, rest)) return true;
#if !OUISPY_EXP_PRUNE_SERVICES
    return faa_console(verb, rest);
#else
    return false;
#endif
}

/* ------------------------------------------------------------- service */
void shell_service_tick(void)
{
#if OUISPY_EXP_FAST_USB_FLASH
    if (!otaStageReceiving()) {
        rb_crash_phase("service: mode");
        ModeManager::tick();
    }
#else
    rb_crash_phase("service: mode");
    ModeManager::tick();
#endif
    rb_crash_phase("service: mesh");
    rbmesh_tick();
#if !OUISPY_EXP_PRUNE_SERVICES
    rb_crash_phase("service: capture");
    rb_cap_tick();
#endif
    rb_crash_phase("service: mode files");
    modectl_tick();
#if !OUISPY_EXP_PRUNE_SERVICES
    rb_crash_phase("service: fox probe");
    fox_probe_service();         /* a probe hunt's name as Foxhunter has it (fox_probe.cpp) */
    rb_crash_phase("service: fox track");
    fox_track_service();         /* the hunt's signal where it was heard, a point a second (fox_track.cpp) */
#endif
    rb_crash_phase("service: wifi sniff");
    hl_sniff_tick();             /* the board's own Wi-Fi: a probe hunt's requests among what it hears */
#if !OUISPY_EXP_PRUNE_SERVICES
    rb_crash_phase("service: sound key");
    skl_tick();                  /* the fleet key by sound: BOOT held 2 s gives it, its press sends it (skey_link.cpp) */
#endif
    if (md_tick) {
        rb_crash_phase("service: mesh detect");
        md_tick();               /* the mesh detect's Meshtastic link (md_bridge.cpp) */
    }
}

/* ------------------------------------------------------------- bring-up and the loop */
void hl_begin(void)
{
    buzzer_init();
    blue_begin();
}

void hl_run(void)
{
    if (const char *why = rb_crash_last())
        Serial.printf("[CRASH] this boot followed an unexpected reset: %s (crash: the details)\n", why);
    uint32_t beat = 0;
    for (;;) {
        rb_crash_phase("loop: buzzer");
        buzzer_update(millis());
        if (millis() - beat >= 1000) {   /* the crash record's heartbeat */
            beat = millis();
            rb_crash_beat("headless", blue_running_id());
            rb_crash_phase("loop: crash log");
            rb_crash_service();
        }
        shell_service_tick();
#if OUISPY_EXP_FAST_USB_FLASH
        if (otaStageReceiving()) {
            static uint32_t lastYieldMs = 0;
            uint32_t nowMs = millis();
            if ((uint32_t)(nowMs - lastYieldMs) >= 10) {
                lastYieldMs = nowMs;
                vTaskDelay(1);
            } else if (!::Serial.available()) {
                uint32_t waitStart = micros();
                while (!::Serial.available() && (uint32_t)(micros() - waitStart) < 1000) {
                    delayMicroseconds(50);
                }
                if (!::Serial.available()) vTaskDelay(1);
            }
        } else {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
#else
        vTaskDelay(pdMS_TO_TICKS(5));
#endif
    }
}

#endif  // BOARD_OUISPY_XIAO
