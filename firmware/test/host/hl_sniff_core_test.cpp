// Host test of hl_sniff_core.h: the OUI SPY board's own 2.4 GHz sniffing (hl_sniff.cpp) and
// FOXHUNTER on its Wi-Fi.
//  - The hop: the next channel of a plan, the same as the loop it replaced for every plan and
//    channel; whose plan keeps the radio (a capture's lock, the PCAP mode's, FOXHUNTER's target's
//    channel, else the hops), the same as before for every plan without FOXHUNTER.
//  - The frame match: a beacon, probe request and response, data and null frames and action
//    frames the target sent are its; frames sent to it, control frames and short frames are not.
//    The channel a beacon or probe response names, every element layout and every length cut
//    short, never read past the end; the target's MAC as fox_target gives it.
//  - The channel: looked for on every channel; an access point's named channel taken at once; a
//    station's loudest channel taken after a sweep; frames off its channel (the mesh's visits) not
//    counted; looked for again after 20 s with nothing; a Bluetooth target left to the BLE scan for
//    the rest of the hunt; millis() wrapping.
//  - A probe hunt (a network's requests, whoever sent them: fox_probe.h): Wi-Fi's from the start,
//    its loudest channel taken after a sweep, held 60 s with no request there (a target's 20 s),
//    each hunt's time set when it starts, millis() wrapping; a state never reset is a target's.
//  - The board's loop as hl_sniff.cpp runs it, the hop and the mesh's visits (rb_mesh.cpp) with it,
//    against made-up radios: an access point found, held on its channel, lost and found again on
//    another; a phone streaming on an access point's channel; a phone probing every 30 s; a BLE
//    target that leaves the radio alone; a phone asking for a network every 30 s with a new
//    address each scan, hunted by the network (held on one channel through its scans, looked for
//    again 60 s after it went quiet) and, beside it, by its first address and by a fixed one.
//
//   c++ -std=gnu++17 -I lib/recon_shell/src test/host/hl_sniff_core_test.cpp (test/host/run_tests.sh)
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <vector>

#include "fox_probe_core.h"
#include "hl_sniff_core.h"

static_assert(HS_FOX_PROBE_LOST_MS == FP_LOCK_MS, "the OUI SPY holds a probe hunt's channel as long as the Recon's C5");

static int fails, checks;
#define CHECK(c)                                                         \
    do {                                                                 \
        checks++;                                                        \
        if (!(c)) {                                                      \
            fails++;                                                     \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);          \
        }                                                                \
    } while (0)

typedef std::vector<uint8_t> Frame;

