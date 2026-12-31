#include "rb_config.h"
#if RB_MODE_FLOCKYOU
/*
 * Mode 3: Flock-You — Promiscuous WiFi Edition
 *
 * Passive 2.4 GHz promiscuous-mode detector for Flock Safety surveillance
 * infrastructure. Wraps the standalone firmware from the `promiscious`
 * branch of colonelpanichacks/flock-you in an anonymous namespace.
 *
 * Detection methods (no AP, no BLE transmit — both radios passive):
 *   - addr2 OUI match  (transmitter-side, union of @NitekryDPaul community
 *                       list and firmware-dump OUIs)
 *   - addr1 OUI match  (receiver-side, @NitekryDPaul's sleeper-catch)
 *   - wildcard probe   (probe req + zero-length SSID + known OUI, the
 *                       DeFlockJoplin high-precision signature; tier 4 when
 *                       the community IE fingerprint also matches)
 *   - BLE advert match (firmware-derived: Penguin/FS-battery names, XUNTONG
 *                       0x09C8 mfg data, Flock/Raven GATT service UUIDs)
 *
 * Outputs:
 *   - Live Flask-compatible JSON over USB-CDC (one line per detection)
 *   - SPIFFS-persisted session with CRC envelope; the host can pull it
 *     back via the CMD:* protocol (CMD:DUMP_PREV / CMD:DUMP_LIVE etc.)
 */

// All includes from the original firmware must be OUTSIDE the namespace
// so they get external linkage. Re-inclusions inside the namespace are
// no-ops thanks to header guards.
#include <Arduino.h>
#include <WiFi.h>
#include "esp_wifi.h"
#include <ctype.h>
#include <string.h>
#include <SPIFFS.h>
#include <Preferences.h>
#include <NimBLEDevice.h>   // BLE side of the Flock-You union signature set
#include "modes.h"
#include "rb_modectl.h"

// Rename setup/loop so they don't collide with the unified main.cpp's
// Arduino entry points (and the other modes' wrapped setup/loop).
#define setup flockyou_promiscious_ns_setup
#define loop  flockyou_promiscious_ns_loop


// Mesh layer hooks (rb_hooks.h): USB lines the mesh console does not claim,
// and channel changes through the radio arbiter.
#include "rb_hooks.h"
#ifdef BOARD_OUISPY_RECON
#include "rb_wd_nimble.h"   /* outside the namespace: wdOn() / wdBleAdvert() link to rb_wardrive.cpp */
#endif
// The piezo's calls through the board's BUZZER gate (rb_buzz_modes.h): muted is silent at once.
#include "rb_buzz_modes.h"
#define Serial rb_serial
#define delay rb_delay
#define vTaskDelay rb_vTaskDelay
#define xTaskCreatePinnedToCore rb_task_create
#define esp_wifi_set_channel rb_wifi_set_channel
namespace {
#include "raw/flockyou_promiscious.cpp"
} // anonymous namespace
#include "rb_buzz_modes_end.h"
#undef Serial
#undef delay
#undef vTaskDelay
#undef xTaskCreatePinnedToCore
#undef esp_wifi_set_channel

#undef setup
#undef loop

/* ---------------------------------------------- prefixes on / off (rb_modectl.h) */
static bool s_fyRunning;
static_assert(OUI_COUNT <= 64, "one bit a prefix");

static void fyOuiLoad(void)
{
    Preferences p;
    p.begin("flockoui", true);
    oui_off_mask = p.getULong64("off", 0);
    p.end();
}

int flock_oui_count(void) { return (int)OUI_COUNT; }

bool flock_oui_get(int i, char out[9], bool *on, uint32_t *hits)
{
    if (i < 0 || i >= (int)OUI_COUNT) return false;
    if (i == 0 && !s_fyRunning) fyOuiLoad();
    strlcpy(out, target_ouis[i], 9);
    *on = !(oui_off_mask & (1ULL << i));
    *hits = oui_hits[i];
    return true;
}

