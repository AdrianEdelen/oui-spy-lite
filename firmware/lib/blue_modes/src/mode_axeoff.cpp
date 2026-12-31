#include "rb_config.h"
#if RB_MODE_AXEOFF
/*
 * Mode 7: AXEOFF — headless Axon detector
 *
 * Passive, beep-only detector for Axon surveillance gear (body cameras,
 * Taser 7/10, Signal sidearm, Axon Fleet). Wraps the standalone firmware
 * from colonelpanichacks/axeoff in an anonymous namespace. No AP, no web
 * server, no NVS config — the buzzer is the entire UX. Time-sliced BLE-first
 * radio schedule; both radios fully passive (BLE passive scan + WiFi
 * promiscuous listen only).
 */

// All includes from the original firmware must be OUTSIDE the namespace
// so they get external linkage. Re-inclusions inside the namespace are
// no-ops thanks to header guards.
#include <Arduino.h>
#include <WiFi.h>
#include "esp_wifi.h"
#include <esp_log.h>
#include <esp_mac.h>
#include <NimBLEDevice.h>
#include <NimBLEScan.h>
#include <NimBLEAdvertisedDevice.h>
#include "modes.h"

// Rename setup/loop so they don't collide with the unified main.cpp's
// Arduino entry points (and the other modes' wrapped setup/loop).
#define setup axeoff_ns_setup
#define loop  axeoff_ns_loop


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
#include "raw/axeoff.cpp"
} // anonymous namespace
#include "rb_buzz_modes_end.h"
#undef Serial
#undef delay
#undef vTaskDelay
#undef xTaskCreatePinnedToCore
#undef esp_wifi_set_channel

#undef setup
#undef loop

void axeoff_setup() {
    // Mode 7 has NO AP (passive sniffing only), but still touches the radio.
    // The preamble matters so a prior mode's leftover softAP state can't
    // reappear on this boot.
    ouispy_mode_preamble("MODE 7 AXEOFF");
    axeoff_ns_setup();
    ouispy_log_ap_state("MODE 7 AXEOFF", /*expectAP=*/false);
}
void axeoff_loop()  { axeoff_ns_loop(); }
void axeoff_stop()  {
    // The mode's globals live in this file's anonymous namespace, so they are
    // reachable unqualified here. Stop mode-specific resources; the manager's
    // releaseRadios() then deinits NimBLE and powers WiFi down after we return.
    if (pBLEScan) {
        if (pBLEScan->isScanning()) pBLEScan->stop();
        pBLEScan->setAdvertisedDeviceCallbacks(nullptr);   // live switch: no stale callback
    }
    esp_wifi_set_promiscuous(false);
    esp_wifi_set_promiscuous_rx_cb(nullptr);
    g_promiscArmed = false;
    g_phase = PHASE_BLE;
    audioToneStop();
}

#endif // RB_MODE_AXEOFF
