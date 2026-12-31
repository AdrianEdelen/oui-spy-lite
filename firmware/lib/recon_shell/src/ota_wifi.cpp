/**
 * ota_wifi.cpp - a Wi-Fi update window for the Recon's S3.
 *
 * SETTINGS > DEVICE > WI-FI UPDATE (or `otawifi [minutes]` from USB or the
 * phone's Bluetooth console) opens it: the Recon joins its saved Wi-Fi (the
 * mesh lends the radio, as for map tiles), answers as oui-spy-recon.local
 * and takes one update with ArduinoOTA (espota.py, or `pio run -t upload
 * --upload-port oui-spy-recon.local`) for the window (5 minutes by default,
 * 1-30). An update restarts into the new image, which confirms itself as any
 * update does (rollback otherwise). The window closes on its own, on
 * `otawifi off`, or on the screen; then the mesh gets its radio back.
 * Nothing listens outside an open window.
 *
 * Lines: OTAWIFI {"state":"joining|open|updating|closed","ip":"..","host":"..","left":s,"pct":n}
 */
#include <Arduino.h>
#include <ArduinoOTA.h>
#include <ESPmDNS.h>
#include <WiFi.h>

#include "map_tiles.h"
#include "shell.h"
#include "rb_out_redirect.h"   /* last: Serial is the console (USB checked, the phone, MCP) */

#define HOST "oui-spy-recon"

static enum { W_OFF, W_JOIN, W_OPEN, W_UPD } s_st;
static uint32_t s_until, s_lastLine;
static int s_pct;

static void line(void)
{
    const char *st = s_st == W_JOIN ? "joining" : s_st == W_OPEN ? "open" : s_st == W_UPD ? "updating" : "closed";
    long left = s_st == W_OFF ? 0 : (long)(s_until - millis()) / 1000;
    Serial.printf("OTAWIFI {\"state\":\"%s\",\"ip\":\"%s\",\"host\":\"%s.local\",\"left\":%ld,\"pct\":%d}\n", st,
                  s_st >= W_OPEN ? WiFi.localIP().toString().c_str() : "", HOST, left < 0 ? 0 : left, s_pct);
}

static void close_window(const char *why)
{
    if (s_st == W_OFF) return;
    if (s_st >= W_OPEN) {
        ArduinoOTA.end();
        MDNS.end();
    }
    s_st = W_OFF;
    map_net_hold(false);
    Serial.printf("[OTA] Wi-Fi update window closed (%s)\n", why);
    line();
}

/* Run once the Wi-Fi is up (map_net_job): start listening. */
static void opened(void)
{
    map_net_hold(true);
    ArduinoOTA.setHostname(HOST);
    ArduinoOTA.setRebootOnSuccess(true);
    ArduinoOTA.onStart([]() {
        s_st = W_UPD;
        s_pct = 0;
        shell_toast("UPDATING OVER WI-FI", C_CYAN, 60000);
        line();
    });
    ArduinoOTA.onProgress([](unsigned int done, unsigned int total) {
        int p = total ? (int)(done * 100ULL / total) : 0;
        if (p != s_pct && p % 10 == 0) {
            s_pct = p;
            line();
        }
    });
    ArduinoOTA.onEnd([]() {
        s_pct = 100;
        line();
        shell_toast("UPDATED: RESTARTING", C_CYAN, 3000);
    });
    ArduinoOTA.onError([](ota_error_t e) {
        Serial.printf("[OTA] update failed (%d)\n", (int)e);
        shell_toast("WI-FI UPDATE FAILED", C_RED, 3000);
        s_st = W_OPEN;
    });
    ArduinoOTA.begin();
    s_st = W_OPEN;
    char t[48];
    snprintf(t, sizeof t, "WI-FI UPDATE OPEN %s", WiFi.localIP().toString().c_str());
    shell_toast(t, C_CYAN, 4000);
    line();
}

bool ota_wifi_open(int minutes)
{
    if (s_st != W_OFF) return true;
    if (!map_wifi_ssid()[0]) return false;
    if (minutes < 1) minutes = 1;
    if (minutes > 30) minutes = 30;
    if (!map_net_job(opened)) return false;
    s_st = W_JOIN;
    s_pct = 0;
    s_until = millis() + (uint32_t)minutes * 60000UL;
    line();
    return true;
}

void ota_wifi_close(void) { close_window("asked"); }
bool ota_wifi_active(void) { return s_st != W_OFF; }

const char *ota_wifi_state(void)
{
    static char t[40];
    switch (s_st) {
        case W_JOIN: return "JOINING";
        case W_UPD: snprintf(t, sizeof t, "UPDATING %d%%", s_pct); return t;
        case W_OPEN: {
            long left = (long)(s_until - millis()) / 1000;
            snprintf(t, sizeof t, "OPEN %s %ldS", WiFi.localIP().toString().c_str(), left < 0 ? 0 : left);
            return t;
        }
        default: return "OFF";
    }
}

/* The shell's service tick. */
void ota_wifi_service(void)
{
    if (s_st == W_OFF) return;
    uint32_t now = millis();
    if (s_st == W_JOIN) {
        map_tiles_service();                          /* the join (map_net_job) */
        if (s_st == W_JOIN && !map_net_busy() && !map_net_online()) close_window("could not join the Wi-Fi");
    } else {
        ArduinoOTA.handle();
    }
    if (s_st != W_UPD && (int32_t)(now - s_until) >= 0) close_window("time up");
    if (s_st != W_OFF && now - s_lastLine > 15000) {
        s_lastLine = now;
        line();
    }
}

bool ota_wifi_console(const String &verb, const String &rest)
{
    if (verb != "otawifi") return false;
    if (rest == "off") {
        ota_wifi_close();
        return true;
    }
    if (rest.length() == 0 && s_st != W_OFF) {
        line();
        return true;
    }
    int m = rest.length() ? rest.toInt() : 5;
    if (!ota_wifi_open(m)) {
        Serial.println(map_wifi_ssid()[0] ? "ERR otawifi: the Wi-Fi is busy, try again" : "ERR otawifi: no Wi-Fi set (wifi \"<ssid>\" <password>)");
        return true;
    }
    Serial.printf("OK otawifi %d min: joining, then %s.local\n", m < 1 ? 1 : m > 30 ? 30 : m, HOST);
    return true;
}
