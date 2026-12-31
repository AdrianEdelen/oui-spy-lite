/* flood_core_test.cpp - the ESP-NOW mesh's flood rules (lib/oui_mesh/src/flood_core.h, as mesh.cpp
 * runs them), and the mesh detect as a relay and the phone's feed:
 *
 *   seen      a frame taken once; copies counted; after the TTL window it is new again; a full table
 *             gives up its oldest; a hit behind a free slot still found; across millis()'s wrap
 *   ttl       ttl 5 reaches four relays and no further; ttl 1 never relayed
 *   delay     weak links go first, strong ones wait, unknown in the middle, jitter under 25 ms
 *   step      wait, stale after 4 s, dropped once two others carried it, else sent
 *   chain     nodes in a line, each hearing only its neighbours: a detection from one end reaches the
 *             far end within the hop limit, each node takes it once, the phone on the mesh detect
 *             gets it once (its feed is what the node takes), and nothing goes round again
 *   crowd     30 nodes all in range of each other: every frame reaches all, each takes it once, and the
 *             managed flood keeps the relays to a handful (no storm)
 *   grid      a 6 x 6 grid, each node hearing its 8 neighbours, frames lost at random: each node takes
 *             each frame once at most, most get every one, relays bounded
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <vector>

#include "../../lib/oui_mesh/src/flood_core.h"

static int g_pass, g_fail;
#define CHECK(c, ...)                                                                                                                      \
    do {                                                                                                                                   \
        if (c) {                                                                                                                           \
            g_pass++;                                                                                                                      \
        } else {                                                                                                                           \
            g_fail++;                                                                                                                      \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                                    \
            printf(__VA_ARGS__);                                                                                                           \
            printf("\n");                                                                                                                  \
        }                                                                                                                                  \
    } while (0)

/* mesh.cpp's numbers */
#define SEEN_N      32
#define SEEN_TTL    60000u
#define TTL0        5
#define RELAY_MAX   4000u
#define RELAY_ENOUGH 2
#define RELAY_SLOTS 12

static uint32_t rng = 88172645u;
static uint32_t rnd() { rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5; return rng; }

static void t_seen()
{
    FloodSeen t[SEEN_N];
    memset(t, 0, sizeof t);
    uint8_t a[6] = { 1, 2, 3, 4, 5, 6 }, b[6] = { 9, 9, 9, 9, 9, 9 };
    CHECK(!flood_seen(t, SEEN_N, a, 7, 1000, SEEN_TTL), "first copy taken");
    CHECK(flood_seen(t, SEEN_N, a, 7, 1010, SEEN_TTL), "second copy dropped");
    CHECK(flood_seen(t, SEEN_N, a, 7, 1020, SEEN_TTL), "third copy dropped");
    CHECK(flood_copies(t, SEEN_N, a, 7) == 2, "two copies counted");
    CHECK(!flood_seen(t, SEEN_N, a, 8, 1030, SEEN_TTL), "another seq is another frame");
    CHECK(!flood_seen(t, SEEN_N, b, 7, 1030, SEEN_TTL), "another origin is another frame");
    CHECK(!flood_seen(t, SEEN_N, a, 7, 1000 + SEEN_TTL, SEEN_TTL), "after the window the seq is new again (it wrapped)");
    /* a hit stored behind a free slot */
    memset(t, 0, sizeof t);
    flood_seen(t, SEEN_N, a, 1, 0, SEEN_TTL);
    flood_seen(t, SEEN_N, b, 1, 0, SEEN_TTL);
    t[0].live = false;   /* the first slot freed */
    CHECK(flood_seen(t, SEEN_N, b, 1, 10, SEEN_TTL), "found behind a free slot");
    /* full: the oldest goes */
    memset(t, 0, sizeof t);
    for (int i = 0; i < SEEN_N; i++) { uint8_t o[6] = { 7, 0, 0, 0, 0, (uint8_t)i }; flood_seen(t, SEEN_N, o, 1, (uint32_t)(100 + i), SEEN_TTL); }
    uint8_t n[6] = { 8, 8, 8, 8, 8, 8 }, first[6] = { 7, 0, 0, 0, 0, 0 }, last[6] = { 7, 0, 0, 0, 0, SEEN_N - 1 };
    CHECK(!flood_seen(t, SEEN_N, n, 1, 200, SEEN_TTL), "a new frame into a full table");
    CHECK(!flood_seen(t, SEEN_N, first, 1, 201, SEEN_TTL), "...the oldest made room");
    CHECK(flood_seen(t, SEEN_N, last, 1, 202, SEEN_TTL), "...the newest kept");
    /* across the wrap of millis() */
    memset(t, 0, sizeof t);
    CHECK(!flood_seen(t, SEEN_N, a, 3, 0xFFFFFF00u, SEEN_TTL), "before the wrap");
    CHECK(flood_seen(t, SEEN_N, a, 3, 0x00000100u, SEEN_TTL), "after the wrap, 512 ms on: still a copy");
}

