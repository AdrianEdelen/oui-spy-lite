// chat_pq_test.cpp - boards running chat_pq.c (a DM's post-quantum key: ML-KEM-768 over the X25519
// key, vouched for by each board's ML-KEM identity key) against each other on a simulated mesh: frames
// lost, late, doubled, changed on the way or played back; boards that restart, race, go away, or have
// no ML-KEM (firmware from before); one that has K0 (a quantum computer) standing between two boards.
//
// Each board has an identity seed (its host keeps it in flash: a restart keeps it), and its host has
// the hash of each other board's identity key as that board's KEY said it (kh: 1 known, 0 not heard
// yet, -1 a board from before, whose KEY said none).
// Each board's K0 with another is a random 32 bytes both share (chat.cpp works it out from X25519);
// a "data frame" is a key handed out by chat_pq_send_key and tried by chat_pq_open_keys at the other
// end, as chat.cpp's seal_for and open_in do. Nothing is ever handed out under K0 alone; K0 comes
// out of chat_pq_open_keys last, marked, only so the host can refuse what a board from before sends.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <random>
#include <set>
#include <vector>

#include "chat_core.h"
#include "chat_crypto.h"
#include "chat_pq.h"

static int g_checks, g_fail;
#define CHECK(c, ...)                                                                                                                      \
    do {                                                                                                                                   \
        g_checks++;                                                                                                                        \
        if (!(c)) {                                                                                                                        \
            g_fail++;                                                                                                                      \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);                                                                                    \
            printf(__VA_ARGS__);                                                                                                           \
            printf("\n");                                                                                                                  \
        }                                                                                                                                  \
    } while (0)

static uint32_t g_now = 1000;
static std::mt19937_64 g_rng(20261204);
static double urand() { return std::uniform_real_distribution<double>(0, 1)(g_rng); }
static bool g_verbose = getenv("PQ_VERBOSE") != nullptr;

struct Net;

struct Board {
    Net *net = nullptr;
    int idx = 0;
    uint8_t id[3] = { 0, 0, 0 };
    chat_pq_t *t = nullptr;
    bool pq = true;              // false: a board from before (drops every KEX frame)
    uint8_t seed[MLKEM768_SEED]; // its identity (kept in flash)
    uint8_t kh[32];              // its identity key's hash (its KEY says it)
    std::map<int, int> khMode;   // what its host has of a peer's hash: 1 (default) its own, 0 not yet, -1 a board from before
    std::map<int, std::vector<uint8_t>> khPin;   // a hash pinned for a peer that is not its own (a forged KEY heard first)
    int khAsked = 0;             // its host asked for a KEY (kh 0)
    bool away = false;           // hears nothing, sends nothing
    bool full = false;           // the mesh's queue full: send refuses
    std::set<int> known;         // what its host kept: peers that answered once
    std::set<int> k0missing;     // a board's key not here yet
    std::set<int> k0done;        // K0 worked out (paced: X25519s a pass)
    int xLeft = 2;
    int sent = 0, kexParsedByOld = 0;
    std::vector<std::pair<int, int>> states;   // (peer, state) as changed() said
};

struct Air {
    int from;
    std::vector<uint8_t> b;
    uint32_t at;
};

struct Net {
    std::vector<Board *> boards;
    std::vector<Air> air;
    std::vector<Air> log;        // every frame sent (for playback)
    double loss = 0, dup = 0, flip = 0;
    std::function<bool(const Air &, int to)> drop;
    uint8_t k0[24][24][32];
    int byId(const uint8_t id[3]) const
    {
        for (auto *b : boards)
            if (memcmp(b->id, id, 3) == 0) return b->idx;
        return -1;
    }
};

static int io_k0(void *ctx, const uint8_t peer[3], uint8_t key[32], bool paced)
{
    Board *b = (Board *)ctx;
    int p = b->net->byId(peer);
    if (p < 0 || b->k0missing.count(p)) return 0;
    if (!b->k0done.count(p)) {
        if (paced) {
            if (b->xLeft <= 0) return -1;
            b->xLeft--;
        }
        b->k0done.insert(p);
    }
    int lo = b->idx < p ? b->idx : p, hi = b->idx < p ? p : b->idx;
    memcpy(key, b->net->k0[lo][hi], 32);
    return 1;
}

static int io_kh(void *ctx, const uint8_t peer[3], uint8_t kh[32])
{
    Board *b = (Board *)ctx;
    int p = b->net->byId(peer);
    if (p < 0) return 0;
    int mode = b->khMode.count(p) ? b->khMode[p] : 1;
    if (mode == 0) b->khAsked++;
    if (mode != 1) return mode;
    if (b->khPin.count(p)) memcpy(kh, b->khPin[p].data(), 32);
    else memcpy(kh, b->net->boards[p]->kh, 32);
    return 1;
}

static bool io_send(void *ctx, const uint8_t peer[3], const uint8_t *f, int len)
{
    Board *b = (Board *)ctx;
    if (b->full) return false;
    CHECK(len > 0 && len <= CHAT_PQ_FRAME_MAX, "frame of %d bytes", len);
    CHECK(memcmp(f + 5, peer, 3) == 0, "frame's to is not its peer");
    chat_msg_t m;
    CHECK(!chat_parse(f, len, &m), "a KEX frame read as a message by chat_parse (a board from before would show it)");
    b->sent++;
    if (b->away) return true;   // (gone into the air, heard by nobody)
    Air a{ b->idx, std::vector<uint8_t>(f, f + len), g_now + 3 + (uint32_t)(urand() * 25) };
    b->net->air.push_back(a);
    b->net->log.push_back(a);
    return true;
}

static void io_changed(void *ctx, const uint8_t peer[3], int state, bool capable)
{
    Board *b = (Board *)ctx;
    int p = b->net->byId(peer);
    b->states.push_back({ p, state });
    if (capable) b->known.insert(p);
}

static bool io_known(void *ctx, const uint8_t peer[3])
{
    Board *b = (Board *)ctx;
    return b->known.count(b->net->byId(peer)) > 0;
}

static void io_say(void *ctx, const char *line)
{
    Board *b = (Board *)ctx;
    if (g_verbose) printf("  [%u] %02X%02X%02X %s\n", g_now, b->id[0], b->id[1], b->id[2], line);
}

static void board_init(Board *b)
{
    if (b->t) {
        memset(b->t, 0, sizeof *b->t);
        free(b->t);
    }
    b->t = (chat_pq_t *)calloc(1, sizeof(chat_pq_t));
    chat_pq_io_t io = { b, io_k0, io_kh, io_send, io_changed, io_known, io_say };
    chat_pq_init(b->t, &io, b->id);
    chat_pq_set_identity(b->t, b->seed);
    memcpy(b->kh, chat_pq_identity_hash(b->t), 32);
}

static Net *net_new(int n, bool randomIds = false)
{
    Net *net = new Net();
    chat_random(&net->k0[0][0][0], sizeof net->k0);
    for (int i = 0; i < n; ++i) {
        Board *b = new Board();
        b->net = net;
        b->idx = i;
        chat_random(b->seed, sizeof b->seed);
        if (randomIds) {
            do chat_random(b->id, 3);
            while (net->byId(b->id) >= 0);
        } else {
            b->id[0] = 0x40;
            b->id[1] = 0x10;
            b->id[2] = (uint8_t)(0x20 + i);   // (in index order: the lower index the lower id)
        }
        board_init(b);
        net->boards.push_back(b);
    }
    return net;
}

static void net_free(Net *net)
{
    for (auto *b : net->boards) {
        free(b->t);
        delete b;
    }
    delete net;
}

// A restart: RAM gone (its keys of conversations' own with it), what its host keeps in flash stays.
static void restart(Board *b)
{
    b->k0done.clear();
    board_init(b);
}

