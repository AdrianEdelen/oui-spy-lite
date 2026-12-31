// siggen_test.cpp - SIGGEN's rules (lib/recon_shell/src/siggen_core.h): the C5 sends carriers and
// standard test packets on the channel grids only, and the power numbers it hands Espressif's RF
// test library stay inside what that library handles without wrapping round to more power.
//   - the grids: Wi-Fi 1-14 and the 20 MHz channels 36-177 at 802.11's centre frequencies, BLE's
//     40 channels every 2 MHz from 2402 with its own numbering (37 / 38 / 39 advertising); every
//     other number, and every MHz between, is refused;
//   - the check: off-grid channels, 802.11b at 5 GHz, OFDM on channel 14, power past the kind's
//     least, a rate, gap, waveform or pattern a kind does not have, an unknown kind: all refused;
//   - the API's numbers for every wish the check passes: the carrier's attenuation index (channel
//     offset + backoff + 32, a signed byte) never goes negative for offsets up to +35, Wi-Fi's
//     backoff is a positive signed byte, BLE's level is 0-15, the BT carrier's attenuation
//     (power + 40) never reaches 129; more dB under means less power, and the default is the least;
//   - the console's words for kinds, channels (numbers and MHz), rates, power, gaps, waveforms
//     and patterns;
//   - the waveforms: every shape's every point at every frequency, width and period stays inside its
//     band and its range, the shapes are what they say (a square's two edges, a sawtooth climbing,
//     a triangle up and down, a sine round its centre), and the times add up to the period;
//   - the module's wish: the least power on open and on every kind change, the rate following
//     the channel, and long random runs of taps never producing a wish the check refuses;
//   - the link packet: a wish goes through link_proto's framing and comes back the same.
//
//   test/host/run_tests.sh
#include "siggen_core.h"
#include "sdr_bands.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <initializer_list>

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

/* 802.11's channel centres, written out the long way. */
static unsigned wifi_mhz_802_11(int ch)
{
    if (ch >= 1 && ch <= 13) return 2412 + 5 * (ch - 1);
    if (ch == 14) return 2484;
    return 5000 + 5 * ch;
}

static void test_grids(void)
{
    /* Wi-Fi: exactly 1-14 and the 20 MHz channels of UNII-1 .. UNII-4 */
    int n = 0;
    for (int ch = 0; ch <= 255; ++ch) {
        bool on = (ch >= 1 && ch <= 14) || (ch >= 36 && ch <= 64 && ch % 4 == 0) ||
                  (ch >= 100 && ch <= 144 && ch % 4 == 0) || (ch >= 149 && ch <= 177 && (ch - 149) % 4 == 0);
        for (uint8_t kind : { (uint8_t)SG_CW, (uint8_t)SG_WIFI }) {
            CHECK((sg_ch_index(kind, (uint8_t)ch) >= 0) == on, "kind %u channel %d on the grid: %d", kind, ch, on);
            CHECK(sg_mhz(kind, (uint8_t)ch) == (on ? wifi_mhz_802_11(ch) : 0u), "kind %u channel %d: %u MHz", kind, ch,
                  sg_mhz(kind, (uint8_t)ch));
        }
        n += on;
    }
    CHECK(n == 42 && SG_WIFI_NCH == 42, "%d Wi-Fi channels", n);
    CHECK(sg_mhz(SG_CW, 1) == 2412 && sg_mhz(SG_CW, 13) == 2472 && sg_mhz(SG_CW, 36) == 5180 && sg_mhz(SG_CW, 177) == 5885,
          "Wi-Fi ends");
    for (int i = 1; i < SG_WIFI_NCH; ++i)
        CHECK(sg_mhz(SG_CW, k_sg_wifi_ch[i]) > sg_mhz(SG_CW, k_sg_wifi_ch[i - 1]), "Wi-Fi order at %d", i);

    /* BLE: RF 0-39 every 2 MHz, BLE's numbers both ways */
    for (int rf = 0; rf <= 255; ++rf) {
        bool on = rf < 40;
        for (uint8_t kind : { (uint8_t)SG_BLE, (uint8_t)SG_BTCW }) {
            CHECK((sg_ch_index(kind, (uint8_t)rf) >= 0) == on, "kind %u rf %d", kind, rf);
            CHECK(sg_mhz(kind, (uint8_t)rf) == (on ? 2402u + 2u * rf : 0u), "kind %u rf %d MHz", kind, rf);
        }
    }
    CHECK(sg_ble_num(0) == 37 && sg_ble_num(12) == 38 && sg_ble_num(39) == 39, "advertising channels");
    CHECK(sg_ble_num(1) == 0 && sg_ble_num(11) == 10 && sg_ble_num(13) == 11 && sg_ble_num(38) == 36, "data channels");
    int seen[40] = { 0 };
    for (int rf = 0; rf < 40; ++rf) {
        int num = sg_ble_num((uint8_t)rf);
        CHECK(num >= 0 && num <= 39, "rf %d -> %d", rf, num);
        if (num >= 0 && num <= 39) seen[num]++;
        CHECK(sg_ble_rf(num) == rf, "rf %d -> %d -> %d", rf, num, sg_ble_rf(num));
    }
    for (int i = 0; i < 40; ++i) CHECK(seen[i] == 1, "BLE number %d used %d times", i, seen[i]);
    CHECK(sg_ble_rf(40) == -1 && sg_ble_rf(-1) == -1 && sg_ble_num(40) == -1, "BLE out of range");
    CHECK(sg_mhz(SG_BLE, (uint8_t)sg_ble_rf(38)) == 2426 && sg_mhz(SG_BLE, (uint8_t)sg_ble_rf(39)) == 2480, "BLE 38 / 39");

    /* stepping: frequency order, stopping at the ends */
    uint8_t ch = 1;
    for (int i = 1; i < SG_WIFI_NCH; ++i) {
        uint8_t nx = sg_ch_step(SG_CW, ch, +1);
        CHECK(nx == k_sg_wifi_ch[i], "step up from %u: %u", ch, nx);
        CHECK(sg_ch_step(SG_CW, nx, -1) == ch, "step back to %u", ch);
        ch = nx;
    }
    CHECK(sg_ch_step(SG_CW, 177, +1) == 177 && sg_ch_step(SG_CW, 1, -1) == 1, "Wi-Fi ends hold");
    CHECK(sg_ch_step(SG_CW, 14, +1) == 36 && sg_ch_step(SG_CW, 36, -1) == 14, "2.4 to 5 GHz");
    CHECK(sg_ch_step(SG_BLE, 39, +1) == 39 && sg_ch_step(SG_BLE, 0, -1) == 0 && sg_ch_step(SG_BLE, 7, +1) == 8, "BLE steps");
    CHECK(sg_ch_step(SG_CW, 15, +1) == 1, "off the grid: the first");

    char t[16];
    sg_ch_text(SG_CW, 165, t, sizeof t);
    CHECK(!strcmp(t, "CH 165"), "%s", t);
    sg_ch_text(SG_BTCW, 0, t, sizeof t);
    CHECK(!strcmp(t, "BLE 37"), "%s", t);
    sg_ch_text(SG_BLE, 19, t, sizeof t);
    CHECK(!strcmp(t, "BLE 17"), "%s", t);
}