static void t_rules()
{
    CHECK(flood_may_relay(5) && flood_may_relay(2) && !flood_may_relay(1) && !flood_may_relay(0), "ttl rule");
    int hops = 0;
    for (uint8_t ttl = TTL0; flood_may_relay(ttl); ttl--) hops++;
    CHECK(hops == 4, "ttl 5: four relays (%d)", hops);
    uint32_t weak = flood_relay_delay_ms(-95, 0), strong = flood_relay_delay_ms(-40, 0), mid = flood_relay_delay_ms(0, 0);
    CHECK(weak == 0 && strong == 110 && mid == 50, "delays %u %u %u", weak, strong, mid);
    CHECK(flood_relay_delay_ms(-120, 0) == 0 && flood_relay_delay_ms(-10, 0) == 110, "held to -95..-40");
    bool jitterOk = true;
    for (int i = 0; i < 1000; i++) {
        uint32_t d = flood_relay_delay_ms(-70, rnd());
        if (d < 50 || d > 74) jitterOk = false;
    }
    CHECK(jitterOk, "jitter under 25 ms");
    CHECK(flood_relay_step(0, 100, 0, 50, RELAY_MAX, RELAY_ENOUGH) == FLOOD_WAIT, "wait");
    CHECK(flood_relay_step(0, 100, 0, 100, RELAY_MAX, RELAY_ENOUGH) == FLOOD_SEND, "due: send");
    CHECK(flood_relay_step(0, 100, 1, 100, RELAY_MAX, RELAY_ENOUGH) == FLOOD_SEND, "one other carried it: send");
    CHECK(flood_relay_step(0, 100, 2, 100, RELAY_MAX, RELAY_ENOUGH) == FLOOD_ENOUGH, "two others: drop");
    CHECK(flood_relay_step(0, 100, 0, RELAY_MAX + 1, RELAY_MAX, RELAY_ENOUGH) == FLOOD_STALE, "stale");
    CHECK(flood_relay_step(0xFFFFFFF0u, 0x10u, 0, 0x20u, RELAY_MAX, RELAY_ENOUGH) == FLOOD_SEND, "across the wrap");
}

/* ------------------------------------------------------------------ a mesh on the host */
/* Each node: the duplicate cache, the relays it holds, what it took (its feed: on the mesh detect,
 * the phone's lines). A tick is 1 ms. A frame sent at t is heard by every node in range at t + 4 (the
 * Long Range rate's airtime), unless lost. */
struct Air { int from; uint8_t origin[6]; uint8_t seq, ttl; uint32_t at; int8_t rssi; };
struct Pend { bool used; uint8_t origin[6]; uint8_t seq, ttl; uint32_t at, due; };
struct Node {
    FloodSeen seen[SEEN_N];
    Pend relay[RELAY_SLOTS];
    std::vector<int> took;   /* frame ids taken */
    int tx = 0, relays = 0, suppressed = 0;
};

struct Net {
    int n;
    std::vector<Node> node;
    std::vector<std::vector<int8_t>> link;   /* rssi a -> b, 0 = out of range */
    std::vector<Air> air;
    int lossPct = 0;
    int totalTx = 0;

    void send(int from, const uint8_t origin[6], uint8_t seq, uint8_t ttl, uint32_t now)
    {
        for (int b = 0; b < n; b++) {
            if (b == from || !link[from][b]) continue;
            if ((int)(rnd() % 100) < lossPct) continue;
            Air a;
            a.from = b;   /* the receiver */
            memcpy(a.origin, origin, 6);
            a.seq = seq;
            a.ttl = ttl;
            a.at = now + 4;
            a.rssi = link[from][b];
            air.push_back(a);
        }
        node[from].tx++;
        totalTx++;
    }