static void deliver(Net *net)
{
    std::vector<Air> due, rest;
    for (auto &a : net->air) (a.at <= g_now ? due : rest).push_back(a);
    net->air.swap(rest);
    for (auto &a : due) {
        for (auto *to : net->boards) {
            if (to->idx == a.from || to->away) continue;
            if (urand() < net->loss) continue;
            if (net->drop && net->drop(a, to->idx)) continue;
            int copies = urand() < net->dup ? 2 : 1;   // (a relay's copy as well)
            for (int c = 0; c < copies; ++c) {
                std::vector<uint8_t> f = a.b;
                if (net->flip > 0 && urand() < net->flip) f[(size_t)(urand() * f.size())] ^= (uint8_t)(1u << (int)(urand() * 8));
                if (!to->pq) {   // a board from before: its parser drops the frame
                    chat_msg_t m;
                    if (chat_parse(f.data(), (int)f.size(), &m)) to->kexParsedByOld++;
                    continue;
                }
                chat_pq_in(to->t, net->boards[a.from]->id, f.data(), (int)f.size(), g_now);
            }
        }
    }
}

static void step(Net *net, uint32_t ms = 5)
{
    g_now += ms;
    deliver(net);
    for (auto *b : net->boards) {
        if (!b->pq || b->away) continue;
        b->xLeft = 2;
        chat_pq_service(b->t, g_now);
    }
}

static bool run_until(Net *net, const std::function<bool()> &cond, uint32_t maxMs, uint32_t ms = 5)
{
    uint32_t end = g_now + maxMs;
    while (g_now < end) {
        if (cond()) return true;
        step(net, ms);
    }
    return cond();
}

static const chat_pq_peer_t *peer_of(const Board *a, const Board *b)
{
    for (int i = 0; i < CHAT_PQ_PEERS; ++i)
        if (a->t->peers[i].used && memcmp(a->t->peers[i].id, b->id, 3) == 0) return &a->t->peers[i];
    return nullptr;
}

static bool up(const Board *a, const Board *b)
{
    const chat_pq_peer_t *p = peer_of(a, b);
    return p && p->hasCur;
}

static bool same_key(const Board *a, const Board *b)
{
    const chat_pq_peer_t *pa = peer_of(a, b), *pb = peer_of(b, a);
    return pa && pb && pa->hasCur && pb->hasCur && memcmp(pa->cur, pb->cur, 32) == 0;
}

static int state(const Board *a, const Board *b) { return chat_pq_state(a->t, b->id, g_now); }

static const uint8_t *k0_of(Net *net, const Board *a, const Board *b)
{
    int lo = a->idx < b->idx ? a->idx : b->idx, hi = a->idx < b->idx ? b->idx : a->idx;
    return net->k0[lo][hi];
}

// A data frame from a to b sealed under key: b tries its keys; the kind that opened it (0 none).
static int data_in(Board *b, Board *from, const uint8_t key[32])
{
    uint8_t keys[4][32], kinds[4];
    int n = chat_pq_open_keys(b->t, from->id, g_now, true, keys, kinds);
    if (n < 0) return -1;
    for (int i = 0; i < n; ++i)
        if (memcmp(keys[i], key, 32) == 0) {
            chat_pq_opened(b->t, from->id, kinds[i], g_now);
            return kinds[i];
        }
    chat_pq_unopened(b->t, from->id, g_now);
    return 0;
}

static bool all_zero(const void *p, size_t n)
{
    const uint8_t *b = (const uint8_t *)p;
    for (size_t i = 0; i < n; ++i)
        if (b[i]) return false;
    return true;
}

// Nothing secret left where nothing is going on: free exchange places (their throwaway private keys,
// their secrets) and free identity jobs.
static bool wiped(const Board *b)
{
    for (int i = 0; i < CHAT_PQ_SLOTS; ++i) {
        if (!b->t->kex[i].used && !all_zero(&b->t->kex[i], sizeof b->t->kex[i])) return false;
        if (!b->t->idtx[i].used && !all_zero(&b->t->idtx[i], sizeof b->t->idtx[i])) return false;
    }
    return true;
}

// ------------------------------------------------------------------------------------------------
static void t_derive(void)
{
    uint8_t k0[32], ss[3][32], offer[CHAT_PQ_OFFER_LEN], reply[CHAT_PQ_REPLY_LEN], a[3] = { 1, 2, 3 }, b[3] = { 1, 2, 4 }, khA[32], khB[32],
        x[32], z[32];
    chat_random(k0, 32);
    chat_random(&ss[0][0], sizeof ss);
    chat_random(offer, sizeof offer);
    chat_random(reply, sizeof reply);
    chat_random(khA, 32);
    chat_random(khB, 32);
    chat_pq_derive(x, k0, ss, a, b, 7, offer, reply, khA, khB);
    chat_pq_derive(z, k0, ss, a, b, 7, offer, reply, khA, khB);
    CHECK(memcmp(x, z, 32) == 0, "derive: not the same twice");
    auto differs = [&](const char *what) {
        chat_pq_derive(z, k0, ss, a, b, 7, offer, reply, khA, khB);
        CHECK(memcmp(x, z, 32) != 0, "derive: another %s, the same key", what);
    };
    chat_pq_derive(z, k0, ss, b, a, 7, offer, reply, khA, khB);
    CHECK(memcmp(x, z, 32) != 0, "derive: the roles swapped, the same key");
    chat_pq_derive(z, k0, ss, a, b, 8, offer, reply, khA, khB);
    CHECK(memcmp(x, z, 32) != 0, "derive: another exchange id, the same key");
    chat_pq_derive(z, k0, ss, a, b, 7, offer, reply, khB, khA);
    CHECK(memcmp(x, z, 32) != 0, "derive: the identity hashes swapped, the same key");
    k0[0] ^= 1, differs("K0"), k0[0] ^= 1;
    for (int i = 0; i < 3; ++i) ss[i][31] ^= 1, differs(i == 0 ? "ss_e" : i == 1 ? "ss_r" : "ss_i"), ss[i][31] ^= 1;
    offer[0] ^= 1, differs("offer (its public key)"), offer[0] ^= 1;
    offer[CHAT_PQ_OFFER_LEN - 1] ^= 1, differs("offer (its ciphertext)"), offer[CHAT_PQ_OFFER_LEN - 1] ^= 1;
    reply[100] ^= 1, differs("reply (ss_e's ciphertext)"), reply[100] ^= 1;
    reply[CHAT_PQ_REPLY_LEN - 1] ^= 1, differs("reply (ss_i's ciphertext)"), reply[CHAT_PQ_REPLY_LEN - 1] ^= 1;
    khA[5] ^= 1, differs("initiator's identity hash"), khA[5] ^= 1;
    khB[5] ^= 1, differs("other's identity hash"), khB[5] ^= 1;
    chat_pq_derive(z, k0, ss, a, b, 7, offer, reply, khA, khB);
    CHECK(memcmp(x, z, 32) == 0, "derive: not the same after the changes undone");
    CHECK(CHAT_PQ_FRAME_MAX <= 208, "a KEX frame (%d) longer than CHAT_BODY_MAX", CHAT_PQ_FRAME_MAX);
    CHECK(CHAT_PQ_OFFER_N == 13 && CHAT_PQ_REPLY_N == 13 && CHAT_PQ_ID_N == 7 && CHAT_PQ_HEAD == 17, "piece counts");
    // the frames a board makes: a piece too long or of a kind not one is none
    uint8_t f[CHAT_PQ_FRAME_MAX];
    CHECK(chat_pq_frame(f, a, b, k0, 1, CHAT_PQ_OFFER, 0, CHAT_PQ_OFFER_N, offer, CHAT_PQ_PIECE) == CHAT_PQ_FRAME_MAX, "frame: an offer's piece");
    CHECK(chat_pq_frame(f, a, b, k0, 1, CHAT_PQ_OFFER, 12, CHAT_PQ_OFFER_N, offer, CHAT_PQ_OFFER_LEN - 12 * CHAT_PQ_PIECE) > 0, "frame: the last piece");
    CHECK(chat_pq_frame(f, a, b, k0, 1, CHAT_PQ_OFFER, 12, CHAT_PQ_OFFER_N, offer, CHAT_PQ_PIECE) == 0, "frame: the last piece too long");
    CHECK(chat_pq_frame(f, a, b, k0, 1, CHAT_PQ_ID, 6, CHAT_PQ_ID_N, offer, MLKEM768_EK - 6 * CHAT_PQ_PIECE) > 0, "frame: an identity's last piece");
    CHECK(chat_pq_frame(f, a, b, k0, 1, CHAT_PQ_CONFIRM, 0, 1, offer, 4) == 0, "frame: a confirm made with K0's key");
    CHECK(chat_pq_frame(f, a, b, k0, 1, 9, 0, 1, offer, 4) == 0, "frame: a kind that is none");
}

