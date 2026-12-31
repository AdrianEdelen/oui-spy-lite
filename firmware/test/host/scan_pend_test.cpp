// scan_pend_test.cpp - the scan responses an active scan waits for (lib/recon_link/src/scan_pend.c):
// a scannable advert begins a wait and its scan response ends it, repeats keep the first start
// and freshen the signal, passive scans and other report types begin nothing, a full table ends
// its oldest, due waits come oldest first, the clock may wrap. Then a model of NimBLE-Arduino
// 1.4.3's NimBLEScan::handleGapEvent (an active scan, maxResults 0, a callback set) is fed a long
// stream of adverts from devices that change their random address and answer scan requests
// sometimes, always or never: alone it holds more and more devices for good (the internal RAM
// the S3 ran out of); with the table's empty scan responses it never holds more than SP_N, and
// every device is reported within SP_WAIT_MS of its first unanswered advert.
//
//   test/host/run_tests.sh
#include "scan_pend.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <map>
#include <set>
#include <vector>

static int checks, fails;
#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        ++checks;                                                          \
        if (!(cond)) {                                                     \
            ++fails;                                                       \
            printf("FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond);         \
            printf(__VA_ARGS__);                                           \
            printf("\n");                                                  \
        }                                                                  \
    } while (0)

static void addrOf(uint32_t id, uint8_t a[6])
{
    for (int i = 0; i < 6; i++) a[i] = (uint8_t)(id >> (8 * (i % 4))) ^ (uint8_t)(i * 37);
}

static void unitChecks(void)
{
    sp_tab_t t;
    sp_wait_t e;
    uint8_t a[6], b[6];
    addrOf(1, a);
    addrOf(2, b);

    sp_reset(&t, 7);
    CHECK(t.gen == 7 && sp_count(&t) == 0, "reset: gen %u count %d", t.gen, sp_count(&t));

    /* advert, then its answer: nothing left, nothing ended */
    CHECK(sp_report(&t, a, 1, SP_ADV_IND, -60, 0, 1000, &e) == 0, "a first advert ends nothing");
    CHECK(sp_count(&t) == 1, "one wait: %d", sp_count(&t));
    CHECK(sp_report(&t, a, 1, SP_SCAN_RSP, -61, 0, 1010, &e) == 0, "an answer ends nothing here");
    CHECK(sp_count(&t) == 0, "answered: %d", sp_count(&t));
    CHECK(sp_due(&t, 999999, 0, &e) == 0, "nothing due once answered");

    /* unanswered: due at SP_WAIT_MS from the first advert, with the latest signal and type */
    sp_report(&t, a, 1, SP_ADV_SCAN_IND, -70, 0, 2000, &e);
    sp_report(&t, a, 0, SP_ADV_IND, -55, 0, 2000 + SP_WAIT_MS - 10, &e);   /* a repeat keeps the start */
    CHECK(sp_due(&t, 2000 + SP_WAIT_MS - 1, SP_WAIT_MS, &e) == 0, "not due before SP_WAIT_MS");
    CHECK(sp_due(&t, 2000 + SP_WAIT_MS, SP_WAIT_MS, &e) == 1, "due at SP_WAIT_MS");
    CHECK(!memcmp(e.addr, a, 6) && e.rssi == -55 && e.type == 0, "the latest signal and type: %d %u", e.rssi, e.type);
    CHECK(sp_count(&t) == 0 && sp_due(&t, 2000 + 10 * SP_WAIT_MS, 0, &e) == 0, "ended once");

    /* a passive scan, and reports that are not scannable, begin nothing */
    CHECK(sp_report(&t, a, 1, SP_ADV_IND, -60, 1, 3000, &e) == 0 && sp_count(&t) == 0, "passive: no wait");
    sp_report(&t, a, 1, SP_ADV_NONCONN, -60, 0, 3000, &e);
    sp_report(&t, b, 1, SP_ADV_DIRECT, -60, 0, 3000, &e);
    sp_report(&t, b, 1, SP_SCAN_RSP, -60, 0, 3000, &e);    /* an answer to nothing we know */
    CHECK(sp_count(&t) == 0, "non-scannable reports: no wait (%d)", sp_count(&t));

    /* a non-scannable report from an address that waits keeps the wait, freshens the signal */
    sp_report(&t, a, 1, SP_ADV_IND, -80, 0, 4000, &e);
    sp_report(&t, a, 1, SP_ADV_NONCONN, -40, 0, 4100, &e);
    CHECK(sp_count(&t) == 1, "still waits");
    CHECK(sp_due(&t, 4000 + SP_WAIT_MS, SP_WAIT_MS, &e) == 1 && e.rssi == -40, "freshened signal %d", e.rssi);

    /* due waits come oldest first; a wait of 0 ends every one, whatever its age */
    sp_reset(&t, 8);
    for (uint32_t k = 0; k < 5; k++) {
        uint8_t x[6];
        addrOf(100 + k, x);
        sp_report(&t, x, 1, SP_ADV_IND, (int8_t)-k, 0, 5000 + 100 * (4 - k), &e);   /* 104 is the oldest */
    }
    uint32_t last = 0;
    int n = 0;
    while (sp_due(&t, 5000 + 400 + SP_WAIT_MS, SP_WAIT_MS, &e)) {
        uint8_t want[6];
        addrOf(104 - n, want);
        CHECK(!memcmp(e.addr, want, 6), "oldest first: due %d", n);
        CHECK(e.at >= last, "in order: began %u after %u", e.at, last);
        last = e.at;
        n++;
    }
    CHECK(n == 5, "five due: %d", n);
    sp_report(&t, a, 1, SP_ADV_IND, -60, 0, 9000, &e);
    CHECK(sp_due(&t, 9001, SP_WAIT_MS, &e) == 0 && sp_due(&t, 9001, 0, &e) == 1, "wait 0: ends a young wait too");

    /* a session that filters duplicates waits longer (SP_WAIT_DUP_MS) */
    sp_reset(&t, 11);
    sp_report(&t, a, 1, SP_ADV_IND, -60, 0, 30000, &e);
    CHECK(sp_due(&t, 30000 + SP_WAIT_MS, SP_WAIT_DUP_MS, &e) == 0, "duplicates filtered: not due at SP_WAIT_MS");
    CHECK(sp_due(&t, 30000 + SP_WAIT_DUP_MS, SP_WAIT_DUP_MS, &e) == 1, "duplicates filtered: due at SP_WAIT_DUP_MS");

    /* a full table ends its oldest for room */
    sp_reset(&t, 9);
    uint32_t ended0 = t.nEnded, full0 = t.nFull;
    for (uint32_t k = 0; k < SP_N; k++) {
        uint8_t x[6];
        addrOf(1000 + k, x);
        CHECK(sp_report(&t, x, 1, SP_ADV_IND, -60, 0, 10000 + k, &e) == 0, "room for %u", k);
    }
    CHECK(sp_count(&t) == SP_N, "full: %d", sp_count(&t));
    uint8_t x[6];
    addrOf(5000, x);
    CHECK(sp_report(&t, x, 1, SP_ADV_IND, -60, 0, 20000, &e) == 1, "full: the oldest ends");
    uint8_t first[6];
    addrOf(1000, first);
    CHECK(!memcmp(e.addr, first, 6), "the oldest was ended");
    CHECK(sp_count(&t) == SP_N && t.nFull == full0 + 1 && t.nEnded == ended0 + 1, "count %d full %u", sp_count(&t), t.nFull);

    /* the millisecond clock wraps */
    sp_reset(&t, 10);
    sp_report(&t, a, 1, SP_ADV_IND, -60, 0, 0xFFFFFF00u, &e);
    CHECK(sp_due(&t, 0xFFFFFF00u + SP_WAIT_MS - 1, SP_WAIT_MS, &e) == 0, "wrap: not yet");
    CHECK(sp_due(&t, 0xFFFFFF00u + SP_WAIT_MS, SP_WAIT_MS, &e) == 1, "wrap: due");
    /* now 0 is a time like any other: a wait begun at 0 still counts as one */
    sp_report(&t, a, 1, SP_ADV_IND, -60, 0, 0, &e);
    CHECK(sp_count(&t) == 1, "begun at 0");
    /* a wait begun after now was read counts as just begun, not as 49 days old */
    CHECK(sp_due(&t, 0xFFFFFFF0u, SP_WAIT_MS, &e) == 0, "begun after now: not due");
}

/* ------------------------------------------------------ NimBLE, as handleGapEvent does it */
struct Held {
    uint8_t advType;    /* its first report's: decides whether its report waits for an answer */
    uint32_t created;
};

struct Model {
    std::map<uint64_t, Held> held;     /* m_scanResults: the devices kept */
    uint32_t reported = 0, worst = 0, maxHeld = 0;
    std::map<uint64_t, uint32_t> waitedSince;   /* first unanswered scannable advert, per held device */

    static uint64_t key(const uint8_t a[6])
    {
        uint64_t k = 0;
        for (int i = 0; i < 6; i++) k = k << 8 | a[i];
        return k;
    }
    /* one BLE_GAP_EVENT_DISC, active scan, maxResults 0, a callback set */
    void report(const uint8_t a[6], uint8_t evt, uint32_t now)
    {
        uint64_t k = key(a);
        auto it = held.find(k);
        if (it == held.end()) {
            if (evt == SP_SCAN_RSP) return;                       /* scan response from unknown device */
            it = held.emplace(k, Held{evt, now}).first;
        }
        bool waits = it->second.advType == SP_ADV_IND || it->second.advType == SP_ADV_SCAN_IND;
        if (!waits || evt == SP_SCAN_RSP) {
            uint32_t w = now - it->second.created;
            if (w > worst) worst = w;
            reported++;
            held.erase(it);                                       /* pScan->erase(): let go */
        }
        if (held.size() > maxHeld) maxHeld = (uint32_t)held.size();
    }
};

struct Dev {
    uint32_t addr;      /* its current address (a counter: every change is a new one) */
    int answers;        /* percent of its scannable adverts answered (0: never) */
    uint8_t type;       /* what it advertises */
};

static void modelRun(bool withTable, uint32_t seed, uint32_t *heldEnd, uint32_t *maxHeld, uint32_t *worst,
                     uint32_t *reported, uint32_t *adverts, uint32_t *addrs)
{
    srand(seed);
    Model m;
    sp_tab_t t;
    sp_reset(&t, 1);
    std::vector<Dev> devs(120);
    uint32_t nextAddr = 1;
    for (auto &d : devs) {
        d.addr = nextAddr++;
        int r = rand() % 100;
        d.answers = r < 30 ? 0 : r < 70 ? 50 + rand() % 45 : 100;
        int ty = rand() % 100;
        d.type = ty < 60 ? SP_ADV_IND : ty < 70 ? SP_ADV_SCAN_IND : ty < 95 ? SP_ADV_NONCONN : SP_ADV_DIRECT;
    }
    uint32_t now = 1, nAdv = 0;
    uint32_t flushAt = 0;
    sp_wait_t e;
    for (int step = 0; step < 400000; step++) {
        now += 1 + rand() % 4;                                    /* a report every 2.5 ms or so */
        Dev &d = devs[rand() % devs.size()];
        if (rand() % 400 == 0) d.addr = nextAddr++;               /* a new random address */
        uint8_t a[6];
        addrOf(d.addr, a);
        m.report(a, d.type, now);
        nAdv++;
        if (withTable && sp_report(&t, a, 0, d.type, -60, 0, now, &e)) m.report(e.addr, SP_SCAN_RSP, now);
        bool scannable = d.type == SP_ADV_IND || d.type == SP_ADV_SCAN_IND;
        if (scannable && rand() % 100 < d.answers && rand() % 10) {   /* answered, and the answer not lost */
            m.report(a, SP_SCAN_RSP, now);
            if (withTable) sp_report(&t, a, 0, SP_SCAN_RSP, -60, 0, now, &e);
        }
        if (withTable && now - flushAt >= 200) {                  /* rb_scan.cpp: every 200 ms */
            flushAt = now;
            while (sp_due(&t, now, SP_WAIT_MS, &e)) m.report(e.addr, SP_SCAN_RSP, now);
            CHECK(m.held.size() <= (size_t)SP_N, "held %zu at step %d", m.held.size(), step);
            for (auto &h : m.held) {
                bool waits = h.second.advType == SP_ADV_IND || h.second.advType == SP_ADV_SCAN_IND;
                if (!waits) continue;
                uint8_t ha[6];
                for (int i = 0; i < 6; i++) ha[i] = (uint8_t)(h.first >> (8 * (5 - i)));
                bool inTable = false;
                for (int i = 0; i < SP_N; i++)
                    if (t.w[i].at && !memcmp(t.w[i].addr, ha, 6)) inTable = true;
                CHECK(inTable, "a device NimBLE holds back is in the table (step %d)", step);
            }
        }
    }
    *heldEnd = (uint32_t)m.held.size();
    *maxHeld = m.maxHeld;
    *worst = m.worst;
    *reported = m.reported;
    *adverts = nAdv;
    *addrs = nextAddr - 1;
}

int main(void)
{
    unitChecks();

    uint32_t heldA, maxA, worstA, repA, advA, addrA;
    uint32_t heldB, maxB, worstB, repB, advB, addrB;
    modelRun(false, 1234, &heldA, &maxA, &worstA, &repA, &advA, &addrA);
    modelRun(true, 1234, &heldB, &maxB, &worstB, &repB, &advB, &addrB);
    printf("model, %u adverts from %u addresses:\n", advA, addrA);
    printf("  NimBLE alone: holds %u devices at the end (most %u)\n", heldA, maxA);
    printf("  with the table: holds %u at the end (most %u), the longest a report waited %u ms\n", heldB, maxB, worstB);
    CHECK(heldA > 4 * SP_N, "the model shows the leak: NimBLE alone held %u", heldA);
    CHECK(maxB <= SP_N + 1, "with the table, at most SP_N held (+1 before a full table ends its oldest): %u", maxB);
    CHECK(worstB <= SP_WAIT_MS + 200 + 10, "every report within SP_WAIT_MS (+ the 200 ms pass): %u", worstB);
    CHECK(repB > repA, "with the table more devices are reported: %u > %u", repB, repA);

    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
