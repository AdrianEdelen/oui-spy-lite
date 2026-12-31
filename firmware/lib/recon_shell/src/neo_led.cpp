/**
 * neo_led.cpp - the lights' brightness, and the switch for every light (neo_led.h).
 */
#include "neo_led.h"
#include <ctype.h>

#include <Preferences.h>

#include "c5_coscan.h"
#include "feedback.h"
#include "rb_led.h"
#include "rb_mesh.h"
#include "sdr_link.h"
#include "shell.h"
#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console: the phone sees every change */

#define RESEND_MS 10000        /* the C5 hears the level again this often while it talks (a C5 restart, a lost packet) */

static const char *const k_name[NEO_LEVELS] = { "OFF", "LOW", "MED", "HIGH" };
static int s_level = NEO_MED;  /* the brightness while on: never OFF (that is the switch) */
static uint32_t s_sentMs;
static uint32_t s_sentEpoch;   /* the switch as it was when the level last went (rb_led_epoch) */
static bool s_sent;
/* BATTERY SAVE keeps the lights off, but a light turned on while it is on wins: SETTINGS > LED, `led`,
 * the top button twice, the phone's switch. Before this the saver held them dark under every one of
 * those (the user, 2026-12-10: "leds are off, and i can't toggle them back on"), the LED button only
 * moving the brightness behind it. Cleared each time the saver goes on; not kept (a restart: saver dark). */
static bool s_saveLit;
static bool s_lastOn = true;   /* the switch as the tick last saw it: an off-to-on from the phone or mesh */

static void keep(int level)
{
    Preferences p;
    if (p.begin("recon-ui", false)) {
        p.putUChar("nled", (uint8_t)level);
        p.end();
    }
}

static void send(void)
{
    s_sentEpoch = rb_led_epoch();                         /* first: a switch after this is sent again */
    uint8_t l = (uint8_t)neo_led_level();
    shell_link_command(LINK_CMD_LED, l);                  /* dropped while the link is ESP-SDR's */
    sdr_fx_level(l);                                      /* the Recon's ESP-SDR's (none to one without lights) */
    s_sentMs = millis();
    s_sent = true;
}

/* The switch first (rb_led.h: before any light, the boot clip's breath included), then the brightness.
 * A board from before the switch kept its lights' OFF as this level: the switch off now, the brightness
 * the one they always had (once: the level kept is never OFF again, but only when the switch is saved
 * off, so a full NVS tries again at the next start). */
void neo_led_init(void)
{
    rb_led_load();
    int l = NEO_MED;
    Preferences p;
    if (p.begin("recon-ui", true)) {
        l = p.getUChar("nled", NEO_MED);
        p.end();
    }
    if (l == NEO_OFF) {
        if (!rb_led_on() || rbmesh_set_led(false)) keep(NEO_MED);
        l = NEO_MED;
    }
    s_level = l > NEO_OFF && l < NEO_LEVELS ? l : NEO_MED;
    s_lastOn = rb_led_on();
}

/* BATTERY SAVE: off, unless turned on since (s_saveLit) */
int neo_led_level(void) { return rb_led_on() && (!shell_batt_save() || s_saveLit) ? s_level : NEO_OFF; }
void neo_led_refresh(void) { send(); }
void neo_led_saver(bool on)
{
    if (on) s_saveLit = false;   /* the saver on: dark again, whatever was lit */
    send();
}
int neo_led_brightness(void) { return s_level; }
const char *neo_led_level_name(int level) { return level >= 0 && level < NEO_LEVELS ? k_name[level] : "?"; }

bool neo_led_switch(bool on)
{
    if (on) s_saveLit = true;          /* lit, BATTERY SAVE or not */
    s_lastOn = on;
    bool saved = rbmesh_set_led(on);   /* every light, live at once, saved, and the phone told (rb_mesh.cpp) */
    send();                            /* the C5 now, before this pass's light (feedback_pass) */
    return saved;
}

bool neo_led_set_level(int level)
{
    if (level < 0 || level >= NEO_LEVELS) return true;
    if (level == NEO_OFF) return neo_led_switch(false);   /* the switch; the brightness stays for when they come back */
    if (level != s_level) {
        s_level = level;
        keep(level);
    }
    s_saveLit = true;                 /* a level asked for is a light asked for, BATTERY SAVE or not */
    s_lastOn = true;
    bool saved = rb_led_on() || rbmesh_set_led(true);
    send();
    return saved;
}

