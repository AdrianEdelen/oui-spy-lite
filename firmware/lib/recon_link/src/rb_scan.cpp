/*
 * rb_scan.cpp - the S3's BLE scans, run by the C5 (see rb_scan.h).
 *
 * The S3 has one 2.4 GHz radio for the phone's Bluetooth link, the mesh
 * (ESP-NOW) and, until now, every BLE scan: the wardriver's own, the modes'.
 * The scans took most of that radio. On drives the phone's link dropped, and
 * with the radio still scanning the phone often could not find the Recon again
 * until it was restarted. The Recon's C5 has a radio of its own, so it runs the
 * scans now and the S3's radio only advertises and carries the link.
 *
 * ble_gap_disc / _cancel / _active are wrapped (-Wl,--wrap, common.ini):
 *  - while the C5's scanner scans BLE for us ("bon":1 in its STAT), a scan is a
 *    session here: its reports come from the C5 (LINE BLE) and go to the scan's
 *    callback in the NimBLE host task, as the controller's own reports would
 *    (a passive scan gets no scan responses, a duplicate filter is kept per
 *    session, a timed scan ends with DISC_COMPLETE); the S3 never scans;
 *  - while a phone is linked the S3's radio never scans, whatever happens to the C5:
 *    one board scans, the other keeps the connection. When the C5 cannot (FPV runs
 *    C5VRX, a C5 restart, a link hiccup) the session pauses until its reports flow
 *    again; a fallback scan on the S3 starved the phone's link of buffers and air
 *    (84 empty mbuf pools in a minute, 11 s of silence, six tries to reconnect);
 *  - with no phone linked and no C5 scanning, the S3 scans itself as before, so a
 *    Recon on its own still sees BLE, and the scan goes back to the C5 (or stops
 *    for a phone that connects) at once. The C5 is asked to scan whenever a session
 *    is on (and for 10 s after one ends: modes scan in rounds).
 *
 * NimBLEScan's results, the devices it keeps, are a plain vector: its handleGapEvent adds
 * and lets go of them in the host task, and its stop(), start() and clearResults() empty it
 * from whichever task called them. Reports are handed to it here, so here they are kept
 * apart:
 *  - every hand-over (a C5 report, a report of the S3's own scan, a timed scan's end) runs
 *    inside a mark, and a stop or a start (the wraps, which NimBLEScan calls just before it
 *    empties its results) waits for the one running; a mode that restarted its scan while a
 *    C5 report was being handed over freed the same device twice (a PANIC caught by heap
 *    poisoning, in nimble_host's NimBLEScan::erase or the loop's NimBLEScan::stop, seconds
 *    after DETECTOR started);
 *  - a timed scan on the C5 counts as running until its DISC_COMPLETE has been handed over,
 *    as NimBLE's own does, so nothing restarts it under that hand-over;
 *  - an active scan's scannable adverts wait for their scan response (scan_pend.h): one that
 *    has not come within a second is handed over empty, so NimBLE reports the device and lets
 *    it go. Unanswered devices were kept for good in the scans that never end (the wardriver's,
 *    FOXHUNTER's), and their internal RAM ran out in a few hours (scan_pend.h).
 *
 * The all-radio capture takes every report here, as the radio gave it and before any session's
 * duplicate filter (capWants).
 */
#include "rb_scan.h"

#include <Arduino.h>
#include <NimBLEDevice.h>
#include <esp_heap_caps.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <stddef.h>
#if defined(CONFIG_NIMBLE_CPP_IDF)
#include "nimble/nimble_port.h"
#include "nimble/hci_common.h"
#else
#include "nimble/porting/nimble/include/nimble/nimble_port.h"
#include "nimble/nimble/include/nimble/hci_common.h"
#endif

#include "link_proto.h"
#include "rb_ble.h"
#include "rb_mesh.h"
#include "scan_pend.h"
#ifdef BOARD_OUISPY_XIAO
#include <Preferences.h>
#endif

extern "C" {
int __real_ble_gap_disc(uint8_t own_addr_type, int32_t duration_ms, const struct ble_gap_disc_params *disc_params,
                        ble_gap_event_fn *cb, void *cb_arg);
int __real_ble_gap_disc_cancel(void);
int __real_ble_gap_disc_active(void);
int __wrap_ble_gap_disc(uint8_t own_addr_type, int32_t duration_ms, const struct ble_gap_disc_params *disc_params,
                        ble_gap_event_fn *cb, void *cb_arg);
int __wrap_ble_gap_disc_cancel(void);
int __wrap_ble_gap_disc_active(void);
}

#define C5_FRESH_MS  4500UL          /* the C5's STAT comes every 2 s */
#define C5_STAT_MS   10000UL         /* the C5 counts as scanning this long after a STAT said so */
#define C5_BLE_MS    8000UL          /* ...or this long after its last BLE reports arrived: the link
                                      * has gone quiet for a few seconds at a time, and every hand-back
                                      * put the S3's own radio to scanning for nothing */
#define HOLD_MS      10000UL         /* the C5 keeps scanning this long after a session ends */
#define RETRY_MS     500UL           /* a refused start on the S3's radio: again after this */
#define RING_SIZE    (24 * 1024)     /* PSRAM: reports waiting for the host task */
#define DUP_N        1024            /* addresses one session's duplicate filter remembers */
#define REC_MAX      (sizeof(link_ble_rec_t) + 31)
#define SETTLE_MS    1500UL          /* the longest a stop or a start waits for a hand-over */
#define ENDING_MS    2000UL          /* a timed scan's end not handed over by then: ended here */
#define PASS_MS      200UL           /* unanswered adverts looked at this often */
#define RES_MS       5000UL          /* NimBLE's results counted this often (BLEDIAG "res") */

/* One scan session: what ble_gap_disc was asked for, and where it runs. */
struct Sess {
    bool on, real;                   /* real: on the S3's own radio */
    bool ending;                     /* a timed session on the C5 ran out: no more reports, it is
                                      * on until its DISC_COMPLETE has been handed over (doneFn) */
    uint8_t own;
    ble_gap_disc_params p;
    ble_gap_event_fn *cb;
    void *arg;
    uint32_t endAt;                  /* 0: until cancelled */
    uint32_t gen;
};
static Sess s;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

