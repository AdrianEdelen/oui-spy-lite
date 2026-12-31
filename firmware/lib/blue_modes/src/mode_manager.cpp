/*
 * OUI SPY - Mode manager
 *
 * Owns the mode registry and the exclusive-activation state machine that the
 * pager UI (and, on the XIAO, the loop) drive. Registry order is pager order.
 */
#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <NimBLEDevice.h>
#include <esp_heap_caps.h>

#include "mode_iface.h"
#include "modes.h"
#include "rb_config.h"
#include "rb_out_redirect.h"   /* Serial = USB + the Bluetooth console */

#include "rb_hooks.h"
#include "rb_buzz.h"          /* rb_buzz_tones_stop: releaseRadios; rb_buzz_mode_octaves */
#include <string.h>

volatile bool rb_mode_starting;   /* rb_hooks.h rb_delay: a starting mode's delays are short */
volatile bool rb_mode_quit;       /* rb_hooks.h: the running mode's tasks end themselves */

/* ---------------------------------------------------------------------------
 * The running mode's tasks (rb_hooks.h rb_task_create), so a live switch can
 * end them: each ends itself at its next delay once rb_mode_quit is set. */
namespace {
constexpr int kMaxTasks = 8;
struct ModeTask { TaskHandle_t h; volatile bool gone; char name[16]; };
ModeTask s_tasks[kMaxTasks];
int s_ntasks;
portMUX_TYPE s_taskMux = portMUX_INITIALIZER_UNLOCKED;
}

