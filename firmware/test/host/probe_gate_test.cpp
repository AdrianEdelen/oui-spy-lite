// Host test of probe_gate.h: which Wi-Fi probe requests go to the phone at once. A device's first
// ask for each network goes straight away, all of a device's networks at once; the same ask again
// once a minute; never while the Bluetooth link has a backlog (a first ask under 8 KB waiting, a
// repeat under 2 KB); one held back goes with the device's next probe; a set's ways, filled and
// overflowing. Then a crowd: every pair on the phone at its first probe, each at most once a
// minute, a small fraction of the probes heard. Then the Recon's C5 (sky-spy-c5): its PROBE
// packet read back as sent for every name length, its hold on a burst's repeats (2 s), and a
// crowd heard through the hold and then the gate: every pair on the phone at its first burst,
// a pair over the link at most once every 2 s; with the link backed up, every pair at the first
// burst after it clears.
//
//   c++ -std=gnu++17 -I lib/recon_shell/src test/host/probe_gate_test.cpp (test/host/run_tests.sh)
#include <stdio.h>
#include <string.h>

#include <set>
#include <vector>

#include "probe_gate.h"

static int fails, checks;
#define CHECK(c)                                                         \
    do {                                                                 \
        checks++;                                                        \
        if (!(c)) {                                                      \
            fails++;                                                     \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);          \
        }                                                                \
    } while (0)

static ProbeGateSlot tab[PG_SLOTS];

static uint32_t key(const uint8_t sa[6], const char *ssid) { return pg_key(sa, (const uint8_t *)ssid, strlen(ssid)); }

/* A probe request as heard: 24-byte header (frame control 0x40, the sender at 10), then the SSID
 * element and a rates element. */
static std::vector<uint8_t> probe(const uint8_t sa[6], const char *ssid, uint8_t fc1 = 0)
{
    std::vector<uint8_t> f(24, 0);
    f[0] = 0x40;
    f[1] = fc1;
    memset(&f[4], 0xFF, 6);
    memcpy(&f[10], sa, 6);
    memset(&f[16], 0xFF, 6);
    size_t n = strlen(ssid);
    f.push_back(0);
    f.push_back((uint8_t)n);
    f.insert(f.end(), ssid, ssid + n);
    const uint8_t rates[] = { 1, 4, 0x82, 0x84, 0x8B, 0x96 };
    f.insert(f.end(), rates, rates + sizeof rates);
    return f;
}