static link_siggen_t W(uint8_t kind, uint8_t ch, uint8_t att, uint8_t rate = 0, uint8_t duty = 0)
{
    link_siggen_t w;
    memset(&w, 0, sizeof w);
    w.kind = kind;
    w.ch = ch;
    w.att = att;
    w.rate = rate;
    w.duty = duty;
    return w;
}

static void test_check(void)
{
    link_siggen_t w;
    w = W(SG_CW, 6, 15);
    CHECK(!sg_check(&w), "carrier on 6");
    w = W(SG_CW, 15, 15);
    CHECK(sg_check(&w) && !strcmp(sg_check(&w), "channel"), "channel 15");
    w = W(SG_CW, 34, 15);
    CHECK(sg_check(&w), "channel 34 (no 20 MHz channel at 5170)");
    w = W(SG_CW, 6, 16);
    CHECK(sg_check(&w) && !strcmp(sg_check(&w), "power"), "carrier at 16 dB under");
    w = W(SG_CW, 6, 15, 4);
    CHECK(sg_check(&w) && !strcmp(sg_check(&w), "rate"), "a carrier has no rate");
    w = W(SG_BTCW, 6, 15, 0, 1);
    CHECK(sg_check(&w) && !strcmp(sg_check(&w), "duty"), "the BT carrier has no duty");
    w = W(SG_WIFI, 36, 16, SG_RATE_1M);
    CHECK(sg_check(&w) && !strcmp(sg_check(&w), "rate"), "802.11b at 5180");
    w = W(SG_WIFI, 14, 16, SG_RATE_6M);
    CHECK(sg_check(&w), "OFDM on 14");
    w = W(SG_WIFI, 14, 16, 3);
    CHECK(!sg_check(&w), "11M on 14");
    w = W(SG_WIFI, 149, 0, 19, 1);
    CHECK(!sg_check(&w), "MCS7 on 149, full, the most power");
    w = W(SG_WIFI, 149, 17, 19);
    CHECK(sg_check(&w), "Wi-Fi 17 dB under");
    w = W(SG_WIFI, 149, 16, 20);
    CHECK(sg_check(&w), "rate 20");
    w = W(SG_WIFI, 6, 16, 4, 3);
    CHECK(!sg_check(&w), "a 100 ms gap");
    w = W(SG_WIFI, 6, 16, 4, 4);
    CHECK(sg_check(&w) && !strcmp(sg_check(&w), "duty"), "gap 4");
    w = W(SG_CW, 6, 15);
    w.wave = SG_WAVE_HOP;
    w.width = SG_NWIDTH - 1;
    w.period = SG_NPERIOD - 1;
    CHECK(!sg_check(&w), "a hop over 160 MHz, 5 s each");
    w.wave = SG_NWAVE;
    CHECK(sg_check(&w) && !strcmp(sg_check(&w), "wave"), "wave 7");
    w.wave = SG_WAVE_SINE;
    w.width = SG_NWIDTH;
    CHECK(sg_check(&w) && !strcmp(sg_check(&w), "wave"), "width past the table");
    w.width = 0;
    w.period = SG_NPERIOD;
    CHECK(sg_check(&w) && !strcmp(sg_check(&w), "wave"), "period past the table");
    w = W(SG_CW, 6, 15, 0, SG_NPDUTY - 1);
    w.wave = SG_WAVE_PULSE;
    CHECK(!sg_check(&w), "a pulse 90 %% on");
    w.duty = SG_NPDUTY;
    CHECK(sg_check(&w) && !strcmp(sg_check(&w), "duty"), "a pulse's duty past the table");
    w = W(SG_WIFI, 6, 16, 4);
    w.wave = SG_WAVE_PULSE;
    CHECK(sg_check(&w) && !strcmp(sg_check(&w), "wave"), "Wi-Fi packets have no waveform");
    w = W(SG_BTCW, 6, 20);
    w.wave = SG_WAVE_SINE;
    CHECK(sg_check(&w) && !strcmp(sg_check(&w), "wave"), "the BT carrier has no waveform");
    w = W(SG_BLE, 0, 45);
    w.pat = SG_PAT_00111100;
    CHECK(!sg_check(&w), "BLE 00111100");
    w.pat = SG_NPAT;
    CHECK(sg_check(&w) && !strcmp(sg_check(&w), "pattern"), "pattern 4");
    w = W(SG_CW, 6, 15);
    w.pat = 1;
    CHECK(sg_check(&w) && !strcmp(sg_check(&w), "pattern"), "a carrier has no pattern");
    w = W(SG_BLE, 39, 45, 3);
    CHECK(!sg_check(&w), "BLE coded S2 on 2480 at the least");
    w = W(SG_BLE, 40, 45);
    CHECK(sg_check(&w), "BLE rf 40");
    w = W(SG_BLE, 0, 44);
    CHECK(sg_check(&w), "BLE 44 dB (not a level)");
    w = W(SG_BLE, 0, 48);
    CHECK(sg_check(&w), "BLE 48 dB");
    w = W(SG_BLE, 0, 45, 4);
    CHECK(sg_check(&w), "BLE rate 4");
    w = W(SG_BTCW, 12, 20);
    CHECK(!sg_check(&w), "BT carrier on 2426");
    w = W(SG_BTCW, 12, 24);
    CHECK(sg_check(&w), "BT carrier 24 dB under");
    w = W(4, 6, 0);
    CHECK(sg_check(&w) && !strcmp(sg_check(&w), "kind"), "kind 4");
}

