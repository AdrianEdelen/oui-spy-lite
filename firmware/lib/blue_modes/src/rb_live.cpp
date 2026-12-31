/*
 * rb_live.cpp - the live feeds' rings (rb_live.h). PSRAM, one portMUX each.
 */
#include "rb_live.h"

#include <Arduino.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <string.h>
#include <stdio.h>

namespace {
struct Ring {
    RbLiveRow *rows;
    int cap;
    volatile int head;          /* next write */
    volatile int count;
    volatile uint32_t seq;
    uint32_t secStart, secSeq, rate;
    portMUX_TYPE mux;
};
Ring s_r[RBL_RINGS] = {
    { nullptr, 0, 0, 0, 0, 0, 0, 0, portMUX_INITIALIZER_UNLOCKED },
    { nullptr, 0, 0, 0, 0, 0, 0, 0, portMUX_INITIALIZER_UNLOCKED },
};
inline bool ok(int r) { return r >= 0 && r < RBL_RINGS; }
}

bool rb_live_begin(int ring, int rows)
{
    if (!ok(ring)) return false;
    Ring &r = s_r[ring];
    if (r.rows) return true;
    if (rows < 8) rows = 8;
    RbLiveRow *p = (RbLiveRow *)heap_caps_calloc((size_t)rows, sizeof(RbLiveRow), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!p) return false;
    portENTER_CRITICAL(&r.mux);
    r.rows = p;
    r.cap = rows;
    r.head = r.count = 0;
    portEXIT_CRITICAL(&r.mux);
    return true;
}

void rb_live_free(int ring)
{
    if (!ok(ring)) return;
    Ring &r = s_r[ring];
    portENTER_CRITICAL(&r.mux);
    RbLiveRow *p = r.rows;
    r.rows = nullptr;
    r.cap = r.head = r.count = 0;
    r.seq++;
    portEXIT_CRITICAL(&r.mux);
    heap_caps_free(p);
}

void rb_live_reset(int ring)
{
    if (!ok(ring)) return;
    Ring &r = s_r[ring];
    portENTER_CRITICAL(&r.mux);
    r.head = r.count = 0;
    r.seq++;
    portEXIT_CRITICAL(&r.mux);
}

bool rb_live_ready(int ring) { return ok(ring) && s_r[ring].rows; }

void rb_live_push(int ring, const RbLiveRow &row)
{
    if (!ok(ring)) return;
    Ring &r = s_r[ring];
    portENTER_CRITICAL_SAFE(&r.mux);
    if (r.rows) {
        r.rows[r.head] = row;
        r.head = (r.head + 1) % r.cap;
        if (r.count < r.cap) r.count++;
        r.seq++;
    }
    portEXIT_CRITICAL_SAFE(&r.mux);
}

uint32_t rb_live_seq(int ring) { return ok(ring) ? s_r[ring].seq : 0; }
int rb_live_count(int ring) { return ok(ring) && s_r[ring].rows ? s_r[ring].count : 0; }

bool rb_live_get(int ring, int i, RbLiveRow *out)
{
    if (!ok(ring)) return false;
    Ring &r = s_r[ring];
    bool got = false;
    portENTER_CRITICAL(&r.mux);
    if (r.rows && i >= 0 && i < r.count) {
        *out = r.rows[(r.head - 1 - i + r.cap) % r.cap];
        got = true;
    }
    portEXIT_CRITICAL(&r.mux);
    return got;
}

uint32_t rb_live_rate(int ring)
{
    if (!ok(ring)) return 0;
    Ring &r = s_r[ring];
    uint32_t now = millis();
    if (now - r.secStart >= 1000) {
        uint32_t s = r.seq;
        r.rate = (now - r.secStart < 2000) ? s - r.secSeq : 0;
        r.secSeq = s;
        r.secStart = now;
    }
    return r.rate;
}

/* ------------------------------------------------------------ wardrive */
void wd_live_obs(uint8_t kind, const uint8_t *mac, const char *txt, uint8_t ch, int8_t rssi, bool isNew, uint8_t sec)
{
    if (!rb_live_ready(RBL_WD) && !rb_live_begin(RBL_WD, 96)) return;   /* wdLoop: loop context */
    RbLiveRow r;
    memset(&r, 0, sizeof(r));
    r.ms = millis();
    r.kind = kind == 1 ? RBL_K_WIFI : kind == 2 ? RBL_K_BLE : RBL_K_154;
    r.ch = ch;
    r.rssi = rssi;
    r.flags = (isNew ? RBL_F_NEW : 0) | (kind == 1 && sec == 0 ? RBL_F_OPEN : 0) | (kind == 1 && sec && sec != 255 ? RBL_F_PROT : 0);
    r.txp = -128;
    r.pan = kind == 1 ? sec : 0xFFFF;          /* wardrive Wi-Fi: the security (DI_SEC, 255 unknown) */
    snprintf(r.type, sizeof(r.type), "%s", kind == 1 ? "AP" : kind == 2 ? "BLE" : "15.4");
    snprintf(r.src, sizeof(r.src), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    if (txt) strlcpy(r.name, txt, sizeof(r.name));
    rb_live_push(RBL_WD, r);
}

/* Another node's sighting that came over the mesh (rb_wardrive.cpp wdFromMesh): in the
 * same list, marked with the node that heard it and where it was then. */
void wd_live_mesh(uint8_t kind, const uint8_t *mac, const char *txt, uint8_t ch, int8_t rssi, bool isNew, uint8_t sec,
                  const char *node, bool hasPos, double lat, double lon)
{
    if (!rb_live_ready(RBL_WD) && !rb_live_begin(RBL_WD, 96)) return;
    RbLiveRow r;
    memset(&r, 0, sizeof(r));
    r.ms = millis();
    r.kind = kind == 1 ? RBL_K_WIFI : kind == 2 ? RBL_K_BLE : RBL_K_154;
    r.ch = ch;
    r.rssi = rssi;
    r.flags = (isNew ? RBL_F_NEW : 0) | (kind == 1 && sec == 0 ? RBL_F_OPEN : 0) | (kind == 1 && sec && sec != 255 ? RBL_F_PROT : 0) |
              RBL_F_MESH | (hasPos ? RBL_F_POS : 0);
    r.txp = -128;
    r.pan = kind == 1 ? sec : 0xFFFF;
    snprintf(r.type, sizeof(r.type), "%s", kind == 1 ? "AP" : kind == 2 ? "BLE" : "15.4");
    snprintf(r.src, sizeof(r.src), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    if (node) strlcpy(r.dst, node, sizeof(r.dst));
    if (hasPos) {
        memcpy(r.raw, &lat, 8);
        memcpy(r.raw + 8, &lon, 8);
    }
    if (txt) strlcpy(r.name, txt, sizeof(r.name));
    rb_live_push(RBL_WD, r);
}
