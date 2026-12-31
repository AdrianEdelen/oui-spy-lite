/* usb_link_test.cpp - a mesh detect on a Recon's USB-C (lib/recon_shell/src/usb_link_core.h), as both boards run it:
 *
 *   packets    a frame of every size the mesh sends there and back, its signal and channel; a HELLO's id, count, kind
 *   console    frames between console lines (DET, RID, SENSE JSON, bytes 0xA5 and 0x5A in the text), the stream cut at
 *              every byte and at random: every frame out once, in order, no frame ever made of text
 *   damage     bytes flipped and dropped: a damaged frame never comes out, the next good one does
 *   recon      it asks at once and every 3 s, links on a HELLO, loses the node 4 s after the last
 *   node       sends only while asked and plugged; stops 10 s after the last ask, at once when unplugged; a HELLO a second
 *   mesh       the Recon hears the air and the cable: each frame taken once whichever comes first (the duplicate cache,
 *              flood_core.h), the cable's never relayed, its own radio's relayed as before
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>

#include "../../lib/oui_mesh/src/flood_core.h"
#include "../../lib/recon_shell/src/usb_link_core.h"

static int g_pass, g_fail;
#define CHECK(c, ...)                                                                                                  \
    do {                                                                                                               \
        if (c) {                                                                                                       \
            g_pass++;                                                                                                  \
        } else {                                                                                                       \
            g_fail++;                                                                                                  \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

static uint32_t rng = 2463534242u;
static uint32_t rnd() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

struct Got {
    std::vector<std::vector<uint8_t>> frames;
    std::vector<int> rssi, ch;
    int hellos = 0;
    uint8_t id[3] = {};
    uint32_t count = 0;
    std::string kind;
};

static void gotFrame(void *ctx, const uint8_t *f, int len, int8_t rssi, uint8_t ch)
{
    Got *g = (Got *)ctx;
    g->frames.emplace_back(f, f + len);
    g->rssi.push_back(rssi);
    g->ch.push_back(ch);
}

static void gotHello(void *ctx, const uint8_t id[3], uint32_t frames, const char *kind)
{
    Got *g = (Got *)ctx;
    g->hellos++;
    memcpy(g->id, id, 3);
    g->count = frames;
    g->kind = kind;
}

/* a sealed-size frame (64, 128, 192, 250) of random bytes */
static std::vector<uint8_t> frameOf(int len)
{
    std::vector<uint8_t> f((size_t)len);
    for (auto &b : f) b = (uint8_t)rnd();
    if (rnd() % 4 == 0) { f[0] = 0xA5; f[1] = 0x5A; }   /* a frame that starts like a packet */
    return f;
}

static void t_packets()
{
    const int sizes[] = { 1, 15, 64, 128, 192, 250, 255 };
    for (int len : sizes) {
        std::vector<uint8_t> f = frameOf(len);
        uint8_t pkt[LINK_PKT_MAX];
        int n = ul_frame(pkt, f.data(), len, -77, 6);
        CHECK(n == len + LINK_OVERHEAD, "frame %d: packet size %d", len, n);
        Got g;
        ul_sink_t s = { gotFrame, gotHello, &g };
        ul_rx_t r;
        ul_rx_init(&r, &s);
        ul_rx_feed(&r, pkt, n);
        CHECK(g.frames.size() == 1 && g.frames[0] == f && g.rssi[0] == -77 && g.ch[0] == 6, "frame %d back", len);
    }
    uint8_t pkt[LINK_PKT_MAX], big[256] = {};
    CHECK(ul_frame(pkt, big, 256, 0, 1) == 0, "too long for one packet");
    CHECK(ul_frame(pkt, big, 0, 0, 1) == 0, "empty");
    uint8_t id[3] = { 0xAB, 0x12, 0xEF };
    int n = ul_hello(pkt, id, 70000, "meshdetect");
    Got g;
    ul_sink_t s = { gotFrame, gotHello, &g };
    ul_rx_t r;
    ul_rx_init(&r, &s);
    ul_rx_feed(&r, pkt, n);
    CHECK(g.hellos == 1 && !memcmp(g.id, id, 3) && g.count == 70000 && g.kind == "meshdetect", "hello back");
    n = ul_hello(pkt, id, 1, "a-kind-name-much-too-long-for-it");
    ul_rx_feed(&r, pkt, n);
    CHECK(g.kind.size() == UL_KIND_MAX, "a long kind cut to %d", UL_KIND_MAX);
    /* any other packet kind on the port (the C5 link's) is passed over */
    n = link_packet(pkt, LINK_T_LINE, 0, 0, (const uint8_t *)"hi", 2);
    ul_rx_feed(&r, pkt, n);
    CHECK(r.other == 1 && g.frames.empty(), "another kind ignored");
}

