#include "rb_config.h"
#if RB_MODE_DETECTOR
/*
 * Mode 1: OUI Spy Detector
 * WiFi & BLE surveillance device scanner with web configuration.
 * Wraps the original detector firmware in an anonymous namespace.
 */

// All includes from the original detector (outside namespace for correct linkage)
#include <Arduino.h>
#include "ouispy_exp.h"
#include <WiFi.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include <DNSServer.h>
#include <Preferences.h>
#include <NimBLEDevice.h>
#include <NimBLEUtils.h>
#include <NimBLEScan.h>
#include <NimBLEAdvertisedDevice.h>
#include <esp_log.h>
#include <esp_wifi.h>
#include <esp_timer.h>   /* before the namespace: the detector's beep timer */
#include <nvs_flash.h>
#include <vector>
#include <algorithm>
#include <FS.h>
#include <SPIFFS.h>
#include <Adafruit_NeoPixel.h>
#include "modes.h"
#include "det_sig.h"   /* the signatures on an advert's bytes: C, outside the namespace below */

// Rename setup/loop to avoid conflict with Arduino entry points
#define setup detector_ns_setup
#define loop  detector_ns_loop

// Anonymous namespace: all symbols get internal linkage (no linker conflicts)

// Mesh layer hooks (rb_hooks.h): USB lines the mesh console does not claim,
// and channel changes through the radio arbiter.
#include "rb_hooks.h"
#ifdef BOARD_OUISPY_RECON
#include "rb_wd_nimble.h"   /* outside the namespace: wdOn() / wdBleAdvert() link to rb_wardrive.cpp */
#include "rb_buzz.h"
#include "shell.h"
#endif
// The piezo's calls through the board's BUZZER gate (rb_buzz_modes.h): muted is silent at once.
#include "rb_buzz_modes.h"
#define Serial rb_serial
#define delay rb_delay
#define vTaskDelay rb_vTaskDelay
#define xTaskCreatePinnedToCore rb_task_create
#define esp_wifi_set_channel rb_wifi_set_channel
namespace {
#ifdef BOARD_OUISPY_RECON
void rbDetLoaded();   // below: the filters just loaded (setup), fixed up and a first run's presets on
bool rbTrackersOn();  // below: the trackers preset is on (the Detector's own Find Hub check)
#endif
#include "raw/detector.cpp"
} // anonymous namespace
#include "rb_buzz_modes_end.h"
#undef Serial
#undef delay
#undef vTaskDelay
#undef xTaskCreatePinnedToCore
#undef esp_wifi_set_channel

/* At every boot, before Bluetooth, the mesh or a mode want room in NVS (src/main.cpp, weak there:
 * an image with no Detector has none): the Detector's filter list in one entry, not 4 per filter,
 * and a device list an earlier build saved let go (raw/detector.cpp fltCompactAtBoot). */
void det_store_compact(void) { fltCompactAtBoot(); }

#undef setup
#undef loop

// ---------------------------------------------------------------------------
// The filter list from the mesh console and the mesh (rb_hooks.h): the phone
// app and the home dashboard set this Detector's list the way they set an
// OUI-SPY detector's. The wire types are this Detector's FilterType values: it matches 0-5
// and 8-11; 6 and 7 (Wi-Fi probe and beacon OUIs) it skips.
namespace {

bool s_detRunning = false;

// The presets and the list's bookkeeping (det_presets.h): no radio in it, so the host test
// (test/host/det_preset_test.cpp) runs the same code against stand-ins for the raw detector.
#include "det_presets.h"

} // namespace

int rb_det_filters_apply(uint8_t op, const uint8_t *rec, uint16_t len, uint8_t &skipped)
{
    skipped = 0;
    if (!s_detRunning) return -1;
    std::vector<TargetFilter> in;
    uint16_t off = 0;
    while (off + 4 <= len) {
        uint8_t type = rec[off], idLen = rec[off + 2], descLen = rec[off + 3];
        off += 4;
        if (off + idLen + descLen > len || !idLen) return -2;
        const char *id = (const char *)(rec + off);
        const char *desc = (const char *)(rec + off + idLen);
        off += idLen + descLen;
        if ((type > FT_META_COMPOSITE && type < FT_SERVICE_UUID_128) || type > FT_LAST) { skipped++; continue; }
        TargetFilter f;
        f.type = (FilterType)type;
        f.identifier = storedId(type, id, idLen);
        f.isFullMAC = type == FT_FULL_MAC;
        for (uint8_t i = 0; i < descLen; i++) f.description += desc[i];
        if (!f.description.length()) f.description = String(filterTypeCode(f.type)) + ": " + f.identifier;
        in.push_back(f);
    }
    if (off != len) return -2;
    if (!pauseScan()) return RB_BUSY;
    int n = 0;
    if (op == RB_FOP_SET) {
        targetFilters = in;
        n = (int)in.size();
    } else if (op == RB_FOP_ADD) {
        for (const TargetFilter &f : in) {
            bool exists = false;
            for (const TargetFilter &g : targetFilters) if (sameFilter(g, f.type, f.identifier)) { exists = true; break; }
            if (!exists) { targetFilters.push_back(f); n++; }
        }
    } else {
        for (const TargetFilter &f : in) {
            for (size_t j = 0; j < targetFilters.size();) {
                if (sameFilter(targetFilters[j], f.type, f.identifier)) { targetFilters.erase(targetFilters.begin() + j); n++; }
                else j++;
            }
        }
    }
    saveConfiguration();
    return n;
}