    void origin(int at, uint8_t seq, uint32_t now)
    {
        uint8_t o[6] = { 0x24, 0x0A, 0xC4, 0, 0, (uint8_t)at };
        flood_seen(node[at].seen, SEEN_N, o, seq, now, SEEN_TTL);   /* our own: never taken back (mesh.cpp drops self) */
        node[at].took.push_back(seq);
        send(at, o, seq, TTL0, now);
    }

    void tick(uint32_t now)
    {
        std::vector<Air> due, rest;
        for (auto &a : air) (a.at <= now ? due : rest).push_back(a);
        air.swap(rest);
        for (auto &a : due) {
            Node &me = node[a.from];
            if (a.origin[5] == (uint8_t)a.from && a.origin[0] == 0x24) continue;   /* our own, relayed back */
            if (flood_seen(me.seen, SEEN_N, a.origin, a.seq, now, SEEN_TTL)) continue;
            me.took.push_back(a.seq);
            if (!flood_may_relay(a.ttl)) continue;
            for (auto &p : me.relay) {
                if (p.used) continue;
                p.used = true;
                memcpy(p.origin, a.origin, 6);
                p.seq = a.seq;
                p.ttl = a.ttl;
                p.at = now;
                p.due = now + flood_relay_delay_ms(a.rssi, rnd());
                break;
            }
        }
        for (int i = 0; i < n; i++) {
            for (auto &p : node[i].relay) {
                if (!p.used) continue;
                int st = flood_relay_step(p.at, p.due, flood_copies(node[i].seen, SEEN_N, p.origin, p.seq), now, RELAY_MAX, RELAY_ENOUGH);
                if (st == FLOOD_WAIT) continue;
                p.used = false;
                if (st == FLOOD_ENOUGH) { node[i].suppressed++; continue; }
                if (st == FLOOD_STALE) continue;
                node[i].relays++;
                send(i, p.origin, p.seq, (uint8_t)(p.ttl - 1), now);
            }
        }
    }
};

static Net make(int n)
{
    Net net;
    net.n = n;
    net.node.resize((size_t)n);
    for (auto &x : net.node) memset(x.seen, 0, sizeof x.seen);
    for (auto &x : net.node) for (auto &p : x.relay) p.used = false;
    net.link.assign((size_t)n, std::vector<int8_t>((size_t)n, 0));
    return net;
}

static int takenTimes(const Node &x, int seq)
{
    int c = 0;
    for (int s : x.took) c += s == seq;
    return c;
}

static void t_chain()
{
    /* 7 nodes in a line: 0 .. 6. Node 0 makes a detection; ttl 5 carries it 5 hops: nodes 1..5 */
    Net net = make(7);
    for (int i = 0; i + 1 < 7; i++) net.link[i][i + 1] = net.link[i + 1][i] = -80;
    net.origin(0, 1, 0);
    for (uint32_t t = 1; t < 10000; t++) net.tick(t);
    for (int i = 1; i <= 5; i++) CHECK(takenTimes(net.node[(size_t)i], 1) == 1, "chain: node %d took it once (%d)", i, takenTimes(net.node[(size_t)i], 1));
    CHECK(takenTimes(net.node[6], 1) == 0, "chain: node 6, six hops out, past the limit");
    CHECK(net.node[5].relays == 0, "chain: the last hop (ttl 1) relays nothing");
    CHECK(net.totalTx <= 6, "chain: %d sends for 5 hops", net.totalTx);
    /* the mesh detect in the middle (node 3): its phone gets each frame once (its feed is what it takes) */
    for (int k = 2; k < 12; k++) net.origin(k % 2 ? 0 : 6, (uint8_t)k, 20000u + (uint32_t)k * 300u);
    for (uint32_t t = 20000; t < 40000; t++) net.tick(t);
    bool once = true;
    for (int k = 2; k < 12; k++) once = once && takenTimes(net.node[3], k) == 1;
    CHECK(once, "chain: the mesh detect in the middle feeds its phone each frame once, from both ends");
}