/* Every wish the check passes, with the API's numbers held against the library's limits. */
static void test_api(void)
{
    int passed = 0;
    for (int kind = 0; kind <= SG_KINDS; ++kind)
        for (int ch = 0; ch <= 255; ++ch)
            for (int att = 0; att <= 64; ++att)
                for (int rate = 0; rate <= 21; ++rate)
                    for (int duty = 0; duty <= SG_NPDUTY; ++duty) {
                        link_siggen_t w = W((uint8_t)kind, (uint8_t)ch, (uint8_t)att, (uint8_t)rate, (uint8_t)duty);
                        sg_api_t a;
                        bool ok = !sg_check(&w);
                        CHECK(sg_api(&w, &a) == ok, "sg_api and sg_check agree: %d %d %d %d %d", kind, ch, att, rate, duty);
                        if (!ok) continue;
                        ++passed;
                        CHECK(sg_mhz((uint8_t)kind, (uint8_t)ch) > 0, "passed off the grid");
                        CHECK(a.chan == (uint32_t)ch, "chan");
                        switch (kind) {
                        case SG_CW:
                            /* the library: index = offset + backoff + 32, a signed byte, below 0 -> 0 (the most) */
                            for (int off = -20; off <= 35; ++off) {
                                int idx = (int8_t)(uint8_t)(off + (int)a.backoff + 32);
                                CHECK(idx >= 0 && idx == off + (int)a.backoff + 32, "carrier wraps: offset %d backoff %u", off,
                                      a.backoff);
                            }
                            CHECK(a.backoff == 4u * att, "carrier backoff");
                            CHECK(a.wave == SG_WAVE_STEADY && a.lo == sg_mhz(SG_CW, (uint8_t)ch) && a.hi == a.lo &&
                                      a.centre == a.lo,
                                  "steady");
                            break;
                        case SG_WIFI:
                            /* the PHY: its most (about 80, a signed byte) - backoff, kept at 16 or over */
                            CHECK(a.backoff <= 64 && (int8_t)a.backoff >= 0 && 80 - (int)a.backoff >= 16, "Wi-Fi backoff %u",
                                  a.backoff);
                            CHECK(a.rate == k_sg_wifi_rate[rate].phy && a.len == 1000, "Wi-Fi rate / length");
                            {
                                static const uint32_t gap[] = { 1000, 0, 10000, 100000 };
                                CHECK(a.contin == (duty == 1) && a.gap_us == gap[duty], "Wi-Fi gap %d", duty);
                            }
                            CHECK(ch > 14 ? !k_sg_wifi_rate[rate].dsss : ch == 14 ? k_sg_wifi_rate[rate].dsss : true,
                                  "Wi-Fi rate %d on channel %d", rate, ch);
                            break;
                        case SG_BLE:
                            CHECK(a.level <= 15 && a.level == 15u - att / 3u, "BLE level %u", a.level);
                            CHECK(a.rate == rate && a.len == 37 && a.pattern == 2, "BLE rate / length / PRBS9");
                            break;
                        case SG_BTCW:
                            CHECK(a.backoff + 40 <= 128, "BT carrier wraps: power %u", a.backoff);
                            break;
                        }
                    }
    /* carrier 42 channels x 16 powers x 5 pulse duties (any wave may carry one); Wi-Fi (13 x 20 rates
     * + 14 x 4 + 28 x 16) x 17 powers x 4 gaps; BT packets 40 x 16 levels x 4 rates; BT carrier 40 x 21 */
    const int want = 42 * 16 * 5 + (13 * 20 + 4 + 28 * 16) * 17 * 4 + 40 * 16 * 4 + 40 * 21;
    CHECK(passed == want, "%d wishes passed, %d expected", passed, want);
    printf("  %d wishes pass the check\n", passed);

    /* more dB under is less power; the least is the default; the API's own enum values */
    for (int kind = 0; kind < SG_KINDS; ++kind) {
        uint8_t ch = sg_is_wifi((uint8_t)kind) ? 6 : 19;
        uint8_t rate = kind == SG_WIFI ? SG_RATE_6M : 0;
        long last = -1;
        for (int i = 0; i < sg_natt((uint8_t)kind); ++i) {
            link_siggen_t w = W((uint8_t)kind, ch, sg_att_at((uint8_t)kind, i), rate);
            sg_api_t a;
            CHECK(sg_api(&w, &a), "kind %d step %d", kind, i);
            long under = kind == SG_BLE ? (long)(15 - a.level) * 12 : (long)a.backoff;   /* 0.25 dB */
            CHECK(under > last, "kind %d step %d: %ld after %ld", kind, i, under, last);
            last = under;
        }
        CHECK(sg_att_at((uint8_t)kind, sg_natt((uint8_t)kind) - 1) == sg_att_max((uint8_t)kind), "kind %d: last step is the least", kind);
    }
    CHECK(sg_natt(SG_CW) == 6 && sg_natt(SG_WIFI) == 5 && sg_natt(SG_BLE) == 16 && sg_natt(SG_BTCW) == 6, "power choices");
    CHECK(k_sg_wifi_rate[SG_RATE_6M].phy == 0x0b && k_sg_wifi_rate[19].phy == 0x17 && k_sg_wifi_rate[SG_RATE_1M].phy == 0,
          "esp_phy_wifi_rate_t values");
    char t[16];
    sg_att_text(0, t, sizeof t);
    CHECK(!strcmp(t, "MAX"), "%s", t);
    sg_att_text(15, t, sizeof t);
    CHECK(!strcmp(t, "-15 DB"), "%s", t);
    sg_att_text(3, t, sizeof t);
    CHECK(!strcmp(t, "-3 DB"), "%s", t);
}