BaseType_t rb_task_create(TaskFunction_t fn, const char *name, uint32_t stack, void *arg, UBaseType_t prio,
                          TaskHandle_t *out, BaseType_t core)
{
    TaskHandle_t h = nullptr;
    BaseType_t r = xTaskCreatePinnedToCore(fn, name, stack, arg, prio, &h, core);
    if (out) *out = h;
    if (r == pdPASS && h) {
        portENTER_CRITICAL(&s_taskMux);
        if (s_ntasks < kMaxTasks) {
            s_tasks[s_ntasks].h = h;
            s_tasks[s_ntasks].gone = false;
            strlcpy(s_tasks[s_ntasks].name, name ? name : "?", sizeof(s_tasks[0].name));
            s_ntasks++;
        }
        portEXIT_CRITICAL(&s_taskMux);
    } else {
        Serial.printf("[MODEMGR] task '%s' not created (internal RAM: %u free)\n", name ? name : "?",
                      (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    }
    return r;
}

void rb_task_quit_point(void)
{
    TaskHandle_t me = xTaskGetCurrentTaskHandle();
    for (int i = 0; i < s_ntasks; ++i) {
        if (s_tasks[i].h == me && !s_tasks[i].gone) {
            s_tasks[i].gone = true;
            vTaskDelete(nullptr);          /* never returns */
        }
    }
}

/* Ends the mode's tasks: they end themselves at their next delay; one still
 * blocked (on a queue, holding nothing) after 1.5 s is deleted. */
static void endModeTasks(void)
{
    if (!s_ntasks) return;
    rb_mode_quit = true;
    uint32_t t0 = millis();
    for (;;) {
        bool all = true;
        for (int i = 0; i < s_ntasks; ++i) all = all && s_tasks[i].gone;
        if (all || millis() - t0 > 1500) break;
        ::delay(10);
    }
    for (int i = 0; i < s_ntasks; ++i) {
        if (!s_tasks[i].gone) {
            Serial.printf("[MODEMGR] task '%s' blocked: deleted\n", s_tasks[i].name);
            vTaskDelete(s_tasks[i].h);
            s_tasks[i].gone = true;
        }
    }
    ::delay(20);                           /* let the idle task free their stacks */
    s_ntasks = 0;
}

namespace {

const ModeDef kModes[] = {
#if RB_MODE_DETECTOR
    { "detector",  "DETECTOR",       "BLE alert tool for specific devices",
      detector_setup,             detector_loop,             detector_stop },
#endif
#if RB_MODE_FOXHUNTER
    { "foxhunter", "FOXHUNTER",      "RSSI proximity tracker",
      foxhunter_setup,            foxhunter_loop,            foxhunter_stop },
#endif
#if RB_MODE_PCAP
    { "pcap",      "PCAP",           "Passive WiFi packet capture (Wireshark-ready)",
      pcap_setup,                 pcap_loop,                 pcap_stop },
#endif
#if RB_MODE_SKYSPY
    { "skyspy",    "SKY SPY",        "Drone Remote ID monitor",
      skyspy_setup,               skyspy_loop,               skyspy_stop },
#endif
#if RB_MODE_BLESNIFF
    { "blesniff",  "BLE SNIFF",      "Passive BLE advertising capture (Wireshark-ready)",
      blesniff_setup,             blesniff_loop,             blesniff_stop },
#endif
#if RB_MODE_AXEOFF
    { "axeoff",    "AXEOFF",         "Headless Axon detector (beep-only)",
      axeoff_setup,               axeoff_loop,               axeoff_stop },
#endif
#if RB_MODE_FLOCKYOU             /* near the end: the user's order */
    { "flock-wifi","FLOCK-YOU WIFI", "Promiscuous 2.4GHz surveillance sniffer",
      flockyou_promiscious_setup, flockyou_promiscious_loop, flockyou_promiscious_stop },
#endif
#if RB_MODE_MESHNODE
    { "mesh",      "MESH NODE",      "OUI-SPY Mesh relay / home node, no scanning",
      meshnode_setup,             meshnode_loop,             meshnode_stop },
#endif
};
constexpr int kModeCount = sizeof(kModes) / sizeof(kModes[0]);

int gActive = -1;  // -1 == IDLE

/* Each mode's sounds, up this many octaves on a board whose piezo is known (rb_buzz.h: the Recon's,
 * loudest at 4 kHz; nothing moves on the OUI SPY): its tunes as they were, nearer the resonance, each
 * mode's alert on or near it. The Detector's 2 kHz hit goes to 4 kHz; Foxhunter's 1 kHz proximity,
 * acquired and solid beeps to 4 kHz (its 1.9 and 2.2 kHz ready pair one octave, to 3.8 and 4.4); Sky
 * Spy's 1 kHz drone beeps to 4 kHz, its heartbeat to 2.4; AXEOFF's detection run to 2.1-5.3 kHz;
 * Flock-You's tiers to 1.2-5.6 kHz, the top tier's chirp 4 then 5.6; PCAP's and BLE Sniff's 1.5 kHz
 * ready chirp to 3 kHz. Two octaves where a mode's top note is low enough: no note passes RB_PIEZO_TOP
 * but the ones that go up fewer. */
uint8_t loudOctaves(const char* id) {
    static const struct { const char* id; uint8_t oct; } k[] = {
        { "detector", 1 }, { "foxhunter", 2 }, { "pcap", 1 }, { "skyspy", 2 },
        { "blesniff", 1 }, { "axeoff", 2 }, { "flock-wifi", 1 },
    };
    for (const auto& e : k)
        if (!strcmp(e.id, id)) return e.oct;
    return 0;  // the mesh node: no sounds of its own
}

} // namespace

namespace ModeManager {

void begin() {
    gActive = -1;
    Serial.println("[MODEMGR] ready (IDLE)");
}

int count() { return kModeCount; }

const ModeDef& at(int i) { return kModes[i]; }

int activeIndex() { return gActive; }

void releaseRadios() {
#ifdef BOARD_OUISPY_RECON
    // The Recon switches modes live: the phone link's GATT server lives on
    // NimBLE and the mesh's ESP-NOW on the STA, so neither goes down. The
    // mode's scan, its callbacks and its promiscuous capture do.
    if (NimBLEDevice::getInitialized()) {
        NimBLEScan* sc = NimBLEDevice::getScan();
        if (sc) {
            /* stop() whether or not a scan runs: it waits for a report being handed to
             * NimBLE and drops a timed scan's end still queued (rb_scan.cpp), so the
             * results can go here without one of them freed twice; a stop refused (a
             * hand-over that would not end) leaves them for the next start */
            bool stopped = sc->stop();
            sc->setAdvertisedDeviceCallbacks(nullptr);
            if (stopped) sc->clearResults();
        }
    }
    esp_wifi_set_promiscuous(false);
    esp_wifi_set_promiscuous_rx_cb(nullptr);
    wifi_promiscuous_filter_t all = { .filter_mask = WIFI_PROMIS_FILTER_MASK_ALL };
    esp_wifi_set_promiscuous_filter(&all);
    wifi_mode_t m = WIFI_MODE_NULL;
    if (esp_wifi_get_mode(&m) == ESP_OK && (m == WIFI_MODE_AP || m == WIFI_MODE_APSTA))
        esp_wifi_set_mode(WIFI_MODE_STA);  // a mode's own AP goes; the mesh keeps the STA
#ifdef BOARD_OUISPY_XIAO
#define MM_BUZZER 3                        // the OUI SPY board's buzzer (ouispy/platformio.ini)
#else
#define MM_BUZZER 40                       // the Recon's: carrier BZ1
#endif
    rb_buzz_tones_stop();                  // the buzzer quiet: a mode's tones still queued go too (rb_buzz.h)
    ledcDetachPin(MM_BUZZER);
    pinMode(MM_BUZZER, OUTPUT);
    digitalWrite(MM_BUZZER, LOW);
    Serial.println("[MODEMGR] radios released (phone link and mesh kept)");
    return;
#endif
    // BLE: only deinit if a mode actually brought the stack up.
    if (NimBLEDevice::getInitialized()) {
        NimBLEDevice::deinit(true);
    }
    // WiFi: drop promiscuous, AP and STA, then power the radio down so the
    // next mode's setup() starts from a known-clean state.
    esp_wifi_set_promiscuous(false);
    WiFi.softAPdisconnect(true);
    WiFi.disconnect(true, true);
    WiFi.mode(WIFI_OFF);
    delay(100);
    Serial.println("[MODEMGR] radios released");
}

void deactivate() {
    if (gActive < 0) return;
    const ModeDef& m = kModes[gActive];
    Serial.printf("[MODEMGR] stopping '%s'\n", m.id);
    rb_mode_quit = true;      // its tasks end at their next delay
    if (NimBLEDevice::getInitialized()) {   // a scan in progress unblocks them
        NimBLEScan* sc = NimBLEDevice::getScan();
        if (sc && sc->isScanning()) sc->stop();
    }
    endModeTasks();           // before stop(): it frees what they use
    if (m.stop) m.stop();
    releaseRadios();
    rb_buzz_mode_octaves(0);  // its pitches gone with it
    gActive = -1;
    rb_mode_quit = false;
    Serial.printf("[MODEMGR] '%s' stopped (internal RAM: %u free)\n", m.id,
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}

void activate(int i) {
    if (i < 0 || i >= kModeCount) {
        Serial.printf("[MODEMGR] activate: bad index %d\n", i);
        return;
    }
    if (i == gActive) return;  // already running
    deactivate();              // stop current + release radios
    Serial.printf("[MODEMGR] starting '%s'\n", kModes[i].id);
    gActive = i;
    rb_mode_quit = false;
    rb_buzz_mode_octaves(loudOctaves(kModes[i].id));  // before its first sound (its start tune)
    rb_mode_starting = true;
    kModes[i].setup();
    rb_mode_starting = false;
    rb_mode_no_ap();           // no AP on the Recon unless `webui 1` (mode_utils.cpp)
}

void tick() {
    if (gActive >= 0) {
        kModes[gActive].loop();
    }
}

} // namespace ModeManager
