#include "rb_config.h"
#if RB_MODE_BLESNIFF
/*
 * Mode 6: BLE SNIFF - Passive BLE Advertising Capture
 *
 * Wraps the merged colonelpanichacks/ouispy-blesniff firmware in an anonymous
 * namespace so its symbols (config/scan/nordic_pcap/pcap_stream/session_pcap/
 * text_summary/web_dashboard) don't collide with any other mode's code.
 *
 * Slot: right after Sky Spy (mode 6). LINKTYPE_BLUETOOTH_LE_LL_WITH_PHDR
 * pcap over USB-CDC + text summary, dashboard at ouispy-blesniff /
 * sniffuntothem, 2 MB in-PSRAM session pcap.
 */

// All includes the merged file needs live OUTSIDE the anonymous namespace so
// they get external linkage. Re-inclusions inside the namespace are no-ops
// thanks to header guards.
#include <Arduino.h>
#include "ouispy_exp.h"
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_timer.h>
#include <esp_heap_caps.h>
#include <driver/ledc.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
#include <NimBLEDevice.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/semphr.h>
#include <sys/time.h>
#include <ctype.h>
#include <string.h>
#include <stdio.h>
#include "modes.h"

// Rename setup/loop so they don't collide with the Arduino entry points in
// main.cpp or the other modes' wrapped setup/loop.
#define setup blesniff_ns_setup
#define loop  blesniff_ns_loop


// Mesh layer hooks (rb_hooks.h): USB lines the mesh console does not claim,
// and channel changes through the radio arbiter.
#include "rb_hooks.h"
#ifdef BOARD_OUISPY_RECON
#include "rb_wd_nimble.h"   /* outside the namespace: wdOn() / wdBleAdvert() link to rb_wardrive.cpp */
#include "btle_ll.h"        /* a packet's CRC for the capture file */
#endif
// The piezo's calls through the board's BUZZER gate (rb_buzz_modes.h): muted is silent at once.
#include "rb_buzz_modes.h"
#define Serial rb_serial
#define delay rb_delay
#define vTaskDelay rb_vTaskDelay
#define xTaskCreatePinnedToCore rb_task_create
#define esp_wifi_set_channel rb_wifi_set_channel
namespace {
#include "raw/blesniff.cpp"
} // anonymous namespace
#include "rb_buzz_modes_end.h"
#undef Serial
#undef delay
#undef vTaskDelay
#undef xTaskCreatePinnedToCore
#undef esp_wifi_set_channel

#undef setup
#undef loop

static bool s_snfRunning;

// The Recon screen's live list (rb_live.h): one row per advert, from the
// dashboard ring, which only the web page's task drains (`webui 1`).
#include "rb_live.h"
#include "rb_modectl.h"
static scan::Frame* s_liveFrame;   // PSRAM scratch