// Two boards with ML-KEM: one key, the same at both ends, in about a second; nothing secret left over.
static void t_basic(void)
{
    Net *net = net_new(2);
    Board *a = net->boards[0], *b = net->boards[1];
    uint8_t key[32], k2[32];
    CHECK(chat_pq_send_key(a->t, b->id, g_now, key) == 0, "basic: a key before any exchange");
    CHECK(state(a, b) == CHAT_PQ_MAKING, "basic: not making (%d)", state(a, b));
    uint32_t t0 = g_now;
    bool ok = run_until(net, [&] { return same_key(a, b); }, 5000);
    CHECK(ok, "basic: no key in 5 s");
    printf("basic: key in %u ms, %d + %d frames\n", g_now - t0, a->sent, b->sent);
    CHECK(g_now - t0 < 1500, "basic: %u ms", g_now - t0);
    CHECK(chat_pq_send_key(a->t, b->id, g_now, key) == CHAT_PQ_UP, "basic: a's send key");
    CHECK(chat_pq_send_key(b->t, a->id, g_now, k2) == CHAT_PQ_UP && memcmp(key, k2, 32) == 0, "basic: b's send key");
    CHECK(memcmp(key, k0_of(net, a, b), 32) != 0, "basic: the key is K0");
    CHECK(data_in(b, a, key) == CHAT_PQ_K_CUR && data_in(a, b, key) == CHAT_PQ_K_CUR, "basic: data under the key");
    CHECK(data_in(b, a, k0_of(net, a, b)) == CHAT_PQ_K_ZERO, "basic: K0 not handed out last, marked (the host refuses it)");
    CHECK(!chat_pq_busy(b->t), "basic: a frame under K0 began an exchange");
    run_until(net, [] { return false; }, 2000);
    printf("basic: %d + %d frames in all\n", a->sent, b->sent);
    // (the first exchange after a start: a asks for b's identity key, its own with the ask, and b answers)
    CHECK(a->sent <= 2 * CHAT_PQ_ID_N + 2 * CHAT_PQ_OFFER_N + CHAT_PQ_CONFIRMS && b->sent <= 2 * CHAT_PQ_ID_N + 2 * CHAT_PQ_REPLY_N,
          "basic: frames %d %d", a->sent, b->sent);
    CHECK(a->t->idsIn == 1 && b->t->idsIn == 1 && chat_pq_has_identity(a->t, b->id) && chat_pq_has_identity(b->t, a->id),
          "basic: identity keys not taken (%u %u)", a->t->idsIn, b->t->idsIn);
    // the next exchange: no identity keys (both have them), only the offer and the reply
    int sa = a->sent, sb = b->sent;
    g_now += CHAT_PQ_REKEY_MS + 10;   // (its time kept as now | 1: a millisecond past it)
    chat_pq_send_key(a->t, b->id, g_now, key);
    t0 = g_now;
    CHECK(run_until(net, [&] { return same_key(a, b) && peer_of(a, b)->curAt > t0; }, 5000), "basic: no second key");
    printf("basic: second key in %u ms\n", g_now - t0);
    run_until(net, [] { return false; }, 2000);
    CHECK(a->sent - sa <= 2 * CHAT_PQ_OFFER_N + CHAT_PQ_CONFIRMS && b->sent - sb <= 2 * CHAT_PQ_REPLY_N, "basic: second: frames %d %d",
          a->sent - sa, b->sent - sb);
    CHECK(a->t->idsIn == 1 && b->t->idsIn == 1, "basic: identity keys taken again");
    CHECK(!chat_pq_busy(a->t) && !chat_pq_busy(b->t), "basic: still busy");
    CHECK(wiped(a) && wiped(b), "basic: an exchange's secrets left in RAM");
    CHECK(a->known.count(1) && b->known.count(0), "basic: capable not said to the host");
    CHECK(a->t->made == 2 && b->t->made == 2 && b->t->answered == 2, "basic: counts %u %u %u", a->t->made, b->t->made, b->t->answered);
    net_free(net);
}

// Loss, copies, changed frames: still one key, the same at both ends.
static void t_loss(double loss, int trials, double want)
{
    int ok = 0, frames = 0;
    std::vector<uint32_t> ms;
    for (int i = 0; i < trials; ++i) {
        Net *net = net_new(2, true);
        net->loss = loss;
        net->dup = 0.1;
        net->flip = 0.05;
        Board *a = net->boards[0], *b = net->boards[1];
        uint8_t key[32];
        uint32_t t0 = g_now;
        chat_pq_send_key(a->t, b->id, g_now, key);
        bool done = run_until(net, [&] { return up(a, b); }, CHAT_PQ_ROUNDS * CHAT_PQ_ROUND_MS + 1500);
        if (done) {
            ms.push_back(g_now - t0);
            chat_pq_send_key(a->t, b->id, g_now, key);
            int k = data_in(b, a, key);   // (a's first frame under it: b has it, confirmed or not)
            CHECK(k == CHAT_PQ_K_CUR || k == CHAT_PQ_K_PEND, "loss %.2f: b could not open a's first frame (%d)", loss, k);
            CHECK(same_key(a, b), "loss %.2f: the two keys differ", loss);
            ok++;
        }
        frames += a->sent + b->sent;
        net_free(net);
    }
    std::sort(ms.begin(), ms.end());
    double rate = (double)ok / trials;
    printf("loss %.2f: %d of %d made, median %u ms, worst %u ms, %.1f frames each\n", loss, ok, trials, ms.empty() ? 0 : ms[ms.size() / 2],
           ms.empty() ? 0 : ms.back(), (double)frames / trials);
    CHECK(rate >= want, "loss %.2f: %.3f made (want %.2f)", loss, rate, want);
}

// Both begin at once: one exchange stands, one key.
static void t_race(void)
{
    for (int r = 0; r < 20; ++r) {
        Net *net = net_new(2, true);
        Board *a = net->boards[0], *b = net->boards[1];
        a->known.insert(1);
        b->known.insert(0);
        uint8_t key[32];
        chat_pq_send_key(a->t, b->id, g_now, key);
        chat_pq_send_key(b->t, a->id, g_now, key);
        bool ok = run_until(net, [&] { return same_key(a, b); }, 6000);
        CHECK(ok, "race: no key");
        run_until(net, [] { return false; }, 3000);
        CHECK(same_key(a, b), "race: keys differ after");
        CHECK(a->t->made + b->t->made == 2, "race: %u keys made", a->t->made + b->t->made);
        const Board *lo = memcmp(a->id, b->id, 3) < 0 ? a : b, *hi = lo == a ? b : a;
        CHECK(peer_of(lo, hi)->curInit && !peer_of(hi, lo)->curInit, "race: the higher id's exchange stood");
        net_free(net);
    }
}

