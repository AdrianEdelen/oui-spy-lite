#include "rb_config.h"
#include "ms_time.h"
#if RB_MODE_FOXHUNTER
/*
 * Mode 2: OUI Spy Foxhunter
 * Single-target RSSI proximity tracker with real-time beeping.
 * Wraps the original foxhunter firmware in an anonymous namespace.
 */

// All includes from the original foxhunter (outside namespace)
#include <Arduino.h>
#include <WiFi.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <NimBLEDevice.h>
#include <NimBLEScan.h>
#include <NimBLEAdvertisedDevice.h>
#include <esp_wifi.h>
#include "modes.h"

// Rename setup/loop
#define setup foxhunter_ns_setup
#define loop  foxhunter_ns_loop


// Mesh layer hooks (rb_hooks.h): USB lines the mesh console does not claim,
// and channel changes through the radio arbiter.
#include "rb_hooks.h"
#ifdef BOARD_OUISPY_RECON
#include "rb_wd_nimble.h"   /* outside the namespace: wdOn() / wdBleAdvert() link to rb_wardrive.cpp */
/* the spin sweep (recon_shell fox_sweep.cpp): each advert of the target, at the IMU's heading */
void fox_sweep_sample(int rssi) __attribute__((weak));
/* the fox track (recon_shell fox_track.cpp): each advert of the target, a point a second where it was heard */
void fox_track_ble(int rssi) __attribute__((weak));
#endif
/* A probe hunt (fox_set_probe below, rb_modectl.h): the network name the hunted device sends probe
 * requests for, in place of a MAC target (targetMAC "" meanwhile). Ahead of the firmware so its
 * startTrackingMode counts it as a target. NVS tracker/probe, kept as the MAC target is. */
static uint8_t s_probe[32];
static uint8_t s_probeN;                 /* its bytes, 0: no probe hunt */
// The piezo's calls through the board's BUZZER gate (rb_buzz_modes.h): muted is silent at once.
#include "rb_buzz_modes.h"
#define Serial rb_serial
#define delay rb_delay
#define vTaskDelay rb_vTaskDelay
#define xTaskCreatePinnedToCore rb_task_create
#define esp_wifi_set_channel rb_wifi_set_channel
namespace {
#include "raw/foxhunter.cpp"
} // anonymous namespace
#include "rb_buzz_modes_end.h"
#undef Serial
#undef delay
#undef vTaskDelay
#undef xTaskCreatePinnedToCore
#undef esp_wifi_set_channel

#undef setup
#undef loop

#include "rb_modectl.h"

static bool s_foxRunning;

/* The probe hunt's name in NVS (the namespace the firmware keeps its target in): saved with each
 * change, gone with a clear (and with the firmware's own reset, which clears the namespace). */
static void probe_save() {
    Preferences p;
    if (!p.begin("tracker", false)) return;
    if (s_probeN) p.putBytes("probe", s_probe, s_probeN);
    else if (p.isKey("probe")) p.remove("probe");
    p.end();
}

static void probe_load() {
    s_probeN = 0;
    Preferences p;
    if (!p.begin("tracker", true)) return;
    if (p.isKey("probe")) {
        size_t n = p.getBytesLength("probe");
        if (n >= 1 && n <= sizeof(s_probe)) s_probeN = (uint8_t)p.getBytes("probe", s_probe, sizeof(s_probe));
    }
    p.end();
}

void foxhunter_setup() {
    ouispy_mode_preamble("MODE 2 FOXHUNTER");
    probe_load();                          /* before the firmware's start: a saved probe hunt is a target */
    foxhunter_ns_setup();
    if (s_probeN && targetMAC.length()) {  /* both saved (they never are together): the MAC, as before */
        s_probeN = 0;
        probe_save();
    }
    s_foxRunning = true;
    ouispy_log_ap_state("MODE 2 FOXHUNTER", /*expectAP=*/true);
}

// ---------------------------------------------------------------------------
// The hunt's controls (rb_modectl.h): the Recon's screen, console and app.
bool fox_running(void) { return s_foxRunning; }

void fox_target(char out[18]) {
    out[0] = 0;
    if (s_foxRunning) strlcpy(out, targetMAC.c_str(), 18);
}