static void t_crowd()
{
    Net net = make(30);
    for (int a = 0; a < 30; a++)
        for (int b = 0; b < 30; b++)
            if (a != b) net.link[(size_t)a][(size_t)b] = (int8_t)(-45 - (int)(rnd() % 40));
    for (int k = 0; k < 20; k++) net.origin(k % 30, (uint8_t)(100 + k), (uint32_t)k * 500u);
    for (uint32_t t = 1; t < 20000; t++) net.tick(t);
    bool all = true, once = true;
    for (int i = 0; i < 30; i++)
        for (int k = 0; k < 20; k++) {
            int c = takenTimes(net.node[(size_t)i], 100 + k);
            all = all && c >= 1;
            once = once && c <= 1;
        }
    CHECK(all, "crowd: every node has every frame");
    CHECK(once, "crowd: each node took each frame once");
    /* 20 frames, 30 nodes all in range: a plain flood would send 20 * 30 = 600 */
    CHECK(net.totalTx <= 20 * 6, "crowd: %d sends for 20 frames (a plain flood: 600)", net.totalTx);
    printf("crowd of 30: %d sends for 20 frames\n", net.totalTx);
}

static void t_grid()
{
    const int W = 6, N = W * W;
    Net net = make(N);
    net.lossPct = 20;
    for (int a = 0; a < N; a++)
        for (int b = 0; b < N; b++) {
            int dx = abs(a % W - b % W), dy = abs(a / W - b / W);
            if (a != b && dx <= 1 && dy <= 1) net.link[(size_t)a][(size_t)b] = (int8_t)(dx + dy == 2 ? -88 : -75);
        }
    for (int k = 0; k < 30; k++) net.origin((int)(rnd() % N), (uint8_t)(150 + k), (uint32_t)k * 700u);
    for (uint32_t t = 1; t < 40000; t++) net.tick(t);
    int got = 0, dup = 0;
    for (int i = 0; i < N; i++)
        for (int k = 0; k < 30; k++) {
            int c = takenTimes(net.node[(size_t)i], 150 + k);
            got += c >= 1;
            dup += c > 1;
        }
    CHECK(dup == 0, "grid: none taken twice (%d)", dup);
    CHECK(got >= N * 30 * 85 / 100, "grid, 20%% loss: %d of %d delivered", got, N * 30);
    CHECK(net.totalTx <= 30 * N, "grid: %d sends for 30 frames on 36 nodes", net.totalTx);
    printf("grid 6x6, 20%% loss: %d of %d delivered, %d sends\n", got, N * 30, net.totalTx);
}

/* What scanning costs the mesh, estimated: each frame a node would hear is lost with the share of the
 * air the radio spends elsewhere (a Bluetooth scan's 30 % window; Wi-Fi Remote ID parked on channel 6,
 * the mesh visited 180 ms a second: 82 %). One-shot frames (drone reports, readings: no ack) on a 4 x 4
 * grid of mesh detects, every node scanning. Detections are acked and resent, so they lose time, not
 * reports; this is the drones' and sensors' share. */
static int gridDelivery(int lossPct, int *sends)
{
    const int W = 4, N = W * W;
    Net net = make(N);
    net.lossPct = lossPct;
    for (int a = 0; a < N; a++)
        for (int b = 0; b < N; b++) {
            int dx = abs(a % W - b % W), dy = abs(a / W - b / W);
            if (a != b && dx <= 1 && dy <= 1) net.link[(size_t)a][(size_t)b] = (int8_t)(dx + dy == 2 ? -88 : -75);
        }
    for (int k = 0; k < 40; k++) net.origin((int)(rnd() % N), (uint8_t)(10 + k), (uint32_t)k * 500u);
    for (uint32_t t = 1; t < 30000; t++) net.tick(t);
    int got = 0;
    for (int i = 0; i < N; i++)
        for (int k = 0; k < 40; k++) got += takenTimes(net.node[(size_t)i], 10 + k) >= 1;
    if (sends) *sends = net.totalTx;
    return got * 1000 / (N * 40);   /* per mille */
}

static void t_cost()
{
    int s0, s30, s82;
    int d0 = gridDelivery(0, &s0), d30 = gridDelivery(30, &s30), d82 = gridDelivery(82, &s82);
    printf("one-shot frames on a 4x4 grid: radio free %d.%d %%, BLE Remote ID scan (30 %% of the air) %d.%d %%, "
           "Wi-Fi Remote ID on channel 6 (82 %%) %d.%d %%\n",
           d0 / 10, d0 % 10, d30 / 10, d30 % 10, d82 / 10, d82 % 10);
    CHECK(d0 == 1000, "no loss: all delivered");
    CHECK(d30 >= 900, "a BLE scan's share: still most delivered (%d per mille)", d30);
    CHECK(d82 < d30, "Wi-Fi Remote ID costs more");
}

int main()
{
    t_seen();
    t_rules();
    t_chain();
    t_crowd();
    t_grid();
    t_cost();
    printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