int rb_det_preset(const char *name)
{
    return s_detRunning ? presetOn(name) : -1;
}

int rb_det_filters_records(uint8_t *out, uint16_t max, bool desc)
{
    if (!s_detRunning) return -1;
    uint16_t n = 0;
    for (const TargetFilter &f : targetFilters) {
        String id = f.identifier;
        if (f.type == FT_MAC_PREFIX || f.type == FT_FULL_MAC) {
            id.replace(":", "");
            id.replace("-", "");
            id.toUpperCase();
        }
        uint8_t idLen = (uint8_t)min<size_t>(id.length(), 40);   // FILTER_ID_MAX: a 128-bit UUID, company data
        uint8_t dLen = desc ? (uint8_t)min<size_t>(f.description.length(), 48) : 0;
        if (!idLen) continue;
        if (n + 4 + idLen + dLen > max) break;
        out[n++] = (uint8_t)f.type;
        out[n++] = f.type == FT_FULL_MAC ? 1 : 0;
        out[n++] = idLen;
        out[n++] = dLen;
        memcpy(out + n, id.c_str(), idLen);
        n += idLen;
        for (uint8_t i = 0; i < dLen; i++) {
            char c = f.description[i];
            out[n++] = (uint8_t)((unsigned char)c < 0x20 ? ' ' : c);
        }
    }
    return n;
}

// ---------------------------------------------------------------------------
// The Detector's controls (rb_modectl.h): the Recon's screen, console and app
// in place of its web page.
#include "rb_modectl.h"

namespace {

// The device list is filled from the NimBLE task; it is copied only while
// the 2 s scan of each 3 s cycle is idle, into a PSRAM snapshot.
RbDetDev *s_devSnap;
int s_devSnapN;
constexpr int DEV_SNAP_MAX = 64;
uint32_t s_devSnapMs;
bool s_devSnapDirty = true;

void devSnapshot(bool force) {
    if (!s_detRunning) { s_devSnapN = 0; return; }
    if (!s_devSnap) s_devSnap = (RbDetDev *)heap_caps_calloc(DEV_SNAP_MAX, sizeof(RbDetDev), MALLOC_CAP_SPIRAM);
    if (!s_devSnap) return;
    uint32_t now = millis();
    if (!force && !s_devSnapDirty && now - s_devSnapMs < 2000) return;
    if (pBLEScan && pBLEScan->isScanning()) {
        if (!force) return;
        pBLEScan->stop();   // the loop starts it again within 3 s
    }
    s_devSnapMs = now;
    s_devSnapDirty = false;
    int n = 0;
    for (size_t i = 0; i < devices.size() && n < DEV_SNAP_MAX; i++) {
        const DeviceInfo &d = devices[i];
        RbDetDev &o = s_devSnap[n];
        strlcpy(o.mac, d.macAddress.c_str(), sizeof(o.mac));
        o.rssi = d.rssi;
        o.ago_ms = now - d.lastSeen;
        strlcpy(o.alias, getDeviceAlias(d.macAddress).c_str(), sizeof(o.alias));
        String f = d.filterDescription;
        if (!f.length() && d.matchedFilter) f = d.matchedFilter;
        strlcpy(o.filter, f.c_str(), sizeof(o.filter));
        // newest first
        int j = n++;
        while (j > 0 && s_devSnap[j - 1].ago_ms > o.ago_ms) { std::swap(s_devSnap[j], s_devSnap[j - 1]); j--; }
    }
    s_devSnapN = n;
}

} // namespace

bool det_running(void) { return s_detRunning; }
int det_filter_count(void) { return s_detRunning ? (int)targetFilters.size() : -1; }

