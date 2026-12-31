/*
 * rb_hooks.h - what a Unified Blue mode sees of the OUI-SPY Mesh layer.
 *
 * The mode wrappers (mode_*.cpp) compile each raw mode with two macros:
 *   Serial               -> rb_serial: writes go to the console (USB, and the
 *                           Bluetooth console while a phone is paired:
 *                           rb_out.h); reads get only the lines the mesh
 *                           console did not claim.
 *   esp_wifi_set_channel -> rb_wifi_set_channel: the radio arbiter. While
 *                           the mesh visits its channel the mode's hop is
 *                           remembered and applied when the visit ends.
 * and the modes that detect something report it with rb_detection() (any
 * task: queued, rate-limited and sent in loop context).
 *
 * Implemented in lib/oui_mesh (rb_mesh.cpp).
 */
#pragma once

#include <Arduino.h>
#include <esp_wifi.h>

#include "rb_out.h"

/* Filter types on the mesh (ouispy-detector FilterType, wire values). */
enum : uint8_t {
    RB_FT_OUI = 0, RB_FT_MAC = 1, RB_FT_CID = 2, RB_FT_SVC = 3, RB_FT_NAME = 4,
    RB_FT_META = 5, RB_FT_PROBE = 6, RB_FT_BEACON = 7,
    RB_FT_UUID128 = 8, RB_FT_MFRDATA = 9, RB_FT_NAMEPFX = 10, RB_FT_NAMEPAT = 11,
    RB_FT_LAST = RB_FT_NAMEPAT,
};

/* A device a mode matched. mac "aa:bb:cc:dd:ee:ff", match = what matched
 * (OUI, company ID, name...), desc = a short label. Call on every hit: the
 * layer reports a new device at once and then a signal update at most every
 * 10 s while it stays in view. Safe from the WiFi and NimBLE tasks. */
void rb_detection(const char *mac, const char *match, const char *desc, int rssi,
                  uint8_t type, bool wifi);

/* Drone Remote ID producers (Sky Spy): frames and adverts for the mesh's
 * Remote ID decoder (rid.cpp), which reports drones as "RID {...}" lines and
 * floods them over the mesh. Heap-free, any task. rb_rid_ble returns where the
 * advert's messages go (rid.h RidRoute), routed even while the mesh is paused
 * (then not reported): below 0 no drone's (a DroneScout bridge's own Remote
 * ID, or a bridge's message for a drone it has not named yet), 0 the drone on
 * the advert's own address, 1 a drone a bridge relays, kept under [to] (the
 * address made from its ID; given in the order printed). */
void rb_rid_wifi(const uint8_t *frame, int len, int8_t rssi);
int rb_rid_ble(const uint8_t *adv, int len, const uint8_t mac[6], int8_t rssi, uint8_t to[6]);
/* A DroneScout bridge's Remote ID advert (rid.cpp ridDsBridgeAdvert: its ping,
 * or any Remote ID from an address that sent one): the Detector's Remote ID
 * filter names it the bridge, never a drone. */
bool rb_ds_bridge_adv(const uint8_t *adv, int len, const uint8_t mac[6]);

esp_err_t rb_wifi_set_channel(uint8_t primary, wifi_second_chan_t second);

/* The running Detector's own filter list (mode_detector.cpp), for the mesh
 * console's mfbegin/mfadd/mfdel self ... mfend, `preset`, `filters` and the
 * same commands arriving over the mesh. Records are the mesh wire format
 * (type, flags, id length, desc length, id, desc). The Detector matches BLE
 * types 0-5 (OUI, MAC, CID, SVC, NAME, META) and 8-11 (UUID, MFR, PFX, PAT);
 * 6 and 7 (Wi-Fi probe and beacon OUIs) are skipped and counted. All return -1 when the Detector is not the running mode, and -4
 * when its scan would not stop for the change (nothing changed: try again).
 * Call from the shell loop. */
enum : uint8_t { RB_FOP_SET = 0, RB_FOP_ADD = 1, RB_FOP_DEL = 2 };
int rb_det_filters_apply(uint8_t op, const uint8_t *rec, uint16_t len, uint8_t &skipped);
/* Preset by name ("axon", "meta", "trackers"...): filters added, -2 unknown,
 * -3 the preset has nothing a BLE detector can match (e.g. verkada). */
int rb_det_preset(const char *name);
/* The list as wire records; desc = false leaves the descriptions out (for a
 * list too long for one mesh transfer). Bytes written, -1 not running. */
int rb_det_filters_records(uint8_t *out, uint16_t max, bool desc);

/* USB serial as the modes see it. */
class RbSerial : public Stream {
public:
    void begin(unsigned long baud) { rb_out.begin(baud); }
    void setTxTimeoutMs(uint32_t ms) { rb_out.setTxTimeoutMs(ms); }
    int available() override;
    int read() override;
    int peek() override;
    void flush() override { rb_out.flush(); }
    size_t write(uint8_t c) override { return rb_out.write(c); }
    size_t write(const uint8_t *b, size_t n) override { return rb_out.write(b, n); }
    using Print::write;
    operator bool() const { return (bool)rb_out; }
    /* The console hands over a line the mesh did not claim (with its '\n'). */
    void feed(const char *text, size_t n);
};
extern RbSerial rb_serial;

/* A mode's own delay() (each wrapper maps it here around its firmware):
 * while the mode is starting, at most 50 ms. The original firmwares wait
 * seconds in setup() for a serial monitor and to show off the LED and
 * buzzer (Detector: about 9 s); on the Recon that froze the screen on
 * STARTING. After setup, delays are as written. */
extern volatile bool rb_mode_starting;

/* Live mode switching (mode_manager.cpp): a mode's tasks are created through
 * rb_task_create (each wrapper maps xTaskCreatePinnedToCore here), so the
 * manager knows them. When the mode stops, rb_mode_quit is set and each of
 * its tasks ends itself at its next delay() / vTaskDelay(); one still blocked
 * (on a queue) after 1.5 s is deleted there. */
extern volatile bool rb_mode_quit;
void rb_task_quit_point(void);   /* ends the calling task if it is a stopping mode's */
BaseType_t rb_task_create(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, UBaseType_t prio,
                          TaskHandle_t *out, BaseType_t core);
static inline void rb_vTaskDelay(TickType_t t)
{
    if (rb_mode_quit) rb_task_quit_point();
    vTaskDelay(t);
}
static inline void rb_delay(unsigned long ms)
{
    if (rb_mode_quit) rb_task_quit_point();
    ::delay(rb_mode_starting && ms > 50 ? 50 : ms);
}