static void test_console(void)
{
    CHECK(sg_parse_kind("carrier") == SG_CW && sg_parse_kind("CW") == SG_CW && sg_parse_kind("wifi") == SG_WIFI &&
              sg_parse_kind("ble") == SG_BLE && sg_parse_kind("btcarrier") == SG_BTCW && sg_parse_kind("btcw") == SG_BTCW,
          "kinds");
    CHECK(sg_parse_kind("zigbee") == -1 && sg_parse_kind("") == -1 && sg_parse_kind("wif") == -1, "no kind");
    uint8_t ch = 0;
    CHECK(sg_parse_ch(SG_CW, "6", &ch) && ch == 6, "wifi 6");
    CHECK(sg_parse_ch(SG_WIFI, "5180", &ch) && ch == 36, "wifi 5180 MHz");
    CHECK(sg_parse_ch(SG_WIFI, "2484mhz", &ch) && ch == 14, "wifi 2484mhz");
    CHECK(!sg_parse_ch(SG_WIFI, "2413", &ch), "wifi 2413 MHz is off the grid");
    CHECK(!sg_parse_ch(SG_WIFI, "5800", &ch), "5800 MHz is between channels 159 and 161");
    CHECK(!sg_parse_ch(SG_WIFI, "15", &ch) && !sg_parse_ch(SG_WIFI, "0", &ch) && !sg_parse_ch(SG_WIFI, "-6", &ch) &&
              !sg_parse_ch(SG_WIFI, "6x", &ch) && !sg_parse_ch(SG_WIFI, "", &ch) && !sg_parse_ch(SG_WIFI, "300", &ch),
          "wifi refusals");
    CHECK(sg_parse_ch(SG_BLE, "37", &ch) && ch == 0, "BLE 37");
    CHECK(sg_parse_ch(SG_BTCW, "38", &ch) && ch == 12, "BLE 38");
    CHECK(sg_parse_ch(SG_BLE, "2480", &ch) && ch == 39, "BLE 2480 MHz");
    CHECK(sg_parse_ch(SG_BLE, "0", &ch) && ch == 1, "BLE 0 is 2404");
    CHECK(!sg_parse_ch(SG_BLE, "40", &ch) && !sg_parse_ch(SG_BLE, "2403", &ch) && !sg_parse_ch(SG_BLE, "2482", &ch),
          "BLE refusals");
    CHECK(sg_parse_rate(SG_WIFI, "6m") == SG_RATE_6M && sg_parse_rate(SG_WIFI, "6") == SG_RATE_6M &&
              sg_parse_rate(SG_WIFI, "5.5") == 2 && sg_parse_rate(SG_WIFI, "mcs7") == 19 && sg_parse_rate(SG_WIFI, "11M") == 3,
          "wifi rates");
    CHECK(sg_parse_rate(SG_WIFI, "mcs8") == -1 && sg_parse_rate(SG_WIFI, "") == -1 && sg_parse_rate(SG_CW, "6m") == -1,
          "no wifi rate");
    CHECK(sg_parse_rate(SG_BLE, "2m") == 1 && sg_parse_rate(SG_BLE, "s8") == 2 && sg_parse_rate(SG_BLE, "500k") == 3 &&
              sg_parse_rate(SG_BLE, "6m") == -1,
          "BLE rates");
    uint8_t att = 99;
    CHECK(sg_parse_att(SG_CW, "max", &att) && att == 0, "max");
    CHECK(sg_parse_att(SG_CW, "min", &att) && att == 15, "carrier min");
    CHECK(sg_parse_att(SG_WIFI, "-12", &att) && att == 12, "-12");
    CHECK(sg_parse_att(SG_WIFI, "16db", &att) && att == 16, "16db");
    CHECK(!sg_parse_att(SG_WIFI, "17", &att) && !sg_parse_att(SG_CW, "16", &att), "past the least");
    CHECK(sg_parse_att(SG_BLE, "10", &att) && att == 12, "BLE 10 dB: the weaker level, 12");
    CHECK(sg_parse_att(SG_BLE, "45", &att) && att == 45 && !sg_parse_att(SG_BLE, "46", &att), "BLE least");
    CHECK(!sg_parse_att(SG_CW, "loud", &att) && !sg_parse_att(SG_CW, "", &att), "no number");

    CHECK(sg_parse_wave("steady") == SG_WAVE_STEADY && sg_parse_wave("PULSE") == SG_WAVE_PULSE &&
              sg_parse_wave("Square") == SG_WAVE_SQUARE && sg_parse_wave("sine") == SG_WAVE_SINE &&
              sg_parse_wave("sawtooth") == SG_WAVE_SAW && sg_parse_wave("saw") == SG_WAVE_SAW &&
              sg_parse_wave("triangle") == SG_WAVE_TRIANGLE && sg_parse_wave("tri") == SG_WAVE_TRIANGLE &&
              sg_parse_wave("hop") == SG_WAVE_HOP && sg_parse_wave("sweep") == -1 && sg_parse_wave("") == -1,
          "waves");
    CHECK(sg_parse_width("2") == 0 && sg_parse_width("20mhz") == SG_WIDTH_20 && sg_parse_width("160") == SG_NWIDTH - 1 &&
              sg_parse_width("5") == -1 && sg_parse_width("20ms") == -1,
          "widths");
    CHECK(sg_parse_period("20") == 0 && sg_parse_period("1000ms") == SG_PERIOD_1S && sg_parse_period("1s") == SG_PERIOD_1S &&
              sg_parse_period("5s") == SG_NPERIOD - 1 && sg_parse_period("5000") == SG_NPERIOD - 1 && sg_parse_period("2s") == 6 &&
              sg_parse_period("10") == -1 && sg_parse_period("100mhz") == -1,
          "periods");
    CHECK(sg_parse_pduty("50") == SG_PDUTY_50 && sg_parse_pduty("10%") == 0 && sg_parse_pduty("90") == SG_NPDUTY - 1 &&
              sg_parse_pduty("33") == -1 && sg_parse_pduty("") == -1,
          "pulse duties");
    CHECK(sg_parse_gap("1ms") == SG_GAP_1MS && sg_parse_gap("none") == SG_GAP_NONE && sg_parse_gap("10MS") == SG_GAP_10MS &&
              sg_parse_gap("100ms") == SG_GAP_100MS && sg_parse_gap("bursts") == SG_GAP_1MS && sg_parse_gap("full") == SG_GAP_NONE &&
              sg_parse_gap("100") == SG_GAP_100MS && sg_parse_gap("5ms") == -1,
          "gaps");
    CHECK(sg_parse_pat("prbs9") == SG_PAT_PRBS9 && sg_parse_pat("1010") == SG_PAT_1010 && sg_parse_pat("00001111") == SG_PAT_00001111 &&
              sg_parse_pat("11110000") == SG_PAT_00001111 && sg_parse_pat("00111100") == SG_PAT_00111100 && sg_parse_pat("prbs15") == -1,
          "patterns");
    CHECK(k_sg_pat_api[SG_PAT_PRBS9] == 2 && k_sg_pat_api[SG_PAT_1010] == 0 && k_sg_pat_api[SG_PAT_00001111] == 1 &&
              k_sg_pat_api[SG_PAT_00111100] == 4,
          "esp_phy_ble_type_t values");
}

