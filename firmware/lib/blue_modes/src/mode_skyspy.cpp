#include "rb_config.h"
#if RB_MODE_SKYSPY
/*
 * Mode 5: Sky Spy - Open Drone ID Detector
 * Monitors WiFi and BLE for FAA Remote ID broadcasts from drones.
 * Ported from classic ESP32 BLE to NimBLE via compatibility macros.
 * Wraps the original Sky-Spy firmware in an anonymous namespace.
 */

// All includes (outside namespace) - NimBLE instead of classic BLE
#include <Arduino.h>
#include <HardwareSerial.h>
#include <NimBLEDevice.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_event.h>
#include <nvs_flash.h>
#include "opendroneid.h"
#include "odid_wifi.h"
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <Preferences.h>
#include "modes.h"

// Rename setup/loop
#define setup skyspy_ns_setup
#define loop  skyspy_ns_loop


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
#include "raw/skyspy.cpp"
} // anonymous namespace
#include "rb_buzz_modes_end.h"
#undef Serial
#undef delay
#undef vTaskDelay
#undef xTaskCreatePinnedToCore
#undef esp_wifi_set_channel

#undef setup
#undef loop

void skyspy_setup() {
    // Mode 5 has NO AP (WIFI_STA + promiscuous for Remote-ID capture), but
    // still touches the radio, so we run the same preamble.
    ouispy_mode_preamble("MODE 5 SKY SPY");
    skyspy_ns_setup();
    ouispy_log_ap_state("MODE 5 SKY SPY", /*expectAP=*/false);
}
void skyspy_loop()  { skyspy_ns_loop(); }
// Live switch (ModeManager): its three tasks have ended by now (rb_task_create);
// the scan, capture and queue go, the buzzer state resets.
void skyspy_stop() {
    if (pBLEScan) {
        pBLEScan->stop();
        pBLEScan->setAdvertisedDeviceCallbacks(nullptr);
    }
    esp_wifi_set_promiscuous(false);
    esp_wifi_set_promiscuous_rx_cb(nullptr);
    // The handle goes first, then the queue: a callback already past its check (it copies
    // the handle) finishes its send meanwhile. Deleted first and cleared after, a send
    // in flight could land in a freed queue.
    if (QueueHandle_t q = printQueue) {
        printQueue = nullptr;
        vTaskDelay(pdMS_TO_TICKS(50));
        vQueueDelete(q);
    }
    rb_buzz_tones_stop();   // its tones still queued dropped, the one sounding cut (rb_buzz.h)
    digitalWrite(LED_PIN, HIGH);
    device_in_range = trigger_detection_beep = trigger_heartbeat_beep = false;
}

#endif // RB_MODE_SKYSPY