// A board from before: nothing ever goes to it. A message for it waits and its exchanges have no
// answer (two tries in the 45 s it waits, at most); it is never asked behind the scenes; what it
// sends under K0 alone begins nothing. Updated (it restarts), it is asked again and answers.
static void t_old_board(void)
{
    Net *net = net_new(2);
    Board *a = net->boards[0], *b = net->boards[1];
    b->pq = false;
    uint8_t key[32];
    int given = 0;
    for (int s = 0; s < 45; ++s) {   // a message waiting 45 s, tried every second
        if (chat_pq_send_key(a->t, b->id, g_now, key)) given++;
        run_until(net, [] { return false; }, 1000, 20);
    }
    CHECK(given == 0, "old: a key handed out %d times for a board with no ML-KEM", given);
    CHECK(state(a, b) == CHAT_PQ_SILENT, "old: not silent (%d)", state(a, b));
    CHECK(b->kexParsedByOld == 0, "old: the old board read %d KEX frames as messages", b->kexParsedByOld);
    printf("old board: %d frames, %u exchanges, while a message waited 45 s\n", a->sent, a->t->failed);
    CHECK(a->t->failed <= 2 && a->sent <= 2 * CHAT_PQ_ROUNDS_SILENT * 2 * CHAT_PQ_OFFER_N, "old: %u exchanges, %d frames", a->t->failed,
          a->sent);
    // nothing behind the scenes while it is around (heard every 3 s, as the host says): not ahead of
    // time, not for what it sends under K0 alone
    int sent = a->sent;
    for (int i = 0; i < 1200; ++i) {
        CHECK(!chat_pq_prekey(a->t, b->id, g_now), "old: asked ahead of time after it did not answer");
        if (i % 20 == 0) CHECK(data_in(a, b, k0_of(net, a, b)) == CHAT_PQ_K_ZERO, "old: its K0 frame not handed out marked");
        run_until(net, [] { return false; }, 3000, 100);
    }
    CHECK(a->sent == sent, "old: %d frames behind the scenes in an hour", a->sent - sent);
    CHECK(!a->known.count(1), "old: kept as capable");
    // away a while (not heard) and back: asked once more (it may have been away, not from before)
    run_until(net, [] { return false; }, CHAT_PQ_GONE_MS + 5000, 100);
    CHECK(state(a, b) == CHAT_PQ_SILENT, "old: away: still silent (%d)", state(a, b));
    if (memcmp(a->id, b->id, 3) > 0) {   /* (the higher id waits for the lower's offer first) */
        CHECK(!chat_pq_prekey(a->t, b->id, g_now), "old: back: the higher id asked before its wait");
        run_until(net, [] { return false; }, CHAT_PQ_DEFER_MS + 100, 100);
    }
    CHECK(chat_pq_prekey(a->t, b->id, g_now), "old: back after a while: not asked again");
    run_until(net, [] { return false; }, 15000, 100);
    CHECK(state(a, b) == CHAT_PQ_SILENT, "old: back: no answer, silent again (%d)", state(a, b));
    sent = a->sent;
    for (int i = 0; i < 100; ++i) {
        CHECK(!chat_pq_prekey(a->t, b->id, g_now), "old: asked again while around after its second silence");
        run_until(net, [] { return false; }, 3000, 100);
    }
    CHECK(a->sent == sent, "old: %d frames after the second silence", a->sent - sent);
    // updated: it restarts (its frames say so), is asked again at once, answers
    b->pq = true;
    restart(b);
    chat_pq_restarted(a->t, b->id, g_now);
    CHECK(state(a, b) == CHAT_PQ_NONE, "old: still silent after it restarted (%d)", state(a, b));
    CHECK(chat_pq_prekey(a->t, b->id, g_now), "old: updated: not asked again ahead of time");
    CHECK(run_until(net, [&] { return same_key(a, b); }, 3000), "old: updated: no key");
    CHECK(state(a, b) == CHAT_PQ_UP && a->known.count(1), "old: updated: not up, or not kept as capable (%d)", state(a, b));
    CHECK(chat_pq_send_key(a->t, b->id, g_now, key) == CHAT_PQ_UP && memcmp(key, k0_of(net, a, b), 32) != 0, "old: updated: K0 handed out");
    net_free(net);
}

// One known to have ML-KEM, away: never K0; exchanges given up and tried again further and further apart.
static void t_away(void)
{
    Net *net = net_new(2);
    Board *a = net->boards[0], *b = net->boards[1];
    a->known.insert(1);
    b->away = true;
    uint8_t key[32];
    int given = 0;
    for (int s = 0; s < 120; ++s) {   // a message waiting, tried every second for two minutes
        if (chat_pq_send_key(a->t, b->id, g_now, key)) given++;
        run_until(net, [] { return false; }, 1000, 10);
    }
    CHECK(given == 0, "away: a key handed out %d times with no exchange", given);
    printf("away: %u exchanges in two minutes of waiting (%d frames)\n", a->t->failed, a->sent);
    CHECK(a->t->failed >= 3 && a->t->failed <= 5, "away: %u exchanges", a->t->failed);
    // behind the scenes (frames it sent that do not open): further and further apart
    uint32_t f0 = a->t->failed;
    for (int s = 0; s < 30 * 60; ++s) {
        chat_pq_unopened(a->t, b->id, g_now);
        run_until(net, [] { return false; }, 1000, 50);
    }
    printf("away: %u more in half an hour behind the scenes\n", a->t->failed - f0);
    CHECK(a->t->failed - f0 <= 10, "away: %u exchanges in half an hour", a->t->failed - f0);
    // back: a message gets its key
    b->away = false;
    b->known.insert(0);
    run_until(net, [] { return false; }, CHAT_PQ_AGAIN_MS, 50);
    chat_pq_send_key(a->t, b->id, g_now, key);
    CHECK(run_until(net, [&] { return same_key(a, b); }, 5000), "away: no key once back");
    net_free(net);
}

// A board restarts: the other's frames under the key it lost bring a new one; never K0 meanwhile.
static void t_restart(void)
{
    Net *net = net_new(2, true);
    Board *a = net->boards[0], *b = net->boards[1];
    uint8_t key[32], old[32];
    chat_pq_send_key(a->t, b->id, g_now, key);
    CHECK(run_until(net, [&] { return same_key(a, b); }, 5000), "restart: no first key");
    run_until(net, [] { return false; }, 1000);
    chat_pq_send_key(a->t, b->id, g_now, old);
    restart(b);
    CHECK(chat_pq_send_key(b->t, a->id, g_now, key) == 0, "restart: a key at once after a restart");
    run_until(net, [&] { return same_key(a, b); }, 5000);   // (its own message's exchange)
    CHECK(same_key(a, b), "restart: no key after b's own message");
    // and the other way: a's frame under a key b lost starts it
    run_until(net, [] { return false; }, 2000);
    chat_pq_send_key(a->t, b->id, g_now, old);
    restart(b);
    CHECK(data_in(b, a, old) == 0, "restart: a key it lost opened");
    CHECK(state(b, a) == CHAT_PQ_MAKING, "restart: no exchange begun (%d)", state(b, a));
    CHECK(run_until(net, [&] { return same_key(a, b); }, 5000), "restart: no new key");
    chat_pq_send_key(a->t, b->id, g_now, key);
    CHECK(memcmp(key, old, 32) != 0, "restart: the same key again");
    CHECK(data_in(b, a, key) == CHAT_PQ_K_CUR, "restart: the new key does not open");
    CHECK(data_in(a, b, old) == CHAT_PQ_K_PREV, "restart: the key before not kept a while at a");
    run_until(net, [] { return false; }, CHAT_PQ_PREV_MS + 1000, 50);
    CHECK(data_in(a, b, old) == 0, "restart: the key before still opens after CHAT_PQ_PREV_MS");
    net_free(net);
}

// Keys made new after their time and after their uses, the old one used until then.
static void t_rekey(void)
{
    Net *net = net_new(2, true);
    Board *a = net->boards[0], *b = net->boards[1];
    uint8_t key[32], k1[32], k2[32];
    chat_pq_send_key(a->t, b->id, g_now, key);
    CHECK(run_until(net, [&] { return same_key(a, b); }, 5000), "rekey: no first key");
    chat_pq_send_key(a->t, b->id, g_now, k1);
    g_now += CHAT_PQ_REKEY_MS + 10;   // (its time kept as now | 1: a millisecond past it)
    CHECK(chat_pq_send_key(a->t, b->id, g_now, key) == CHAT_PQ_UP && memcmp(key, k1, 32) == 0, "rekey: not the old key meanwhile");
    CHECK(run_until(net, [&] { return same_key(a, b) && memcmp(peer_of(a, b)->cur, k1, 32) != 0; }, 5000), "rekey (time): none");
    chat_pq_send_key(b->t, a->id, g_now, k2);
    CHECK(memcmp(k1, k2, 32) != 0, "rekey: the same key");
    CHECK(data_in(b, a, k1) == CHAT_PQ_K_PREV, "rekey: what was on its way under the key before not opened");
    for (int i = 0; i < CHAT_PQ_REKEY_USES + 1; ++i) chat_pq_send_key(b->t, a->id, g_now, key);
    CHECK(run_until(net, [&] { return same_key(a, b) && memcmp(peer_of(a, b)->cur, k2, 32) != 0; }, 5000), "rekey (uses): none");
    CHECK(a->t->made == 3 && b->t->made == 3, "rekey: %u %u made", a->t->made, b->t->made);
    run_until(net, [] { return false; }, 2000);
    CHECK(wiped(a) && wiped(b), "rekey: secrets left");
    net_free(net);
}