/* The waveforms: every point of every shape at every frequency, width and period. */
static void test_waves(void)
{
    long points = 0;
    for (unsigned f = 2000; f <= 6100; ++f) {
        if (!sg_mhz_ok(f)) continue;
        unsigned rlo = f <= SG_FREE_24_HI ? SG_FREE_24_LO : SG_FREE_5_LO, rhi = f <= SG_FREE_24_HI ? SG_FREE_24_HI : SG_FREE_5_HI;
        for (int wd = 0; wd < SG_NWIDTH; ++wd) {
            unsigned lo, hi, half = k_sg_width_mhz[wd] / 2u;
            sg_wave_band(f, (uint8_t)wd, &lo, &hi);
            CHECK(lo <= f && f <= hi && lo >= rlo && hi <= rhi, "%u: %u..%u inside its range", f, lo, hi);
            CHECK(lo == (f >= rlo + half ? f - half : rlo) && hi == (f + half <= rhi ? f + half : rhi), "%u width %u: %u..%u", f,
                  k_sg_width_mhz[wd], lo, hi);
            if (f % 13 && f != rlo && f != rhi && f != rlo + 1 && f != rhi - 1) continue;   /* every point on a sample of them */
            for (int wv = SG_WAVE_SQUARE; wv <= SG_WAVE_TRIANGLE; ++wv)
                for (int pd = 0; pd < SG_NPERIOD; ++pd) {
                    link_siggen_t w = W(SG_CW, 0, 15);
                    w.mhz = (uint16_t)f;
                    w.wave = (uint8_t)wv;
                    w.width = (uint8_t)wd;
                    w.period = (uint8_t)pd;
                    sg_api_t a;
                    CHECK(sg_api(&w, &a), "wave %d", wv);
                    CHECK(a.n >= 2 && a.n <= SG_WAVE_MAX_N && a.dwell_ms >= (wv == SG_WAVE_SINE ? 5u : SG_DWELL_MIN_MS) &&
                              a.n * a.dwell_ms <= k_sg_period_ms[pd] && k_sg_period_ms[pd] - a.n * a.dwell_ms < a.n &&
                              (wv != SG_WAVE_SINE || a.n % 4 == 0),
                          "wave %d period %u: %u x %u ms", wv, k_sg_period_ms[pd], a.n, a.dwell_ms);
                    /* a cycle takes the PERIOD exactly, each point dwell_ms or one more */
                    bool even = a.period_ms == k_sg_period_ms[pd] && sg_wave_end_ms(&a, a.n - 1u) == a.period_ms &&
                                sg_wave_end_ms(&a, a.n) == sg_wave_end_ms(&a, 0);
                    for (uint32_t k = 0; k < a.n; ++k) {
                        uint32_t d = sg_wave_end_ms(&a, k) - (k ? sg_wave_end_ms(&a, k - 1u) : 0u);
                        even = even && (d == a.dwell_ms || d == a.dwell_ms + 1u);
                    }
                    CHECK(even, "wave %d period %u: the points share out the period", wv, k_sg_period_ms[pd]);
                    unsigned mn = 99999, mx = 0;
                    for (uint32_t k = 0; k < a.n; ++k) {
                        uint32_t m = sg_wave_mhz(&a, k);
                        ++points;
                        CHECK(m >= a.lo && m <= a.hi && sg_mhz_ok(m), "wave %d at %u: point %u %u outside %u..%u", wv, f, k, m, a.lo, a.hi);
                        mn = m < mn ? m : mn;
                        mx = m > mx ? m : mx;
                    }
                    /* the whole band is reached */
                    CHECK(mn == a.lo && mx == a.hi, "wave %d at %u: reaches %u..%u of %u..%u", wv, f, mn, mx, a.lo, a.hi);
                }
        }
    }
    printf("  %ld waveform points\n", points);

    /* the shapes, on a free 2440 with 20 MHz and 1 s: 64 points of 15 ms */
    link_siggen_t w = W(SG_CW, 0, 15);
    w.mhz = 2440;
    w.width = SG_WIDTH_20;
    w.period = SG_PERIOD_1S;
    sg_api_t a;
    w.wave = SG_WAVE_SQUARE;
    CHECK(sg_api(&w, &a) && a.n == 2 && a.dwell_ms == 500 && sg_wave_mhz(&a, 0) == 2430 && sg_wave_mhz(&a, 1) == 2450, "square 2430 / 2450");
    w.wave = SG_WAVE_SAW;
    CHECK(sg_api(&w, &a) && a.n == 64 && a.dwell_ms == 15, "sawtooth: 64 points of 15 ms or more");
    CHECK(sg_wave_end_ms(&a, 0) == 15 && sg_wave_end_ms(&a, 1) == 31 && sg_wave_end_ms(&a, 31) == 500 &&
              sg_wave_end_ms(&a, 63) == 1000,
          "the 64 share out 1 s: %u %u %u %u", sg_wave_end_ms(&a, 0), sg_wave_end_ms(&a, 1), sg_wave_end_ms(&a, 31),
          sg_wave_end_ms(&a, 63));
    bool up = true;
    for (uint32_t k = 1; k < a.n; ++k) up = up && sg_wave_mhz(&a, k) >= sg_wave_mhz(&a, k - 1);
    CHECK(up && sg_wave_mhz(&a, 0) == 2430 && sg_wave_mhz(&a, 63) == 2450 && sg_wave_mhz(&a, 64) == 2430, "a sawtooth climbs, then down");
    w.wave = SG_WAVE_TRIANGLE;
    CHECK(sg_api(&w, &a), "triangle");
    bool tri = sg_wave_mhz(&a, 0) == 2430 && sg_wave_mhz(&a, 32) == 2450;
    for (uint32_t k = 1; k <= 32; ++k) tri = tri && sg_wave_mhz(&a, k) >= sg_wave_mhz(&a, k - 1);
    for (uint32_t k = 33; k < 64; ++k) tri = tri && sg_wave_mhz(&a, k) <= sg_wave_mhz(&a, k - 1);
    CHECK(tri, "a triangle up to 2450 and back");
    w.wave = SG_WAVE_SINE;
    CHECK(sg_api(&w, &a) && sg_wave_mhz(&a, 0) == 2440 && sg_wave_mhz(&a, 16) == 2450 && sg_wave_mhz(&a, 32) == 2440 &&
              sg_wave_mhz(&a, 48) == 2430,
          "a sine round 2440");
    long sum = 0;
    for (uint32_t k = 0; k < a.n; ++k) sum += (long)sg_wave_mhz(&a, k) - 2440;
    CHECK(sum == 0, "a sine's points balance round the centre: %ld", sum);
    w.wave = SG_WAVE_PULSE;
    w.duty = 1;                                       /* 25 % */
    CHECK(sg_api(&w, &a) && a.on_ms == 250 && a.off_ms == 750 && a.lo == 2440 && a.hi == 2440, "a pulse 250 on, 750 off");
    w.wave = SG_WAVE_HOP;
    w.duty = 0;
    w.period = 2;                                     /* 100 ms */
    CHECK(sg_api(&w, &a) && a.dwell_ms == 100 && a.lo == 2430 && a.hi == 2450, "a hop every 100 ms over 2430..2450");
    /* at a range's end the width is cut there, and the shape flattens against it */
    w.wave = SG_WAVE_SINE;
    w.mhz = 2100;
    w.width = SG_NWIDTH - 1;                          /* 160 */
    w.period = SG_PERIOD_1S;
    CHECK(sg_api(&w, &a) && a.lo == 2095 && a.hi == 2180 && sg_wave_mhz(&a, 48) == 2095 && sg_wave_mhz(&a, 16) == 2180,
          "a sine at 2100, 160 wide: 2095..2180");
    /* a channel's carrier moves round its centre */
    w = W(SG_CW, 36, 15);
    w.wave = SG_WAVE_TRIANGLE;
    w.width = SG_WIDTH_20;
    CHECK(sg_api(&w, &a) && a.chan == 36 && a.centre == 5180 && a.lo == 5170 && a.hi == 5190, "channel 36: 5170..5190");
    /* the shortest period: a triangle's two points of 10 ms, a sine's four of 5 */
    w.period = 0;
    CHECK(sg_api(&w, &a) && a.n == 2 && a.dwell_ms == 10, "20 ms: two points");
    w.wave = SG_WAVE_SINE;
    CHECK(sg_api(&w, &a) && a.n == 4 && a.dwell_ms == 5 && sg_wave_mhz(&a, 1) == 5190 && sg_wave_mhz(&a, 3) == 5170, "a 20 ms sine");
}

