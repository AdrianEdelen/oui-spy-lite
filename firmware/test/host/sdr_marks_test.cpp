// sdr_marks_test.cpp - the SDR's marks (lib/recon_shell/src/sdr_marks.c): what the identifier
// (sdr_ident.c, tested on real signals in sdr_ident_test.cpp) named, kept between its windows and
// dropped a while after it stops naming it; one carrier one mark (whichever channels it was named
// by), a named and an unnamed Wi-Fi network kept apart, the order (FPV, cell, then the strongest),
// the channel names the screen and the marks use, and the FPV scan's finds (each transmitter on a
// channel once, however many passes mark it; again once it has been gone a while).
//
//   test/host/run_tests.sh
#include "sdr_bands.h"
#include "sdr_marks.h"

#include <stdio.h>
#include <string.h>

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

static sdr_mark_t mk(char k, unsigned mhz, const char *l, unsigned db, unsigned w)
{
    sdr_mark_t m;
    memset(&m, 0, sizeof m);
    m.k = k;
    m.mhz = (uint16_t)mhz;
    snprintf(m.l, sizeof m.l, "%s", l);
    m.db = (uint8_t)db;
    m.w = (uint8_t)w;
    return m;
}

static const sdr_mark_t *find(const sdr_mark_t *m, int n, char k, const char *l)
{
    for (int i = 0; i < n; ++i)
        if (m[i].k == k && !strcmp(m[i].l, l)) return &m[i];
    return nullptr;
}