// A unit left running: 24.8 days after a key was made new (where a signed difference reads a time
// long gone as ahead again), the key before opens nothing, and the key in use that long is old (made
// new at its next use), with nothing happening between.
static void t_long_uptime(void)
{
    Net *net = net_new(2, true);
    Board *a = net->boards[0], *b = net->boards[1];
    uint8_t key[32], k1[32], k2[32];
    chat_pq_send_key(a->t, b->id, g_now, key);
    CHECK(run_until(net, [&] { return same_key(a, b); }, 5000), "long: no first key");
    chat_pq_send_key(a->t, b->id, g_now, k1);
    g_now += CHAT_PQ_REKEY_MS + 10;
    chat_pq_send_key(a->t, b->id, g_now, key);
    CHECK(run_until(net, [&] { return same_key(a, b) && memcmp(peer_of(a, b)->cur, k1, 32) != 0; }, 5000), "long: no new key");
    CHECK(data_in(b, a, k1) == CHAT_PQ_K_PREV, "long: the key before not kept a while");
    g_now += 0x80000000u + CHAT_PQ_PREV_MS + 5000u;
    CHECK(data_in(b, a, k1) != CHAT_PQ_K_PREV, "long: the key before opens again 24.8 days on");
    chat_pq_send_key(a->t, b->id, g_now, k2);
    CHECK(run_until(net, [&] { return same_key(a, b) && memcmp(peer_of(a, b)->cur, k2, 32) != 0; }, 5000),
          "long: a key in use 24.8 days not made new");
    net_free(net);
}

// Every confirm lost: the reply's rounds bring it again; with none at all, the first frame under the
// key confirms it.
static void t_confirm_lost(void)
{
    for (int pass = 0; pass < 2; ++pass) {
        Net *net = net_new(2, true);
        Board *a = net->boards[0], *b = net->boards[1];
        uint32_t until = pass == 0 ? g_now + 1500 : 0xFFFFFFFF;
        net->drop = [&](const Air &f, int) { return f.b[14] == CHAT_PQ_CONFIRM && g_now < until; };
        uint8_t key[32];
        chat_pq_send_key(a->t, b->id, g_now, key);
        CHECK(run_until(net, [&] { return up(a, b); }, 5000), "confirm: a has no key");
        bool bUp = run_until(net, [&] { return up(b, a); }, CHAT_PQ_ROUNDS * CHAT_PQ_ROUND_MS + 1000);
        if (pass == 0) {
            CHECK(bUp && same_key(a, b), "confirm: the confirm again did not come (b up %d)", bUp);
        } else {
            CHECK(!bUp, "confirm: b took the key with no confirm");
            chat_pq_send_key(a->t, b->id, g_now, key);
            CHECK(data_in(b, a, key) == CHAT_PQ_K_PEND && same_key(a, b), "confirm: a's frame did not confirm it");
        }
        net_free(net);
    }
}

// Changed on the way, from someone else, played back: nothing taken.
static void t_forged(void)
{
    Net *net = net_new(3, true);
    Board *a = net->boards[0], *b = net->boards[1], *c = net->boards[2];
    uint8_t key[32], cur[32];
    chat_pq_send_key(a->t, b->id, g_now, key);
    CHECK(run_until(net, [&] { return same_key(a, b); }, 5000), "forged: no key");
    run_until(net, [] { return false; }, 2000);
    std::vector<Air> rec = net->log;
    memcpy(cur, peer_of(b, a)->cur, 32);
    uint32_t made = a->t->made + b->t->made;
    // every byte of every frame changed: nothing taken
    for (auto &f : rec) {
        Board *to = f.from == 0 ? b : a;
        for (size_t i = 0; i < f.b.size(); ++i) {
            std::vector<uint8_t> x = f.b;
            x[i] ^= 0x01;
            chat_pq_in(to->t, net->boards[f.from]->id, x.data(), (int)x.size(), g_now);
        }
    }
    // the frames from c's id (it has no K0 of a and b's), and from a to c taken as b's
    for (auto &f : rec) {
        chat_pq_in(f.from == 0 ? b->t : a->t, c->id, f.b.data(), (int)f.b.size(), g_now);
        chat_pq_in(c->t, net->boards[f.from]->id, f.b.data(), (int)f.b.size(), g_now);
    }
    for (int i = 0; i < 400; ++i) step(net);
    CHECK(memcmp(peer_of(b, a)->cur, cur, 32) == 0 && same_key(a, b), "forged: the key changed");
    CHECK(a->t->made + b->t->made == made && c->t->made == 0, "forged: a key made from forged frames");
    CHECK(peer_of(c, a) == nullptr || !peer_of(c, a)->hasPend, "forged: c answered frames not its");
    // played back after a new key: the old offer is not answered again
    g_now += CHAT_PQ_REKEY_MS + 10;   // (its time kept as now | 1: a millisecond past it)
    chat_pq_send_key(a->t, b->id, g_now, key);
    CHECK(run_until(net, [&] { return same_key(a, b) && memcmp(peer_of(b, a)->cur, cur, 32) != 0; }, 5000), "forged: no new key");
    run_until(net, [] { return false; }, 3000);
    uint32_t answered = b->t->answered;
    memcpy(cur, peer_of(b, a)->cur, 32);
    int bSent = b->sent;
    for (auto &f : rec)
        if (f.from == 0) chat_pq_in(b->t, a->id, f.b.data(), (int)f.b.size(), g_now);
    for (int i = 0; i < 2000; ++i) step(net);
    CHECK(b->t->answered == answered && b->sent == bSent, "forged: an old offer played back answered (%d frames)", b->sent - bSent);
    CHECK(memcmp(peer_of(b, a)->cur, cur, 32) == 0 && same_key(a, b), "forged: the key changed by a playback");
    net_free(net);
}

// Seven boards, every pair at once (each with as many exchanges as it has places), on a lossy mesh.
static void t_many(void)
{
    const int N = 7;
    Net *net = net_new(N, true);
    net->loss = 0.1;
    net->dup = 0.1;
    uint8_t key[32];
    auto all = [&] {
        for (int i = 0; i < N; ++i)
            for (int j = i + 1; j < N; ++j)
                if (!same_key(net->boards[i], net->boards[j])) return false;
        return true;
    };
    uint32_t t0 = g_now;
    bool ok = false;
    while (!ok && g_now - t0 < 60000) {   // messages waiting both ways: send_key again every half second
        for (int i = 0; i < N; ++i)
            for (int j = 0; j < N; ++j)
                if (i != j && !up(net->boards[i], net->boards[j])) chat_pq_send_key(net->boards[i]->t, net->boards[j]->id, g_now, key);
        ok = run_until(net, all, 500);
    }
    int frames = 0;
    for (auto *b : net->boards) frames += b->sent;
    printf("many: %d boards, %d pairs keyed in %u ms, %d frames\n", N, N * (N - 1) / 2, g_now - t0, frames);
    CHECK(ok, "many: not every pair keyed in a minute");
    net_free(net);
}

// One board, ten at once: places run out, the rest wait their turn.
static void t_slots(void)
{
    const int N = 11;
    Net *net = net_new(N, true);
    Board *x = net->boards[0];
    uint8_t key[32];
    uint32_t t0 = g_now;
    bool ok = false;
    while (!ok && g_now - t0 < 30000) {
        for (int j = 1; j < N; ++j)
            if (!up(x, net->boards[j])) chat_pq_send_key(x->t, net->boards[j]->id, g_now, key);
        ok = run_until(net, [&] {
            for (int j = 1; j < N; ++j)
                if (!same_key(x, net->boards[j])) return false;
            return true;
        }, 200);
    }
    printf("slots: %d keys in %u ms (%d places)\n", N - 1, g_now - t0, CHAT_PQ_SLOTS);
    CHECK(ok, "slots: not all keyed");
    net_free(net);
}