static volatile bool s_c5Can, s_c5On;
static volatile uint32_t s_c5StatMs, s_c5BleMs, s_lastOnMs, s_retryAt;
static uint32_t s_nRx, s_nDeliver, s_nDrop, s_nDup, s_nToC5, s_nToS3, s_nLocal;
static uint32_t s_gapMax;           /* the longest wait between two packets of C5 reports, ms */
static bool s_pauseSaid;

static uint8_t *s_ring;
static size_t s_rh, s_rt;            /* bytes in [rt, rh) */
static struct ble_npl_event s_evDrain, s_evDone;
static bool s_evInit;
static ble_gap_event_fn *s_doneCb;
static void *s_doneArg;
static uint32_t s_doneGen, s_endingAt;

static uint32_t *s_dup;
static uint32_t s_dupGen;
static int s_dupN;

/* ------------------------------------------- hand-overs and NimBLEScan's results (the top) */
#define START_GRACE_MS 50UL          /* NimBLEScan::start() empties its results within this of the wrap */
#define RES_CAP        200           /* a scan that never ends holding more: devices nobody lets go */

static volatile int s_hand;             /* hand-overs running in the host task now */
static volatile uint32_t s_hands;       /* hand-overs begun so far */
static volatile TaskHandle_t s_hostTask;
static uint32_t s_nSettle, s_nLate;     /* stops / starts that waited for one; that gave up */
static bool s_lateSaid;
static volatile uint32_t s_startAt;     /* the last session's start, and the task that asked */
static volatile TaskHandle_t s_startBy;
static volatile uint32_t s_nStops;      /* scans stopped so far (rb_scan_stops) */

/* Under s_mux, in the host task only. */
static inline void handBegin(void)
{
    s_hand = s_hand + 1;
    s_hands = s_hands + 1;
    s_hostTask = xTaskGetCurrentTaskHandle();   /* a NimBLE restart makes a new host task */
}

static inline void handEnd(void)
{
    portENTER_CRITICAL(&s_mux);
    s_hand = s_hand - 1;
    portEXIT_CRITICAL(&s_mux);
}

/* A stop or a start just changed the session (under s_mux, where hand and hands were read):
 * NimBLEScan empties its results as soon as the wrap returns, so the hand-over running then
 * ends first. Any later one sees the session as it is now: off, or new with NimBLE ignoring
 * its reports while it clears. In the host task itself (a callback that stops or starts a
 * scan) the running one is the caller's own: nothing to wait for. False: it did not end in
 * SETTLE_MS, and the wrap refuses (NimBLEScan then empties nothing, the caller tries again). */
static bool settle(int hand, uint32_t hands)
{
    if (!hand || xTaskGetCurrentTaskHandle() == s_hostTask) return true;
    s_nSettle++;
    uint32_t t0 = millis();
    while (s_hand && s_hands == hands) {
        if (millis() - t0 > SETTLE_MS) {
            s_nLate++;
            if (!s_lateSaid && (bool)::Serial) {
                s_lateSaid = true;
                ::Serial.println("[BLE] a scan stop or start waited 1.5 s for a report being handed to NimBLE: refused");
            }
            return false;
        }
        vTaskDelay(1);
    }
    return true;
}

/* The scannable adverts still waiting for their scan response (scan_pend.h): the host
 * task's, in PSRAM. */
static sp_tab_t *s_wait;
static uint32_t s_passAt;
static volatile uint32_t s_res;         /* devices NimBLEScan held at the last count */
static uint32_t s_resAt, s_nCapped;
static volatile uint32_t s_capSay;      /* a cap to tell the console (from the loop) */
static const uint8_t s_noData[1] = {0};