int main()
{
    const uint8_t a[6] = { 0x54, 0x67, 0xE6, 0x7F, 0xC4, 0x68 };
    const uint8_t b[6] = { 0xDA, 0x11, 0x22, 0x33, 0x44, 0x55 };

    // keys: the same pair the same key, any other pair another; never 0 (an empty slot)
    CHECK(key(a, "HomeNet") == key(a, "HomeNet"));
    CHECK(key(a, "HomeNet") != key(a, "HomeNet2"));
    CHECK(key(a, "HomeNet") != key(b, "HomeNet"));
    CHECK(key(a, "") != key(b, ""));
    CHECK(key(a, "") != key(a, "HomeNet"));
    CHECK(key(a, "") != 0 && key(a, "HomeNet") != 0);

    // a probe request's network: named, wildcard, with flags set; not a beacon; not malformed
    {
        const uint8_t *ss;
        size_t n;
        auto f = probe(a, "HomeNet");
        CHECK(pg_probe_ssid(f.data(), f.size(), &ss, &n) && n == 7 && !memcmp(ss, "HomeNet", 7));
        auto w = probe(a, "");
        CHECK(pg_probe_ssid(w.data(), w.size(), &ss, &n) && n == 0);
        auto r = probe(a, "HomeNet", 0x08);                       // a retry
        CHECK(pg_probe_ssid(r.data(), r.size(), &ss, &n) && n == 7);
        auto bcn = probe(a, "HomeNet");
        bcn[0] = 0x80;
        CHECK(!pg_probe_ssid(bcn.data(), bcn.size(), &ss, &n));
        auto resp = probe(a, "HomeNet");
        resp[0] = 0x50;
        CHECK(!pg_probe_ssid(resp.data(), resp.size(), &ss, &n));
        auto data = probe(a, "HomeNet");
        data[0] = 0x48;                                            // a null data frame, type 2 subtype 4
        CHECK(!pg_probe_ssid(data.data(), data.size(), &ss, &n));
        auto big = probe(a, "HomeNet");
        big[25] = 33;
        CHECK(!pg_probe_ssid(big.data(), big.size(), &ss, &n));
        auto cut = probe(a, "HomeNet");
        CHECK(!pg_probe_ssid(cut.data(), 30, &ss, &n));            // the name runs past the frame
        CHECK(!pg_probe_ssid(cut.data(), 25, &ss, &n));
        auto tag = probe(a, "HomeNet");
        tag[24] = 1;                                               // the rates element first: no SSID element
        CHECK(!pg_probe_ssid(tag.data(), tag.size(), &ss, &n));
    }

    // first ask at once, then once a minute
    uint32_t t0 = 1000;
    uint32_t k = key(a, "HomeNet");
    CHECK(pg_state(tab, k, t0) == PG_NEW);
    CHECK(pg_due(tab, k, t0, 0));
    pg_sent(tab, k, t0);
    CHECK(pg_state(tab, k, t0) == PG_RECENT);
    CHECK(!pg_due(tab, k, t0 + 1, 0));
    CHECK(!pg_due(tab, k, t0 + PG_AGAIN_MS - 1, 0));
    CHECK(pg_state(tab, k, t0 + PG_AGAIN_MS) == PG_AGAIN);
    CHECK(pg_due(tab, k, t0 + PG_AGAIN_MS, 0));

    // every network a device asks for goes at once, not one a minute
    const char *nets[] = { "Starbucks WiFi", "Airport Free", "Hotel Guest", "Office-5G", "" };
    for (const char *s : nets) {
        uint32_t kk = key(a, s);
        CHECK(pg_due(tab, kk, t0 + 5, 0));
        pg_sent(tab, kk, t0 + 5);
    }
    for (const char *s : nets) CHECK(!pg_due(tab, key(a, s), t0 + 6, 0));

    // the link's backlog: a first ask goes under 8 KB waiting, a repeat only under 2 KB; one held
    // back is not marked, so the device's next probe carries it
    uint32_t kb = key(b, "Cafe");
    CHECK(pg_due(tab, kb, t0, PG_NEW_QUEUED - 1));
    CHECK(!pg_due(tab, kb, t0, PG_NEW_QUEUED));
    CHECK(pg_state(tab, kb, t0 + 10) == PG_NEW);                 // held back, still new
    CHECK(pg_due(tab, kb, t0 + 10, 0));
    pg_sent(tab, kb, t0 + 10);
    uint32_t again = t0 + 10 + PG_AGAIN_MS;
    CHECK(!pg_due(tab, kb, again, PG_AGAIN_QUEUED));
    CHECK(!pg_due(tab, kb, again, PG_NEW_QUEUED - 1));
    CHECK(pg_due(tab, kb, again, PG_AGAIN_QUEUED - 1));

    // one set's ways: a new pair takes an empty way, then the one sent longest ago; a pair sent
    // again keeps its own way (never two of one pair). Only a ninth pair of a set asking within the
    // same minute sends one again early: a line more, nothing lost.
    {
        memset(tab, 0, sizeof tab);
        uint32_t set0 = key(a, "Collide-0") & (PG_SETS - 1);
        uint32_t ks[PG_WAYS + 1];
        int got = 0;
        char s[32];
        for (int i = 0; i < 400000 && got < (int)PG_WAYS + 1; i++) {
            snprintf(s, sizeof s, "Collide-%d", i);
            uint32_t c = key(a, s);
            if ((c & (PG_SETS - 1)) != set0) continue;
            bool dup = false;
            for (int j = 0; j < got; j++) dup |= ks[j] == c;
            if (!dup) ks[got++] = c;
        }
        CHECK(got == (int)PG_WAYS + 1);
        for (unsigned i = 0; i < PG_WAYS; i++) pg_sent(tab, ks[i], 5000 + i);   // ks[0] sent longest ago
        pg_sent(tab, ks[3], 5100);                                             // again: its own way
        for (unsigned i = 0; i < PG_WAYS; i++) CHECK(pg_state(tab, ks[i], 5101) == PG_RECENT);
        int copies = 0;
        for (unsigned w = 0; w < PG_WAYS; w++) copies += tab[set0 * PG_WAYS + w].key == ks[3];
        CHECK(copies == 1);
        pg_sent(tab, ks[PG_WAYS], 5102);                                       // a ninth: the set is full
        CHECK(pg_state(tab, ks[PG_WAYS], 5103) == PG_RECENT);
        CHECK(pg_state(tab, ks[0], 5103) == PG_NEW);                           // the one sent longest ago went
        for (unsigned i = 1; i < PG_WAYS; i++) CHECK(pg_state(tab, ks[i], 5103) == PG_RECENT);
        // past the minute a way is free to take: the pair it held is due again anyway
        CHECK(pg_state(tab, ks[1], 5001 + PG_AGAIN_MS) == PG_AGAIN);
    }

    // the clock wrapping (millis after 49.7 days)
    {
        uint32_t kw = key(b, "Wrap");
        uint32_t s = 0xFFFFF000u;
        pg_sent(tab, kw, s);
        CHECK(pg_state(tab, kw, s + 8192) == PG_RECENT);            // past the wrap, 8 s later
        CHECK(pg_state(tab, kw, s + PG_AGAIN_MS) == PG_AGAIN);
        pg_sent(tab, kw, 0);                                       // sent at 0: still a mark
        CHECK(pg_state(tab, kw, 1) == PG_RECENT);
    }

    // a crowd: 300 devices asking for 3 networks each, every 2 s, for 3 minutes, the link clear.
    // Every pair reaches the phone at its first probe; each pair at most once a minute after that.
    {
        memset(tab, 0, sizeof tab);
        std::set<uint32_t> seen;
        std::vector<uint32_t> last(300 * 3, 0);
        long heard = 0, sent = 0, late = 0, tooSoon = 0;
        for (uint32_t t = 100000; t < 100000 + 180000; t += 2000) {
            for (int d = 0; d < 300; d++) {
                uint8_t sa[6] = { 0xDA, 0x00, 0x00, 0x00, (uint8_t)(d >> 8), (uint8_t)d };
                for (int j = 0; j < 3; j++) {
                    char s[16];
                    snprintf(s, sizeof s, "net-%d-%d", d % 50, j);   // networks shared between devices
                    uint32_t kk = key(sa, s);
                    heard++;
                    if (pg_due(tab, kk, t, 0)) {
                        int i = d * 3 + j;
                        if (last[i] && t - last[i] < PG_AGAIN_MS) tooSoon++;
                        last[i] = t;
                        pg_sent(tab, kk, t);
                        sent++;
                    }
                    if (t == 100000 && !seen.count(kk)) {
                        if (pg_state(tab, kk, t) != PG_RECENT) late++;
                        seen.insert(kk);
                    }
                }
            }
        }
        CHECK(late == 0);
        CHECK(tooSoon == 0);
        printf("crowd: %ld probes heard, %ld lines (%.1f%%), %zu pairs\n", heard, sent, 100.0 * sent / heard, seen.size());
        CHECK(sent >= 900 * 3);                                    // each pair at 0, 60 and 120 s (and slot collisions)
        CHECK(sent < heard / 10);
    }

    // ---- the Recon's C5 (sky-spy-c5): its PROBE packet, and its hold on a burst's repeats

    // the packet: link_probe_t then the name, every length 0-32, read back as sent; LINK_PROBE_ON
    // alone (shorter) and a name past 32 are no probe request; a buffer too small takes none
    {
        uint8_t pl[LINK_PAYLOAD_MAX];
        char name[40];
        bool all = true;
        for (int n = 0; n <= 32; n++) {
            for (int i = 0; i < n; i++) name[i] = (char)('A' + (i * 7 + n) % 26);
            if (n) name[n - 1] = '"';                              // any byte: the name goes as heard
            int len = pr_pack(pl, sizeof pl, a, (int8_t)(-30 - n), (uint8_t)(n % 2 ? 6 : 149), (const uint8_t *)name, (size_t)n);
            link_probe_t h;
            const uint8_t *ss = nullptr;
            size_t sn = 99;
            bool ok = len == (int)sizeof(link_probe_t) + n && pr_unpack(pl, (size_t)len, &h, &ss, &sn) && sn == (size_t)n &&
                      !memcmp(ss, name, (size_t)n) && !memcmp(h.sa, a, 6) && h.rssi == -30 - n && h.ch == (n % 2 ? 6 : 149);
            all &= ok;
        }
        CHECK(all);
        CHECK(sizeof(link_probe_t) == 8);
        const uint8_t on = LINK_PROBE_ON;
        link_probe_t h;
        const uint8_t *ss;
        size_t sn;
        CHECK(!pr_unpack(&on, 1, &h, &ss, &sn));                    // the scanner saying it sends them
        CHECK(!pr_unpack(pl, sizeof(link_probe_t) - 1, &h, &ss, &sn));
        CHECK(!pr_unpack(pl, sizeof(link_probe_t) + 33, &h, &ss, &sn));
        CHECK(!pr_unpack(nullptr, 9, &h, &ss, &sn));
        CHECK(pr_pack(pl, sizeof(link_probe_t) + 6, a, -50, 6, (const uint8_t *)"HomeNet", 7) == 0);   // no room
        CHECK(pr_pack(pl, sizeof(link_probe_t) + 7, a, -50, 6, (const uint8_t *)"HomeNet", 7) == 15);
        char big[40];
        memset(big, 'x', sizeof big);
        CHECK(pr_pack(pl, sizeof pl, a, -50, 6, (const uint8_t *)big, 40) == (int)sizeof(link_probe_t) + 32);   // a name's 32 at most
        CHECK(sizeof(link_probe_t) + 32 <= LINK_PAYLOAD_MAX);
    }

    // the hold: a pair goes, its repeats within 2 s are held, then it goes again; one that did not
    // go after all (the queue to the link full) goes with the next probe; a slot taken by another
    // pair lets both go (a packet more, nothing lost); the clock wrapping
    {
        static ProbeHold hold[512];
        uint32_t kh = key(a, "HomeNet"), kw = key(a, "");
        CHECK(!ph_held(hold, 512, kh, 5000));
        CHECK(ph_held(hold, 512, kh, 5001));
        CHECK(ph_held(hold, 512, kh, 5000 + PH_HOLD_MS - 1));
        CHECK(!ph_held(hold, 512, kw, 5002));                         // another network of the same device
        CHECK(!ph_held(hold, 512, kh, 5000 + PH_HOLD_MS));
        CHECK(ph_held(hold, 512, kh, 5000 + PH_HOLD_MS + 1));
        ph_unmark(hold, 512, kh);
        CHECK(!ph_held(hold, 512, kh, 5000 + PH_HOLD_MS + 2));
        uint32_t other = kh + 512;                                    // the same slot, another pair
        CHECK(!ph_held(hold, 512, other, 9000));
        CHECK(!ph_held(hold, 512, kh, 9001));
        CHECK(!ph_held(hold, 512, other, 9002));
        ph_unmark(hold, 512, kh);                                     // not its slot's pair any more: no change
        CHECK(ph_held(hold, 512, other, 9003));
        CHECK(!ph_held(hold, 512, kw, 0xFFFFFF00u));
        CHECK(ph_held(hold, 512, kw, 0x00000100u));                   // 512 ms on, past the wrap
        CHECK(!ph_held(hold, 512, kw, 0xFFFFFF00u + PH_HOLD_MS));
        CHECK(!ph_held(nullptr, 0, kw, 1));
    }

    // a crowd as the Recon hears it: 400 devices, each asking for 1-4 networks (a third wildcard
    // only) in a burst every 20-60 s, every ask of a burst heard 1-3 times by the C5 (the channels
    // it sits on), for 5 minutes. Through the C5's hold, then the display's gate with the link
    // clear: every pair on the phone at its first burst, never twice within the minute, a pair at
    // most once every 2 s over the link, the phone a small fraction of what was heard.
    {
        memset(tab, 0, sizeof tab);
        static ProbeHold hold[512];
        memset(hold, 0, sizeof hold);
        struct Ask { uint32_t key, linkAt, phoneAt; bool first; };
        std::vector<std::vector<Ask>> asks(400);
        std::vector<uint32_t> next(400);
        unsigned seed = 12345;
        auto rnd = [&seed](unsigned m) { seed = seed * 1103515245u + 12345u; return (seed >> 8) % m; };
        for (int d = 0; d < 400; d++) {
            uint8_t sa[6] = { 0xDA, 0xA1, 0x00, 0x00, (uint8_t)(d >> 8), (uint8_t)d };
            int nn = d % 3 == 0 ? 1 : 1 + (int)rnd(4);
            std::set<uint32_t> mine;                                 // each of its networks once
            while ((int)mine.size() < nn) {
                char s[20] = "";
                if (d % 3 != 0) snprintf(s, sizeof s, "net-%d", (int)rnd(120));
                if (mine.insert(key(sa, s)).second) asks[d].push_back({ key(sa, s), 0, 0, true });
            }
            next[d] = 1000 + rnd(30000);
        }
        long heard = 0, link = 0, phone = 0, late = 0, tooSoon = 0, linkSoon = 0;
        for (uint32_t t = 1000; t < 1000 + 300000; t += 10) {
            for (int d = 0; d < 400; d++) {
                if (t < next[d]) continue;
                next[d] = t + 20000 + rnd(40000);
                for (Ask &q : asks[d]) {
                    int copies = 1 + (int)rnd(3);
                    for (int c = 0; c < copies; c++) {
                        uint32_t at = t + (uint32_t)c * 3;
                        heard++;
                        if (ph_held(hold, 512, q.key, at)) continue;     // the C5: a burst's repeat
                        if (q.linkAt && at - q.linkAt < PH_HOLD_MS) linkSoon++;
                        q.linkAt = at;
                        link++;
                        if (!pg_due(tab, q.key, at, 0)) continue;        // the display's gate
                        if (q.phoneAt && at - q.phoneAt < PG_AGAIN_MS) tooSoon++;
                        q.phoneAt = at;
                        pg_sent(tab, q.key, at);
                        phone++;
                    }
                    if (q.first) {
                        q.first = false;
                        if (!q.phoneAt) late++;                         // not on the phone after its first burst
                    }
                }
            }
        }
        long pairs = 0;
        for (auto &v : asks) pairs += (long)v.size();
        CHECK(late == 0);
        CHECK(tooSoon == 0);
        CHECK(linkSoon == 0);
        CHECK(link < heard * 2 / 3);
        CHECK(phone >= pairs && phone <= link && phone < heard / 2);
        printf("recon crowd: %ld pairs, %ld probes heard, %ld over the link, %ld lines to the phone\n", pairs, heard, link, phone);
    }

    // the link backed up as a crowd's first bursts come: nothing goes while it is, every pair still
    // reaches the phone, at the device's next burst once the link has room (the C5 holds a repeat
    // 2 s at most, so a held-back pair is never stuck behind its own hold)
    {
        memset(tab, 0, sizeof tab);
        static ProbeHold hold[512];
        memset(hold, 0, sizeof hold);
        std::vector<uint32_t> keys, onPhone;
        for (int d = 0; d < 200; d++) {
            uint8_t sa[6] = { 0x3A, 0x00, 0x00, 0x01, (uint8_t)(d >> 8), (uint8_t)d };
            keys.push_back(key(sa, d % 2 ? "Office" : ""));
        }
        onPhone.assign(keys.size(), 0);
        long sentBusy = 0;
        for (uint32_t t = 0; t < 70000; t += 5000) {               // a burst from each device every 5 s
            size_t queued = t < 12000 ? PG_NEW_QUEUED + 100 : 0;    // backed up for the first 12 s
            for (size_t i = 0; i < keys.size(); i++) {
                uint32_t at = t + (uint32_t)i;
                if (ph_held(hold, 512, keys[i], at)) continue;
                if (!pg_due(tab, keys[i], at, queued)) continue;
                pg_sent(tab, keys[i], at);
                if (queued) sentBusy++;
                if (!onPhone[i]) onPhone[i] = at;
            }
        }
        CHECK(sentBusy == 0);
        long missing = 0, slow = 0;
        for (uint32_t at : onPhone) {
            if (!at) missing++;
            else if (at > 15000 + 200) slow++;                      // the first burst after the backlog
        }
        CHECK(missing == 0);
        CHECK(slow == 0);
    }

    printf("%s: %d checks, %d failed\n", fails ? "FAIL" : "ok", checks, fails);
    return fails ? 1 : 0;
}