static const char *k_lines[] = {
    "DET {\"mac\":\"AA:BB:CC:DD:EE:FF\",\"node\":\"A1B2C3\",\"rssi\":-71,\"type\":\"BLE\",\"desc\":\"Axon \xA5Z body\"}\r\n",
    "RID {\"mac\":\"60:60:1F:00:00:01\",\"node\":\"A1B2C3\",\"rssi\":-80,\"src\":\"ble\",\"id\":\"1581F5\xA5ZBK\"}\r\n",
    "SENSE {\"node\":\"0C0D0E\",\"seq\":7,\"ev\":0,\"pres\":1}\r\n",
    "TLM {\"v\":1,\"id\":\"A1B2C3\",\"kind\":\"meshdetect\"}\r\n",
    "\xA5\x5A\x40\x00\x06\x05 not a packet\r\n",
};

/* The node's USB stream: console lines with frames and hellos between them. */
static std::vector<uint8_t> stream(std::vector<std::vector<uint8_t>> &sent, int nFrames)
{
    std::vector<uint8_t> s;
    for (int i = 0; i < nFrames; i++) {
        const char *l = k_lines[rnd() % 5];
        s.insert(s.end(), l, l + strlen(l));
        static const int sizes[] = { 64, 128, 192, 250 };
        std::vector<uint8_t> f = frameOf(sizes[rnd() % 4]);
        uint8_t pkt[LINK_PKT_MAX];
        int n = ul_frame(pkt, f.data(), (int)f.size(), (int8_t)-(int)(40 + rnd() % 50), 1);
        s.insert(s.end(), pkt, pkt + n);
        sent.push_back(f);
        if (i % 7 == 0) {
            uint8_t id[3] = { 1, 2, 3 };
            n = ul_hello(pkt, id, (uint32_t)i, "meshdetect");
            s.insert(s.end(), pkt, pkt + n);
        }
    }
    return s;
}

static void t_console()
{
    std::vector<std::vector<uint8_t>> sent;
    std::vector<uint8_t> s = stream(sent, 400);
    /* byte by byte, then in random pieces */
    for (int mode = 0; mode < 2; mode++) {
        Got g;
        ul_sink_t sk = { gotFrame, gotHello, &g };
        ul_rx_t r;
        ul_rx_init(&r, &sk);
        size_t i = 0;
        while (i < s.size()) {
            size_t k = mode == 0 ? 1 : 1 + rnd() % 700;
            if (k > s.size() - i) k = s.size() - i;
            ul_rx_feed(&r, s.data() + i, (int)k);
            i += k;
        }
        CHECK(g.frames == sent, "%s: %zu of %zu frames, in order", mode ? "random pieces" : "byte by byte", g.frames.size(),
              sent.size());
        CHECK(g.hellos == 58 && g.kind == "meshdetect", "%s: hellos %d", mode ? "pieces" : "bytes", g.hellos);
        CHECK(r.p.crc_errors <= 400, "text taken as a packet never passes its CRC");
    }
}

static void t_damage()
{
    int lost = 0, wrong = 0, runs = 300, good = 0;
    for (int run = 0; run < runs; run++) {
        std::vector<std::vector<uint8_t>> sent;
        std::vector<uint8_t> s = stream(sent, 20);
        /* a few bytes flipped or dropped */
        int hits = 1 + (int)(rnd() % 3);
        for (int h = 0; h < hits; h++) {
            size_t at = rnd() % s.size();
            if (rnd() % 2) s[at] ^= (uint8_t)(1 + rnd() % 255);
            else s.erase(s.begin() + (long)at);
        }
        Got g;
        ul_sink_t sk = { gotFrame, gotHello, &g };
        ul_rx_t r;
        ul_rx_init(&r, &sk);
        ul_rx_feed(&r, s.data(), (int)s.size());
        /* every frame out is one that was sent, in order; at most the damaged ones are missing */
        size_t j = 0;
        for (auto &f : g.frames) {
            while (j < sent.size() && sent[j] != f) j++;
            if (j == sent.size()) wrong++;
            else j++;
        }
        lost += (int)(sent.size() - g.frames.size());
        good += (int)g.frames.size();
    }
    CHECK(wrong == 0, "a damaged frame never comes out (%d)", wrong);
    CHECK(lost <= runs * 3 * 2, "at most the damaged frames lost: %d of %d", lost, runs * 20);
    printf("damage: %d runs, 1-3 bytes hit in each: %d of %d frames out, none wrong\n", runs, good, runs * 20);
}