static bool foxParseMac(const char *in, char out[18]) {
    char hex[13];
    int n = 0;
    for (const char *p = in; *p; p++) {
        if (isxdigit((unsigned char)*p)) {
            if (n == 12) return false;
            hex[n++] = (char)toupper((unsigned char)*p);
        } else if (*p != ':' && *p != '-' && *p != ' ') {
            return false;
        }
    }
    if (n != 12) return false;
    snprintf(out, 18, "%.2s:%.2s:%.2s:%.2s:%.2s:%.2s", hex, hex + 2, hex + 4, hex + 6, hex + 8, hex + 10);
    return true;
}

/* A new target, a MAC (m, "" none) or a probe hunt's name (probe, n bytes; NULL none): the hunt
 * starts over. The NimBLE callback reads targetMAC: the scan stops while it changes. */
static void set_hunt(const char *m, const uint8_t *probe, size_t n) {
    bool scanning = pBLEScan && pBLEScan->isScanning();
    if (scanning) pBLEScan->stop();
    targetMAC = m;
    bool hadProbe = s_probeN != 0;
    s_probeN = 0;
    if (probe && n >= 1 && n <= sizeof(s_probe)) {
        memcpy(s_probe, probe, n);
        s_probeN = (uint8_t)n;
    }
    targetDetected = false;
    newTargetDetected = false;
    lastTargetSeen = 0;
    currentRSSI = -100;
    firstDetection = true;
    sessionFirstDetection = true;
    ledcWrite(0, 0);
    saveConfiguration();
    if (hadProbe || s_probeN) probe_save();
    if (currentMode != TRACKING_MODE) startTrackingMode();
    else if (scanning) {
        pBLEScan->setMaxResults(0);        /* no stored results (foxhunter.cpp, startTrackingMode) */
        pBLEScan->start(0, nullptr, false);
    }
}

bool fox_set_target(const char *mac) {
    if (!s_foxRunning) return false;
    char m[18] = "";
    if (mac && *mac && strcmp(mac, "-") && !foxParseMac(mac, m)) return false;
    set_hunt(m, nullptr, 0);               /* a MAC target, or none: no probe hunt either */
    Serial.println(m[0] ? "Target MAC: " + targetMAC : String("Target MAC cleared"));
    return true;
}

/* ---------------------------------------------------------------------------
 * The probe hunt (rb_modectl.h): the device that sends probe requests for a network, its readings
 * from recon_shell's fox_probe.cpp (the Recon's C5, the OUI SPY's own sniffer, a capture). */
size_t fox_probe(uint8_t out[32]) {
    if (!s_foxRunning || !s_probeN) return 0;
    if (out) memcpy(out, s_probe, s_probeN);
    return s_probeN;
}

bool fox_set_probe(const uint8_t *ssid, size_t n) {
    if (!s_foxRunning || !ssid || n < 1 || n > sizeof(s_probe)) return false;
    set_hunt("", ssid, n);
    Serial.println("Target: the device probing for a network (no MAC)");
    return true;
}

/* A probe request for the name hunted, counted as a C5-heard target's frame is (fox_feed): the
 * signal, the beeps, the spin sweep and the app's RSSI line ("DEBUG: Target detected": a device
 * asks once every 2 s at most, the C5's hold, but a crowd asking for one name could be many, so
 * at most four a second as fox_feed's). Not reported to the mesh as FOXHUNT TARGET: its sender
 * is no fixed device. */
bool fox_probe_feed(int rssi) {
    if (!s_foxRunning || currentMode != TRACKING_MODE || !s_probeN) return false;
    if (rssi >= 0) rssi = -1;
    if (rssi < -127) rssi = -127;
    currentRSSI = rssi;
    lastTargetSeen = millis();
#ifdef BOARD_OUISPY_RECON
    if (fox_sweep_sample) fox_sweep_sample(rssi);
#endif
    targetDetected = true;
    newTargetDetected = true;
    static uint32_t s_printMs;
    if (!s_printMs || millis() - s_printMs >= 250) {
        s_printMs = ms_stamp(millis());
        rb_serial.print("DEBUG: Target detected, RSSI: ");
        rb_serial.println(rssi);
    }
    return true;
}

