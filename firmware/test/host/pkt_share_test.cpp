// Host test of pkt_share.h: the capture's lines shared out between the radios, and the names its
// Bluetooth senders gave. Air like the bench's on 2026-12-11 is played through it: Bluetooth's 76
// packets a second, Wi-Fi in bursts as the scanner goes round its channels, a rare Zigbee frame.
// Every radio gets its lines, next to none go unused, and never more go out in a second than the
// rate, whatever comes (but for a radio's very first packet, which always shows).
//
//   c++ -std=gnu++17 -I lib/recon_shell/src test/host/pkt_share_test.cpp (test/host/run_tests.sh)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <vector>

#include "pkt_share.h"

static int fails, checks;
#define CHECK(c)                                                         \
    do {                                                                 \
        checks++;                                                        \
        if (!(c)) {                                                      \
            fails++;                                                     \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);          \
        }                                                                \
    } while (0)

enum { W2, W5, ZB, BLE };
struct At { int ms, r; };

/* A second of the packets in [air], in time order: the lines each radio got. */
static std::vector<int> play(pkt_share_t &s, uint16_t rate, std::vector<At> air)
{
    std::vector<int> got(PS_N, 0), n(PS_N, 0);
    int past = 0;                                             /* a radio's first, with no line left or all kept */
    std::stable_sort(air.begin(), air.end(), [](const At &a, const At &b) { return a.ms < b.ms; });
    ps_second(&s, rate);
    for (const At &a : air) {
        const bool first = !s.ever[a.r], none = !s.lines, line = ps_take(&s, a.r, (uint32_t)a.ms);
        CHECK(line || !first);
        past += first && none;
        n[a.r]++, got[a.r] += line;
    }
    CHECK(got[0] + got[1] + got[2] + got[3] <= rate + past);
    for (int r = 0; r < PS_N; r++) CHECK(got[r] <= n[r]);
    return got;
}

/* ... with each radio's n[r] packets anywhere in the second. */
static std::vector<int> second(pkt_share_t &s, uint16_t rate, std::vector<int> n)
{
    std::vector<At> air;
    for (int r = 0; r < PS_N; r++)
        for (int i = 0; i < n[r]; i++) air.push_back({ rand() % 1000, r });
    return play(s, rate, air);
}