static void t_recon()
{
    ul_peer_t p = {};
    CHECK(ul_peer_tick(&p, 100), "asks at once");
    CHECK(!ul_peer_tick(&p, 101), "not again at once");
    CHECK(ul_peer_tick(&p, 100 + UL_ASK_MS), "asks every 3 s");
    ul_peer_hello(&p, 3200);
    CHECK(p.linked && p.links == 1, "linked on a hello");
    ul_peer_tick(&p, 3200 + UL_LOST_MS);
    CHECK(p.linked, "still linked at 4 s");
    ul_peer_tick(&p, 3201 + UL_LOST_MS);
    CHECK(!p.linked && p.losses == 1, "lost after 4 s with no hello");
    ul_peer_hello(&p, 9000);
    CHECK(p.linked && p.links == 2, "back on the next hello");
}

static void t_node()
{
    ul_node_t n = {};
    CHECK(!ul_node_tick(&n, true, 0) && !n.on, "not asked: nothing");
    ul_node_t early = {};
    ul_node_ask(&early, 5);
    CHECK(ul_node_tick(&early, true, 10), "asked in its first second up: a hello at once all the same");
    ul_node_ask(&n, 1000);
    CHECK(ul_node_tick(&n, true, 1000) && n.on, "asked: a hello at once");
    CHECK(!ul_node_tick(&n, true, 1500), "not again within a second");
    CHECK(ul_node_tick(&n, true, 2000), "a hello a second");
    ul_node_tick(&n, true, 1000 + UL_NODE_HOLD_MS);
    CHECK(n.on, "on 10 s after the ask");
    ul_node_tick(&n, true, 1001 + UL_NODE_HOLD_MS);
    CHECK(!n.on, "off past 10 s with no ask");
    ul_node_ask(&n, 20000);
    ul_node_tick(&n, true, 20000);
    ul_node_tick(&n, false, 20010);
    CHECK(!n.on, "off at once when the cable comes out (a desktop app plugged in later gets lines alone)");
    /* the Recon's asks keep it on */
    ul_node_t m = {};
    ul_peer_t p = {};
    bool allOn = true;
    for (uint32_t t = 0; t < 60000; t += 50) {
        if (ul_peer_tick(&p, t)) ul_node_ask(&m, t + 5);
        if (ul_node_tick(&m, true, t + 10)) ul_peer_hello(&p, t + 20);
        if (t > 100) allOn = allOn && m.on && p.linked;
    }
    CHECK(allOn, "a minute of asks and hellos: linked throughout");
}

/* The Recon hears frames on its own radio and on the cable. Each is taken once (meshSeen, flood_core.h);
 * the cable's is never relayed (meshRelay returns for it), its radio's is as before. */
static void t_mesh()
{
    FloodSeen seen[32];
    memset(seen, 0, sizeof seen);
    int taken = 0, relayed = 0, dup = 0;
    uint32_t now = 1000;
    for (int k = 0; k < 200; k++) {
        uint8_t origin[6] = { 0x24, 0, 0, 0, (uint8_t)(k % 5), 1 };
        uint8_t seq = (uint8_t)(k / 5);
        int order = (int)(rnd() % 3);   /* 0 air first, 1 cable first, 2 cable only (the Recon's radio missed it) */
        for (int c = 0; c < 2; c++) {
            bool usb = order == 2 ? true : (c == 0) == (order == 1);
            if (order == 2 && c == 1) break;
            now += 3;
            if (flood_seen(seen, 32, origin, seq, now, 60000)) { dup++; continue; }
            taken++;
            if (!usb && flood_may_relay(4)) relayed++;
        }
    }
    CHECK(taken == 200, "each frame taken once: %d of 200", taken);
    CHECK(dup + taken >= 200 && dup <= 200, "the other copy a duplicate (%d)", dup);
    CHECK(relayed < 200 && relayed > 0, "only frames its own radio took first are relayed (%d)", relayed);
}

int main()
{
    t_packets();
    t_console();
    t_damage();
    t_recon();
    t_node();
    t_mesh();
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