void neo_led_tick(void)
{
    uint32_t now = millis();
    /* the switch moved (the phone, the mesh, `audio`): the level now, to whichever image has the C5 */
    if (rb_led_epoch() != s_sentEpoch) {
        bool on = rb_led_on();
        if (on && !s_lastOn) s_saveLit = true;   /* turned on from elsewhere (the phone, the mesh) */
        s_lastOn = on;
        send();
        return;
    }
    /* again now and then while the scanner or C5VRX runs (ESP-SDR's link is its own: the Recon's ESP-SDR
     * has the level with every look, feedback.cpp) */
    int img = coscan_c5_image();
    if (img != COSCAN_IMG_SCAN && img != COSCAN_IMG_VRX) return;
    if (s_sent && now - s_sentMs < RESEND_MS) return;
    send();
}

/* screen bright [0-4] | screen save [on|off]: the backlight's brightness and BATTERY SAVE (shell.cpp),
 * here beside the lights' verb so the phone has both. */
static bool screen_console(const String &rest)
{
    String r = rest;
    r.trim();
    r.toLowerCase();
    if (r.startsWith("bright")) {
        String v = r.substring(6);
        v.trim();
        if (v.length()) {
            long l = v.toInt();
            if (l < 0 || l >= SHELL_BRIGHT_LEVELS || !isdigit((unsigned char)v[0])) {
                Serial.printf("ERR usage: screen bright 0-%d (0 brightest)\n", SHELL_BRIGHT_LEVELS - 1);
                return true;
            }
            shell_set_bright((int)l);
        }
    } else if (r.startsWith("save")) {
        String v = r.substring(4);
        v.trim();
        if (v == "on" || v == "1") shell_set_batt_save(true);
        else if (v == "off" || v == "0") shell_set_batt_save(false);
        else if (v.length()) {
            Serial.println("ERR usage: screen save on|off");
            return true;
        }
    } else if (r.length()) {
        Serial.println("ERR usage: screen [bright 0-4 | save on|off]");
        return true;
    }
    Serial.printf("OK screen bright %d (%d %%) save %s\n", shell_bright(), shell_bright_pct(), shell_batt_save() ? "on" : "off");
    return true;
}

bool neo_led_console(const String &verb, const String &rest)
{
    if (verb == "screen") return screen_console(rest);
    if (verb != "led") return false;
    String r = rest;
    r.trim();
    r.toLowerCase();
    if (r.startsWith("test")) {                     /* led test <name>: a touch's, a detection's or a find's light and buzz */
        String what = r.substring(4);
        what.trim();
        if (!what.length() || !feedback_test(what.c_str())) {
            Serial.println("ERR usage: led test <tap|press|swipe|open|close|drone|police|alpr|tracker|meshtastic|detection|fpv|net|key|keyfail|beat|lost>");
            return true;
        }
        Serial.printf("OK led test %s (led %s)\n", what.c_str(), neo_led_level_name(neo_led_level()));
        return true;
    }
    bool saved = true;
    if (r.length()) {
        int l = r == "off" || r == "0" ? NEO_OFF : r == "low" || r == "1" ? NEO_LOW
              : r == "med" || r == "medium" || r == "2" ? NEO_MED : r == "high" || r == "3" ? NEO_HIGH : -1;
        if (r == "on" || r == "toggle") {
            saved = neo_led_switch(r == "on" || neo_led_level() == NEO_OFF);   /* toggle: by what shows */
        } else if (l == NEO_OFF) {
            saved = neo_led_switch(false);
        } else if (l > NEO_OFF) {
            saved = neo_led_set_level(l);
        } else {
            Serial.println("ERR usage: led [on|off|toggle|low|med|high|0-3|test <name>]");
            return true;
        }
    }
    char look[160];
    feedback_status(look, sizeof look);
    const char *kept = saved ? "" : "; the switch not saved (NVS full?): it holds until a restart";
    if (rb_led_on())
        Serial.printf("OK led %s, %s%s\n", neo_led_level_name(s_level), look, kept);
    else
        Serial.printf("OK led OFF, every light (%s when on), %s%s\n", neo_led_level_name(s_level), look, kept);
    return true;
}
