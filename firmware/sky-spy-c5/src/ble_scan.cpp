/**
 * ble_scan.cpp - the C5 as the Recon's BLE scanner. See ble_scan.h.
 *
 * Until now the S3 ran every BLE scan on the one 2.4 GHz radio that also
 * carries the phone's Bluetooth link and the mesh; the scans took most of it,
 * and on drives the phone's link dropped and often could not come back. The
 * C5 has its own radio: here a NimBLE observer scans for the S3 (half the
 * radio, 50 ms in every 100; Wi-Fi 2.4 / 5 GHz and 802.15.4 share the rest
 * through the coexistence arbiter) and every report goes to the S3 unchanged:
 * address, type, report type, RSSI, data. Scan requests, when the S3's scan is
 * active, come from a non-resolvable private address that changes every 15
 * minutes: the Recon's scans do not announce a fixed identity. While FREEDRIVER
 * has the station on a network the scan goes on with less of the radio, 24 ms in
 * every 80, and stands still for its joins alone (ble_scan_share).
 *
 * Reports are collected in the NimBLE host task into a ring and sent from
 * loop() in LINE BLE packets (several reports each, at most 25 ms late), only
 * while the link's UART has room: what cannot go is counted, never blocks.
 */
#include "ble_scan.h"

#include <Arduino.h>
#include <stddef.h>
#include <string.h>

#include "host/ble_hs.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"

#include "link_proto.h"

/* Arduino frees the Bluetooth controller's memory at start unless something
 * claims Bluetooth (esp32-hal-bt.c): this image does. */
extern "C" bool btInUse(void) { return true; }

#define RING_SIZE  32768                   /* about 1.5 s of a dense street's reports */
#define ITVL       160                       /* 100 ms (0.625 ms units) */
#define WINDOW     80                        /* 50 ms */
#define ITVL_SMALL 128                       /* 80 ms: a beacon every 102.4 ms is never in the window twice running ... */
#define WINDOW_SMALL 38                      /* ... of 24 ms */
#define ROTATE_MS  (15UL * 60UL * 1000UL)    /* a new private address for the scan requests */
#define BATCH_MS   25                        /* a report waits at most this long for others */

static uint8_t *s_ring;
static size_t s_head, s_tail;                /* bytes in [tail, head) */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_ok, s_synced, s_running, s_paused;
static volatile bool s_want, s_wantActive = true;
static bool s_activeNow, s_smallNow;
static volatile uint8_t s_share = BLE_SHARE_ALL;
static volatile uint32_t s_n, s_drop;
static uint8_t s_own = BLE_OWN_ADDR_PUBLIC;
static uint32_t s_addrAt, s_failAt, s_firstAt;
static bool s_back;                          /* the next start is its share's change alone: not worth a line */
static int s_lastRc;

static size_t used(void) { return (s_head + RING_SIZE - s_tail) % RING_SIZE; }

/* NimBLE host task */
static void put(const link_ble_rec_t &r, const uint8_t *d)
{
    size_t n = sizeof(r) + r.len;
    const uint8_t *h = (const uint8_t *)&r;
    portENTER_CRITICAL(&s_mux);
    if (RING_SIZE - 1 - used() < n) {
        s_drop++;
    } else {
        for (size_t i = 0; i < sizeof(r); i++) {
            s_ring[s_head] = h[i];
            s_head = (s_head + 1) % RING_SIZE;
        }
        for (size_t i = 0; i < r.len; i++) {
            s_ring[s_head] = d[i];
            s_head = (s_head + 1) % RING_SIZE;
        }
    }
    portEXIT_CRITICAL(&s_mux);
}

static int gap_cb(struct ble_gap_event *e, void *)
{
    if (e->type == BLE_GAP_EVENT_DISC) {
        link_ble_rec_t r;
        memcpy(r.addr, e->disc.addr.val, 6);
        r.addr_type = e->disc.addr.type;
        r.evt = e->disc.event_type;
        r.rssi = e->disc.rssi;
        r.len = e->disc.length_data > 31 ? 31 : e->disc.length_data;
        s_n++;
        put(r, e->disc.data);
    } else if (e->type == BLE_GAP_EVENT_DISC_COMPLETE) {
        s_running = false;                    /* loop() starts it again while wanted */
    }
    return 0;
}

static void on_sync(void)
{
    s_running = false;
    s_addrAt = 0;                             /* a fresh address before the next start */
    s_synced = true;
}

static void on_reset(int reason)
{
    (void)reason;
    s_synced = false;
    s_running = false;
}

static void host_task(void *)
{
    nimble_port_run();                        /* returns only when NimBLE stops */
    nimble_port_freertos_deinit();
}

/* loop() */
static void new_addr(void)
{
    ble_addr_t a;
    s_own = BLE_OWN_ADDR_PUBLIC;
    if (ble_hs_id_gen_rnd(1, &a) == 0 && ble_hs_id_set_rnd(a.val) == 0) s_own = BLE_OWN_ADDR_RANDOM;
}

static void stop_scan(void)
{
    if (!s_running) return;
    ble_gap_disc_cancel();
    s_running = false;
}