const char *det_preset_name(int i) {
    return i >= 0 && i < RB_NPRESETS ? k_rbPresets[i].name : nullptr;
}

int det_preset_state(const char *name) { return s_detRunning ? presetState(name) : -1; }
int det_preset_remove(const char *name) { return s_detRunning ? presetOff(name) : -1; }
int det_preset_all(bool on) { return s_detRunning ? presetsAll(on) : -1; }
int det_other_filters(void) { return s_detRunning ? othersCount() : -1; }
int det_clear_others(void) { return s_detRunning ? othersClear() : -1; }

bool det_beep(void) { return s_detRunning && buzzerEnabled; }
void det_set_beep(bool on) {
    if (!s_detRunning) return;
    buzzerEnabled = on;
    preferences.begin("ouispy", false);   /* that key alone: saveConfiguration writes every filter */
    preferences.putBool("buzzerEnabled", on);
    preferences.end();
}

/* The board's one beep switch (`audio`, the app's Buzzer under "On a detection", the Recon's
   SETTINGS BUZZER) sets the Detector's own beep with it, whichever mode runs: saved for the
   Detector's next start, and live if it runs now. Without this a board muted once on its own
   (the Detector's BEEP) stayed silent with the app's switch on. det_beep_pref: as saved. */
bool det_beep_pref(void) { return buzzerEnabled; }
void det_set_beep_pref(bool on) {
    buzzerEnabled = on;
    Preferences p;
    p.begin("ouispy", false);
    p.putBool("buzzerEnabled", on);
    p.end();
}

int det_device_count(void) { devSnapshot(false); return s_devSnapN; }

int det_device(int i, RbDetDev *out) {
    if (i == 0) devSnapshot(false);
    if (i < 0 || i >= s_devSnapN) return 0;
    *out = s_devSnap[i];
    return 1;
}

int det_alias(const char *mac, const char *alias) {
    if (!s_detRunning || !mac || strlen(mac) < 17) return 0;
    String m(mac);
    m.toLowerCase();
    if (!setDeviceAlias(m, String(alias ? alias : ""))) return -1;   /* the list is full */
    saveDeviceAliases();
    s_devSnapDirty = true;
    return 1;
}

bool det_clear_devices(void) {
    if (!s_detRunning || !pauseScan()) return false;
    clearDetectedDevices();
    s_devSnapN = 0;
    s_devSnapDirty = true;
    return true;
}

bool det_clear_filters(void) {
    if (!s_detRunning || !pauseScan()) return false;
    targetFilters.clear();
    saveConfiguration();
    return true;
}

void det_session(int *live, bool *prev, uint32_t *prev_bytes) {
    *live = s_detRunning ? bleDetCount : 0;
    *prev = s_detRunning && blePrevExists;
    *prev_bytes = s_detRunning ? (uint32_t)blePrevBytes : 0;
}
void det_clear_live(void) { if (s_detRunning) { bleDetCount = 0; bleSessionDirty = true; } }
void det_clear_prev(void) {
    if (!s_detRunning) return;
    if (bleSpiffsReady && SPIFFS.exists(BLE_PREV_FILE)) SPIFFS.remove(BLE_PREV_FILE);
    bleRefreshPrevMeta();
}

// Exported mode entry points (called from main.cpp)
void detector_setup() {
    s_detRunning = true;
    ouispy_mode_preamble("MODE 1 DETECTOR");
    detector_ns_setup();
    ouispy_log_ap_state("MODE 1 DETECTOR", /*expectAP=*/true);
}
void detector_loop()  { detector_ns_loop(); }
void detector_stop() {
    s_detRunning = false;
    // The mode's globals live in this file's anonymous namespace, so they are
    // reachable unqualified here. Stop mode-specific resources; the manager's
    // releaseRadios() then deinits NimBLE and powers WiFi down after we return.
    if (pBLEScan) {
        bool stopped = pBLEScan->stop();                   // waits for a report being handed over (rb_scan.cpp)
        pBLEScan->setAdvertisedDeviceCallbacks(nullptr);   // live switch: no stale callback
        if (stopped) pBLEScan->clearResults();             // refused: the next start clears them
    }
    s_devSnapN = 0;
#ifdef BOARD_OUISPY_RECON
    beepsOff();
    if (s_devNew || s_devSeen) {           // only what changed; the scan is stopped above
        s_devNew = false;
        s_devSeen = false;
        saveDetectedDevices();
    }
#else
    saveDetectedDevices();
#endif
    currentMode = CONFIG_MODE;
    newMatchFound = false;
    detectorDNS.stop();
    server.end();
    strip.clear();
    strip.show();
}

#endif // RB_MODE_DETECTOR