static void test_wish(void)
{
    sg_ui_t u;
    sg_ui_init(&u);
    link_siggen_t w;
    sg_ui_wish(&u, 1, &w);
    CHECK(!sg_check(&w) && w.kind == SG_CW && w.ch == 6 && w.att == sg_att_max(SG_CW), "the first wish: carrier on 6 at the least");
    sg_ui_set_att(&u, 0);
    CHECK(u.att == 0, "power up");
    sg_ui_open(&u);
    CHECK(u.att == sg_att_max(SG_CW), "open again: the least");
    sg_ui_set_att(&u, 3);
    sg_ui_set_kind(&u, SG_BLE);
    CHECK(u.att == sg_att_max(SG_BLE), "a kind change: the least");
    sg_ui_set_att(&u, 7);
    CHECK(u.att == sg_att_max(SG_BLE), "BLE takes no 7 dB");
    sg_ui_set_kind(&u, SG_WIFI);
    sg_ui_set_ch(&u, 14);
    sg_ui_wish(&u, 2, &w);
    CHECK(!sg_check(&w) && w.rate == SG_RATE_1M, "channel 14: 802.11b");
    sg_ui_set_ch(&u, 36);
    sg_ui_wish(&u, 3, &w);
    CHECK(!sg_check(&w) && w.rate == SG_RATE_6M, "36: OFDM");
    CHECK(!sg_ui_set_rate(&u, SG_RATE_1M), "1M refused at 5 GHz");
    sg_ui_set_kind(&u, SG_BTCW);
    sg_ui_wish(&u, 4, &w);
    CHECK(w.ch == 19 && w.rate == 0 && w.duty == 0 && !sg_check(&w), "BT carrier: the Bluetooth channel kept");

    /* the waveform's settings reach the wish only where they change what goes out */
    sg_ui_set_kind(&u, SG_CW);
    sg_ui_set_width(&u, 5);
    sg_ui_set_period(&u, 0);
    sg_ui_set_pduty(&u, 4);
    sg_ui_wish(&u, 5, &w);
    CHECK(!sg_check(&w) && w.wave == SG_WAVE_STEADY && w.width == 0 && w.period == 0 && w.duty == 0, "steady carries none of them");
    sg_ui_set_wave(&u, SG_WAVE_PULSE);
    sg_ui_wish(&u, 6, &w);
    CHECK(!sg_check(&w) && w.wave == SG_WAVE_PULSE && w.width == 0 && w.period == 0 && w.duty == 4, "pulse: its period and duty");
    sg_ui_set_period(&u, 3);
    sg_ui_wish(&u, 7, &w);
    CHECK(w.period == 3 && w.width == 0, "pulse: 200 ms");
    sg_ui_set_wave(&u, SG_WAVE_SINE);
    sg_ui_wish(&u, 8, &w);
    CHECK(!sg_check(&w) && w.width == 5 && w.period == 3 && w.duty == 0, "sine: width and period, no duty");
    CHECK(!sg_ui_set_wave(&u, SG_NWAVE) && !sg_ui_set_width(&u, -1) && !sg_ui_set_period(&u, SG_NPERIOD) &&
              !sg_ui_set_pduty(&u, 99) && !sg_ui_set_gap(&u, SG_NGAP) && !sg_ui_set_pat(&u, SG_NPAT) && u.wave == SG_WAVE_SINE,
          "out of the tables: nothing changes");
    sg_ui_set_kind(&u, SG_WIFI);
    sg_ui_wish(&u, 9, &w);
    CHECK(!sg_check(&w) && w.wave == 0 && w.width == 0 && w.period == 0, "Wi-Fi packets carry no waveform");
    sg_ui_set_gap(&u, SG_GAP_100MS);
    sg_ui_wish(&u, 10, &w);
    CHECK(!sg_check(&w) && w.duty == SG_GAP_100MS, "a 100 ms gap");
    sg_ui_set_kind(&u, SG_BLE);
    sg_ui_set_pat(&u, SG_PAT_1010);
    sg_ui_wish(&u, 11, &w);
    CHECK(!sg_check(&w) && w.pat == SG_PAT_1010 && w.duty == 0, "BT packets: 1010");
    sg_ui_set_kind(&u, SG_BTCW);
    sg_ui_wish(&u, 12, &w);
    CHECK(!sg_check(&w) && w.pat == 0, "the BT carrier carries no pattern");

    /* random taps never make a wish the C5 refuses, and never more power than asked */
    srand(1);
    int bad = 0;
    for (int i = 0; i < 200000; ++i) {
        switch (rand() % 12) {
        case 0: sg_ui_set_kind(&u, (uint8_t)(rand() % 5)); break;
        case 1: sg_ui_set_ch(&u, (uint8_t)(rand() % 256)); break;
        case 2: sg_ui_step(&u, rand() % 3 - 1); break;
        case 3: sg_ui_set_att(&u, (uint8_t)(rand() % 64)); break;
        case 4: sg_ui_set_rate(&u, (uint8_t)(rand() % 24)); break;
        case 5: sg_ui_set_gap(&u, rand() % 6 - 1); break;
        case 6: sg_ui_open(&u); break;
        case 7: sg_ui_set_wave(&u, rand() % 9 - 1); break;
        case 8: sg_ui_set_width(&u, rand() % 9 - 1); break;
        case 9: sg_ui_set_pduty(&u, rand() % 7 - 1); break;
        case 10: sg_ui_set_period(&u, rand() % 10 - 1); break;
        case 11: sg_ui_set_pat(&u, rand() % 6 - 1); break;
        }
        sg_ui_wish(&u, (uint8_t)i, &w);
        if (sg_check(&w)) {
            if (++bad < 5) printf("FAIL refused wish: kind %u ch %u att %u rate %u duty %u (%s)\n", w.kind, w.ch, w.att, w.rate,
                                  w.duty, sg_check(&w));
        }
    }
    CHECK(bad == 0, "%d refused wishes in 200000 taps", bad);
}