// Keys ahead of time: of two boards that both want one, the lower id begins and the other answers
// (one exchange, not two); one the lower id does not want is begun by the higher after
// CHAT_PQ_DEFER_MS; one known to have ML-KEM but away is asked further and further apart, and at
// once when it is back; one that never answered is asked once.
static void t_prekey(void)
{
    {
        Net *net = net_new(2);
        Board *a = net->boards[0], *b = net->boards[1];   // (a's id the lower)
        uint32_t t0 = g_now;
        auto both = [&] {
            chat_pq_prekey(a->t, b->id, g_now);
            chat_pq_prekey(b->t, a->id, g_now);
        };
        CHECK(run_until(net, [&] { both(); return same_key(a, b); }, 5000), "prekey: no key");
        printf("prekey: key in %u ms ahead of time\n", g_now - t0);
        CHECK(g_now - t0 < 1500, "prekey: %u ms (the lower id did not begin at once)", g_now - t0);
        run_until(net, [&] { both(); return false; }, 3000);
        CHECK(same_key(a, b) && peer_of(a, b)->curInit && a->t->made == 1 && b->t->made == 1 && b->t->answered == 1,
              "prekey: not one exchange, the lower id's");
        CHECK(!chat_pq_busy(a->t) && !chat_pq_busy(b->t), "prekey: busy with a key there");
        net_free(net);
    }
    {
        Net *net = net_new(2);
        Board *a = net->boards[0], *b = net->boards[1];
        uint32_t t0 = g_now;
        CHECK(run_until(net, [&] { chat_pq_prekey(b->t, a->id, g_now); return same_key(a, b); }, CHAT_PQ_DEFER_MS + 5000),
              "prekey: the higher id never began");
        CHECK(g_now - t0 >= CHAT_PQ_DEFER_MS, "prekey: the higher id did not wait (%u ms)", g_now - t0);
        net_free(net);
    }
    {
        Net *net = net_new(2);
        Board *a = net->boards[0], *b = net->boards[1];
        a->known.insert(1);
        b->away = true;
        int begun = 0;
        for (int s = 0; s < 30 * 60; ++s) {   // heard (the host asks) for half an hour, never answering
            if (chat_pq_prekey(a->t, b->id, g_now)) begun++;
            run_until(net, [] { return false; }, 1000, 50);
        }
        printf("prekey: %d exchanges in half an hour with one that does not answer (%d frames)\n", begun, a->sent);
        CHECK(begun >= 3 && begun <= 10, "prekey: %d exchanges in half an hour", begun);
        // not heard for a while (the host does not ask), then back: at once
        run_until(net, [] { return false; }, CHAT_PQ_GONE_MS + 1000, 50);
        b->away = false;
        b->known.insert(0);
        uint32_t t0 = g_now;
        CHECK(run_until(net, [&] { chat_pq_prekey(a->t, b->id, g_now); return same_key(a, b); }, 5000), "prekey: no key once back");
        CHECK(g_now - t0 < 1500, "prekey: back, the key took %u ms", g_now - t0);
        net_free(net);
    }
    {
        Net *net = net_new(2);
        Board *a = net->boards[0], *b = net->boards[1];
        b->pq = false;
        int begun = 0;
        for (int s = 0; s < 10 * 60; ++s) {
            if (chat_pq_prekey(a->t, b->id, g_now)) begun++;
            run_until(net, [] { return false; }, 1000, 50);
        }
        CHECK(begun == 1 && state(a, b) == CHAT_PQ_SILENT, "prekey: a board that never answered asked %d times (state %d)", begun,
              state(a, b));
        net_free(net);
    }
}

// A board restarts and the other hears it (its mesh frames say so): the keys it lost go at once and
// nothing is sealed under them; an offer on its way to it is still answered; a reply on its way
// from it is dropped (its throwaway key went with it).
static void t_restarted(void)
{
    Net *net = net_new(2);
    Board *a = net->boards[0], *b = net->boards[1];
    uint8_t key[32];
    chat_pq_send_key(a->t, b->id, g_now, key);
    CHECK(run_until(net, [&] { return same_key(a, b); }, 5000), "restarted: no first key");
    run_until(net, [] { return false; }, 1000);
    restart(b);
    chat_pq_restarted(a->t, b->id, g_now);
    CHECK(!up(a, b) && state(a, b) == CHAT_PQ_NONE, "restarted: a kept the key b lost (%d)", state(a, b));
    CHECK(chat_pq_send_key(a->t, b->id, g_now, key) == 0, "restarted: a key handed out that b lost");
    CHECK(run_until(net, [&] { return same_key(a, b); }, 3000), "restarted: no new key");
    // b restarts while a's offer (a key made new) is on its way: b answers its next round
    g_now += CHAT_PQ_REKEY_MS + 10;   // (its time kept as now | 1: a millisecond past it)
    chat_pq_send_key(a->t, b->id, g_now, key);
    step(net, 100);
    restart(b);
    chat_pq_restarted(a->t, b->id, g_now);
    CHECK(state(a, b) == CHAT_PQ_MAKING, "restarted: a's offer dropped (%d)", state(a, b));
    CHECK(run_until(net, [&] { return same_key(a, b); }, 6000), "restarted: the offer on its way not answered");
    // b restarts while a answers b's offer: a's reply goes, b's next offer is answered
    g_now += CHAT_PQ_REKEY_MS + 10;   // (its time kept as now | 1: a millisecond past it)
    chat_pq_send_key(b->t, a->id, g_now, key);
    CHECK(run_until(net, [&] { const chat_pq_peer_t *p = peer_of(a, b); return p && p->hasPend; }, 3000), "restarted: a did not answer");
    restart(b);
    chat_pq_restarted(a->t, b->id, g_now);
    const chat_pq_peer_t *p = peer_of(a, b);
    CHECK(!p->hasPend && !p->hasCur && !chat_pq_busy(a->t), "restarted: a kept its reply or its key");
    CHECK(chat_pq_send_key(b->t, a->id, g_now, key) == 0, "restarted: b had a key");
    CHECK(run_until(net, [&] { return same_key(a, b); }, 6000), "restarted: no key after");
    run_until(net, [] { return false; }, 3000);
    CHECK(wiped(a) && wiped(b), "restarted: secrets left");
    net_free(net);
}

// Odds and ends: a board's key not here yet, K0 not worked out yet (paced), the mesh's queue full,
// a peer not known, forgotten.
static void t_misc(void)
{
    Net *net = net_new(2, true);
    Board *a = net->boards[0], *b = net->boards[1];
    uint8_t key[32];
    a->k0missing.insert(1);
    CHECK(chat_pq_send_key(a->t, b->id, g_now, key) == 0 && state(a, b) == CHAT_PQ_NONE, "misc: an exchange with no K0");
    CHECK(!chat_pq_prekey(a->t, b->id, g_now) && !chat_pq_busy(a->t), "misc: ahead of time with no K0");
    a->k0missing.clear();
    b->k0done.clear();   // (b's X25519 not worked out yet: its first pieces wait their next round)
    a->full = true;
    chat_pq_send_key(a->t, b->id, g_now, key);
    run_until(net, [] { return false; }, 300);
    CHECK(a->sent == 0, "misc: sent into a full queue");
    a->full = false;
    CHECK(run_until(net, [&] { return same_key(a, b); }, 5000), "misc: no key after the queue emptied");
    CHECK(a->known.count(1), "misc: an unknown board that answered not kept as capable");
    chat_pq_forget(a->t, b->id);
    a->known.erase(1);
    CHECK(state(a, b) == CHAT_PQ_NONE && !chat_pq_capable(a->t, b->id), "misc: forget kept something");
    CHECK(chat_pq_send_key(a->t, b->id, g_now, key) == 0 && state(a, b) == CHAT_PQ_MAKING, "misc: forgotten: no exchange begun");
    CHECK(run_until(net, [&] { return same_key(a, b); }, 5000), "misc: no key after forget");
    net_free(net);
}