/* A prefix ("00:03:7f", "00037F", "all") on or off; saved. Hits in this
 * session's table from a prefix turned off are dropped. -1 = not on the list. */
int flock_oui_set(const char *prefix, bool on)
{
    char want[9] = "";
    int k = 0;
    for (const char *c = prefix; *c && k < 8; ++c) {
        if (isxdigit((unsigned char)*c)) {
            if (k == 2 || k == 5) want[k++] = ':';
            want[k++] = (char)tolower((unsigned char)*c);
        }
    }
    want[k] = 0;
    bool all = !strcasecmp(prefix, "all");
    fyOuiLoad();
    uint64_t m = oui_off_mask;
    int n = 0;
    for (size_t i = 0; i < OUI_COUNT; ++i) {
        if (!all && strcmp(target_ouis[i], want)) continue;
        if (on) m &= ~(1ULL << i);
        else m |= 1ULL << i;
        ++n;
    }
    if (!n) return -1;
    oui_off_mask = m;
    Preferences p;
    p.begin("flockoui", false);
    p.putULong64("off", m);
    p.end();
    if (!on && s_fyRunning) {
        int w = 0;
        for (int r = 0; r < fyDetCount; ++r) {
            bool drop = false;
            for (size_t i = 0; i < OUI_COUNT; ++i)
                if ((m & (1ULL << i)) && !strncasecmp(fyDet[r].mac, target_ouis[i], 8)) { drop = true; break; }
            if (!drop) fyDet[w++] = fyDet[r];
        }
        if (w != fyDetCount) { fyDetCount = w; fyDirty = true; }
    }
    return n;
}

/* This session's catches (newest seen last), while the mode runs. */
int flock_hit_count(void) { return s_fyRunning ? fyDetCount : 0; }
bool flock_hit(int i, RbFlockHit *o)
{
    if (!s_fyRunning || i < 0 || i >= fyDetCount) return false;
    const FYDetection &d = fyDet[i];
    strlcpy(o->mac, d.mac, sizeof(o->mac));
    strlcpy(o->method, d.method, sizeof(o->method));
    strlcpy(o->ssid, d.ssid, sizeof(o->ssid));
    o->tier = d.tier;
    o->rssi = d.rssi;
    o->count = d.count;
    o->ago_ms = millis() - d.lastSeen;
    return true;
}

void flockyou_promiscious_setup() {
    fyOuiLoad();
    s_fyRunning = true;
    // Mode 3 has NO AP (promiscuous only), but still touches the radio.
    // The preamble matters so a prior mode's leftover softAP state can't
    // reappear on this boot.
    ouispy_mode_preamble("MODE 3 FLOCK-YOU");
    flockyou_promiscious_ns_setup();
    ouispy_log_ap_state("MODE 3 FLOCK-YOU", /*expectAP=*/false);
}
void flockyou_promiscious_loop()  { flockyou_promiscious_ns_loop(); }
// Live switch (ModeManager): capture and scan stop, the session is saved now
// (as the autosave would), the buzzer and LED are quiet.
void flockyou_promiscious_stop() {
    s_fyRunning = false;
    esp_wifi_set_promiscuous(false);
    esp_wifi_set_promiscuous_rx_cb(nullptr);
    if (NimBLEDevice::getInitialized()) {
        NimBLEScan* sc = NimBLEDevice::getScan();
        if (sc) { sc->stop(); sc->setAdvertisedDeviceCallbacks(nullptr); }
    }
    if (fySpiffsReady && fyDirty) fySaveSession();
#if USE_BUZZER
    digitalWrite(BUZZER_PIN, LOW);
#endif
#if USE_LED && !defined(USE_APA102_LED)
    ledSet(false);
#endif
    fyLastTargetSeen = 0;
}

#endif // RB_MODE_FLOCKYOU