static void test_packet(void)
{
    CHECK(sizeof(link_siggen_t) == 12, "%zu bytes", sizeof(link_siggen_t));
    link_siggen_t w = W(SG_WIFI, 0, 8, 12, 1);
    w.mhz = 5800;
    w.seq = 200;
    uint8_t pkt[LINK_PKT_MAX];
    int n = link_packet(pkt, LINK_T_SCAN, LINK_SCAN_SIGGEN, 1, (const uint8_t *)&w, sizeof w);
    struct Got { int n; uint8_t type, a, b; link_siggen_t w; } got = { 0, 0, 0, 0, {} };
    link_parser_t p;
    link_parser_init(&p);
    link_parser_feed(&p, pkt, n, [](void *ctx, uint8_t type, uint8_t a, uint8_t b, const uint8_t *pl, int len) {
        Got *g = (Got *)ctx;
        g->n++;
        g->type = type;
        g->a = a;
        g->b = b;
        if (len == (int)sizeof(link_siggen_t)) memcpy(&g->w, pl, sizeof(link_siggen_t));
    }, &got);
    CHECK(got.n == 1 && got.type == LINK_T_SCAN && got.a == LINK_SCAN_SIGGEN && got.b == 1, "the packet");
    CHECK(sg_same(&got.w, &w) && got.w.seq == 200 && got.w.mhz == 5800 && !sg_check(&got.w), "the wish came back");

    /* a display from before mhz sends six bytes: on its channel */
    uint8_t six[6] = { SG_CW, 6, 15, 0, 0, 7 };
    link_siggen_t o;
    CHECK(sg_wish_from(six, 6, &o) && o.kind == SG_CW && o.ch == 6 && o.att == 15 && o.seq == 7 && o.mhz == 0 &&
              !sg_check(&o) && sg_wish_mhz(&o) == 2437,
          "a 6-byte wish");
    CHECK(!sg_wish_from(six, 5, &o), "five bytes are no wish");
    uint8_t eight[8];
    memcpy(eight, &w, 8);
    CHECK(sg_wish_from(eight, 8, &o) && sg_same(&o, &w), "an 8-byte wish (before the waveforms)");

    /* the whole wish, a hop with its settings, through the framing */
    link_siggen_t h = W(SG_CW, 0, 9);
    h.mhz = 5915;
    h.wave = SG_WAVE_HOP;
    h.width = 4;
    h.period = 5;
    h.seq = 9;
    n = link_packet(pkt, LINK_T_SCAN, LINK_SCAN_SIGGEN, 1, (const uint8_t *)&h, sizeof h);
    got = { 0, 0, 0, 0, {} };
    link_parser_init(&p);
    link_parser_feed(&p, pkt, n, [](void *ctx, uint8_t type, uint8_t a, uint8_t b, const uint8_t *pl, int len) {
        Got *g = (Got *)ctx;
        g->n++;
        (void)type, (void)a, (void)b;
        sg_wish_from(pl, len, &g->w);
    }, &got);
    CHECK(got.n == 1 && sg_same(&got.w, &h) && got.w.period == 5 && !sg_check(&got.w), "a hop came back");
}