int main()
{
    srand(1);
    /* three busy radios at 20 lines a second: each its share, next to none unused */
    pkt_share_t s = {};
    auto g = second(s, 20, { 30, 30, 0, 76 });
    CHECK(g[0] + g[1] + g[3] == 20);                          /* the first second: whatever comes */
    for (int k = 0; k < 200; k++) {
        g = second(s, 20, { 30, 30, 0, 76 });
        CHECK(g[W2] >= 6 && g[W5] >= 6 && g[BLE] >= 6);
        CHECK(g[W2] + g[W5] + g[BLE] >= 19);
    }

    /* Wi-Fi in bursts, a channel's worth in a tenth of a second every few seconds, as the scanner
     * brings it, under a steady Bluetooth: the bursts get their lines, the rest go to Bluetooth */
    s = {};
    int sum[PS_N] = {}, w5n = 0, secs = 400;
    for (int k = 0; k < secs; k++) {
        std::vector<At> air;
        for (int i = 0; i < 76; i++) air.push_back({ rand() % 1000, BLE });
        for (int i = 0; i < 5; i++) air.push_back({ rand() % 1000, W2 });
        if (k % 3 == 0) {
            int at = rand() % 900;
            for (int i = 0; i < 45; i++) air.push_back({ at + rand() % 100, W5 });
            w5n++;
        }
        g = play(s, 20, air);
        for (int r = 0; r < PS_N; r++) sum[r] += g[r];
        if (k > 1) CHECK(g[0] + g[1] + g[2] + g[3] >= 17);
    }
    CHECK(sum[W2] >= secs * 7 / 2);                           /* of the 5 a second there were */
    CHECK(sum[W5] >= w5n * 4);                                /* each burst shows */
    CHECK(sum[W2] + sum[W5] + sum[BLE] >= secs * 37 / 2);     /* 18.5 of the 20 lines used */

    /* a Zigbee frame came once, long ago: the next one always shows, however late in its second */
    s = {};
    second(s, 20, { 30, 30, 1, 76 });
    for (int k = 0; k < 30; k++) second(s, 20, { 30, 30, 0, 76 });
    for (int at : { 0, 500, 990, 999 }) {
        std::vector<At> air;
        for (int i = 0; i < 990; i++) air.push_back({ i, i % 3 == 2 ? BLE : i % 3 });
        air.push_back({ at, ZB });
        CHECK(play(s, 20, air)[ZB] == 1);
        for (int k = 0; k < 10; k++) second(s, 20, { 30, 30, 0, 76 });
    }

    /* the first Zigbee frame of a capture shows too, every line of its second gone or not */
    for (int at : { 0, 300, 700, 950 }) {
        s = {};
        for (int k = 0; k < 5; k++) second(s, 20, { 30, 30, 0, 76 });
        std::vector<At> air;
        for (int i = 0; i < 1000; i += 8) air.push_back({ i, i / 8 % 3 == 2 ? BLE : i / 8 % 3 });
        air.push_back({ at, ZB });
        CHECK(play(s, 20, air)[ZB] == 1);
    }

    /* less in the air than the rate: every packet but the few that come while a line is still kept
     * for another radio */
    s = {};
    second(s, 20, { 3, 2, 0, 5 });
    g = second(s, 20, { 3, 2, 1, 5 });
    CHECK(g[W2] == 3 && g[W5] == 2 && g[ZB] == 1 && g[BLE] == 5);

    /* one radio alone gets them all */
    s = {};
    second(s, 50, { 0, 0, 0, 400 });
    CHECK(second(s, 50, { 0, 0, 0, 400 })[BLE] == 50);

    /* a radio with little to say gives the rest of its share to the others */
    s = {};
    for (int k = 0; k < 4; k++) g = second(s, 20, { 2, 300, 0, 300 });
    CHECK(g[W2] == 2 && g[W5] >= 8 && g[BLE] >= 8);

    /* a few lines a second are shared out as they come, none kept back */
    s = {};
    second(s, 3, { 9, 9, 9, 9 });
    g = second(s, 3, { 9, 9, 9, 9 });
    CHECK(g[0] + g[1] + g[2] + g[3] >= 2);
    s = {};
    CHECK(second(s, 1, { 0, 0, 0, 9 })[BLE] == 1);

    /* any air at any rate: never more lines than the rate, at least its share for a radio that
     * had the same to say the second before, and the lines used while there are packets for them */
    for (int k = 0; k < 3000; k++) {
        const uint16_t rate = (uint16_t)(1 + rand() % 200);
        std::vector<int> n = { rand() % 80, rand() % 80, rand() % 4, rand() % 300 };
        s = {};
        second(s, rate, n);
        /* all of it at the start of the second, when the shares are whole */
        std::vector<At> air;
        for (int r = 0; r < PS_N; r++)
            for (int i = 0; i < n[r]; i++) air.push_back({ 0, r });
        g = play(s, rate, air);
        int got = 0, all = 0;
        for (int r = 0; r < PS_N; r++) {
            got += g[r], all += n[r];
            CHECK(g[r] >= std::min(n[r], rate / PS_N));
        }
        CHECK(got == std::min<int>(rate, all));
    }
    s = {};                                                   /* no second begun: the first shows, no more, no harm */
    CHECK(ps_take(&s, BLE, 0) && !ps_take(&s, BLE, 0) && ps_take(&s, W2, 5000) && !ps_take(&s, W2, 5000));

    /* the names: kept by address, the newest wins, another address has none, a long one is cut */
    static pkt_name_t t[PN_N];
    const uint8_t a[6] = { 1, 2, 3, 4, 5, 6 }, b[6] = { 1, 2, 3, 4, 5, 7 };
    CHECK(pn_get(t, a)[0] == 0);
    pn_put(t, a, "FLIPPER ZERO");
    CHECK(!strcmp(pn_get(t, a), "FLIPPER ZERO"));
    CHECK(pn_get(t, b)[0] == 0);
    pn_put(t, a, "TILE");
    CHECK(!strcmp(pn_get(t, a), "TILE"));
    pn_put(t, b, "0123456789012345678901234567890123456789");
    CHECK(strlen(pn_get(t, b)) == 32);
    const uint8_t zero[6] = {};                               /* an empty slot is no name for 00:00:00:00:00:00 */
    memset(t, 0, sizeof t);
    CHECK(pn_get(t, zero)[0] == 0);
    /* many addresses: each slot's last one is the one it has, never another's name */
    for (uint32_t i = 0; i < 5000; i++) {
        uint8_t x[6] = { (uint8_t)i, (uint8_t)(i >> 8), 0x5A, 0x11, 0x22, 0xC3 };
        char nm[16];
        snprintf(nm, sizeof nm, "N%u", (unsigned)i);
        pn_put(t, x, nm);
        CHECK(!strcmp(pn_get(t, x), nm));
    }
    int kept = 0;
    for (uint32_t i = 0; i < 5000; i++) {
        uint8_t x[6] = { (uint8_t)i, (uint8_t)(i >> 8), 0x5A, 0x11, 0x22, 0xC3 };
        char nm[16];
        snprintf(nm, sizeof nm, "N%u", (unsigned)i);
        const char *o = pn_get(t, x);
        CHECK(!o[0] || !strcmp(o, nm));
        kept += o[0] != 0;
    }
    CHECK(kept > PN_N * 9 / 10);                              /* the slots all get used */

    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