static sp_tab_t *waitTab(uint32_t gen)
{
    if (!s_wait) {
        s_wait = (sp_tab_t *)heap_caps_calloc(1, sizeof(sp_tab_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_wait) s_wait = (sp_tab_t *)heap_caps_calloc(1, sizeof(sp_tab_t), MALLOC_CAP_8BIT);
        if (!s_wait) return nullptr;
        sp_reset(s_wait, gen);
    }
    if (s_wait->gen != gen) sp_reset(s_wait, gen);
    return s_wait;
}

/* An unanswered advert's scan response, empty: NimBLE reports the device (its advert's data,
 * as at a scan's end) and, keeping no results, lets it go. Inside a hand-over. */
static void handEmptyRsp(ble_gap_event_fn *cb, void *arg, const sp_wait_t *w)
{
    struct ble_gap_event e;
    memset(&e, 0, sizeof(e));
    e.type = BLE_GAP_EVENT_DISC;
    e.disc.event_type = BLE_HCI_ADV_RPT_EVTYPE_SCAN_RSP;
    e.disc.length_data = 0;
    e.disc.addr.type = w->type;
    memcpy(e.disc.addr.val, w->addr, 6);
    e.disc.rssi = w->rssi;
    e.disc.data = s_noData;
    cb(&e, arg);
}

/* A report just handed over: the waits of a scan that never ends follow it (a full table
 * ends its oldest now). A timed scan's end reports and lets go of what still waits. */
static void waitNote(const struct ble_gap_event *e, uint32_t gen, bool passive, bool forever, ble_gap_event_fn *cb,
                     void *arg, uint32_t now)
{
    if (!forever) return;
    sp_tab_t *t = waitTab(gen);
    sp_wait_t w;
    if (t && sp_report(t, e->disc.addr.val, e->disc.addr.type, e->disc.event_type, e->disc.rssi, passive ? 1 : 0, now, &w))
        handEmptyRsp(cb, arg, &w);
}

/* NimBLE's results counted (every RES_MS; at once with force). A scan that never ends and
 * holds more than RES_CAP has devices nobody lets go (one with no callback set, which NimBLE
 * never erases, or one that keeps every result): they go. Inside a hand-over. */
static void resCount(uint32_t now, bool forever, bool force)
{
    if (!force && s_resAt && now - s_resAt < RES_MS) return;
    s_resAt = now ? now : 1;
    if (!NimBLEDevice::getInitialized()) return;
    NimBLEScan *sc = NimBLEDevice::getScan();
    uint32_t n = sc->getResults().getCount();
    if (forever && n > RES_CAP) {
        sc->clearResults();
        s_nCapped += n;
        s_capSay = n;
        n = 0;
    }
    s_res = n;
}

/* Every PASS_MS: in a scan that never ends, the adverts unanswered for the session's wait
 * get their empty scan response; and NimBLE's results are counted. In the host task, each
 * in a hand-over of its own while the session is still on. */
static void waitPass(uint32_t now)
{
    if (s_passAt && now - s_passAt < PASS_MS) return;
    s_passAt = now ? now : 1;
    for (int k = 0; k <= SP_N; k++) {
        ble_gap_event_fn *cb;
        void *arg;
        uint32_t gen, wait;
        bool forever;
        portENTER_CRITICAL(&s_mux);
        bool on = s.on && !s.ending && s.cb;
        cb = s.cb;
        arg = s.arg;
        gen = s.gen;
        forever = !s.endAt;
        wait = s.p.filter_duplicates ? SP_WAIT_DUP_MS : SP_WAIT_MS;
        if (on) handBegin();
        portEXIT_CRITICAL(&s_mux);
        if (!on) return;
        sp_wait_t w;
        bool due = forever && s_wait && s_wait->gen == gen && sp_due(s_wait, now, wait, &w);
        if (due) handEmptyRsp(cb, arg, &w);
        else resCount(now, forever, false);
        handEnd();
        if (!due) return;
    }
}

/* The C5 scans BLE for us: its STAT said so lately, or its reports keep coming. The
 * reports themselves are the better sign: on a busy link a STAT can come late or be lost,
 * and going by STATs alone handed the scans back and forth every few seconds. */
/* A time stamp that is never 0 (0 means "never") and never in the future: `millis() | 1`
 * could be a millisecond ahead, and an unsigned age taken in that same millisecond came
 * out as 49 days, so a fresh C5 status read as long gone and the scans paused for nothing.
 * Ages are taken signed for the same reason. */
static inline uint32_t stamp(uint32_t t) { return t ? t : 1; }
static inline bool within(uint32_t now, uint32_t t, uint32_t ms) { return t && (int32_t)(now - t) < (int32_t)ms; }

#ifdef BOARD_OUISPY_XIAO
/* The OUI-SPY board (ouispy/platformio.ini) has no C5: its own radio is the only scanner, with
 * a phone linked as well, so the session always runs there. While a phone is linked a scan gets
 * s_capPct of the radio, duplicates filtered (passive too with s_capPassive): the rest is the
 * link's and the mesh's. On the Recon a 30 % share was not enough room for the link (d3c4a54:
 * 84 empty mbuf pools, 11 s of silence), which is why its C5 scans; this board has no such way
 * out, so the share is set on the console (`blescan`, kept in NVS) to find what the link
 * keeps up with, and the scan is started again with the new share whenever a phone links or
 * goes (s_capWas). */
#define CAP_NVS "rb-scan"
static volatile uint8_t s_capPct = 30;
static volatile bool s_capPassive;
static bool s_capLoaded, s_capWas;
static bool localAllowed(void) { return true; }

static void capLoad(void)
{
    if (s_capLoaded) return;
    s_capLoaded = true;
    Preferences p;
    if (!p.begin(CAP_NVS, true)) return;
    uint8_t v = p.getUChar("pct", 30);
    s_capPct = v < 5 ? 5 : v > 100 ? 100 : v;
    s_capPassive = p.getBool("passive", false);
    p.end();
}

void rb_scan_cap(uint8_t *pct, bool *passive)
{
    capLoad();
    *pct = s_capPct;
    *passive = s_capPassive;
}

void rb_scan_set_cap(uint8_t pct, bool passive)
{
    capLoad();
    s_capPct = pct < 5 ? 5 : pct > 100 ? 100 : pct;
    s_capPassive = passive;
    Preferences p;
    if (p.begin(CAP_NVS, false)) {
        p.putUChar("pct", s_capPct);
        p.putBool("passive", passive);
        p.end();
    }
    s_capWas = !s_capWas;   /* the tick starts the running scan again with it */
}
#else
/* The S3's own radio scans only while no phone is linked (see the top). */
static bool localAllowed(void) { return rb_ble_links() == 0; }
#endif

static bool c5Ready(uint32_t now)
{
    if (!s_c5Can) return false;
    bool stat = s_c5On && within(now, s_c5StatMs, C5_STAT_MS);
    bool rep = within(now, s_c5BleMs, C5_BLE_MS);
    return stat || rep;
}

bool rb_scan_c5(void)
{
    return c5Ready(millis());
}

bool rb_scan_local(void)
{
    return s.on && s.real;
}

/* chat.cpp: a text of this board's waiting for its receipts (none in a build without CHAT) */
extern bool chat_rcpt_wait(void) __attribute__((weak));

/* A text of this board's waiting for its receipts, no phone linked: a scan on this radio looks
 * for YIELD_WIN every YIELD_ITVL meanwhile (a second or two at most), its other settings kept, so
 * the receipts are heard and a hunt still hears its target, less often. A mesh frame at the Long
 * Range rate takes about 4 ms: one window every 16 ms hits most of them, however short the window.
 * On the bench (2026-12-04) the OUI SPY's FOXHUNTER scan (13 ms of every 16) let 2 receipts of 9
 * back; 3 ms of every 16 let about half back on the first try; with no scan, 9 of 10. Its texts
 * showed as not delivered when they had been. (A phone linked: the link's share below.) */
#define YIELD_ITVL      640     /* 400 ms (0.625 ms units) */
#define YIELD_WIN       64      /* 40 ms */
/* The link's share filters duplicates, and the controller never forgets an address it has
 * reported (its cache is never refreshed): a scan that asked for every report, FOXHUNTER's,
 * heard its target once with a phone linked and its readings stopped (on the bench, 2026-12-04:
 * 18 reports, then none for 30 s). Such a scan is started again, which empties that cache: each
 * device is reported again. How soon follows how many reports came since the scan started,
 * DUP_REPORT_MS each, from DUP_REFRESH_MIN_MS (a few devices: about 4 readings a second each) to
 * DUP_REFRESH_MAX_MS (a crowd): about 40 reports a second at most, the link keeps its share. */
#define DUP_REFRESH_MIN_MS  250UL
#define DUP_REFRESH_MAX_MS  2000UL
#define DUP_REPORT_MS       25UL
static bool s_yieldWas, s_dupForced, s_quiet;
static uint32_t s_realAt, s_quietAt, s_nYield, s_nRefresh, s_repAtStart;
static volatile uint32_t s_nLocalRep;   /* the reports a scan on this radio handed over */

static bool linkedNow(void) { return rb_ble_links() > 0; }

static bool yieldWanted(void)
{
    return chat_rcpt_wait && !linkedNow() && chat_rcpt_wait();
}

/* A scan on the S3's own radio while a phone is linked gets 30 % of it, duplicates
 * filtered (a 95 % scan with every report starved the link's connection events). */
static void capLocal(struct ble_gap_disc_params *q)
{
    bool linked = linkedNow();
    s_yieldWas = !linked && yieldWanted();
    s_dupForced = false;
#ifdef BOARD_OUISPY_XIAO
    capLoad();
    s_capWas = linked;
    uint32_t pct = s_capPct;
    if (linked && s_capPassive) q->passive = 1;
#else
    uint32_t pct = 30;
#endif
    if (!linked) {
        if (!s_yieldWas) return;
        if (q->itvl < YIELD_ITVL) q->itvl = YIELD_ITVL;   /* (duplicates as the scan asked) */
        if (!q->window || q->window > YIELD_WIN) q->window = YIELD_WIN;
        return;
    }
    if (!q->itvl) q->itvl = 160;                     /* NimBLE's default is a 100 % scan */
    uint16_t most = (uint16_t)((uint32_t)q->itvl * pct / 100);
    if (!q->window || q->window > most) q->window = most ? most : 1;
    s_dupForced = !q->filter_duplicates;
    q->filter_duplicates = 1;
}

/* The scan on this radio is to be started again with the settings for now: 1 a phone linked or
 * went (or `blescan` changed the share), 2 a receipt wait began or ended, 3 the forced duplicate
 * filter's refresh. */
static int restartWhy(uint32_t now)
{
#ifdef BOARD_OUISPY_XIAO
    if (s_capWas != linkedNow()) return 1;
#endif
    if (s_yieldWas != yieldWanted()) return 2;
    if (s_dupForced) {
        uint32_t ms = (s_nLocalRep - s_repAtStart) * DUP_REPORT_MS;
        ms = ms < DUP_REFRESH_MIN_MS ? DUP_REFRESH_MIN_MS : ms > DUP_REFRESH_MAX_MS ? DUP_REFRESH_MAX_MS : ms;
        if ((int32_t)(now - s_realAt) >= (int32_t)ms) return 3;
    }
    return 0;
}

/* ------------------------------------------------------- the host task */
static size_t ringUsed(void) { return (s_rh + RING_SIZE - s_rt) % RING_SIZE; }

static bool dupSeen(const link_ble_rec_t *r, uint32_t gen)
{
    if (!s_dup) {
        s_dup = (uint32_t *)heap_caps_calloc(DUP_N, sizeof(uint32_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_dup) return false;
    }
    if (gen != s_dupGen) {
        memset(s_dup, 0, DUP_N * sizeof(uint32_t));
        s_dupGen = gen;
        s_dupN = 0;
    }
    uint32_t h = 2166136261u;
    for (int i = 0; i < 6; i++) h = (h ^ r->addr[i]) * 16777619u;
    h = (h ^ r->addr_type) * 16777619u;
    h = (h ^ (r->evt == BLE_HCI_ADV_RPT_EVTYPE_SCAN_RSP)) * 16777619u;   /* its scan response passes once too */
    if (!h) h = 1;
    for (uint32_t k = 0, i = h % DUP_N; k < DUP_N; k++, i = (i + 1) % DUP_N) {
        if (s_dup[i] == h) return true;
        if (!s_dup[i]) {
            if (s_dupN >= DUP_N * 3 / 4) return false;   /* full: the rest pass */
            s_dup[i] = h;
            s_dupN++;
            return false;
        }
    }
    return false;
}

static void post(struct ble_npl_event *ev)
{
    if (!NimBLEDevice::getInitialized()) return;
    ble_npl_eventq_put(nimble_port_get_dflt_eventq(), ev);   /* a queued event is not queued twice */
}

/* The C5's reports to the session's callback, 24 at a time (the host's other work
 * goes in between), each inside a hand-over. */
static void drainFn(struct ble_npl_event *)
{
    uint8_t rec[REC_MAX];
    uint32_t now = millis();
    bool more = true;
    for (int k = 0; k < 24; k++) {
        ble_gap_event_fn *cb;
        void *arg;
        bool take, passive, dup, forever;
        uint32_t gen;
        size_t n = 0;
        portENTER_CRITICAL(&s_mux);
        take = s.on && !s.real && !s.ending && s.cb;
        cb = s.cb;
        arg = s.arg;
        passive = s.p.passive;
        dup = s.p.filter_duplicates;
        forever = !s.endAt;
        gen = s.gen;
        size_t used = ringUsed();
        if (used >= sizeof(link_ble_rec_t)) {
            n = sizeof(link_ble_rec_t) + s_ring[(s_rt + offsetof(link_ble_rec_t, len)) % RING_SIZE];
            if (n > REC_MAX || n > used) {
                s_rt = s_rh;                          /* cannot happen: start clean */
                n = 0;
            } else {
                for (size_t i = 0; i < n; i++) {
                    rec[i] = s_ring[s_rt];
                    s_rt = (s_rt + 1) % RING_SIZE;
                }
            }
        }
        if (n && take) handBegin();
        portEXIT_CRITICAL(&s_mux);
        if (!n) {
            more = false;
            break;
        }
        if (!take) continue;                          /* the session ended or moved: these go */
        const link_ble_rec_t *r = (const link_ble_rec_t *)rec;
        if (passive && r->evt == BLE_HCI_ADV_RPT_EVTYPE_SCAN_RSP) {
            handEnd();
            continue;
        }
        if (dup && dupSeen(r, gen)) {
            s_nDup++;
            handEnd();
            continue;
        }
        struct ble_gap_event e;
        memset(&e, 0, sizeof(e));
        e.type = BLE_GAP_EVENT_DISC;
        e.disc.event_type = r->evt;
        e.disc.length_data = r->len;
        e.disc.addr.type = r->addr_type;
        memcpy(e.disc.addr.val, r->addr, 6);
        e.disc.rssi = r->rssi;
        e.disc.data = rec + sizeof(link_ble_rec_t);
        s_nDeliver++;
        cb(&e, arg);
        waitNote(&e, gen, passive, forever, cb, arg, now);
        handEnd();
    }
    waitPass(now);
    if (more) post(&s_evDrain);                       /* more waiting: after the host's other events */
}

/* A timed scan on the C5 ran out: DISC_COMPLETE, in the host task like NimBLE's own, and
 * as with NimBLE's own the scan is over from that moment (until then a stop or a start
 * finds it running, and neither empties NimBLE's results under this hand-over). */
static void doneFn(struct ble_npl_event *)
{
    ble_gap_event_fn *cb = nullptr;
    void *arg = nullptr;
    portENTER_CRITICAL(&s_mux);
    if (s_doneCb && s.on && s.ending && !s.real && s.gen == s_doneGen) {
        cb = s_doneCb;
        arg = s_doneArg;
        s.on = false;
        s.ending = false;
        s_lastOnMs = stamp(millis());
        handBegin();
    }
    s_doneCb = nullptr;
    portEXIT_CRITICAL(&s_mux);
    if (!cb) return;
    struct ble_gap_event e;
    memset(&e, 0, sizeof(e));
    e.type = BLE_GAP_EVENT_DISC_COMPLETE;
    e.disc_complete.reason = 0;
    cb(&e, arg);                                      /* NimBLE reports what still waited, and lets it go */
    if (s_wait) sp_reset(s_wait, 0);
    resCount(millis(), false, true);
    handEnd();
}

static void evInit(void)
{
    if (s_evInit) return;
    ble_npl_event_init(&s_evDrain, drainFn, nullptr);
    ble_npl_event_init(&s_evDone, doneFn, nullptr);
    s_evInit = true;
}

/* -------------------------------------------------- the capture, every mode */
/* The all-radio capture (recon_shell rb_capture.cpp; weak: absent from an image without it) gets
 * every Bluetooth packet a scan here reports: adverts and scan responses each as they were heard,
 * the repeats too, whatever session runs or none. It was fed from the running mode's own scan
 * callback, what was left once that scan had dropped the repeats it asked not to hear: on the
 * bench (2026-12-11), with DETECTOR running, 4 of the 58 packets a second the C5 heard. */
bool rb_cap_ble_on(void) __attribute__((weak));
void rb_cap_ble(const uint8_t addr[6], uint8_t addrType, uint8_t evt, int8_t rssi, const uint8_t *adv, uint8_t len)
    __attribute__((weak));
static bool capWants(void) { return rb_cap_ble_on && rb_cap_ble && rb_cap_ble_on(); }

/* NimBLE's callback for a session on the S3's own radio: its end ends the session. Each
 * event is a hand-over too, and its reports follow the waits as the C5's do. A report that
 * comes after the session stopped or moved to the C5 (NimBLE checks for a scan before it
 * calls back, and a cancel can fall in between) is not handed over: a stop may be emptying
 * NimBLE's results. */
static int localCb(struct ble_gap_event *e, void *)
{
    ble_gap_event_fn *cb;
    void *arg;
    uint32_t gen;
    bool passive, live, forever;
    portENTER_CRITICAL(&s_mux);
    cb = s.cb;
    arg = s.arg;
    gen = s.gen;
    passive = s.p.passive;
    forever = !s.endAt;
    live = s.on && s.real;
    if (e->type == BLE_GAP_EVENT_DISC_COMPLETE && live) {
        s.on = false;
        s_lastOnMs = stamp(millis());
    }
    if (live) handBegin();
    portEXIT_CRITICAL(&s_mux);
    if (!live) return 0;
    if (e->type == BLE_GAP_EVENT_DISC) {
        s_nLocalRep = s_nLocalRep + 1;
        if (capWants())
            rb_cap_ble(e->disc.addr.val, e->disc.addr.type, e->disc.event_type, e->disc.rssi, e->disc.data,
                       e->disc.length_data);
    }
    if (e->type == BLE_GAP_EVENT_DISC_COMPLETE) {
        /* a session another task started a moment ago (a host reset ends the new scan at
         * once): its NimBLEScan::start() may still be emptying the results this end goes
         * through, which NimBLE's DISC_COMPLETE does not wait for. Let it finish. */
        uint32_t since = millis() - s_startAt;
        if (s_startBy != xTaskGetCurrentTaskHandle() && since < START_GRACE_MS)
            vTaskDelay(pdMS_TO_TICKS(START_GRACE_MS - since) + 1);
    }
    int rc = cb ? cb(e, arg) : 0;
    uint32_t now = millis();
    if (cb && e->type == BLE_GAP_EVENT_DISC) waitNote(e, gen, passive, forever, cb, arg, now);
    if (e->type == BLE_GAP_EVENT_DISC_COMPLETE) {
        if (s_wait) sp_reset(s_wait, 0);
        resCount(now, false, true);
    }
    handEnd();
    if (e->type == BLE_GAP_EVENT_DISC) waitPass(now);
    return rc;
}

/* ------------------------------------------------------------ the wraps */
int __wrap_ble_gap_disc(uint8_t own, int32_t dur, const struct ble_gap_disc_params *p, ble_gap_event_fn *cb, void *arg)
{
    struct ble_gap_disc_params dflt;
    memset(&dflt, 0, sizeof(dflt));
    if (!p) p = &dflt;
    if (dur == 0) dur = 10240;                        /* NimBLE's default duration */
    evInit();
    uint32_t now = millis();
    bool c5 = c5Ready(now), local = !c5 && localAllowed();
    portENTER_CRITICAL(&s_mux);
    if (s.on) {
        portEXIT_CRITICAL(&s_mux);
        return BLE_HS_EALREADY;
    }
    s.on = true;
    s.real = local;
    s.ending = false;
    s.own = own;
    s.p = *p;
    s.cb = cb;
    s.arg = arg;
    s.endAt = dur == BLE_HS_FOREVER ? 0 : (now + (uint32_t)dur) | 1;
    s.gen++;
    s_lastOnMs = stamp(now);
    s_doneCb = nullptr;                               /* an earlier session's end is no longer this one's */
    s_startAt = now;
    s_startBy = xTaskGetCurrentTaskHandle();
    uint32_t gen = s.gen;
    int hand = s_hand;
    uint32_t hands = s_hands;
    portEXIT_CRITICAL(&s_mux);
    if (!settle(hand, hands)) {                       /* NimBLEScan::start() clears its results next */
        portENTER_CRITICAL(&s_mux);
        if (s.gen == gen) s.on = false;
        portEXIT_CRITICAL(&s_mux);
        return BLE_HS_EBUSY;                          /* refused: start() fails and clears nothing */
    }
    if (!local) return 0;                             /* the C5's reports, or paused for the phone */
    struct ble_gap_disc_params q = *p;
    capLocal(&q);
    int rc = __real_ble_gap_disc(own, dur, &q, localCb, nullptr);
    if (rc != 0) {
        portENTER_CRITICAL(&s_mux);
        s.on = false;
        portEXIT_CRITICAL(&s_mux);
        return rc;
    }
    s_realAt = now;
    s_repAtStart = s_nLocalRep;
    s_quiet = false;
    s_nLocal++;
    return 0;
}

/* NimBLEScan::stop() empties its results right after this: no hand-over may run then, and a
 * timed scan's end still queued is dropped (a cancel wins over it, as with NimBLE's own). */
int __wrap_ble_gap_disc_cancel(void)
{
    portENTER_CRITICAL(&s_mux);
    bool on = s.on, real = s.real;
    uint32_t gen = s.gen;
    s.on = false;
    s.ending = false;
    s_doneCb = nullptr;
    s_nStops = s_nStops + 1;
    if (on) s_lastOnMs = stamp(millis());
    portEXIT_CRITICAL(&s_mux);
    int rc;
    if (!on) rc = __real_ble_gap_disc_cancel();       /* nothing of ours: NimBLE's own answer */
    else if (!real) rc = 0;
    else {
        rc = __real_ble_gap_disc_cancel();
        if (rc == BLE_HS_EALREADY) rc = 0;
        if (rc != 0) {                                /* the S3's own scan goes on, and so does the session */
            portENTER_CRITICAL(&s_mux);
            if (!s.on && s.gen == gen) s.on = true;
            portEXIT_CRITICAL(&s_mux);
            return rc;                                /* stop() fails and clears nothing */
        }
    }
    portENTER_CRITICAL(&s_mux);
    int hand = s_hand;
    uint32_t hands = s_hands;
    portEXIT_CRITICAL(&s_mux);
    if (!settle(hand, hands)) return BLE_HS_EBUSY;   /* refused: stop() fails and clears nothing */
    return rc;
}

int __wrap_ble_gap_disc_active(void)
{
    return s.on ? 1 : __real_ble_gap_disc_active();
}

/* ------------------------------------------------------------ the C5 side */
uint8_t rb_scan_c5_flags(void)
{
    if (!s_c5Can) return 0;
    uint32_t now = millis();
    bool want = s.on || within(now, s_lastOnMs, HOLD_MS) || capWants();   /* (a capture needs no session) */
    if (!want) return 0;
    return LINK_SF_BLE | (s.p.passive ? LINK_SF_BLE_PASSIVE : 0);
}

void rb_scan_c5_stat(bool canBle, bool scanning)
{
    s_c5Can = canBle;
    s_c5On = canBle && scanning;
    s_c5StatMs = stamp(millis());
}

bool rb_scan_c5_idle(void)
{
    return s_c5Can && !s_c5On && within(millis(), s_c5StatMs, C5_FRESH_MS);
}

/* ------------------------------------------------- Remote ID, every mode */
/* The C5's Bluetooth reports that carry Remote ID (service data 0xFFFA, app code 0x0D) go to the
 * mesh's Remote ID decoder whatever session takes the rest, or none. Until now only Sky Spy mode
 * decoded them (its scan's callback), so in every other mode the Recon heard no drone that sends
 * its Remote ID over Bluetooth. Decoded on the NimBLE host task, as the S3's own scans' are
 * (rid.cpp's Bluetooth decode is that task's), from a ring of their own: no duplicate filter (a
 * drone's adverts take turns with its messages), no session needed. In Sky Spy mode its callback
 * decodes them as well: the same advert merged twice changes nothing. */
#define RID_RING_SIZE 4096
static uint8_t *s_ridRing;
static size_t s_ridH, s_ridT;                  /* bytes in [T, H) */
static portMUX_TYPE s_ridMux = portMUX_INITIALIZER_UNLOCKED;
static struct ble_npl_event s_evRid;
static bool s_evRidInit;
static uint32_t s_nRid, s_nRidDrop;

static bool advRid(const uint8_t *d, int n)
{
    for (int i = 0; i + 1 < n;) {
        uint8_t l = d[i];
        if (!l || i + 1 + l > n) return false;
        const uint8_t *a = d + i + 1;          /* a[0] the AD type */
        if (a[0] == 0x16 && l >= 6 && a[1] == 0xFA && a[2] == 0xFF && a[3] == 0x0D) return true;
        i += 1 + l;
    }
    return false;
}

static void ridDrainFn(struct ble_npl_event *)
{
    uint8_t rec[REC_MAX];
    for (int k = 0; k < 16; k++) {
        size_t n = 0;
        portENTER_CRITICAL(&s_ridMux);
        size_t used = (s_ridH + RID_RING_SIZE - s_ridT) % RID_RING_SIZE;
        if (used >= sizeof(link_ble_rec_t)) {
            n = sizeof(link_ble_rec_t) + s_ridRing[(s_ridT + offsetof(link_ble_rec_t, len)) % RID_RING_SIZE];
            if (n > REC_MAX || n > used) {
                s_ridT = s_ridH;                  /* cannot happen: start clean */
                n = 0;
            } else {
                for (size_t i = 0; i < n; i++) {
                    rec[i] = s_ridRing[s_ridT];
                    s_ridT = (s_ridT + 1) % RID_RING_SIZE;
                }
            }
        }
        portEXIT_CRITICAL(&s_ridMux);
        if (!n) return;
        const link_ble_rec_t *r = (const link_ble_rec_t *)rec;
        uint8_t be[6], to[6];
        for (int i = 0; i < 6; i++) be[i] = r->addr[5 - i];   /* in the order it prints, as Sky Spy's */
        rb_rid_ble(rec + sizeof(link_ble_rec_t), r->len, be, r->rssi, to);
    }
    post(&s_evRid);                               /* more waiting: after the host's other events */
}

/* The reports in [p, p + o) that carry Remote ID, to the host task (rb_scan_c5_reports). */
static void ridTake(const uint8_t *p, int o)
{
    if (!s_ridRing) {
        s_ridRing = (uint8_t *)heap_caps_malloc(RID_RING_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_ridRing) return;
    }
    bool any = false;
    for (int at = 0; at + (int)sizeof(link_ble_rec_t) <= o;) {
        const link_ble_rec_t *r = (const link_ble_rec_t *)(p + at);
        int n = (int)sizeof(link_ble_rec_t) + r->len;
        if (advRid(p + at + sizeof(link_ble_rec_t), r->len)) {
            bool fit;
            portENTER_CRITICAL(&s_ridMux);
            fit = RID_RING_SIZE - 1 - (s_ridH + RID_RING_SIZE - s_ridT) % RID_RING_SIZE >= (size_t)n;
            if (fit)
                for (int i = 0; i < n; i++) {
                    s_ridRing[s_ridH] = p[at + i];
                    s_ridH = (s_ridH + 1) % RID_RING_SIZE;
                }
            portEXIT_CRITICAL(&s_ridMux);
            if (fit) {
                s_nRid++;
                any = true;
            } else {
                s_nRidDrop++;
            }
        }
        at += n;
    }
    if (!any || !NimBLEDevice::getInitialized()) return;
    if (!s_evRidInit) {
        ble_npl_event_init(&s_evRid, ridDrainFn, nullptr);
        s_evRidInit = true;
    }
    post(&s_evRid);
}

void rb_scan_c5_reports(const uint8_t *p, int len)
{
    const bool cap = capWants();                      /* the capture: every report, any session or none */
    int o = 0, recs = 0;
    while (o + (int)sizeof(link_ble_rec_t) <= len) {
        const link_ble_rec_t *r = (const link_ble_rec_t *)(p + o);
        int n = (int)sizeof(link_ble_rec_t) + r->len;
        if (r->len > 31 || o + n > len) break;
        if (cap) rb_cap_ble(r->addr, r->addr_type, r->evt, r->rssi, p + o + sizeof(link_ble_rec_t), r->len);
        o += n;
        recs++;
    }
    if (o) ridTake(p, o);                             /* Remote ID: every mode, any session or none */
    s_nRx += recs;
    if (recs) {
        uint32_t now = millis();
        int32_t gap = s_c5BleMs ? (int32_t)(now - s_c5BleMs) : 0;
        if (gap > (int32_t)s_gapMax && gap < 60000) s_gapMax = (uint32_t)gap;
        s_c5BleMs = stamp(now);
    }
    if (!o || !s.on || s.real || s.ending) return;    /* no session takes them now */
    if (!s_ring) {
        s_ring = (uint8_t *)heap_caps_malloc(RING_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_ring) return;
    }
    bool fit;
    portENTER_CRITICAL(&s_mux);
    fit = RING_SIZE - 1 - ringUsed() >= (size_t)o;
    if (fit)
        for (int i = 0; i < o; i++) {
            s_ring[s_rh] = p[i];
            s_rh = (s_rh + 1) % RING_SIZE;
        }
    portEXIT_CRITICAL(&s_mux);
    if (!fit) {
        s_nDrop += recs;
        return;
    }
    evInit();
    post(&s_evDrain);
}

/* ------------------------------------------------------------------ tick */
static uint32_t s_moveAt;                /* a refused stop of the S3's own scan: again after this */

void rb_scan_tick(void)
{
    uint32_t now = millis();
    bool c5 = c5Ready(now);
    if (s_capSay) {
        uint32_t n = s_capSay;
        s_capSay = 0;
        if ((bool)::Serial)
            ::Serial.printf("[BLE] NimBLE held %lu devices from a scan that never ends and lets none go: they went\n", (unsigned long)n);
    }
    Sess x;
    portENTER_CRITICAL(&s_mux);
    x = s;
    if (s.on) s_lastOnMs = stamp(now);
    portEXIT_CRITICAL(&s_mux);
    if (!x.on) return;

    if (x.ending) {
        /* its DISC_COMPLETE is on its way (doneFn); one never handed over (NimBLE went down
         * meanwhile) ends the session here, so no mode waits on a scan that is not there */
        if ((int32_t)(now - s_endingAt) >= (int32_t)ENDING_MS) {
            portENTER_CRITICAL(&s_mux);
            if (s.on && s.ending && s.gen == x.gen) {
                s.on = false;
                s.ending = false;
                s_doneCb = nullptr;
                s_lastOnMs = stamp(now);
            }
            portEXIT_CRITICAL(&s_mux);
        }
        return;
    }
    if (!x.real && x.endAt && (int32_t)(now - x.endAt) >= 0) {   /* a timed session on the C5 ran out */
        bool ended;
        portENTER_CRITICAL(&s_mux);
        ended = s.on && !s.real && !s.ending && s.gen == x.gen;
        if (ended) {
            s.ending = true;            /* no more reports; on until doneFn hands over its end */
            s_doneCb = x.cb;
            s_doneArg = x.arg;
            s_doneGen = x.gen;
            s_endingAt = now;
        }
        portEXIT_CRITICAL(&s_mux);
        if (ended) {
            evInit();
            post(&s_evDone);
        }
        return;
    }
    bool local = !c5 && localAllowed();
    int why = x.real && local ? restartWhy(now) : 0;
    if (why) {
        /* stopped here: the branch for a session off the radio below starts it again at once with
         * the settings for now (restartWhy) */
        if (s_moveAt && (int32_t)(now - s_moveAt) < 0) return;
        int rc = __real_ble_gap_disc_cancel();
        if (rc != 0 && rc != BLE_HS_EALREADY) {
            s_moveAt = (now + RETRY_MS) | 1;
            return;
        }
        s_moveAt = 0;
        s_quiet = why >= 2;                           /* (no line for those: every text, every second) */
        s_quietAt = now;
        if (why == 2 && !s_yieldWas) s_nYield++;
        if (why == 3) s_nRefresh++;
        portENTER_CRITICAL(&s_mux);
        if (s.on && s.real && s.gen == x.gen) s.real = false;
        portEXIT_CRITICAL(&s_mux);
        return;
    }
    if (x.real && !local) {
        /* the C5 scans again, or a phone linked: the S3's radio stops scanning at once (if the
         * controller refuses, the scan goes on here and is stopped again shortly) */
        if (s_moveAt && (int32_t)(now - s_moveAt) < 0) return;
        int rc = __real_ble_gap_disc_cancel();
        if (rc != 0 && rc != BLE_HS_EALREADY) {
            s_moveAt = (now + RETRY_MS) | 1;
            return;
        }
        s_moveAt = 0;
        bool moved;
        portENTER_CRITICAL(&s_mux);
        moved = s.on && s.real && s.gen == x.gen;
        if (moved) s.real = false;
        portEXIT_CRITICAL(&s_mux);
        if (moved) {
            s_nToC5++;
            s_pauseSaid = false;
            if ((bool)::Serial)
                ::Serial.printf(c5 ? "[BLE] scans moved to the C5: the S3's radio is the phone's again (%d)\n"
                                   : "[BLE] a phone linked: the S3's own scan stopped, the radio is the link's (%d)\n",
                                rc);
        }
    } else if (!x.real && !c5 && !local) {
        if (!s_pauseSaid) {                           /* once per pause */
            s_pauseSaid = true;
            if ((bool)::Serial)
                ::Serial.printf("[BLE] the C5 is not scanning (can %d, says on %d, status %ld ms ago, reports %ld ms ago) and a phone is "
                                "linked: BLE scans pause, the link keeps the radio\n",
                                s_c5Can ? 1 : 0, s_c5On ? 1 : 0, s_c5StatMs ? (long)(int32_t)(now - s_c5StatMs) : -1L,
                                s_c5BleMs ? (long)(int32_t)(now - s_c5BleMs) : -1L);
        }
    } else if (!x.real && local && (!s_retryAt || (int32_t)(now - s_retryAt) >= 0)) {
        /* no phone and no C5 scan: the S3 scans itself meanwhile */
        int32_t rem = x.endAt ? (int32_t)(x.endAt - now) : BLE_HS_FOREVER;
        if (rem <= 0) rem = 1;
        struct ble_gap_disc_params q = x.p;
        capLocal(&q);
        portENTER_CRITICAL(&s_mux);
        bool still = s.on && !s.real && s.gen == x.gen;
        if (still) s.real = true;
        portEXIT_CRITICAL(&s_mux);
        if (!still) return;
        int rc = __real_ble_gap_disc(x.own, rem, &q, localCb, nullptr);
        if (rc != 0 && rc != BLE_HS_EALREADY) {
            portENTER_CRITICAL(&s_mux);
            if (s.gen == x.gen) s.real = false;
            portEXIT_CRITICAL(&s_mux);
            s_retryAt = (now + RETRY_MS) | 1;
            return;
        }
        s_retryAt = 0;
        s_pauseSaid = false;
        s_realAt = now;
        s_repAtStart = s_nLocalRep;
        bool quiet = s_quiet && (int32_t)(now - s_quietAt) < 1000;
        s_quiet = false;
        if (quiet) return;                            /* a receipt wait's or a refresh's: no line, no count */
        s_nToS3++;
        s_nLocal++;
#ifdef BOARD_OUISPY_XIAO
        if ((bool)::Serial) {
            if (s_capWas) ::Serial.printf("[BLE] scanning on %u %% of the radio, %s (a phone is linked)\n", (unsigned)s_capPct,
                                          s_capPassive ? "passive" : "active");
            else ::Serial.println("[BLE] scanning on the whole radio (no phone linked)");
        }
#else
        if ((bool)::Serial) ::Serial.println("[BLE] no phone and no C5 scan: the S3 scans itself meanwhile");
#endif
    } else if (c5) {
        s_pauseSaid = false;
    }
}

uint32_t rb_scan_results(void)
{
    return s_res;
}

uint32_t rb_scan_gen(void)
{
    return s.gen;
}

uint32_t rb_scan_stops(void)
{
    return s_nStops;
}

const char *rb_scan_diag(void)
{
    static char out[400];
    sp_tab_t *w = s_wait;
    snprintf(out, sizeof(out),
             ",\"scan\":\"%s\",\"c5can\":%d,\"c5rx\":%lu,\"c5dl\":%lu,\"c5dup\":%lu,\"c5drop\":%lu,\"toc5\":%lu,\"tos3\":%lu,\"local\":%lu,\"c5gap\":%lu"
             ",\"res\":%lu,\"rescap\":%lu,\"rspwait\":%d,\"rspnone\":%lu,\"rspfull\":%lu,\"settle\":%lu,\"late\":%lu"
             ",\"yield\":%lu,\"dupre\":%lu,\"lrep\":%lu,\"c5rid\":%lu,\"c5riddrop\":%lu",
             !s.on ? "off" : s.real ? "s3" : s.ending ? "ending" : c5Ready(millis()) ? "c5" : "paused", s_c5Can ? 1 : 0,
             (unsigned long)s_nRx, (unsigned long)s_nDeliver, (unsigned long)s_nDup, (unsigned long)s_nDrop,
             (unsigned long)s_nToC5, (unsigned long)s_nToS3, (unsigned long)s_nLocal, (unsigned long)s_gapMax,
             (unsigned long)s_res, (unsigned long)s_nCapped, w ? sp_count(w) : 0, w ? (unsigned long)w->nEnded : 0UL, w ? (unsigned long)w->nFull : 0UL,
             (unsigned long)s_nSettle, (unsigned long)s_nLate, (unsigned long)s_nYield, (unsigned long)s_nRefresh, (unsigned long)s_nLocalRep,
             (unsigned long)s_nRid, (unsigned long)s_nRidDrop);
    return out;
}