static void liveAdv(const scan::Frame& f) {
    static const char* const k_pdu[7] = { "ADV_IND", "DIRECT", "NONCONN", "SCAN_REQ", "SCAN_RSP", "CONNECT", "SCAN_IND" };
    RbLiveRow r;
    memset(&r, 0, sizeof(r));
    r.ms = millis();
    r.idx = f.idx;
    r.kind = RBL_K_BLE;
    r.ch = f.channel == 0xFF ? 0 : f.channel;
    r.rssi = f.rssi;
    r.len = f.payload_len;
    r.txp = f.tx_power;
    r.atype = f.addr_type == scan::ADDR_PUBLIC ? 0 : f.addr_type == scan::ADDR_RANDOM_STATIC ? 1
            : f.addr_type == scan::ADDR_RANDOM_NRP ? 2 : f.addr_type == scan::ADDR_RANDOM_RPA ? 3 : 0;
    if (f.addr_type != scan::ADDR_PUBLIC) r.flags |= RBL_F_RANDOM;
    strlcpy(r.type, f.ll_pdu_type < 7 ? k_pdu[f.ll_pdu_type] : "ADV", sizeof(r.type));
    snprintf(r.src, sizeof(r.src), "%02X:%02X:%02X:%02X:%02X:%02X", f.addr[5], f.addr[4], f.addr[3], f.addr[2], f.addr[1], f.addr[0]);
    // AD structures: the name (0x09 complete, 0x08 short) and the company ID (0xFF)
    const uint8_t* p = f.payload;
    int n = f.payload_len;
    for (int o = 0; o + 1 < n;) {
        int l = p[o];
        if (!l || o + 1 + l > n) break;
        uint8_t t = p[o + 1];
        if ((t == 0x09 || (t == 0x08 && !r.name[0])) && l > 1) {
            int k = l - 1 < (int)sizeof(r.name) - 1 ? l - 1 : (int)sizeof(r.name) - 1;
            for (int i = 0; i < k; i++) { char c = (char)p[o + 2 + i]; r.name[i] = c >= 32 && c < 127 ? c : '.'; }
            r.name[k] = 0;
        } else if (t == 0xFF && l >= 3 && !r.pan) {
            r.pan = p[o + 2] | (p[o + 3] << 8);
        }
        o += 1 + l;
    }
    r.nraw = f.payload_len < RBL_RAW ? f.payload_len : RBL_RAW;
    memcpy(r.raw, f.payload, r.nraw);
    rb_live_push(RBL_MODE, r);
}

static void liveDrain() {
    if (rb_webui_on()) return;
    if (!rb_live_ready(RBL_MODE) && !rb_live_begin(RBL_MODE, 160)) return;
    if (!s_liveFrame) s_liveFrame = (scan::Frame*)heap_caps_malloc(sizeof(scan::Frame), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_liveFrame) return;
    for (int i = 0; i < 64 && scan::pop_dashboard(s_liveFrame); i++) liveAdv(*s_liveFrame);
}

void blesniff_setup() {
    ouispy_mode_preamble("MODE 6 BLESNIFF");
    blesniff_ns_setup();
    s_snfRunning = true;
    ouispy_log_ap_state("MODE 6 BLESNIFF", /*expectAP=*/true);
}
void blesniff_loop()  { blesniff_ns_loop(); liveDrain(); }

// ---------------------------------------------------------------------------
// The capture's controls (rb_modectl.h): the Recon's screen, console and app
// in place of the web page.
#include "rb_modectl.h"

bool snfctl_running(void) { return s_snfRunning; }

bool snfctl_status(RbCapStatus *st) {
    if (!s_snfRunning) return false;
    st->state = session_pcap::state_name();
    st->total = scan::total_adverts();
    st->pps = scan::adverts_per_sec();
    st->dropped = scan::dropped_pcap() + session_pcap::dropped();
    st->bytes = session_pcap::size();
    st->bytes2 = 0;
    st->cap = session_pcap::capacity();
    st->chan = 0;
    return true;
}

bool snfctl_session(const char *op) {
    if (!s_snfRunning) return false;
    if (!strcmp(op, "record")) return session_pcap::cmd_record();
    if (!strcmp(op, "pause")) return session_pcap::cmd_pause();
    if (!strcmp(op, "resume")) return session_pcap::cmd_resume();
    if (!strcmp(op, "stop")) return session_pcap::cmd_stop();
    if (!strcmp(op, "clear")) { scan::clear_ring(); return true; }
    if (!strcmp(op, "discard")) {
        // capdel * (mode_ctl.cpp): the stopped session goes, back to idle; the web page has no
        // such button
        if (session_pcap::state() != session_pcap::State::STOPPED || session_pcap::downloads_in_flight()) return false;
        xSemaphoreTake(session_pcap::g_lock, portMAX_DELAY);
        session_pcap::reset_ring_locked();
        session_pcap::g_state = session_pcap::State::IDLE;
        xSemaphoreGive(session_pcap::g_lock);
        return true;
    }
    return false;
}

