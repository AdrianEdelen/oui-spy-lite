#include "rb_config.h"
#if RB_MODE_PCAP
/*
 * Mode 4: PCAP — Passive WiFi Packet Capture
 *
 * Wraps the merged colonelpanichacks/ouispy-pcap firmware in an anonymous
 * namespace so its symbols (config/capture/pcap_stream/session_pcap/
 * text_summary/web_dashboard) don't collide with any other mode's code.
 *
 * Fills the mode-4 slot vacated by the retired Flock-You BLE mode.
 */

// All includes the merged file needs live OUTSIDE the anonymous namespace so
// they get external linkage. Re-inclusions inside the namespace are no-ops
// thanks to header guards.
#include <Arduino.h>
#include "ouispy_exp.h"
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_wifi_types.h>
#include <esp_timer.h>
#include <esp_heap_caps.h>
#include <driver/ledc.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <AsyncTCP.h>
#include <ESPAsyncWebServer.h>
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
#define setup pcap_ns_setup
#define loop  pcap_ns_loop


// Mesh layer hooks (rb_hooks.h): USB lines the mesh console does not claim,
// and channel changes through the radio arbiter.
#include "rb_hooks.h"
// The piezo's calls through the board's BUZZER gate (rb_buzz_modes.h): muted is silent at once.
#include "rb_buzz_modes.h"
#define Serial rb_serial
#define delay rb_delay
#define vTaskDelay rb_vTaskDelay
#define xTaskCreatePinnedToCore rb_task_create
#define esp_wifi_set_channel rb_wifi_set_channel
namespace {
#include "raw/pcap.cpp"
} // anonymous namespace
#include "rb_buzz_modes_end.h"
#undef Serial
#undef delay
#undef vTaskDelay
#undef xTaskCreatePinnedToCore
#undef esp_wifi_set_channel

#undef setup
#undef loop

// C5 co-scan (Recon): the C5's frames into the capture, and the capture
// settings for the C5 (c5_coscan.cpp in recon_shell).
static volatile bool s_pcapRunning;

// The Recon screen's live list (rb_live.h): one row per frame.
#include "rb_live.h"
#include "rb_modectl.h"
static capture::Frame* s_liveFrame;   // PSRAM scratch: a Frame is 2.5 KB, too big for the loop's stack

static void live154(uint8_t ch, int8_t rssi, const uint8_t* d, uint16_t len) {
    static const char* const k_type[8] = { "BEACON", "DATA", "ACK", "CMD", "RSV", "MULTI", "FRAG", "EXT" };
    if (!rb_live_ready(RBL_MODE)) return;
    RbLiveRow r;
    memset(&r, 0, sizeof(r));
    r.ms = millis();
    r.kind = RBL_K_154;
    r.ch = ch;
    r.rssi = rssi;
    r.len = len;
    r.txp = -128;
    r.pan = 0xFFFF;
    strcpy(r.src, "-");
    strcpy(r.dst, "-");
    if (len >= 3) {
        uint16_t fc = d[0] | (d[1] << 8);
        strlcpy(r.type, k_type[fc & 7], sizeof(r.type));
        if (fc & 0x08) r.flags |= RBL_F_PROT;
        int dm = (fc >> 10) & 3, sm = (fc >> 14) & 3, o = 3;
        if (dm && o + 2 + (dm == 3 ? 8 : 2) <= len) {
            r.pan = d[o] | (d[o + 1] << 8); o += 2;
            c154::addr_text(d + o, dm, r.dst); o += dm == 3 ? 8 : 2;
        }
        if (sm) {
            if (!(fc & 0x40) && o + 2 <= len) { r.pan = d[o] | (d[o + 1] << 8); o += 2; }
            if (o + (sm == 3 ? 8 : 2) <= len) c154::addr_text(d + o, sm, r.src);
        }
    } else {
        strcpy(r.type, "SHORT");
    }
    r.nraw = len < RBL_RAW ? len : RBL_RAW;
    memcpy(r.raw, d, r.nraw);
    rb_live_push(RBL_MODE, r);
}

static void liveWifi(const capture::Frame& f) {
    RbLiveRow r;
    memset(&r, 0, sizeof(r));
    r.ms = millis();
    r.idx = f.idx;
    r.kind = RBL_K_WIFI;
    r.ch = f.channel;
    r.rssi = f.rssi;
    r.len = f.len;
    r.txp = -128;
    r.pan = 0xFFFF;
    if (f.len >= 2) {
        uint8_t t = (f.data[0] >> 2) & 3, sub = (f.data[0] >> 4) & 15;
        strlcpy(r.type, t == 0 ? text_summary::mgmt_subtype(sub) : t == 1 ? text_summary::ctrl_subtype(sub)
                        : t == 2 ? text_summary::data_subtype(sub) : "EXT", sizeof(r.type));
        if (f.data[1] & 0x08) r.flags |= RBL_F_RETRY;
        if (f.data[1] & 0x40) r.flags |= RBL_F_PROT;
    }
    if (f.len >= 10) text_summary::format_mac(f.data + 4, r.dst);
    if (f.len >= 16) text_summary::format_mac(f.data + 10, r.src);
    if (f.len >= 22 && ((f.data[0] >> 2) & 3) != 1) text_summary::format_mac(f.data + 16, r.bssid);
    text_summary::extract_ssid(f, r.name, sizeof(r.name));
    r.nraw = f.len < RBL_RAW ? f.len : RBL_RAW;
    memcpy(r.raw, f.data, r.nraw);
    rb_live_push(RBL_MODE, r);
}