// The identity keys' hashes as a host has them: not heard yet (no exchange, its KEY asked for), a
// board from before (its KEY said none: nothing at all goes to it, not even an ask; what it sends under
// K0 alone begins nothing), heard at last (asked at once); a hash pinned that is not the board's own
// (a forged KEY heard first): its identity key refused, no key ever.
static void t_identity(void)
{
    {
        Net *net = net_new(2);
        Board *a = net->boards[0], *b = net->boards[1];
        a->khMode[1] = 0;
        uint8_t key[32];
        int given = 0;
        for (int s = 0; s < 10; ++s) {
            if (chat_pq_send_key(a->t, b->id, g_now, key)) given++;
            run_until(net, [] { return false; }, 1000, 20);
        }
        CHECK(given == 0 && a->sent == 0 && state(a, b) == CHAT_PQ_NONE && a->khAsked > 0,
              "identity: not heard yet: %d keys, %d frames, state %d, asked %d", given, a->sent, state(a, b), a->khAsked);
        a->khMode.erase(1);   // its KEY with the hash
        chat_pq_identity_heard(a->t, b->id, g_now);
        chat_pq_send_key(a->t, b->id, g_now, key);
        CHECK(run_until(net, [&] { return same_key(a, b); }, 5000), "identity: no key once its hash was heard");
        net_free(net);
    }
    {
        Net *net = net_new(2);
        Board *a = net->boards[0], *b = net->boards[1];
        a->khMode[1] = -1;
        b->pq = false;
        uint8_t key[32];
        int given = 0;
        for (int s = 0; s < 120; ++s) {
            if (chat_pq_send_key(a->t, b->id, g_now, key)) given++;
            chat_pq_prekey(a->t, b->id, g_now);
            CHECK(data_in(a, b, k0_of(net, a, b)) == CHAT_PQ_K_ZERO, "identity: from before: its K0 frame not handed out marked");
            run_until(net, [] { return false; }, 1000, 20);
        }
        CHECK(given == 0 && a->sent == 0, "identity: from before: %d keys, %d frames", given, a->sent);
        CHECK(state(a, b) == CHAT_PQ_SILENT && !a->known.count(1), "identity: from before: state %d", state(a, b));
        b->pq = true;   // updated: it restarts, its KEY comes with the hash
        restart(b);
        chat_pq_restarted(a->t, b->id, g_now);
        a->khMode.erase(1);
        chat_pq_identity_heard(a->t, b->id, g_now);
        CHECK(state(a, b) == CHAT_PQ_NONE, "identity: updated: still silent (%d)", state(a, b));
        uint32_t t0 = g_now;
        CHECK(run_until(net, [&] { chat_pq_prekey(a->t, b->id, g_now); return same_key(a, b); }, 5000), "identity: updated: no key");
        printf("identity: a board updated keyed in %u ms\n", g_now - t0);
        net_free(net);
    }
    {
        Net *net = net_new(2);
        Board *a = net->boards[0], *b = net->boards[1];
        std::vector<uint8_t> fake(32);
        chat_random(fake.data(), 32);
        a->khPin[1] = fake;
        uint8_t key[32];
        for (int s = 0; s < 60; ++s) {
            chat_pq_send_key(a->t, b->id, g_now, key);
            if (s % 10 == 0) chat_pq_send_key(b->t, a->id, g_now, key);
            run_until(net, [] { return false; }, 1000, 20);
            CHECK(!up(a, b) && !up(b, a), "identity: a key made against a hash not b's own");
        }
        printf("identity: pinned not its own: %u identity keys refused, %u exchanges given up\n", a->t->idsBad, a->t->failed);
        CHECK(a->t->idsBad > 0 && a->t->idsIn == 0, "identity: b's refused %u, taken %u", a->t->idsBad, a->t->idsIn);
        net_free(net);
    }
}

// One that has K0 of a and b (a quantum computer worked it out from their X25519 keys) stands between
// them: every frame between the two goes to it, and it plays b to a and a to b with boards of its own
// (K0 theirs, the identity its own), answering and beginning exchanges. Its own identity keys are
// refused; with a's and b's passed on as they are, the boards may take keys from it, but no key either
// takes is one it has. Once it is gone, a and b make a key of their own.
struct Imp {
    Board *as = nullptr, *to = nullptr;   // it plays `as` to `to`
    chat_pq_t *t = nullptr;
    std::vector<Air> out;
    std::set<std::vector<uint8_t>> *keys = nullptr;
};
static int imp_k0(void *ctx, const uint8_t *, uint8_t key[32], bool)
{
    Imp *m = (Imp *)ctx;
    memcpy(key, k0_of(m->as->net, m->as, m->to), 32);
    return 1;
}
static int imp_kh(void *ctx, const uint8_t *, uint8_t kh[32])
{
    memcpy(kh, ((Imp *)ctx)->to->kh, 32);   // (the other's KEY, heard on the air)
    return 1;
}
static bool imp_send(void *ctx, const uint8_t *, const uint8_t *f, int len)
{
    Imp *m = (Imp *)ctx;
    m->out.push_back(Air{ m->as->idx, std::vector<uint8_t>(f, f + len), g_now });
    return true;
}
static void imp_changed(void *, const uint8_t *, int, bool) {}
static bool imp_known(void *, const uint8_t *) { return true; }
static void imp_say(void *ctx, const char *line)
{
    if (g_verbose) printf("  [%u] (it, as %02X%02X%02X) %s\n", g_now, ((Imp *)ctx)->as->id[0], ((Imp *)ctx)->as->id[1], ((Imp *)ctx)->as->id[2], line);
}

static void imp_init(Imp *m, Board *as, Board *to, const uint8_t seed[MLKEM768_SEED], std::set<std::vector<uint8_t>> *keys)
{
    m->as = as;
    m->to = to;
    m->keys = keys;
    m->t = (chat_pq_t *)calloc(1, sizeof(chat_pq_t));
    chat_pq_io_t io = { m, imp_k0, imp_kh, imp_send, imp_changed, imp_known, imp_say };
    chat_pq_init(m->t, &io, as->id);
    chat_pq_set_identity(m->t, seed);
}

static void imp_keys(Imp *m)
{
    for (int i = 0; i < CHAT_PQ_PEERS; ++i) {
        const chat_pq_peer_t &p = m->t->peers[i];
        if (!p.used) continue;
        if (p.hasCur) m->keys->insert(std::vector<uint8_t>(p.cur, p.cur + 32));
        if (p.hasPend) m->keys->insert(std::vector<uint8_t>(p.pend, p.pend + 32));
        if (p.prevUntil) m->keys->insert(std::vector<uint8_t>(p.prev, p.prev + 32));
    }
}

static void t_mitm(void)
{
    for (int relay = 0; relay < 2; ++relay) {
        Net *net = net_new(2, true);
        Board *a = net->boards[0], *b = net->boards[1];
        std::set<std::vector<uint8_t>> evil;
        uint8_t seed[MLKEM768_SEED];
        chat_random(seed, sizeof seed);
        Imp asB, asA;
        imp_init(&asB, b, a, seed, &evil);
        imp_init(&asA, a, b, seed, &evil);
        std::vector<Air> heard;
        bool on = true;
        net->drop = [&](const Air &f, int) {
            if (on) heard.push_back(f);
            return on;
        };
        auto taken = [&](const Board *x, const Board *y) {   // a key x took (or keeps) for y that it has
            const chat_pq_peer_t *p = peer_of(x, y);
            if (!p) return false;
            if (p->hasCur && evil.count(std::vector<uint8_t>(p->cur, p->cur + 32))) return true;
            if (p->hasPend && evil.count(std::vector<uint8_t>(p->pend, p->pend + 32))) return true;
            return p->prevUntil && evil.count(std::vector<uint8_t>(p->prev, p->prev + 32)) > 0;
        };
        uint8_t key[32];
        int aUpMs = 0, bUpMs = 0, bad = 0;
        uint32_t t0 = g_now;
        while (g_now - t0 < 180000) {
            if ((g_now - t0) % 500 == 0) {   // messages waiting both ways; it begins too
                chat_pq_send_key(a->t, b->id, g_now, key);
                chat_pq_send_key(b->t, a->id, g_now, key);
                chat_pq_send_key(asA.t, b->id, g_now, key);
                chat_pq_send_key(asB.t, a->id, g_now, key);
            }
            step(net);
            for (auto &f : heard) {
                bool fromA = f.from == a->idx;
                Imp *m = fromA ? &asB : &asA;   // what a sends goes to the one playing b
                chat_pq_in(m->t, (fromA ? a : b)->id, f.b.data(), (int)f.b.size(), g_now);
                int type = f.b[14];
                // the identity keys passed on as they are, and the HAVEs (for them; one for an exchange
                // with it the other has not: nothing there)
                if (relay && (type == CHAT_PQ_ID || type == CHAT_PQ_ID_ASK || type == CHAT_PQ_HAVE))
                    chat_pq_in((fromA ? b : a)->t, (fromA ? a : b)->id, f.b.data(), (int)f.b.size(), g_now);
            }
            heard.clear();
            for (Imp *m : { &asB, &asA }) {
                chat_pq_service(m->t, g_now);
                for (auto &f : m->out) {
                    int type = f.b[14];
                    if (relay && (type == CHAT_PQ_ID || type == CHAT_PQ_ID_ASK)) continue;   // (the real ones go instead)
                    chat_pq_in(m->to->t, m->as->id, f.b.data(), (int)f.b.size(), g_now);
                }
                m->out.clear();
                imp_keys(m);
            }
            if (up(a, b)) aUpMs += 5;
            if (up(b, a)) bUpMs += 5;
            if (taken(a, b) || taken(b, a)) bad++;
        }
        printf("mitm (%s): %zu keys of its own, a up %d s, b up %d s, refused %u + %u identity keys, a %u b %u made\n",
               relay ? "the real identity keys passed on" : "its own identity keys", evil.size(), aUpMs / 1000, bUpMs / 1000, a->t->idsBad,
               b->t->idsBad, a->t->made, b->t->made);
        CHECK(bad == 0, "mitm (relay %d): a or b took a key it has (%d passes)", relay, bad);
        if (relay) CHECK(!evil.empty() && a->t->made > 0, "mitm: no exchange with it completed (the test does not test)");
        if (!relay) {
            CHECK(a->t->idsBad > 0 && b->t->idsBad > 0 && a->t->idsIn == 0 && b->t->idsIn == 0, "mitm: its identity keys taken (%u %u in)",
                  a->t->idsIn, b->t->idsIn);
            CHECK(aUpMs == 0 && bUpMs == 0, "mitm: a key taken with no identity key");
        }
        // gone: what each seals under its key the other cannot open, and a key of their own follows
        on = false;
        t0 = g_now;
        bool ok = run_until(net, [&] {
            if ((g_now - t0) % 1000 == 0) {
                if (chat_pq_send_key(a->t, b->id, g_now, key) == CHAT_PQ_UP) data_in(b, a, key);
                if (chat_pq_send_key(b->t, a->id, g_now, key) == CHAT_PQ_UP) data_in(a, b, key);
            }
            return same_key(a, b) && !taken(a, b) && !taken(b, a);
        }, 120000);
        printf("mitm (%s): a key of their own %u ms after it left\n", relay ? "relay" : "own", g_now - t0);
        CHECK(ok, "mitm (relay %d): no key of their own after it left", relay);
        free(asA.t);
        free(asB.t);
        net_free(net);
    }
}