static const uint8_t T[6] = { 0x3C, 0x22, 0xFB, 0x10, 0x20, 0x30 };      /* the hunted device */
static const uint8_t AP2[6] = { 0x9C, 0x53, 0x22, 0x40, 0x50, 0x60 };    /* another access point */
static const uint8_t BC[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

/* A 24-byte header: frame control, duration, address 1-3, sequence. */
static Frame header(uint8_t fc0, uint8_t fc1, const uint8_t a1[6], const uint8_t a2[6], const uint8_t a3[6])
{
    Frame f(24, 0);
    f[0] = fc0;
    f[1] = fc1;
    memcpy(&f[4], a1, 6);
    memcpy(&f[10], a2, 6);
    memcpy(&f[16], a3, 6);
    f[22] = 0x40;
    return f;
}

static void element(Frame &f, uint8_t id, const void *p, size_t n)
{
    f.push_back(id);
    f.push_back((uint8_t)n);
    f.insert(f.end(), (const uint8_t *)p, (const uint8_t *)p + n);
}

/* A beacon (or, sub 5, a probe response) from [bssid]: timestamp, interval, capability, then the
 * SSID, rates, the DS Parameter Set naming [ch] (0: none) and a TIM. */
static Frame beacon(const uint8_t bssid[6], uint8_t ch, uint8_t sub = 8, const char *ssid = "Garage")
{
    Frame f = header((uint8_t)(sub << 4), 0, sub == 8 ? BC : AP2, bssid, bssid);
    const uint8_t fixed[12] = { 1, 2, 3, 4, 5, 6, 7, 8, 0x64, 0x00, 0x11, 0x04 };
    f.insert(f.end(), fixed, fixed + 12);
    element(f, 0, ssid, strlen(ssid));
    const uint8_t rates[] = { 0x82, 0x84, 0x8B, 0x96, 0x0C, 0x12, 0x18, 0x24 };
    element(f, 1, rates, sizeof rates);
    if (ch) element(f, 3, &ch, 1);
    const uint8_t tim[] = { 0, 1, 0, 0 };
    element(f, 5, tim, sizeof tim);
    return f;
}

/* A probe request from [sa], with a DS Parameter Set when [ch] (as many phones send). */
static Frame probe(const uint8_t sa[6], const char *ssid, uint8_t ch = 0)
{
    Frame f = header(0x40, 0, BC, sa, BC);
    element(f, 0, ssid, strlen(ssid));
    const uint8_t rates[] = { 0x02, 0x04, 0x0B, 0x16 };
    element(f, 1, rates, sizeof rates);
    if (ch) element(f, 3, &ch, 1);
    return f;
}

/* A probe request asking for [ssid], whoever sent it: a probe hunt's match (hl_sniff.cpp,
 * pg_probe_ssid and fox_probe_wants). */
static bool probe_for(const Frame &f, const char *ssid)
{
    size_t n = strlen(ssid);
    return f.size() >= 26 + n && f[0] == 0x40 && f[24] == 0 && f[25] == n && !memcmp(&f[26], ssid, n);
}

/* A data frame: [fc0] 0x08 data, 0x88 QoS data, 0x48 null; [fc1] 0x01 to the access point, 0x02
 * from it. */
static Frame data(uint8_t fc0, uint8_t fc1, const uint8_t a1[6], const uint8_t a2[6], const uint8_t a3[6], size_t body = 40)
{
    Frame f = header(fc0, fc1, a1, a2, a3);
    if (fc0 == 0x88) {
        f.push_back(0);
        f.push_back(0);
    }
    f.insert(f.end(), body, 0xAB);
    return f;
}

/* hs_next_ch's loop as hl_sniff.cpp had it (hop) */
static uint8_t old_next(uint16_t p, uint8_t cur)
{
    uint8_t ch = cur;
    for (int i = 1; i <= 13; i++) {
        uint8_t c = (uint8_t)((ch + i - 1) % 13 + 1);
        if (p & (1u << (c - 1))) {
            ch = c;
            break;
        }
    }
    return ch;
}

/* hl_sniff.cpp's plan() before FOXHUNTER took the radio: [pcapLock] passed only while the PCAP mode runs */
static uint16_t old_plan(bool cap, uint8_t capLock, uint8_t pcapLock, uint16_t wd, uint16_t pcap)
{
    if (cap && capLock >= 1 && capLock <= 13) return (uint16_t)(1u << (capLock - 1));
    if (pcapLock >= 1 && pcapLock <= 13) return (uint16_t)(1u << (pcapLock - 1));
    uint16_t p = (uint16_t)(wd | pcap);
    return p ? p : 0x1FFF;
}

static uint16_t bit(int ch) { return (uint16_t)(1u << (ch - 1)); }

/* Copied into a buffer of exactly [n] bytes: a read past the end is the address sanitizer's. */
static uint8_t ds_cut(const Frame &f, size_t n)
{
    uint8_t *b = (uint8_t *)malloc(n ? n : 1);
    if (n) memcpy(b, f.data(), n);
    uint8_t ch = hs_ds_channel(b, n);
    free(b);
    return ch;
}

static bool mac_cut(const char *s, size_t n, uint8_t out[6])
{
    char *b = (char *)malloc(n + 1);
    memcpy(b, s, n);
    b[n] = 0;
    bool ok = hs_parse_mac(b, out);
    free(b);
    return ok;
}

/* ------------------------------------------------------------------ the board's loop */
/* hl_sniff.cpp's tick, one 5 ms pass: FOXHUNTER's frames (counted in hs_fox_frame as they come,
 * here), hs_fox_tick, hs_fox_listens, the plan, the hop every DWELL_MS while the plan has more
 * than one channel; the mesh's radio share as rb_mesh.cpp's arbiterTick: a VISIT_MS visit to its
 * own channel every VISIT_EVERY_MS after the last, while the hop is elsewhere. A target's frames
 * are the ones T sent; a probe hunt's ([name]) the requests for its network, whoever sent them,
 * naming no channel (probesTick). */
struct Sim {
    hs_fox_t fox;
    const char *name = nullptr;        /* a probe hunt's network, nullptr a target (T) */
    uint16_t wd = 0;                   /* the wardriver's channels, 0 off */
    uint8_t meshCh = 1;
    uint16_t plan = 0;
    uint8_t ch = 0;                    /* the hop's */
    uint32_t hopAt = 0;
    bool visiting = false;
    uint32_t visitAt = 0, nextVisit = 1000;
    bool listens = true;
    /* what happened */
    uint32_t counted = 0, echoes = 0, offChannel = 0, heardAny = 0;
    uint32_t lastCounted = 0;
    int maxLockPastSilence = 0;        /* ms the hunt held a channel past its lost time of silence */
    bool badPlan = false;
    explicit Sim(int hunt = HS_HUNT_MAC) { hs_fox_reset(&fox, hunt); }
    uint8_t radio() const { return visiting ? meshCh : ch; }

    void pass(uint32_t now, bool tracking)
    {
        hs_fox_tick(&fox, now);
        listens = hs_fox_listens(&fox, tracking);
        uint16_t p = hs_plan(false, 0, 0, wd, 0, listens ? hs_fox_plan(&fox) : 0);
        if (!p || (p & ~HS_ALL)) badPlan = true;
        if (p != plan) {
            plan = p;
            hopAt = now;
            ch = hs_next_ch(plan, ch);
        } else if (now - hopAt >= 200 && (plan & (plan - 1))) {
            hopAt = now;
            ch = hs_next_ch(plan, ch);
        }
        if (ch < 1 || ch > 13) badPlan = true;
        if (visiting) {
            if (now - visitAt >= 180) {
                visiting = false;
                nextVisit = now + 1000;
            }
        } else if (ch != meshCh && (int32_t)(now - nextVisit) >= 0) {
            visiting = true;
            visitAt = now;
        }
        if (fox.ch && lastCounted && now - lastCounted > fox.lostMs) {
            int past = (int)(now - lastCounted - fox.lostMs);
            if (past > maxLockPastSilence) maxLockPastSilence = past;
        }
    }

    /* A frame on the air, sent on [tx]: the radio hears it within [reach] channels of it,
     * [perCh] dB weaker each channel away. True when it counted. */
    bool air(const Frame &f, int tx, int reach, int rssi, int perCh, uint32_t now)
    {
        int d = abs((int)radio() - tx);
        if (d > reach || !listens) return false;
        if (name ? !probe_for(f, name) : !hs_fox_from(f.data(), f.size(), T)) return false;
        heardAny++;
        uint8_t held = fox.ch;
        uint8_t ds = name ? 0 : hs_ds_channel(f.data(), f.size());
        bool c = hs_fox_frame(&fox, radio(), ds, (int8_t)(rssi - perCh * d), now);
        if (c) {
            counted++;
            lastCounted = now;
            if (held && fox.ch == held && radio() != held) offChannel++;   /* counted off its channel: must not be */
        } else {
            echoes++;
        }
        return c;
    }
};

int main()
{
    // ------------------------------------------------------------------ the hop
    {
        int bad = 0;
        for (unsigned p = 0; p <= 0x1FFF; p++)
            for (uint8_t c = 0; c <= 13; c++)
                if (hs_next_ch((uint16_t)p, c) != old_next((uint16_t)p, c)) bad++;
        CHECK(bad == 0);                                      // the loop it replaced, every plan and channel
        CHECK(hs_next_ch(HS_ALL, 0) == 1);
        CHECK(hs_next_ch(HS_ALL, 13) == 1);
        CHECK(hs_next_ch(HS_ALL, 5) == 6);
        uint16_t w = bit(1) | bit(6) | bit(11);
        CHECK(hs_next_ch(w, 0) == 1 && hs_next_ch(w, 1) == 6 && hs_next_ch(w, 6) == 11 && hs_next_ch(w, 11) == 1);
        CHECK(hs_next_ch(w, 3) == 6);
        CHECK(hs_next_ch(bit(6), 0) == 6 && hs_next_ch(bit(6), 6) == 6 && hs_next_ch(bit(6), 12) == 6);
        CHECK(hs_next_ch(0, 4) == 4);                         // no plan: stays
    }

    // ------------------------------------------------------------------ whose plan
    {
        uint16_t w = bit(1) | bit(6) | bit(11);
        CHECK(hs_plan(false, 0, 0, 0, 0, 0) == HS_ALL);       // nothing asks: every channel
        CHECK(hs_plan(false, 0, 0, w, 0, 0) == w);            // the wardriver's
        CHECK(hs_plan(true, 6, 0, w, 0, bit(3)) == bit(6));   // a capture's lock over everything
        CHECK(hs_plan(true, 0, 0, w, 0, bit(3)) == w);        // a capture taking Wi-Fi: its hop, not the hunt's channel
        CHECK(hs_plan(true, 0, 0, 0, 0, HS_ALL) == HS_ALL);
        CHECK(hs_plan(true, 0, 0, w, 0, HS_ALL) == w);        // ... nor the hunt's look
        CHECK(hs_plan(false, 6, 0, w, 0, 0) == w);            // a lock left over with no capture: nothing
        CHECK(hs_plan(false, 0, 3, w, 0, bit(9)) == bit(3));  // the PCAP mode's lock
        CHECK(hs_plan(false, 0, 0, w, 0, bit(9)) == bit(9));  // the hunt's channel over the wardriver's hop
        CHECK(hs_plan(false, 0, 0, w, 0, HS_ALL) == HS_ALL);  // the hunt looking: every channel
        CHECK(hs_plan(false, 0, 0, 0, bit(2) | bit(4), 0) == (bit(2) | bit(4)));
        CHECK(hs_plan(false, 0, 0, bit(11), bit(2), 0) == (bit(11) | bit(2)));
        CHECK(hs_plan(false, 0, 14, 0, 0, 0) == HS_ALL);      // past 13: no lock
        CHECK(hs_plan(true, 14, 0, 0, 0, 0) == HS_ALL);
        // without the hunt, as before, for every lock and a spread of hops
        int bad = 0;
        const uint16_t masks[] = { 0, 1, bit(6), w, 0x0FFF, 0x1000, 0x1FFF, 0x0AAA, 0x1555, bit(13) };
        for (int cap = 0; cap < 2; cap++)
            for (int cl = 0; cl <= 14; cl++)
                for (int pl = 0; pl <= 14; pl++)
                    for (uint16_t a : masks)
                        for (uint16_t b : masks)
                            if (hs_plan(cap, (uint8_t)cl, (uint8_t)pl, a, b, 0) != old_plan(cap, (uint8_t)cl, (uint8_t)pl, a, b)) bad++;
        CHECK(bad == 0);
    }

    // ------------------------------------------------------------------ the frame match
    {
        CHECK(hs_fox_from(beacon(T, 6).data(), beacon(T, 6).size(), T));
        Frame pr = probe(T, "HomeNet"), resp = beacon(T, 6, 5), act = header(0xD0, 0, BC, T, BC);
        act.push_back(0x7F);
        CHECK(hs_fox_from(pr.data(), pr.size(), T));                    // a probe request it sent
        CHECK(hs_fox_from(resp.data(), resp.size(), T));                // a probe response
        CHECK(hs_fox_from(act.data(), act.size(), T));                  // an action frame (ESP-NOW among them)
        Frame up = data(0x08, 0x01, AP2, T, AP2), qos = data(0x88, 0x01, AP2, T, BC), nul = data(0x48, 0x11, AP2, T, AP2, 0);
        Frame down = data(0x08, 0x02, BC, T, AP2), wds = data(0x08, 0x03, AP2, T, AP2);
        CHECK(hs_fox_from(up.data(), up.size(), T));                    // a station's data to its access point
        CHECK(hs_fox_from(qos.data(), qos.size(), T));
        CHECK(hs_fox_from(nul.data(), nul.size(), T));                  // null data, power save
        CHECK(hs_fox_from(down.data(), down.size(), T));                // an access point's data to its stations
        CHECK(hs_fox_from(wds.data(), wds.size(), T));
        Frame to = data(0x08, 0x02, T, AP2, AP2), resp2 = header(0x50, 0, T, AP2, AP2), bcn2 = beacon(AP2, 6);
        CHECK(!hs_fox_from(to.data(), to.size(), T));                   // sent to it, not by it
        CHECK(!hs_fox_from(resp2.data(), resp2.size(), T));
        CHECK(!hs_fox_from(bcn2.data(), bcn2.size(), T));
        Frame rts = header(0xB4, 0, AP2, T, BC), bar = header(0x84, 0, AP2, T, BC), cts = header(0xC4, 0, T, BC, BC);
        rts.resize(16);
        bar.resize(20);
        cts.resize(10);
        CHECK(!hs_fox_from(rts.data(), rts.size(), T));                 // control frames: never
        CHECK(!hs_fox_from(bar.data(), bar.size(), T));
        CHECK(!hs_fox_from(cts.data(), cts.size(), T));
        Frame ext = header(0x0C, 0, T, T, T);
        CHECK(!hs_fox_from(ext.data(), ext.size(), T));                 // an extension frame
        Frame shortf = probe(T, "");
        CHECK(hs_fox_from(shortf.data(), 16, T) && !hs_fox_from(shortf.data(), 15, T));
        CHECK(!hs_fox_from(nullptr, 30, T) && !hs_fox_from(pr.data(), pr.size(), nullptr));
        uint8_t other[6];
        memcpy(other, T, 6);
        other[5] ^= 1;
        CHECK(!hs_fox_from(pr.data(), pr.size(), other));              // one bit off
        Frame retry = probe(T, "HomeNet");
        retry[1] = 0x08;
        CHECK(hs_fox_from(retry.data(), retry.size(), T));              // a retry is still its
    }

    // ------------------------------------------------------------------ the channel a beacon names
    {
        Frame b = beacon(T, 6);
        CHECK(hs_ds_channel(b.data(), b.size()) == 6);
        Frame r = beacon(T, 11, 5);
        CHECK(hs_ds_channel(r.data(), r.size()) == 11);                 // a probe response
        Frame none = beacon(T, 0);
        CHECK(hs_ds_channel(none.data(), none.size()) == 0);
        Frame c14 = beacon(T, 14), c0 = beacon(T, 0);
        CHECK(hs_ds_channel(c14.data(), c14.size()) == 0);              // past 13
        for (int c = 1; c <= 13; c++) {
            Frame bc = beacon(T, (uint8_t)c);
            CHECK(hs_ds_channel(bc.data(), bc.size()) == c);
        }
        Frame pq = probe(T, "HomeNet", 6);
        CHECK(hs_ds_channel(pq.data(), pq.size()) == 0);                // a probe request's says where it was sent, not where it lives
        Frame d = data(0x08, 0x02, BC, T, AP2);
        CHECK(hs_ds_channel(d.data(), d.size()) == 0);
        Frame two = header(0x80, 0, BC, T, T);                          // a DS element two bytes long: none
        const uint8_t fixed[12] = { 0 };
        two.insert(two.end(), fixed, fixed + 12);
        const uint8_t two_b[2] = { 6, 0 };
        element(two, 3, two_b, 2);
        CHECK(hs_ds_channel(two.data(), two.size()) == 0);
        Frame cut = header(0x80, 0, BC, T, T);                          // an SSID longer than the frame: stops there
        cut.insert(cut.end(), fixed, fixed + 12);
        cut.push_back(0);
        cut.push_back(32);
        cut.insert(cut.end(), 5, 'x');
        CHECK(hs_ds_channel(cut.data(), cut.size()) == 0);
        Frame last = header(0x80, 0, BC, T, T);                         // the DS element the last bytes of the frame
        last.insert(last.end(), fixed, fixed + 12);
        uint8_t nine = 9;
        element(last, 3, &nine, 1);
        CHECK(hs_ds_channel(last.data(), last.size()) == 9);
        // every length of a beacon: 0 or its channel, its channel once the element is all there, nothing read past the end
        size_t dsEnd = 0;
        for (size_t o = 36; o + 2 <= b.size(); o += 2 + b[o + 1])
            if (b[o] == 3) dsEnd = o + 3;
        CHECK(dsEnd > 36);
        int bad = 0;
        for (size_t n = 0; n <= b.size(); n++) {
            uint8_t c = ds_cut(b, n);
            if (n >= dsEnd ? c != 6 : c != 0) bad++;
        }
        CHECK(bad == 0);
        CHECK(hs_ds_channel(nullptr, 100) == 0);
    }

    // ------------------------------------------------------------------ the target as fox_target gives it
    {
        uint8_t m[6] = { 0 };
        CHECK(hs_parse_mac("3C:22:FB:10:20:30", m) && !memcmp(m, T, 6));
        uint8_t l[6] = { 0 };
        CHECK(hs_parse_mac("3c:22:fb:10:20:30", l) && !memcmp(l, T, 6));
        uint8_t keep[6] = { 1, 2, 3, 4, 5, 6 }, was[6];
        memcpy(was, keep, 6);
        CHECK(!hs_parse_mac("", keep) && !memcmp(keep, was, 6));        // nothing written on a refusal
        CHECK(!hs_parse_mac(nullptr, keep));
        CHECK(!hs_parse_mac("3C:22:FB:10:20:30:", keep));
        CHECK(!hs_parse_mac("3C-22-FB-10-20-30", keep));
        CHECK(!hs_parse_mac("3C22FB102030", keep));
        CHECK(!hs_parse_mac("3G:22:FB:10:20:30", keep));
        CHECK(!hs_parse_mac(" 3C:22:FB:10:20:30", keep));
        CHECK(!memcmp(keep, was, 6));
        const char *full = "3C:22:FB:10:20:30";
        int bad = 0;
        for (size_t n = 0; n < strlen(full); n++)
            if (mac_cut(full, n, keep)) bad++;                          // every prefix refused, nothing read past its end
        CHECK(bad == 0 && mac_cut(full, strlen(full), keep));
    }

    // ------------------------------------------------------------------ the channel, step by step
    {
        hs_fox_t h;
        hs_fox_reset(&h);
        CHECK(h.kind == HS_FOX_ANY && h.ch == 0 && hs_fox_plan(&h) == HS_ALL);
        CHECK(hs_fox_listens(&h, false));                               // a new hunt looks for it
        // an access point: its beacon heard a channel away names its own; taken at once
        CHECK(hs_fox_frame(&h, 5, 6, -70, 1000));
        CHECK(h.kind == HS_FOX_WIFI && h.ch == 6 && hs_fox_plan(&h) == bit(6));
        CHECK(hs_fox_frame(&h, 6, 6, -60, 1100) && hs_fox_frame(&h, 6, 0, -61, 1150));   // on its channel: counted
        CHECK(!hs_fox_frame(&h, 1, 6, -80, 1200));                      // heard on the mesh's channel: an echo
        CHECK(!hs_fox_frame(&h, 7, 0, -75, 1250));
        CHECK(h.ch == 6 && h.heard == 1150);                            // echoes do not keep it
        hs_fox_tick(&h, 1150 + HS_FOX_LOST_MS - 1);
        CHECK(h.ch == 6);
        hs_fox_tick(&h, 1150 + HS_FOX_LOST_MS);
        CHECK(h.ch == 0 && hs_fox_plan(&h) == HS_ALL);                  // 20 s with nothing: looked for again
        CHECK(hs_fox_listens(&h, false) && hs_fox_listens(&h, true));   // a Wi-Fi target stays one (our own readings track it)
        // it moved: named on its new channel, heard next door
        CHECK(hs_fox_frame(&h, 10, 11, -72, 30000) && h.ch == 11);
        CHECK(hs_fox_frame(&h, 11, 3, -70, 30100) && h.ch == 3);        // on its channel, a beacon naming another: it moved there
    }
    {
        // a station (no channel named): the look goes on, the loudest channel taken after a sweep
        hs_fox_t h;
        hs_fox_reset(&h);
        CHECK(hs_fox_frame(&h, 4, 0, -75, 10000) && h.ch == 0);
        CHECK(hs_fox_frame(&h, 5, 0, -65, 10200) && hs_fox_frame(&h, 6, 0, -52, 10400) && hs_fox_frame(&h, 7, 0, -66, 10600));
        CHECK(hs_fox_frame(&h, 8, 0, -77, 10800));
        hs_fox_tick(&h, 10000 + HS_FOX_SETTLE_MS - 1);
        CHECK(h.ch == 0 && hs_fox_plan(&h) == HS_ALL);
        hs_fox_tick(&h, 10000 + HS_FOX_SETTLE_MS);
        CHECK(h.ch == 6);                                               // the loudest
        CHECK(!hs_fox_frame(&h, 5, 0, -60, 14000) && hs_fox_frame(&h, 6, 0, -52, 14100));
        // ties go to the first; a channel outside 1-13 counts but is never taken
        hs_fox_reset(&h);
        CHECK(hs_fox_frame(&h, 3, 0, -60, 0) && h.heard == 1);         // millis() 0 still counts as heard
        CHECK(hs_fox_frame(&h, 9, 0, -60, 500));
        hs_fox_tick(&h, HS_FOX_SETTLE_MS + 1);
        CHECK(h.ch == 3);
        hs_fox_reset(&h);
        CHECK(hs_fox_frame(&h, 14, 0, -40, 100) && hs_fox_frame(&h, 0, 0, -40, 200));
        hs_fox_tick(&h, 100000);
        CHECK(h.ch == 0 && h.first == 0);
        // a beacon in the middle of the look: its channel at once
        hs_fox_reset(&h);
        CHECK(hs_fox_frame(&h, 2, 0, -50, 100) && h.ch == 0);
        CHECK(hs_fox_frame(&h, 3, 1, -55, 400) && h.ch == 1 && h.first == 0);
    }
    {
        // a Bluetooth target: the BLE scan tracks it before Wi-Fi hears it; left alone for the rest of the hunt
        hs_fox_t h;
        hs_fox_reset(&h);
        CHECK(hs_fox_listens(&h, false));
        CHECK(!hs_fox_listens(&h, true) && h.kind == HS_FOX_BLE);
        CHECK(!hs_fox_listens(&h, false));                              // out of the BLE scan's reach: still not Wi-Fi's
        hs_fox_reset(&h);                                               // a new target
        CHECK(hs_fox_listens(&h, false));
        // heard on Wi-Fi first: tracking (by its own readings) never makes it Bluetooth
        CHECK(hs_fox_frame(&h, 6, 6, -50, 100) && hs_fox_listens(&h, true) && hs_fox_listens(&h, false));
    }
    {
        // millis() wrapping: held, settled and lost across it
        hs_fox_t h;
        hs_fox_reset(&h);
        uint32_t t0 = 0xFFFFF000u;
        CHECK(hs_fox_frame(&h, 6, 6, -50, t0) && h.ch == 6);
        hs_fox_tick(&h, t0 + HS_FOX_LOST_MS - 1);                      // wraps past 0
        CHECK(h.ch == 6);
        hs_fox_tick(&h, t0 + HS_FOX_LOST_MS);
        CHECK(h.ch == 0);
        hs_fox_reset(&h);
        CHECK(hs_fox_frame(&h, 4, 0, -50, 0xFFFFFF00u));
        hs_fox_tick(&h, 0xFFFFFF00u + HS_FOX_SETTLE_MS - 1);
        CHECK(h.ch == 0);
        hs_fox_tick(&h, 0xFFFFFF00u + HS_FOX_SETTLE_MS);
        CHECK(h.ch == 4);
    }
    {
        // a probe hunt: a network's requests, whoever sends them. Wi-Fi's from the start, so never
        // left to the BLE scan, even when Foxhunter tracks it before this radio has heard it (a
        // capture's readings); a request names no channel, so the loudest over a sweep is taken;
        // held 60 s with no request there, where a target is looked for again after 20 s.
        hs_fox_t h;
        hs_fox_reset(&h, HS_HUNT_PROBE);
        CHECK(h.kind == HS_FOX_WIFI && h.ch == 0 && h.first == 0 && h.lostMs == HS_FOX_PROBE_LOST_MS);
        CHECK(hs_fox_plan(&h) == HS_ALL);
        CHECK(hs_fox_listens(&h, true) && hs_fox_listens(&h, false) && h.kind == HS_FOX_WIFI);
        CHECK(hs_fox_frame(&h, 3, 0, -71, 5000) && hs_fox_frame(&h, 4, 0, -58, 5040) && hs_fox_frame(&h, 5, 0, -69, 5080));
        hs_fox_tick(&h, 5000 + HS_FOX_SETTLE_MS - 1);
        CHECK(h.ch == 0 && hs_fox_plan(&h) == HS_ALL);
        hs_fox_tick(&h, 5000 + HS_FOX_SETTLE_MS);
        CHECK(h.ch == 4 && hs_fox_plan(&h) == bit(4));                  // the loudest
        CHECK(!hs_fox_frame(&h, 1, 0, -60, 30000) && h.heard == 5080);   // heard on the mesh's channel: neither counted nor kept
        CHECK(hs_fox_frame(&h, 4, 0, -57, 35000) && h.heard == 35000);   // the next scan, on its channel
        hs_fox_tick(&h, 35000 + HS_FOX_LOST_MS);                         // a target's time: held on
        CHECK(h.ch == 4);
        hs_fox_tick(&h, 35000 + HS_FOX_PROBE_LOST_MS - 1);
        CHECK(h.ch == 4);
        hs_fox_tick(&h, 35000 + HS_FOX_PROBE_LOST_MS);
        CHECK(h.ch == 0 && h.first == 0 && hs_fox_plan(&h) == HS_ALL);  // 60 s with none there: looked for again
        CHECK(hs_fox_listens(&h, true));                                 // still Wi-Fi's
        CHECK(hs_fox_frame(&h, 9, 0, -62, 100000) && h.ch == 0);        // found again, on another channel after a sweep
        hs_fox_tick(&h, 100000 + HS_FOX_SETTLE_MS);
        CHECK(h.ch == 9);
        // each hunt's time is set when it starts: a target's again after a probe hunt (and, tracked
        // before Wi-Fi heard it, the BLE scan's, as before)
        hs_fox_reset(&h);
        CHECK(h.lostMs == HS_FOX_LOST_MS && h.kind == HS_FOX_ANY);
        hs_fox_reset(&h, HS_HUNT_MAC);
        CHECK(h.lostMs == HS_FOX_LOST_MS && h.kind == HS_FOX_ANY);
        CHECK(!hs_fox_listens(&h, true) && h.kind == HS_FOX_BLE);
        hs_fox_reset(&h, HS_HUNT_PROBE);
        CHECK(h.lostMs == HS_FOX_PROBE_LOST_MS && h.kind == HS_FOX_WIFI);
        // held, then lost, across millis() wrapping
        uint32_t t0 = 0xFFFFF000u;
        CHECK(hs_fox_frame(&h, 6, 0, -50, t0));
        hs_fox_tick(&h, t0 + HS_FOX_SETTLE_MS);
        CHECK(h.ch == 6);
        hs_fox_tick(&h, t0 + HS_FOX_PROBE_LOST_MS - 1);                // past 0
        CHECK(h.ch == 6);
        hs_fox_tick(&h, t0 + HS_FOX_PROBE_LOST_MS);
        CHECK(h.ch == 0);
        // a state never reset (all zero, as hl_sniff.cpp's before its first hunt) is a target's: 20 s
        hs_fox_t z;
        memset(&z, 0, sizeof z);
        CHECK(hs_fox_frame(&z, 6, 6, -50, 1000) && z.ch == 6);
        hs_fox_tick(&z, 1000 + HS_FOX_LOST_MS - 1);
        CHECK(z.ch == 6);
        hs_fox_tick(&z, 1000 + HS_FOX_LOST_MS);
        CHECK(z.ch == 0);
    }

    // ------------------------------------------------------------------ the board's loop
    {
        // An access point on 11, a beacon every 102 ms and data every 50 ms, heard up to two channels
        // away 12 dB weaker each; the wardriver on 1, 6, 11; the mesh on 10, so its visits hear the
        // access point next door. Silent from 30 s; back at 60 s on channel 3.
        Sim s;
        s.wd = bit(1) | bit(6) | bit(11);
        s.meshCh = 10;
        Frame b11 = beacon(T, 11), b3 = beacon(T, 3), dn = data(0x08, 0x02, BC, T, T);
        uint32_t lockAt = 0, relookAt = 0, relockAt = 0, firstHeard = 0, firstBeacon = 0, lockedFrames = 0, lockedCounted = 0;
        uint32_t lastBefore = 0;                                         // its last counted frame before it went silent
        for (uint32_t now = 5; now <= 70000; now += 5) {
            s.pass(now, false);
            bool on = now < 30000 || now >= 60000;
            int tx = now < 60000 ? 11 : 3;
            for (int k = 0; k < 2 && on; k++) {                         // what reached the radio in these 5 ms
                bool sent = k == 0 ? now % 102 < 5 : now % 50 < 5;
                if (!sent) continue;
                const Frame &f = k == 0 ? (tx == 11 ? b11 : b3) : dn;
                bool wasLocked = s.fox.ch == tx;
                if (wasLocked && now < 30000) lockedFrames++;
                uint32_t before = s.heardAny;
                bool c = s.air(f, tx, 2, -45, 12, now);
                if (k == 0 && s.heardAny != before && !firstBeacon) firstBeacon = now;
                if (c && !firstHeard) firstHeard = now;
                if (c && wasLocked && now < 30000) lockedCounted++;
            }
            if (now == 29995) lastBefore = s.lastCounted;
            if (!lockAt && s.fox.ch == 11) lockAt = now;
            if (lockAt && !relookAt && now > 30000 && s.fox.ch == 0) relookAt = now;
            if (relookAt && !relockAt && s.fox.ch == 3) relockAt = now;
        }
        printf("access point: heard at %u ms, its beacon at %u ms, held on 11 at %u ms, %u of %u frames counted on it, "
               "%u echoes; looked for again at %u ms; held on 3 at %u ms\n",
               (unsigned)firstHeard, (unsigned)firstBeacon, (unsigned)lockAt, (unsigned)lockedCounted, (unsigned)lockedFrames,
               (unsigned)s.echoes, (unsigned)relookAt, (unsigned)relockAt);
        CHECK(firstHeard && firstHeard <= 2600 + 600);                   // within the first sweep
        CHECK(firstBeacon && lockAt == firstBeacon);                     // its first beacon heard names its channel
        CHECK(lockedFrames && lockedCounted * 100 >= lockedFrames * 80); // the mesh's visits take ~15 %
        CHECK(s.echoes > 0);                                             // heard during the visits next door...
        CHECK(s.offChannel == 0);                                        // ... and never counted
        CHECK(lastBefore > 29000 && relookAt == lastBefore + HS_FOX_LOST_MS);   // looked for again 20 s after its last frame
        CHECK(relockAt > 60000 && relockAt <= 60000 + 3300);            // found again within a sweep, on its new channel
        CHECK(s.maxLockPastSilence <= 5);                               // never held past the 20 s by more than a pass
        CHECK(!s.badPlan);
    }
    {
        // A phone streaming on its access point's channel 6: a data frame every 100 ms, heard up to
        // two channels away 10 dB weaker each. No wardriver; the mesh on 1. Its loudest channel is
        // taken after a sweep, and only frames heard on it count.
        Sim s;
        Frame up = data(0x88, 0x01, AP2, T, AP2);
        uint32_t first = 0, lockAt = 0;
        uint8_t lockCh = 0;
        for (uint32_t now = 5; now <= 30000; now += 5) {
            s.pass(now, false);
            if (now % 100 < 5 && now >= 1234) {
                bool c = s.air(up, 6, 2, -55, 10, now);
                if (c && !first) first = now;
            }
            if (!lockAt && s.fox.ch) {
                lockAt = now;
                lockCh = s.fox.ch;
            }
        }
        printf("station: heard at %u ms, held on %u at %u ms, %u counted, %u echoes\n", (unsigned)first, (unsigned)lockCh,
               (unsigned)lockAt, (unsigned)s.counted, (unsigned)s.echoes);
        CHECK(first && lockCh == 6);
        CHECK(lockAt >= first + HS_FOX_SETTLE_MS && lockAt <= first + HS_FOX_SETTLE_MS + 5);
        CHECK(s.offChannel == 0 && s.fox.ch == 6 && !s.badPlan);
    }
    {
        // A phone not on any network, probing every 30 s: two probe requests on each channel, 40 ms
        // a channel from 1 to 13, heard a channel away 8 dB weaker. The wardriver on 1, 6, 11; the
        // mesh on 1. Ten minutes.
        Sim s;
        s.wd = bit(1) | bit(6) | bit(11);
        Frame p1 = probe(T, ""), p2 = probe(T, "HomeNet");
        int scans = 0, heardScans = 0, heardLocked = 0, lockedScans = 0;
        bool heardThis = false;
        for (uint32_t now = 5; now <= 600000; now += 5) {
            s.pass(now, false);
            uint32_t into = (now + 30000 - 7000) % 30000;               // the first scan at 7 s
            if (into == 0) {
                if (scans && heardThis) heardScans++;
                scans++;
                heardThis = false;
                if (s.fox.ch) lockedScans++;
            }
            if (into < 13 * 40 && (into % 40 == 5 || into % 40 == 15)) {
                int tx = 1 + (int)(into / 40);
                bool wasLocked = s.fox.ch != 0;
                bool c = s.air(into % 40 == 5 ? p1 : p2, tx, 1, -60, 8, now);
                if (c) heardThis = true;
                if (c && wasLocked) heardLocked++;
            }
        }
        if (heardThis) heardScans++;
        printf("probing phone: %d scans, %d heard (%d starting on its channel, %d probes counted there), %d probes counted, "
               "%d echoes\n",
               scans, heardScans, lockedScans, heardLocked, (int)s.counted, (int)s.echoes);
        CHECK(scans == 20);
        CHECK(heardScans * 2 >= scans);                                 // looking across a scan hears most of them
        CHECK(s.offChannel == 0 && !s.badPlan);
        CHECK(s.maxLockPastSilence <= 5);
    }
    {
        // A BLE target: the board's BLE scan tracks it from 1.5 s. The hunt stops listening on Wi-Fi,
        // so the wardriver's plan is all the radio has; it never comes back for this target.
        Sim s;
        s.wd = bit(1) | bit(6) | bit(11);
        bool lookedFirst = false, plainAfter = true;
        for (uint32_t now = 5; now <= 60000; now += 5) {
            bool tracking = now >= 1500 && now < 20000;                 // heard, then out of its reach
            s.pass(now, tracking);
            if (now < 1500 && s.plan == HS_ALL) lookedFirst = true;
            if (now >= 1500 && (s.listens || s.plan != s.wd)) plainAfter = false;
        }
        CHECK(lookedFirst && plainAfter && s.fox.kind == HS_FOX_BLE);
    }
    {
        // A probe hunt for "HomeNet": a phone asking for it every 30 s with a new address each scan,
        // as phones do (the first scan's is T): a wildcard request and one for HomeNet on each
        // channel, 40 ms a channel from 1 to 13, heard a channel away 8 dB weaker. The wardriver on
        // 1, 6, 11; the mesh on 10, so its visits hear the phone off the hunt's channel. Twenty
        // scans, then quiet for two minutes. Beside it, the same
        // phone hunted by the address of its first scan, and a phone of fixed address (T) hunted by
        // it: the same requests, a target's 20 s.
        Sim s(HS_HUNT_PROBE), first, fixed;
        s.name = "HomeNet";
        s.wd = first.wd = fixed.wd = bit(1) | bit(6) | bit(11);
        s.meshCh = first.meshCh = fixed.meshCh = 10;
        int scans = 0, heard = 0, lockedAtScan = 0, firstHeard = 0, fixedLockedAtScan = 0, relooks = 0;
        bool heardThis = false, firstThis = false, planOk = true;
        uint32_t relookAt = 0, lastBefore = 0;
        uint8_t was = 0, heldOn = 0;
        for (uint32_t now = 5; now <= 720000; now += 5) {
            s.pass(now, false);
            first.pass(now, false);
            fixed.pass(now, false);
            if (s.fox.ch && s.plan != bit(s.fox.ch)) planOk = false;   // its channel over the wardriver's hop
            if (was && !s.fox.ch) {
                if (now < 600000) relooks++;                            // looked for again while the phone asks
                else if (!relookAt) relookAt = now;
            }
            was = s.fox.ch;
            if (!heldOn) heldOn = s.fox.ch;
            uint32_t into = (now + 30000 - 7000) % 30000;               // the first scan at 7 s
            if (now >= 7000 && now < 600000 && into == 0) {
                if (scans && heardThis) heard++;
                if (scans && firstThis) firstHeard++;
                scans++;
                heardThis = firstThis = false;
                if (s.fox.ch) lockedAtScan++;
                if (fixed.fox.ch) fixedLockedAtScan++;
            }
            if (now >= 7000 && now < 600000 && into < 13 * 40 && (into % 40 == 5 || into % 40 == 15)) {
                uint8_t sa[6];
                memcpy(sa, T, 6);
                sa[5] = (uint8_t)(T[5] + scans - 1);                    // a new address each scan
                Frame f = probe(sa, into % 40 == 5 ? "" : "HomeNet"), ff = probe(T, into % 40 == 5 ? "" : "HomeNet");
                int tx = 1 + (int)(into / 40);
                if (s.air(f, tx, 1, -60, 8, now)) heardThis = true;
                if (first.air(f, tx, 1, -60, 8, now)) firstThis = true;
                fixed.air(ff, tx, 1, -60, 8, now);
            }
            if (now == 599995) lastBefore = s.lastCounted;
        }
        if (heardThis) heard++;
        if (firstThis) firstHeard++;
        printf("probe hunt: %d scans, %d heard (%d starting on its channel, %u), %u requests counted, %u echoes, looked "
               "for again %d times while it asked; quiet from %u ms, looked for again at %u ms. By its first address: %d "
               "scans heard; a fixed address on its channel at %d scans\n",
               scans, heard, lockedAtScan, (unsigned)heldOn, (unsigned)s.counted, (unsigned)s.echoes, relooks,
               (unsigned)lastBefore, (unsigned)relookAt, firstHeard, fixedLockedAtScan);
        CHECK(scans == 20);
        CHECK(heard * 10 >= scans * 8);                                 // the mesh's visits hide a scan now and then...
        CHECK(lockedAtScan == scans - 1 && relooks == 0);              // ... but it is held on one channel from its first scan on
        CHECK(heldOn && heldOn != s.meshCh && s.echoes > 0 && s.offChannel == 0);   // heard during the visits, never counted
        CHECK(planOk && !s.badPlan && s.maxLockPastSilence <= 5);
        CHECK(lastBefore > 577000 && relookAt == lastBefore + HS_FOX_PROBE_LOST_MS);   // 60 s after its last request there
        CHECK(firstHeard == 1);                                         // by its address: its first scan alone
        CHECK(fixedLockedAtScan == 0);                                  // a target's 20 s lets go between scans
    }

    printf("%d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