// From pcap_loop: the dashboard ring, which only the web page's task drains
// (and that runs only with `webui 1`), into the live list.
static void liveDrain() {
    if (rb_webui_on()) return;
    if (!rb_live_ready(RBL_MODE) && !rb_live_begin(RBL_MODE, 160)) return;
    if (!s_liveFrame) s_liveFrame = (capture::Frame*)heap_caps_malloc(sizeof(capture::Frame), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_liveFrame) return;
    for (int i = 0; i < 64 && capture::pop_dashboard(s_liveFrame); i++) liveWifi(*s_liveFrame);
}

void pcap_c5_frame(uint8_t phy, uint8_t ch, int8_t rssi, uint8_t rate, const uint8_t* d, uint16_t len) {
    if (!s_pcapRunning) return;
    if (phy == 0) capture::inject(ch, rssi, rate, d, len);
    else { c154::inject(ch, rssi, d, len); live154(ch, rssi, d, len); }
}
bool pcap_c5_config(uint8_t* lock, uint16_t* hopmask, uint16_t* dwell, uint8_t* ft) {
    if (!s_pcapRunning) return false;
    const config::Config& c = config::get();
    *lock = c.mode == config::MODE_HOP ? 0 : c.chan;
    *hopmask = c.hopmask;
    *dwell = c.dwell_ms;
    *ft = c.ft_mask;
    return true;
}

void pcap_setup() {
    ouispy_mode_preamble("MODE 4 PCAP");
    pcap_ns_setup();
    s_pcapRunning = true;
    ouispy_log_ap_state("MODE 4 PCAP", /*expectAP=*/true);
}
void pcap_loop()  { pcap_ns_loop(); liveDrain(); }

// ---------------------------------------------------------------------------
// The capture's controls (rb_modectl.h): the Recon's screen, console and app
// in place of the web page. Same rules as the page's handlers.
#include "rb_modectl.h"

bool pcapctl_running(void) { return s_pcapRunning; }

bool pcapctl_status(RbCapStatus *st) {
    if (!s_pcapRunning) return false;
    st->state = session_pcap::state_name();
    st->total = capture::total_packets();
    st->pps = capture::packets_per_sec();
    st->dropped = capture::dropped_pcap() + session_pcap::dropped();
    st->bytes = session_pcap::size();
    st->bytes2 = c154::size();
    st->cap = session_pcap::capacity();
    st->chan = config::get().mode == config::MODE_HOP ? 0 : config::get().chan;
    return true;
}

bool pcapctl_session(const char *op) {
    if (!s_pcapRunning) return false;
    if (!strcmp(op, "record")) return session_pcap::cmd_record();
    if (!strcmp(op, "pause")) return session_pcap::cmd_pause();
    if (!strcmp(op, "resume")) return session_pcap::cmd_resume();
    if (!strcmp(op, "stop")) return session_pcap::cmd_stop();
    if (!strcmp(op, "clear")) { capture::clear_ring(); return true; }
    if (!strcmp(op, "discard")) {
        // capdel * (mode_ctl.cpp): the stopped session goes, its 802.15.4 frames with it (c154
        // follows the epoch), back to idle; the web page has no such button
        if (session_pcap::state() != session_pcap::State::STOPPED || session_pcap::downloads_in_flight()) return false;
        xSemaphoreTake(session_pcap::g_lock, portMAX_DELAY);
        session_pcap::reset_ring_locked();
        session_pcap::g_state = session_pcap::State::IDLE;
        xSemaphoreGive(session_pcap::g_lock);
        return true;
    }
    return false;
}

static bool pcapNum(const char *v, long lo, long hi, long *out) {
    char *e;
    long x = strtol(v, &e, 0);
    if (e == v || *e || x < lo || x > hi) return false;
    *out = x;
    return true;
}