// The bench (2026-12-04, before HAVEs): a Recon, losing about a tenth of what it hears, and an OUI SPY
// board whose own Bluetooth scan shares its radio, losing 45%: 4.0 s for a key, the identity keys
// swapped too. Here: a first key, then one after the OUI SPY board restarts (the Recon has its
// identity key still, the OUI SPY board the Recon's no more: it comes with the offer).
static void t_bench(int trials, uint32_t wantFirst, uint32_t wantAgain)
{
    std::vector<uint32_t> first, again;
    int frames = 0, haves = 0;
    for (int i = 0; i < trials; ++i) {
        Net *net = net_new(2, true);
        Board *a = net->boards[0], *b = net->boards[1];
        net->drop = [&](const Air &, int to) { return urand() < (to == b->idx ? 0.45 : 0.10); };
        uint8_t key[32];
        uint32_t t0 = g_now;
        chat_pq_send_key(a->t, b->id, g_now, key);
        if (run_until(net, [&] { return up(a, b); }, 30000)) first.push_back(g_now - t0);
        CHECK(run_until(net, [&] { return same_key(a, b); }, 15000), "bench %d: the keys differ", i);
        haves += (int)b->t->haves;
        restart(b);   // (a hears it restart: its boot count)
        chat_pq_restarted(a->t, b->id, g_now);
        t0 = g_now;
        chat_pq_send_key(a->t, b->id, g_now, key);
        if (run_until(net, [&] { return up(a, b); }, 30000)) again.push_back(g_now - t0);
        CHECK(run_until(net, [&] { return same_key(a, b); }, 15000), "bench %d: the keys differ after the restart", i);
        frames += a->sent + b->sent;
        haves += (int)(a->t->haves + b->t->haves);
        net_free(net);
    }
    std::sort(first.begin(), first.end());
    std::sort(again.begin(), again.end());
    auto med = [](const std::vector<uint32_t> &v) { return v.empty() ? 0u : v[v.size() / 2]; };
    auto p90 = [](const std::vector<uint32_t> &v) { return v.empty() ? 0u : v[v.size() * 9 / 10]; };
    printf("bench (b loses 45%%, a 10%%): a first key %zu of %d, median %u ms, 9 in 10 by %u ms, worst %u ms; after b restarts %zu of %d, "
           "median %u ms, 9 in 10 by %u ms, worst %u ms; %.1f frames, %.1f HAVEs each\n",
           first.size(), trials, med(first), p90(first), first.empty() ? 0 : first.back(), again.size(), trials, med(again), p90(again),
           again.empty() ? 0 : again.back(), (double)frames / trials, (double)haves / trials);
    CHECK((int)first.size() == trials && (int)again.size() == trials, "bench: %zu and %zu of %d made", first.size(), again.size(), trials);
    CHECK(med(first) <= wantFirst && med(again) <= wantAgain, "bench: medians %u and %u ms (want %u and %u)", med(first), med(again),
          wantFirst, wantAgain);
}

// HAVEs played back: right after an exchange what they begin is bounded (an identity key's missing
// pieces, CHAT_PQ_RESENDS times at most, and only CHAT_PQ_ID_RESEND_MS after its ID; an exchange
// over, nothing), and after that nothing at all. The key stays.
static void t_have(void)
{
    Net *net = net_new(2, true);
    Board *a = net->boards[0], *b = net->boards[1];
    net->drop = [&](const Air &, int to) { return urand() < (to == b->idx ? 0.45 : 0.10); };
    uint8_t key[32], cur[32];
    chat_pq_send_key(a->t, b->id, g_now, key);
    CHECK(run_until(net, [&] { return same_key(a, b); }, 30000), "have: no key");
    memcpy(cur, peer_of(a, b)->cur, 32);
    std::vector<Air> haves;
    for (auto &f : net->log)
        if (f.b.size() > 14 && f.b[14] == CHAT_PQ_HAVE) haves.push_back(f);
    CHECK(!haves.empty(), "have: none sent at 45%% loss (the test does not test)");
    net->drop = nullptr;
    auto play = [&] {
        for (int r = 0; r < 20; ++r) {
            for (auto &f : haves) {
                Board *from = net->boards[f.from], *to = from == a ? b : a;
                chat_pq_in(to->t, from->id, f.b.data(), (int)f.b.size(), g_now);
            }
            step(net, 50);
        }
        run_until(net, [] { return false; }, 2000);
    };
    int sa = a->sent, sb = b->sent;
    play();
    int bound = 2 * CHAT_PQ_RESENDS * 2 * CHAT_PQ_ID_N;   // (both boards: every pass of missing pieces a whole identity key, twice)
    printf("have: %zu HAVEs played back 20 times each right after: %d + %d frames (at most %d)\n", haves.size(), a->sent - sa, b->sent - sb,
           bound);
    CHECK((a->sent - sa) + (b->sent - sb) <= bound, "have: played back right after, %d + %d frames", a->sent - sa, b->sent - sb);
    run_until(net, [] { return false; }, CHAT_PQ_ID_RESEND_MS);
    sa = a->sent;
    sb = b->sent;
    play();
    CHECK(a->sent == sa && b->sent == sb, "have: played back later, %d + %d frames", a->sent - sa, b->sent - sb);
    CHECK(same_key(a, b) && memcmp(peer_of(a, b)->cur, cur, 32) == 0, "have: the key changed");
    CHECK(wiped(a) && wiped(b), "have: something left where nothing goes on");
    net_free(net);
}

int main(void)
{
    t_derive();
    t_basic();
    t_loss(0.0, 50, 1.0);
    t_loss(0.10, 300, 0.995);
    t_loss(0.25, 300, 0.98);
    t_loss(0.40, 200, 0.80);
    t_race();
    t_old_board();
    t_away();
    t_restart();
    t_prekey();
    t_restarted();
    t_rekey();
    t_long_uptime();
    t_confirm_lost();
    t_forged();
    t_many();
    t_slots();
    t_misc();
    t_identity();
    t_mitm();
    t_bench(300, 3500, 3000);   // (with HAVEs 2620 and 2230 ms; without, 4665 and 4310, and 4 and 5 of 300 not made in 30 s)
    t_have();
    printf("%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