/* Any whole MHz the SDR receives, for the carrier and Wi-Fi packets; nothing between or outside. */
static void test_free(void)
{
    CHECK(SG_FREE_24_LO == SDR_RX_24_LO && SG_FREE_24_HI == SDR_RX_24_HI && SG_FREE_5_LO == SDR_RX_5_LO &&
              SG_FREE_5_HI == SDR_RX_5_HI,
          "SIGGEN's ranges are the SDR's");
    int okn = 0;
    CHECK(!sg_mhz_ok(0), "0 MHz");                   /* 0 in a wish is "on its channel" (test_check) */
    for (unsigned f = 1; f <= 7000; ++f) {
        bool in = (f >= 2095 && f <= 2715) || (f >= 4730 && f <= 6000);
        CHECK(sg_mhz_ok(f) == in, "%u MHz", f);
        for (uint8_t kind = 0; kind < SG_KINDS; ++kind) {
            link_siggen_t w = W(kind, 0, sg_att_max(kind), kind == SG_WIFI ? SG_RATE_6M : 0);
            w.mhz = (uint16_t)f;
            bool ok = !sg_check(&w);
            CHECK(ok == (in && sg_free_ok(kind)), "kind %u at %u MHz: %s", kind, f, sg_check(&w) ? sg_check(&w) : "ok");
            sg_api_t a;
            if (ok) {
                okn++;
                CHECK(sg_api(&w, &a) && a.chan == f && a.chan > 177, "the library gets %u as MHz (%u)", f, a.chan);
                CHECK(sg_wish_mhz(&w) == f, "wish MHz");
            }
        }
        if (in) {   /* 802.11b only on the 2.4 GHz path */
            link_siggen_t b = W(SG_WIFI, 0, 16, SG_RATE_1M);
            b.mhz = (uint16_t)f;
            CHECK(!sg_check(&b) == (f < SG_PHY_5G_MHZ), "1M at %u MHz", f);
        }
    }
    CHECK(okn == 2 * ((2715 - 2095 + 1) + (6000 - 4730 + 1)), "%d free wishes", okn);
    link_siggen_t both = W(SG_CW, 6, 15);
    both.mhz = 2440;
    CHECK(sg_check(&both) && !strcmp(sg_check(&both), "channel"), "a channel and a frequency at once");

    /* stepping across the gap, held inside */
    CHECK(sg_free_step(2715, +1) == 4730 && sg_free_step(4730, -1) == 2715, "the gap is one step");
    CHECK(sg_free_step(2710, +10) == 4734 && sg_free_step(4734, -10) == 2710, "across the gap and back");
    CHECK(sg_free_step(2095, -100) == 2095 && sg_free_step(6000, +100) == 6000 && sg_free_step(5990, +100) == 6000,
          "held at the ends");
    for (unsigned f = 2095; f <= 6000; f += 7) {
        if (!sg_mhz_ok(f)) continue;
        for (long d : { 1L, 10L, 100L }) {
            unsigned up = sg_free_step(f, d);
            CHECK(sg_mhz_ok(up), "%u + %ld = %u", f, d, up);
            if (up != 6000) CHECK(sg_free_step(up, -d) == f, "%u + %ld - %ld", f, d, d);
        }
    }
    CHECK(sg_ch_near(2440, +1) == 7 && sg_ch_near(2440, -1) == 6 && sg_ch_near(2100, -1) == 1 && sg_ch_near(5990, +1) == 177 &&
              sg_ch_near(4800, +1) == 36,
          "the nearest channels");

    /* presets: inside the ranges, one name each, found by loose names */
    for (int i = 0; i < SG_NPRESET; ++i) {
        CHECK(sg_mhz_ok(k_sg_presets[i].mhz), "%s at %u", k_sg_presets[i].name, k_sg_presets[i].mhz);
        CHECK(strlen(k_sg_presets[i].name) <= 10, "%s fits a button", k_sg_presets[i].name);
        CHECK(sg_preset_find(k_sg_presets[i].name) == i, "%s found as itself", k_sg_presets[i].name);
    }
    CHECK(sg_preset_find("n41low") == 14 && sg_preset_find("FPV5.8") == 19 && sg_preset_find("unii-1") == 6 &&
              sg_preset_find("b1/b66") == 12 && sg_preset_find("ble37") == 0 && sg_preset_find("nope") == -1,
          "loose names");
    unsigned m;
    CHECK(sg_parse_mhz("5800", &m) && m == 5800 && sg_parse_mhz("2095mhz", &m) && m == 2095, "MHz");
    CHECK(!sg_parse_mhz("3000", &m) && !sg_parse_mhz("6001", &m) && !sg_parse_mhz("2094", &m) && !sg_parse_mhz("58x", &m),
          "MHz refused");

    /* the module: a channel's centre snaps to it, the rest is free; the BT kinds take channels only */
    sg_ui_t u;
    sg_ui_init(&u);
    CHECK(sg_ui_set_mhz(&u, 2442) && u.freeMhz == 0 && u.wifiCh == 7, "2442 is channel 7");
    CHECK(sg_ui_set_mhz(&u, 2440) && u.freeMhz == 2440 && sg_ui_ch(&u) == 0 && sg_ui_mhz(&u) == 2440, "2440 free");
    link_siggen_t w;
    sg_ui_wish(&u, 1, &w);
    CHECK(!sg_check(&w) && w.mhz == 2440 && w.ch == 0, "a free wish");
    sg_ui_tune(&u, +1);
    CHECK(sg_ui_mhz(&u) == 2441, "+1");
    sg_ui_tune(&u, +1);
    CHECK(sg_ui_mhz(&u) == 2442 && u.freeMhz == 0 && u.wifiCh == 7, "+1 onto channel 7");
    sg_ui_set_mhz(&u, 2715);
    sg_ui_tune(&u, +1);
    CHECK(sg_ui_mhz(&u) == 4730, "+1 across the gap: %u", sg_ui_mhz(&u));
    sg_ui_step(&u, +1);
    CHECK(u.freeMhz == 0 && u.wifiCh == 36, "CH + from 4730: channel 36");
    sg_ui_set_kind(&u, SG_WIFI);
    u.wifiRate = SG_RATE_1M;
    sg_ui_set_mhz(&u, 2100);
    sg_ui_wish(&u, 2, &w);
    CHECK(!sg_check(&w) && w.rate == SG_RATE_1M, "11b at 2100");
    sg_ui_set_mhz(&u, 4800);
    sg_ui_wish(&u, 3, &w);
    CHECK(!sg_check(&w) && w.rate == SG_RATE_6M, "the rate refits at 4800");
    sg_ui_set_kind(&u, SG_BTCW);
    CHECK(!sg_ui_set_mhz(&u, 2441) && sg_ui_set_mhz(&u, 2440) && u.bleRf == 19, "BT: channel centres only");
    sg_ui_tune(&u, +100);
    CHECK(u.bleRf == 19, "BT kinds do not tune");

    /* random taps, free tuning among them: never a wish the C5 refuses */
    srand(7);
    int bad = 0;
    for (int i = 0; i < 300000; ++i) {
        switch (rand() % 9) {
        case 0: sg_ui_set_kind(&u, (uint8_t)(rand() % 5)); break;
        case 1: sg_ui_set_ch(&u, (uint8_t)(rand() % 256)); break;
        case 2: sg_ui_step(&u, rand() % 3 - 1); break;
        case 3: sg_ui_set_att(&u, (uint8_t)(rand() % 64)); break;
        case 4: sg_ui_set_rate(&u, (uint8_t)(rand() % 24)); break;
        case 5: sg_ui_set_gap(&u, rand() % 4); break;
        case 6: sg_ui_set_mhz(&u, (unsigned)(rand() % 7000)); break;
        case 7: { static const long d[] = { -100, -10, -1, 1, 10, 100 }; sg_ui_tune(&u, d[rand() % 6]); break; }
        case 8: sg_ui_set_mhz(&u, k_sg_presets[rand() % SG_NPRESET].mhz); break;
        }
        sg_ui_wish(&u, (uint8_t)i, &w);
        if (sg_check(&w) && ++bad < 5)
            printf("FAIL refused: kind %u ch %u mhz %u att %u rate %u (%s)\n", w.kind, w.ch, w.mhz, w.att, w.rate, sg_check(&w));
    }
    CHECK(bad == 0, "%d refused wishes in 300000 taps with free tuning", bad);
}

int main(void)
{
    test_grids();
    test_check();
    test_api();
    test_console();
    test_wish();
    test_packet();
    test_free();
    test_waves();
    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