bool pcapctl_set(const char *key, const char *v) {
    if (!s_pcapRunning) return false;
    long x;
    if (!strcmp(key, "reset")) { config::reset_defaults(); capture::apply_mode(); return true; }
    if (!v) return false;
    if (!strcmp(key, "mode")) {
        if (strcmp(v, "lock") && strcmp(v, "hop")) return false;
        config::set_mode(!strcmp(v, "hop") ? config::MODE_HOP : config::MODE_LOCKED);
        capture::apply_mode();
        return true;
    }
    if (!strcmp(key, "chan")) {
        if (!pcapNum(v, 1, 14, &x)) return false;
        config::set_channel((uint8_t)x);
        config::set_mode(config::MODE_LOCKED);
        capture::apply_mode();
        return true;
    }
    if (!strcmp(key, "hopmask")) {
        if (!pcapNum(v, 1, 0x3FFF, &x)) return false;
        config::set_hopmask((uint16_t)x);
        return true;
    }
    if (!strcmp(key, "dwell")) {
        if (!pcapNum(v, 100, 2000, &x)) return false;
        config::set_dwell((uint16_t)x);
        return true;
    }
    if (!strcmp(key, "ftmask")) {
        if (!pcapNum(v, 1, 7, &x)) return false;
        config::set_ftmask((uint8_t)x);
        capture::apply_filter_mask();
        return true;
    }
    if (!strcmp(key, "bssids")) { config::set_bssids(strcmp(v, "-") ? v : ""); return true; }
    if (!strcmp(key, "ouis")) { config::set_ouis(strcmp(v, "-") ? v : ""); return true; }
    return false;
}

int pcapctl_get(char *out, size_t n) {
    if (!s_pcapRunning) return -1;
    const config::Config &c = config::get();
    return snprintf(out, n, "\"mode\":\"%s\",\"chan\":%u,\"hopmask\":%u,\"dwell\":%u,\"ftmask\":%u,"
                    "\"bssids\":\"%s\",\"ouis\":\"%s\"",
                    c.mode == config::MODE_HOP ? "hop" : "lock", (unsigned)c.chan, (unsigned)c.hopmask,
                    (unsigned)c.dwell_ms, (unsigned)c.ft_mask, c.bssids, c.ouis);
}

uint32_t pcapctl_size(int part) {
    if (!s_pcapRunning || session_pcap::state() != session_pcap::State::STOPPED) return 0;
    size_t n = part ? c154::size() : session_pcap::size();
    return n > session_pcap::GLOBAL_HDR_LEN ? (uint32_t)n : 0;
}

size_t pcapctl_read(int part, uint32_t off, uint8_t *buf, size_t n) {
    if (!pcapctl_size(part)) return 0;
    if (part) return c154::read_chunk(off, buf, n);
    session_pcap::download_begin();
    size_t got = session_pcap::read_chunk(off, buf, n);
    session_pcap::download_end();
    return got;
}
void pcap_stop() {
    s_pcapRunning = false;
    rb_live_free(RBL_MODE);
    heap_caps_free(s_liveFrame);
    s_liveFrame = nullptr;
    // Live switch (ModeManager): its tasks (writer, LED, hop, dashboard) have
    // ended by now (rb_task_create). Free what setup() takes, so the next start
    // (or BLE SNIFF's own 6 MB session) gets the PSRAM back.
    capture::hop_task_run = false;
    web_dashboard::server.end();
    auto freeRing = [](capture::Ring& r) {
        portENTER_CRITICAL(&r.mux);
        void* p = r.slots;
        r.slots = nullptr;
        r.capacity = r.head = r.tail = 0;
        portEXIT_CRITICAL(&r.mux);
        free(p);
    };
    freeRing(capture::ring_pcap);
    freeRing(capture::ring_dash);
    if (session_pcap::g_lock) xSemaphoreTake(session_pcap::g_lock, portMAX_DELAY);
    heap_caps_free(session_pcap::g_buf);
    session_pcap::g_buf = nullptr;
    session_pcap::g_cap = session_pcap::g_used = 0;
    session_pcap::g_state = session_pcap::State::IDLE;
    if (session_pcap::g_lock) { vSemaphoreDelete(session_pcap::g_lock); session_pcap::g_lock = nullptr; }
    if (c154::g_lock) xSemaphoreTake(c154::g_lock, portMAX_DELAY);
    heap_caps_free(c154::g_buf);
    c154::g_buf = nullptr;
    c154::g_used = 0;
    if (c154::g_lock) { vSemaphoreDelete(c154::g_lock); c154::g_lock = nullptr; }
    pcap_task_h = led_task_h = capture::hop_task_handle = web_dashboard::dash_task_h = nullptr;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, PCAP_BUZZER_CH, 0);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, PCAP_BUZZER_CH);
    digitalWrite(PCAP_LED_PIN, HIGH);
    // main.cpp reboots back to the selector on BOOT hold, so this only runs
    // in the (currently unused) hot-swap path via ModeManager. Just kill the
    // radio; the async web server + writer tasks unwind cleanly on restart.
    esp_wifi_set_promiscuous(false);
}

#endif // RB_MODE_PCAP