bool snfctl_set(const char *key, const char *v) {
    if (!s_snfRunning) return false;
    if (!strcmp(key, "reset")) { config::reset_defaults(); scan::apply_scan_params(); return true; }
    if (!v) return false;
    char *e;
    long x = strtol(v, &e, 0);
    if (e == v || *e) return false;
    if (!strcmp(key, "window")) {
        if (x < 10 || x > 2000) return false;
        config::set_scan_window((uint16_t)x);
        scan::apply_scan_params();
        return true;
    }
    if (!strcmp(key, "interval")) {
        if (x < 20 || x > 4000) return false;
        config::set_scan_interval((uint16_t)x);
        scan::apply_scan_params();
        return true;
    }
    if (!strcmp(key, "ftmask")) {
        if (x < 1 || x > 255) return false;
        config::set_ftmask((uint8_t)x);
        return true;
    }
    return false;
}

int snfctl_get(char *out, size_t n) {
    if (!s_snfRunning) return -1;
    const config::Config &c = config::get();
    return snprintf(out, n, "\"window\":%u,\"interval\":%u,\"ftmask\":%u", (unsigned)c.scan_window_ms,
                    (unsigned)c.scan_interval_ms, (unsigned)c.ft_mask);
}

uint32_t snfctl_size(int part) {
    if (!s_snfRunning || part || session_pcap::state() != session_pcap::State::STOPPED) return 0;
    size_t n = session_pcap::size();
    return n > session_pcap::GLOBAL_HDR_LEN ? (uint32_t)n : 0;
}

size_t snfctl_read(int part, uint32_t off, uint8_t *buf, size_t n) {
    if (!snfctl_size(part)) return 0;
    session_pcap::download_begin();
    size_t got = session_pcap::read_chunk(off, buf, n);
    session_pcap::download_end();
    return got;
}
void blesniff_stop() {
    s_snfRunning = false;
    rb_live_free(RBL_MODE);
    heap_caps_free(s_liveFrame);
    s_liveFrame = nullptr;
    // Live switch (ModeManager): its tasks have ended by now (rb_task_create).
    // The scan's callback goes and the rings and the 6 MB session are freed.
    if (NimBLEDevice::getInitialized()) {
        NimBLEScan* sc = NimBLEDevice::getScan();
        if (sc) { sc->stop(); sc->setAdvertisedDeviceCallbacks(nullptr); }
    }
    web_dashboard::server.end();
    auto freeRing = [](scan::Ring& r) {
        portENTER_CRITICAL(&r.mux);
        void* p = r.slots;
        r.slots = nullptr;
        r.capacity = r.head = r.tail = 0;
        portEXIT_CRITICAL(&r.mux);
        free(p);
    };
    freeRing(scan::ring_pcap);
    freeRing(scan::ring_dash);
    if (session_pcap::g_lock) xSemaphoreTake(session_pcap::g_lock, portMAX_DELAY);
    heap_caps_free(session_pcap::g_buf);
    session_pcap::g_buf = nullptr;
    session_pcap::g_cap = session_pcap::g_used = 0;
    session_pcap::g_state = session_pcap::State::IDLE;
    if (session_pcap::g_lock) { vSemaphoreDelete(session_pcap::g_lock); session_pcap::g_lock = nullptr; }
    pcap_task_h = led_task_h = web_dashboard::dash_task_h = nullptr;
    digitalWrite(BLESNIFF_LED_PIN, HIGH);
    // main.cpp reboots back to the selector on BOOT hold, so this only runs
    // in the (currently unused) hot-swap path via ModeManager. Best-effort
    // teardown; the async web server + writer tasks unwind cleanly on restart.
    if (NimBLEDevice::getInitialized()) {
        NimBLEScan* s = NimBLEDevice::getScan();
        if (s) s->stop();
    }
}

#endif // RB_MODE_BLESNIFF