static void apply(uint32_t now)
{
    const bool small = s_share == BLE_SHARE_SMALL;
    bool want = s_want && !s_paused && s_share != BLE_SHARE_NONE && s_synced;
    bool rotate = s_running && s_activeNow && now - s_addrAt > ROTATE_MS;
    if (s_running && (!want || rotate || s_activeNow != s_wantActive || s_smallNow != small)) stop_scan();
    if (!want || s_running) return;
    if (s_failAt && now - s_failAt < 1000) return;     /* a refused start: again in a second */
    if (!s_addrAt || now - s_addrAt > ROTATE_MS) {
        new_addr();
        s_addrAt = now ? now : 1;
    }
    struct ble_gap_disc_params p;
    memset(&p, 0, sizeof(p));
    p.itvl = small ? ITVL_SMALL : ITVL;
    p.window = small ? WINDOW_SMALL : WINDOW;
    p.filter_policy = BLE_HCI_SCAN_FILT_NO_WL;
    p.limited = 0;
    p.passive = s_wantActive ? 0 : 1;
    p.filter_duplicates = 0;                 /* every report: the S3 filters per scan */
    int rc = ble_gap_disc(s_own, BLE_HS_FOREVER, &p, gap_cb, nullptr);
    if (rc == 0) {
        s_running = true;
        s_activeNow = s_wantActive;
        s_smallNow = small;
        s_failAt = 0;
        if (!s_back) Serial.printf("[C5BLE] scanning BLE for the S3 (%s, %s address)\n", s_activeNow ? "active" : "passive",
                                   s_own == BLE_OWN_ADDR_RANDOM ? "private" : "public");
        s_back = false;
    } else {
        if (rc != s_lastRc) Serial.printf("[C5BLE] scan start refused (%d): trying again\n", rc);
        s_failAt = now ? now : 1;
    }
    s_lastRc = rc;
}

static void send_batch(const uint8_t *p, int n)
{
    uint8_t pkt[LINK_PKT_MAX];
    int m = link_packet(pkt, LINK_T_LINE, LINK_LINE_BLE, 0, p, n);
    if (m > 0) Serial0.write(pkt, m);
}

static void flush(uint32_t now)
{
    uint8_t pl[LINK_PAYLOAD_MAX];
    for (int k = 0; k < 16; k++) {
        size_t have;
        portENTER_CRITICAL(&s_mux);
        have = used();
        portEXIT_CRITICAL(&s_mux);
        if (!have) {
            s_firstAt = 0;
            return;
        }
        if (!s_firstAt) s_firstAt = now ? now : 1;
        /* not a full packet yet: wait for more, a little */
        if (have < LINK_PAYLOAD_MAX - (sizeof(link_ble_rec_t) + 31) && now - s_firstAt < BATCH_MS) return;
        if (Serial0.availableForWrite() < LINK_PKT_MAX + 16) return;   /* the link is busy: they wait */
        int n = 0;
        portENTER_CRITICAL(&s_mux);
        while (used() >= sizeof(link_ble_rec_t)) {
            size_t rec = sizeof(link_ble_rec_t) + s_ring[(s_tail + offsetof(link_ble_rec_t, len)) % RING_SIZE];
            if (n + rec > LINK_PAYLOAD_MAX) break;
            for (size_t i = 0; i < rec; i++) {
                pl[n++] = s_ring[s_tail];
                s_tail = (s_tail + 1) % RING_SIZE;
            }
        }
        portEXIT_CRITICAL(&s_mux);
        if (!n) return;
        send_batch(pl, n);
        s_firstAt = 0;
    }
}

/* ------------------------------------------------------------- the API */
void ble_scan_begin(void)
{
    s_ring = (uint8_t *)malloc(RING_SIZE);
    if (!s_ring) {
        Serial.println("[C5BLE] no memory for the report ring: no BLE scans here");
        return;
    }
    esp_err_t e = nimble_port_init();         /* the controller too (ESP-IDF 5) */
    if (e != ESP_OK) {
        Serial.printf("[C5BLE] NimBLE did not start (%d): no BLE scans here\n", (int)e);
        return;
    }
    ble_hs_cfg.sync_cb = on_sync;
    ble_hs_cfg.reset_cb = on_reset;
    nimble_port_freertos_init(host_task);
    s_ok = true;
    Serial.println("[C5BLE] NimBLE up: BLE scans for the S3 when its role asks");
}

void ble_scan_set(bool on, bool active)
{
    s_want = on && s_ok;
    s_wantActive = active;
}

void ble_scan_pause(bool on)
{
    s_paused = on;
    if (on && s_ok) stop_scan();
}

void ble_scan_share(uint8_t share)
{
    if (share == s_share) return;
    s_share = share;
    s_back = true;
    if (s_ok) apply(millis());                /* at once: a join waits for the radio */
}

void ble_scan_tick(void)
{
    if (!s_ok) return;
    uint32_t now = millis();
    apply(now);
    flush(now);
}

bool ble_scan_ok(void) { return s_ok; }
bool ble_scan_running(void) { return s_running; }
bool ble_scan_on(void) { return s_running || (s_share == BLE_SHARE_NONE && s_want && !s_paused && s_synced); }
uint32_t ble_scan_reports(void) { return s_n; }
uint32_t ble_scan_dropped(void) { return s_drop; }