int fox_signal(uint32_t *ago_ms) {
    if (!s_foxRunning || !lastTargetSeen) { if (ago_ms) *ago_ms = 0; return 0; }
    if (ago_ms) *ago_ms = millis() - lastTargetSeen;
    return currentRSSI;
}

bool fox_tracking(void) { return s_foxRunning && targetDetected && millis() - lastTargetSeen < 5000; }

// The target heard by the C5 (a Wi-Fi 2.4 / 5 GHz or 802.15.4 target: recon_shell fox_hunt.cpp,
// from the C5's frames on its channel), or on the OUI SPY by its own 2.4 GHz radio (hl_sniff.cpp),
// counted as an advert from the S3's own BLE scan is: the signal, the beeps, the spin sweep, the
// mesh's FOXHUNT TARGET and the app's RSSI line (at most four a second: a Wi-Fi access point is
// heard ten times a second, and every line goes to the phone over Bluetooth). True when it was the
// target's, counted (the caller then puts it on the fox track with its radio).
bool fox_feed(const char *mac, int rssi) {
    if (!s_foxRunning || currentMode != TRACKING_MODE || !mac || targetMAC.length() == 0) return false;
    if (strcasecmp(mac, targetMAC.c_str())) return false;
    currentRSSI = rssi;
    lastTargetSeen = millis();
    static uint32_t s_detMs, s_printMs;
    if (millis() - s_detMs >= 1000) {
        s_detMs = millis();
        rb_detection(targetMAC.c_str(), targetMAC.c_str(), "FOXHUNT TARGET", rssi, RB_FT_MAC, false);
    }
#ifdef BOARD_OUISPY_RECON
    if (fox_sweep_sample) fox_sweep_sample(rssi);
#endif
    targetDetected = true;
    newTargetDetected = true;
    if (millis() - s_printMs >= 250) {
        s_printMs = millis();
        rb_serial.print("DEBUG: Target detected, RSSI: ");
        rb_serial.println(rssi);
    }
    return true;
}

int fox_nearby(RbFoxNear *out, int max, uint32_t within_ms) {
    if (!s_foxRunning || !foxNear || max <= 0) return 0;
    uint32_t now = millis();
    int n = 0;
    for (int i = 0; i < FOX_NEAR_N; i++) {
        FoxNear e;
        portENTER_CRITICAL(&foxNearMux);
        e = foxNear[i];
        portEXIT_CRITICAL(&foxNearMux);
        if (!e.ms || now - e.ms > within_ms) continue;
        RbFoxNear r;
        snprintf(r.mac, sizeof(r.mac), "%02X:%02X:%02X:%02X:%02X:%02X", e.mac[0], e.mac[1], e.mac[2], e.mac[3], e.mac[4], e.mac[5]);
        r.rssi = e.rssi;
        r.ago_ms = now - e.ms;
        strlcpy(r.name, e.name, sizeof(r.name));
        // insert, strongest first
        int j = n < max ? n++ : max;
        while (j > 0 && out[j - 1].rssi < r.rssi) {
            if (j < max) out[j] = out[j - 1];
            j--;
        }
        if (j < max) out[j] = r;
    }
    return n;
}

bool fox_buzzer(void) { return buzzerEnabled; }
void fox_set_buzzer(bool on) { buzzerEnabled = on; if (!on) ledcWrite(0, 0); if (s_foxRunning) saveConfiguration(); }
bool fox_led(void) { return ledEnabled; }
void fox_set_led(bool on) { ledEnabled = on; if (!on) ledOff(); if (s_foxRunning) saveConfiguration(); }
void foxhunter_loop()  { foxhunter_ns_loop(); }
// Live switch (ModeManager): the scan and its callback go, the buzzer and LED
// are quiet, the hunt forgets its state; the target stays saved.
void foxhunter_stop() {
    s_foxRunning = false;
    if (pBLEScan) {
        pBLEScan->stop();
        pBLEScan->setAdvertisedDeviceCallbacks(nullptr);
    }
    foxhunterDNS.stop();
    server.end();
    ledcWrite(0, 0);
    ledOff();
    currentMode = CONFIG_MODE;
    targetDetected = newTargetDetected = false;
    lastTargetSeen = 0;
    modeSwitchScheduled = deviceResetScheduled = 0;
    isBeeping = false;
}

#endif // RB_MODE_FOXHUNTER