int main()
{
    sdr_marks_t t;
    sdr_mark_t out[SDR_MARKS_MAX];
    const uint32_t hold = 5000;

    /* 1. a mark stays between the identifier's windows, and goes once it is not named for hold */
    sdr_marks_reset(&t);
    sdr_mark_t a1 = mk(SDR_MARK_FPV, 5865, "A1", 60, 18);
    sdr_marks_ingest(&t, &a1, 1, 1000);
    int n = sdr_marks_current(&t, 1000, hold, out, SDR_MARKS_MAX);
    CHECK(n == 1 && find(out, n, SDR_MARK_FPV, "A1"), "FPV A1 shows at once");
    n = sdr_marks_current(&t, 5500, hold, out, SDR_MARKS_MAX);
    CHECK(n == 1, "still there 4.5 s on, between windows");
    n = sdr_marks_current(&t, 6500, hold, out, SDR_MARKS_MAX);
    CHECK(n == 0, "gone 5.5 s after it was last named");

    /* 2. one carrier, one mark: named A1, then A1/B8 (1 MHz apart), then A1 again */
    sdr_marks_reset(&t);
    sdr_mark_t v1 = mk(SDR_MARK_FPV, 5865, "A1", 60, 18), v2 = mk(SDR_MARK_FPV, 5865, "A1/B8", 61, 18);
    sdr_marks_ingest(&t, &v1, 1, 0);
    sdr_marks_ingest(&t, &v2, 1, 2000);
    n = sdr_marks_current(&t, 2000, hold, out, SDR_MARKS_MAX);
    CHECK(n == 1 && find(out, n, SDR_MARK_FPV, "A1/B8"), "one FPV mark, its newest name (got %d)", n);
    sdr_mark_t other = mk(SDR_MARK_FPV, 5806, "R5", 50, 18);
    sdr_marks_ingest(&t, &other, 1, 2000);
    n = sdr_marks_current(&t, 2000, hold, out, SDR_MARKS_MAX);
    CHECK(n == 2, "a second carrier 59 MHz away is a second mark");

    /* 3. a named Wi-Fi channel and an unnamed burst nearby are two marks, neither overwrites */
    sdr_marks_reset(&t);
    sdr_mark_t w149 = mk(SDR_MARK_WIFI, 5745, "149", 27, 20), wp = mk(SDR_MARK_WIFI, 5746, "", 27, 23);
    sdr_marks_ingest(&t, &w149, 1, 0);
    sdr_marks_ingest(&t, &wp, 1, 0);
    sdr_marks_ingest(&t, &w149, 1, 2000);
    n = sdr_marks_current(&t, 2000, hold, out, SDR_MARKS_MAX);
    CHECK(n == 2 && find(out, n, SDR_MARK_WIFI, "149") && find(out, n, SDR_MARK_WIFI, ""), "WIFI 149 and WIFI kept apart");

    /* 4. the order: FPV first, cell next, then the strongest */
    sdr_marks_reset(&t);
    sdr_mark_t ms[4] = { mk(SDR_MARK_WIFI, 2447, "8", 45, 20), mk(SDR_MARK_BLE, 2426, "38", 50, 2),
                         mk(SDR_MARK_CELL, 2152, "B1/66", 30, 7), mk(SDR_MARK_FPV, 5865, "A1", 20, 18) };
    sdr_marks_ingest(&t, ms, 4, 0);
    n = sdr_marks_current(&t, 0, hold, out, SDR_MARKS_MAX);
    CHECK(n == 4 && out[0].k == SDR_MARK_FPV && out[1].k == SDR_MARK_CELL && out[2].k == SDR_MARK_BLE && out[3].k == SDR_MARK_WIFI,
          "FPV, CELL, then the strongest");

    /* 5. a sweep holds its marks longer (its steps decide once in 8 passes) */
    sdr_marks_reset(&t);
    sdr_marks_ingest(&t, &a1, 1, 0);
    CHECK(sdr_marks_current(&t, 12000, 13300, out, SDR_MARKS_MAX) == 1, "held 12 s in a sweep holding 13.3 s");

    /* 6. more marks than slots: the oldest goes */
    sdr_marks_reset(&t);
    for (int i = 0; i < SDR_MARK_SLOTS + 2; ++i) {
        char l[6];
        snprintf(l, sizeof l, "%d", i);
        sdr_mark_t b = mk(SDR_MARK_BLE, 2402 + 30 * i, l, 20, 2);
        sdr_marks_ingest(&t, &b, 1, (uint32_t)i * 10);
    }
    n = sdr_marks_current(&t, 200, hold, out, SDR_MARKS_MAX);
    CHECK(n == SDR_MARKS_MAX, "at most %d shown (got %d)", SDR_MARKS_MAX, n);

    /* 7. the channel helpers */
    uint16_t at = 0;
    CHECK(sdr_ble_channel(2402, &at) == 37 && at == 2402, "BLE 37");
    CHECK(sdr_ble_channel(2426, &at) == 38, "BLE 38");
    CHECK(sdr_ble_channel(2480, &at) == 39, "BLE 39");
    CHECK(sdr_ble_channel(2404, &at) == 0 && sdr_ble_channel(2424, &at) == 10 && sdr_ble_channel(2428, &at) == 11 &&
              sdr_ble_channel(2478, &at) == 36, "BLE data channels 0, 10, 11, 36");
    CHECK(sdr_wifi_channel(2412, &at) == 1 && sdr_wifi_channel(2484, &at) == 14 && sdr_wifi_channel(5180, &at) == 36 &&
              sdr_wifi_channel(5745, &at) == 149 && sdr_wifi_channel(5600, &at) == 120, "Wi-Fi 1, 14, 36, 149, 120");
    CHECK(sdr_wifi_channel(5955, &at) == 1001 && at == 5955 && sdr_wifi_channel(5995, &at) == 1009, "Wi-Fi 6E 1 and 9");
    CHECK(sdr_wifi_channel(2600, &at) < 0, "2600 is no Wi-Fi channel");
    CHECK(sdr_fpv_channel(5698, 3.0, &at) && !strcmp(sdr_fpv_channel(5698, 3.0, &at), "R2") && at == 5695 &&
              sdr_fpv_channel(5715, 3.0, &at) == nullptr, "3 MHz from R2 still R2; 5715, 10 MHz from any, none");
    CHECK(!strcmp(sdr_mark_kind_id(SDR_MARK_FPV), "fpv") && !strcmp(sdr_mark_kind_name(SDR_MARK_CELL), "CELL"), "kind names");
    int ble = sdr_band_find("ble");
    CHECK(ble >= 0 && sdr_band_at(ble)->nch == 40, "the BLE band has 40 channels");
    CHECK(ble >= 0 && sdr_band_ch_find(ble, "38") > 0 && sdr_band_at(ble)->ch[sdr_band_ch_find(ble, "38") - 1].mhz == 2426,
          "BLE band: channel 38 is 2426");

    /* 8. the FPV scan's finds, a pass a tick */
    const uint32_t grace = 3;
    sdr_fpv_found_t f;
    sdr_fpv_found_reset(&f);
    sdr_mark_t got;
    memset(&got, 0, sizeof got);
    sdr_mark_t r3 = mk(SDR_MARK_FPV, 5732, "R3", 30, 18), r3off = mk(SDR_MARK_FPV, 5734, "", 22, 18),
               f4 = mk(SDR_MARK_FPV, 5800, "F4", 40, 18), r5 = mk(SDR_MARK_FPV, 5806, "R5", 25, 18),
               loose = mk(SDR_MARK_FPV, 5715, "", 35, 18), wifi = mk(SDR_MARK_WIFI, 5745, "149", 40, 20);
    CHECK(sdr_fpv_found(&f, nullptr, 0, 1, grace, &got) == 0, "nothing marked, nothing found");
    CHECK(sdr_fpv_found(&f, &loose, 1, 2, grace, &got) == 0, "an FPV signal on no channel is no channel found");
    CHECK(sdr_fpv_found(&f, &wifi, 1, 3, grace, &got) == 0, "a Wi-Fi mark is none");
    CHECK(sdr_fpv_found(&f, &r3, 1, 4, grace, &got) == 1 && !strcmp(got.l, "R3") && got.mhz == 5732, "R3 found");
    int again = 0;
    for (uint32_t p = 5; p < 40; ++p) again += sdr_fpv_found(&f, &r3, 1, p, grace, &got);
    CHECK(again == 0, "R3 marked pass after pass: found once (got %d more)", again);
    CHECK(sdr_fpv_found(&f, &r3off, 1, 40, grace, &got) == 0, "R3's carrier unnamed a pass (2 MHz off): still held");
    CHECK(sdr_fpv_found(&f, &r3, 1, 41, grace, &got) == 0, "named again: no new find");
    CHECK(sdr_fpv_found(&f, nullptr, 0, 43, grace, &got) == 0 && sdr_fpv_found(&f, &r3, 1, 44, grace, &got) == 0,
          "a pass or two without it (the marks cleared a moment): no new find");
    CHECK(sdr_fpv_found(&f, nullptr, 0, 48, grace, &got) == 0 && sdr_fpv_found(&f, &r3, 1, 49, grace, &got) == 1,
          "gone longer than the grace, then marked again: found again");
    sdr_mark_t two[3] = { f4, r3, r5 };                                    /* by rank, as the marks come */
    memset(&got, 0, sizeof got);
    CHECK(sdr_fpv_found(&f, two, 3, 50, grace, &got) == 2 && !strcmp(got.l, "F4"),
          "F4 and R5 together: two finds, the first the strongest (got %s)", got.l);
    CHECK(sdr_fpv_found(&f, two, 3, 51, grace, &got) == 0, "and none the next pass");
    sdr_fpv_found_reset(&f);
    CHECK(sdr_fpv_found(&f, two, 3, 52, grace, &got) == 3, "started over (another band, a new session): all three again");
    /* full: more transmitters than it holds, the one marked longest ago goes */
    sdr_fpv_found_reset(&f);
    int many = 0;
    for (int i = 0; i < SDR_FPV_FOUND_MAX + 2; ++i) {
        char l[6];
        snprintf(l, sizeof l, "X%d", i);
        sdr_mark_t x = mk(SDR_MARK_FPV, 5000 + 20 * i, l, 30, 18);
        many += sdr_fpv_found(&f, &x, 1, (uint32_t)(100 + i), 1000, &got);
    }
    CHECK(many == SDR_FPV_FOUND_MAX + 2 && f.n == SDR_FPV_FOUND_MAX, "%d found, %d held", many, f.n);
    sdr_mark_t x0 = mk(SDR_MARK_FPV, 5000, "X0", 30, 18), xl = mk(SDR_MARK_FPV, 5000 + 20 * (SDR_FPV_FOUND_MAX + 1), "XL", 30, 18);
    CHECK(sdr_fpv_found(&f, &xl, 1, 200, 1000, &got) == 0 && sdr_fpv_found(&f, &x0, 1, 201, 1000, &got) == 1,
          "the newest still held, the oldest let go");
    /* the tick wraps */
    sdr_fpv_found_reset(&f);
    CHECK(sdr_fpv_found(&f, &r3, 1, 0xFFFFFFFEu, grace, &got) == 1 && sdr_fpv_found(&f, &r3, 1, 1, grace, &got) == 0,
          "held across the tick's wrap");

    printf("sdr_marks_test: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
