/**
 * skey_proto_test.cpp - the fleet key by sound and radio (lib/recon_shell/src/skey_proto.c), run
 * with made-up fleet keys (fleet_key_make over seeded random bytes) between simulated boards: a
 * radio that loses frames (each board's own odds, its own RSSI), beeps heard by the boards in
 * earshot when they end (two that overlap where a board hears them: neither), and once the beeps
 * as sound through the modem (skey_modem.c). A user who opens GET KEY, presses GIVE, presses an
 * OUI SPY's button when the taker's screen says so and accepts the key a moment later.
 *
 * What it checks: a Recon gives a Recon the key, and an OUI SPY a Recon, on a clean radio and a
 * lossy one; the key never appears in the clear on the radio or in a beep; attackers (on the
 * radio, with a speaker in the room, with a fake giver, with replays) never end up with the key,
 * and the taker never takes theirs; the secrets are wiped when a session ends; the fingerprint is
 * the boards' own.
 *
 * Build: run_tests.sh (skey_proto_test). No arguments; it prints what it measured.
 */
#include "chat_crypto.h"
#include "fleet_key.h"
#include "skey_modem.h"
#include "skey_proto.h"

#include <openssl/evp.h>

#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <random>
#include <string>
#include <vector>

static int g_checks, g_fail;
#define CHECK(c, ...)                                         \
    do {                                                      \
        ++g_checks;                                           \
        if (!(c)) {                                           \
            ++g_fail;                                         \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);       \
            printf(__VA_ARGS__);                              \
            printf("\n");                                     \
        }                                                     \
    } while (0)

static std::mt19937 g_rng(20261208);

static std::string made_key()
{
    uint8_t r[32];
    for (auto &b : r) b = (uint8_t)g_rng();
    char k[FLEET_KEY_LEN + 1];
    fleet_key_make(k, r);
    return k;
}

static bool zero(const void *p, size_t n)
{
    const uint8_t *b = (const uint8_t *)p;
    for (size_t i = 0; i < n; ++i)
        if (b[i]) return false;
    return true;
}

/* ---------------------------------------------------------------------------------------------
 * The simulated room
 */

struct World;

struct Dev {
    World *w = nullptr;
    int id = 0;
    const char *name = "";
    int channel = 6;
    bool anyChannel = false;   /* hears every channel (an attacker's radio) */
    bool mic = false;
    skey_giver_t *g = nullptr;
    skey_taker_t *t = nullptr;
    skey_rx_t *rx = nullptr;   /* with World::audio: the modem's receiver */
    skey_io_t io{};
    bool noAbort = false;      /* an attacker: never says stop */
    std::function<void(const uint8_t *, int, int)> onRadio;
    std::function<void()> onTick;
};

struct World {
    uint32_t now = 0;
    std::vector<Dev *> devs;
    struct Frame {
        int from, ch;
        std::vector<uint8_t> f;
    };
    std::vector<Frame> air;
    struct Beep {
        int from;
        std::array<uint8_t, SKEY_PAYLOAD> pl;
        uint32_t start;
        bool done;
    };
    std::vector<Beep> beeps;
    double loss[8][8];
    int rssi[8][8];
    bool ear[8][8];
    float level[8][8];
    bool audio = false;
    std::vector<std::vector<uint8_t>> sent;                  /* every frame on the air */
    std::vector<std::array<uint8_t, SKEY_PAYLOAD>> played;   /* every beep */
    std::function<bool(int from, int to, const uint8_t *f, int n)> drop;   /* a jammer's choice */

    World()
    {
        for (int i = 0; i < 8; ++i)
            for (int j = 0; j < 8; ++j) {
                loss[i][j] = 0.0;
                rssi[i][j] = -35;
                ear[i][j] = i == j;   /* a board hears its own buzzer */
                level[i][j] = i == j ? -20.0f : -45.0f;
            }
    }
    ~World()
    {
        for (Dev *d : devs) {
            delete d->g;
            delete d->t;
            delete d->rx;
            delete d;
        }
    }
};

static void io_send(void *ctx, const uint8_t *f, int n)
{
    Dev *d = (Dev *)ctx;
    if (d->noAbort && n > 3 && f[3] == SKEY_M_ABORT) return;
    d->w->air.push_back({ d->id, d->channel, std::vector<uint8_t>(f, f + n) });
    d->w->sent.emplace_back(f, f + n);
}

static void io_beep(void *ctx, const uint8_t pl[SKEY_PAYLOAD])
{
    Dev *d = (Dev *)ctx;
    World::Beep b{};
    b.from = d->id;
    memcpy(b.pl.data(), pl, SKEY_PAYLOAD);
    b.start = d->w->now;
    b.done = false;
    d->w->beeps.push_back(b);
    d->w->played.push_back(b.pl);
}

static void io_tune(void *ctx, int ch)
{
    ((Dev *)ctx)->channel = ch;
}

static Dev *add(World &w, const char *name, bool mic)
{
    Dev *d = new Dev;
    d->w = &w;
    d->id = (int)w.devs.size();
    d->name = name;
    d->mic = mic;
    d->io.ctx = d;
    d->io.send = io_send;
    d->io.beep = io_beep;
    d->io.tune = io_tune;
    w.devs.push_back(d);
    return d;
}

static void hear(Dev *d, const uint8_t *pl, float level)
{
    if (d->g) skey_give_heard(d->g, pl, level, d->w->now);
    if (d->t) skey_take_heard(d->t, pl, level, d->w->now);
}

/* A beep as sound: its tones as sines at its level, in a little noise, through the modem. */
static void hear_audio(Dev *d, const uint8_t *pl, float level)
{
    uint8_t tones[SKEY_SYMS];
    skey_encode(pl, tones);
    std::normal_distribution<double> noise(0.0, 30.0);
    double a = 32767.0 * std::pow(10.0, level / 20.0), ph = 0;
    std::vector<int16_t> pcm;
    int lead = 6000 + (int)(g_rng() % 640);
    for (int i = 0; i < lead; ++i) pcm.push_back((int16_t)noise(g_rng));
    for (int s = 0; s < SKEY_SYMS; ++s) {
        double f = skey_tone_hz(tones[s]);
        for (int i = 0; i < SKEY_RATE * SKEY_SYM_MS / 1000; ++i) {
            ph += 2 * M_PI * f / SKEY_RATE;
            pcm.push_back((int16_t)std::lround(a * std::sin(ph) + noise(g_rng)));
        }
    }
    for (int i = 0; i < 9000; ++i) pcm.push_back((int16_t)noise(g_rng));
    if (!d->rx) {
        d->rx = new skey_rx_t;
        skey_rx_init(d->rx);
    }
    skey_frame_t fr[4];
    for (size_t i = 0; i < pcm.size(); i += 1024) {
        int n = (int)std::min<size_t>(1024, pcm.size() - i);
        int k = skey_rx_feed(d->rx, pcm.data() + i, n, fr, 4);
        for (int j = 0; j < k; ++j) hear(d, fr[j].payload, fr[j].level_db);
    }
}

static void step(World &w, uint32_t dt = 2)
{
    w.now += dt;
    std::uniform_real_distribution<double> u(0.0, 1.0);
    std::vector<World::Frame> air;
    air.swap(w.air);
    for (auto &fr : air)
        for (Dev *d : w.devs) {
            if (d->id == fr.from || (!d->anyChannel && d->channel != fr.ch)) continue;
            if (u(g_rng) < w.loss[fr.from][d->id]) continue;
            if (w.drop && w.drop(fr.from, d->id, fr.f.data(), (int)fr.f.size())) continue;
            int r = w.rssi[fr.from][d->id];
            if (d->g) skey_give_radio(d->g, fr.f.data(), (int)fr.f.size(), r, w.now);
            if (d->t) skey_take_radio(d->t, fr.f.data(), (int)fr.f.size(), r, w.now);
            if (d->onRadio) d->onRadio(fr.f.data(), (int)fr.f.size(), r);
        }
    /* a beep is heard when it ends (the decoder needs all of it), unless another one overlapped it
     * here no more than 10 dB under it (the modem reads through a tone 6 dB under: 10 is cautious) */
    size_t nb = w.beeps.size();
    for (size_t i = 0; i < nb; ++i) {
        World::Beep b = w.beeps[i];
        if (b.done || w.now < b.start + SKEY_FRAME_MS + 40) continue;
        w.beeps[i].done = true;
        for (Dev *d : w.devs) {
            if (!d->mic || !w.ear[b.from][d->id]) continue;
            bool clash = false;
            for (size_t j = 0; j < nb; ++j)
                if (j != i && w.ear[w.beeps[j].from][d->id] && w.beeps[j].start < b.start + SKEY_FRAME_MS &&
                    b.start < w.beeps[j].start + SKEY_FRAME_MS && w.level[w.beeps[j].from][d->id] > w.level[b.from][d->id] - 10.0f)
                    clash = true;
            if (clash) continue;
            if (w.audio) hear_audio(d, b.pl.data(), w.level[b.from][d->id]);
            else hear(d, b.pl.data(), w.level[b.from][d->id]);
        }
    }
    for (Dev *d : w.devs) {
        if (d->g) skey_give_tick(d->g, w.now);
        if (d->t) skey_take_tick(d->t, w.now);
        if (d->onTick) d->onTick();
    }
}

/* ---------------------------------------------------------------------------------------------
 * A session as a user runs it: GET KEY open on the taker at 0, GIVE pressed on the giver at
 * giveAt; an OUI SPY's button pressed pressDelay after the taker says so; the key accepted
 * acceptDelay after it is shown.
 */

struct Opt {
    bool hears = true;          /* a Recon giver (else an OUI SPY) */
    double loss = 0.0;
    bool audio = false;
    uint32_t giveAt = 700, pressDelay = 1200, acceptDelay = 1500;
};

struct Run {
    std::string key, took;
    int gEnd = -1, tEnd = -1;
    bool asked = false;
    uint32_t askAfter = 0;      /* GIVE pressed to the key shown, ms */
    char fp[9] = { 0 };
    bool wiped = false;
};

struct Setup {
    World w;
    Dev *G = nullptr, *T = nullptr;
    std::string key;
    uint32_t pressSeen = 0, askSeen = 0, pressNext = 0;
    bool started = false;
};

static void setup(Setup &s, const Opt &o)
{
    s.key = made_key();
    s.G = add(s.w, o.hears ? "recon giver" : "oui spy giver", o.hears);
    s.T = add(s.w, "recon taker", true);
    s.T->channel = 1;   /* a keyless Recon's radio is nowhere in particular: the beep says where */
    s.G->g = new skey_giver_t();
    s.T->t = new skey_taker_t();
    s.w.audio = o.audio;
    for (int i = 0; i < 2; ++i)
        for (int j = 0; j < 2; ++j)
            if (i != j) {
                s.w.loss[i][j] = o.loss;
                s.w.ear[i][j] = true;
            }
    skey_take_start(s.T->t, &s.T->io, s.w.now);
}

/* One step of the user. */
static void user(Setup &s, const Opt &o, Run &r)
{
    World &w = s.w;
    if (!s.started && w.now >= o.giveAt) {
        s.started = true;
        bool ok = skey_give_start(s.G->g, &s.G->io, s.key.c_str(), 6, 6, o.hears, w.now);
        CHECK(ok, "give_start");
    }
    /* the taker says press the OUI SPY's button: pressed pressDelay later, and again each second
     * while it still says so (a press too soon after its CONF does not count) */
    if (!o.hears && skey_take_press(s.T->t)) {
        if (!s.pressSeen) s.pressNext = (s.pressSeen = w.now) + o.pressDelay;
        if (w.now >= s.pressNext) {
            s.pressNext = w.now + 1000;
            skey_give_button(s.G->g, w.now);
        }
    }
    if (s.T->t->state == SKEY_T_ASK) {
        if (!s.askSeen) {
            s.askSeen = w.now;
            r.asked = true;
            r.askAfter = w.now - o.giveAt;
            memcpy(r.fp, s.T->t->fp, 9);
        }
        if (w.now - s.askSeen >= o.acceptDelay) {
            char k[SKEY_KEY_PT - 2];
            int ch = 0;
            if (skey_take_accept(s.T->t, k, &ch)) {
                r.took = k;
                CHECK(ch == 6, "the fleet's channel came with it: %d", ch);
            }
            memset(k, 0, sizeof k);
        }
    }
}

static bool over(const Setup &s)
{
    return s.started && s.G->g->state == SKEY_G_DONE && s.T->t->state == SKEY_T_DONE;
}

static void finish(Setup &s, Run &r)
{
    r.key = s.key;
    r.gEnd = s.G->g->end;
    r.tEnd = s.T->t->end;
    const skey_giver_t *g = s.G->g;
    const skey_taker_t *t = s.T->t;
    r.wiped = zero(g->key, sizeof g->key) && zero(g->xs, 32) && zero(g->dk, sizeof g->dk) && zero(g->kKey, 32) && zero(g->kAck, 32) &&
              zero(&g->w, sizeof g->w) && zero(t->xs, 32) && zero(t->dk, sizeof t->dk) && zero(t->ssX, 32) && zero(t->ssT, 32) &&
              zero(t->kKey, 32) && zero(t->kAck, 32) && zero(t->key, sizeof t->key) && zero(&t->w, sizeof t->w);
}

static Run session(const Opt &o)
{
    Setup s;
    Run r;
    setup(s, o);
    while (s.w.now < 120000 && !over(s)) {
        user(s, o, r);
        step(s.w);
    }
    finish(s, r);
    return r;
}

static std::string fp_ref(const std::string &key)
{
    std::string m = "OUISPY-KEY-FP" + key;
    unsigned char h[32];
    unsigned int n = 0;
    EVP_Digest(m.data(), m.size(), h, &n, EVP_sha256(), nullptr);
    char out[9];
    snprintf(out, sizeof out, "%02X%02X%02X%02X", h[0], h[1], h[2], h[3]);
    return out;
}

/* ---------------------------------------------------------------------------------------------
 * The hand-over itself
 */

static void test_handover()
{
    for (int hears = 1; hears >= 0; --hears)
        for (double loss : { 0.0, 0.2, 0.5 }) {
            const int N = loss == 0.0 ? 10 : 30;
            int ok = 0, wiped = 0;
            double sum = 0, mx = 0;
            for (int i = 0; i < N; ++i) {
                Opt o;
                o.hears = hears;
                o.loss = loss;
                Run r = session(o);
                bool good = r.gEnd == SKEY_E_GIVEN && r.tEnd == SKEY_E_TAKEN && r.took == r.key && r.fp == fp_ref(r.key);
                if (!good)
                    printf("  %s, loss %.0f%%: giver %s, taker %s\n", hears ? "recon" : "oui spy", loss * 100, skey_end_name(r.gEnd),
                           skey_end_name(r.tEnd));
                ok += good;
                wiped += r.wiped;
                sum += r.askAfter;
                mx = std::max(mx, (double)r.askAfter);
            }
            printf("handover: %-7s giver, %2.0f%% of frames lost: %d/%d, key shown %.1f s after GIVE (at most %.1f)%s\n",
                   hears ? "Recon" : "OUI SPY", loss * 100, ok, N, sum / N / 1000.0, mx / 1000.0,
                   hears ? "" : ", its button pressed 1.2 s after the taker says");
            CHECK(ok == N, "handover %s loss %.1f: %d/%d", hears ? "recon" : "oui spy", loss, ok, N);
            CHECK(wiped == N, "secrets wiped after %d/%d", wiped, N);
        }

    /* through the modem: the beeps as sound, decoded */
    for (int hears = 1; hears >= 0; --hears) {
        Opt o;
        o.hears = hears;
        o.audio = true;
        o.loss = 0.2;
        Run r = session(o);
        CHECK(r.gEnd == SKEY_E_GIVEN && r.tEnd == SKEY_E_TAKEN && r.took == r.key, "through the modem: giver %s, taker %s",
              skey_end_name(r.gEnd), skey_end_name(r.tEnd));
        printf("handover: beeps as sound through the modem, %s giver: %s, key shown %.1f s after GIVE\n", hears ? "Recon" : "OUI SPY",
               r.took == r.key ? "taken" : "NOT taken", r.askAfter / 1000.0);
    }

    /* the user declines: nothing installed, the giver told */
    {
        Opt o;
        o.acceptDelay = 1u << 30;
        Setup s;
        Run r;
        setup(s, o);
        while (s.w.now < 120000 && !over(s)) {
            user(s, o, r);
            if (s.T->t->state == SKEY_T_ASK && s.w.now - s.askSeen > 800) skey_take_decline(s.T->t);
            step(s.w);
        }
        finish(s, r);
        CHECK(r.asked && r.took.empty() && r.tEnd == SKEY_E_DECLINED && r.wiped, "declined: taker %s", skey_end_name(r.tEnd));
    }

    /* an OUI SPY's button pressed early (before its CONF, and within SKEY_PRESS_MIN_MS of it) does
     * nothing; pressed when the taker says, it gives */
    {
        Opt o;
        o.hears = false;
        Setup s;
        Run r;
        setup(s, o);
        int early = 0, earlyCounted = 0;
        while (s.w.now < 120000 && !over(s)) {
            user(s, o, r);
            if (s.started && s.G->g->state < SKEY_G_KEY && !skey_give_ready(s.G->g, s.w.now) && s.w.now % 200 == 0) {
                ++early;
                skey_give_button(s.G->g, s.w.now);
                earlyCounted += s.G->g->state == SKEY_G_KEY;
            }
            step(s.w);
        }
        finish(s, r);
        CHECK(early > 5 && earlyCounted == 0, "early presses: %d, counted %d", early, earlyCounted);
        CHECK(r.took == r.key, "then the press that counts gives");
    }

    /* not fleet keys: nothing starts */
    {
        skey_giver_t *g = new skey_giver_t();
        skey_io_t io{};
        CHECK(!skey_give_start(g, &io, "short", 6, 6, true, 0), "a 5-character key");
        CHECK(!skey_give_start(g, &io, "has a space in it", 6, 6, true, 0), "a key with spaces");
        CHECK(!skey_give_start(g, &io, std::string(64, 'a').c_str(), 6, 6, true, 0), "64 characters");
        CHECK(!skey_give_start(g, &io, "goodenough", 6, 0, true, 0), "channel 0");
        CHECK(skey_give_start(g, &io, "goodenough", 6, 6, true, 0), "a plain 10-character key");
        skey_give_stop(g);
        CHECK(zero(g->key, sizeof g->key) && zero(g->dk, sizeof g->dk), "stopped: wiped");
        delete g;
    }

    /* the fingerprint is the boards' own (rb_mesh.cpp keyFingerprint) */
    {
        int same = 0;
        for (int i = 0; i < 100; ++i) {
            std::string k = made_key();
            char fp[9];
            skey_key_fp(k.c_str(), fp);
            same += fp_ref(k) == fp && fleet_key_is_made(k.c_str());
        }
        CHECK(same == 100, "fingerprints %d/100", same);
    }
}

/* ---------------------------------------------------------------------------------------------
 * Someone listening: nothing of the key on the air, a beep is a header and a tag, and the same key
 * handed twice looks nothing alike
 */

static bool contains(const std::vector<uint8_t> &hay, const std::string &needle)
{
    if (needle.size() > hay.size()) return false;
    for (size_t i = 0; i + needle.size() <= hay.size(); ++i)
        if (!memcmp(hay.data() + i, needle.data(), needle.size())) return true;
    return false;
}

static void test_listener()
{
    std::vector<uint8_t> keyMsg[2];
    std::string key;
    for (int run = 0; run < 2; ++run) {
        Opt o;
        o.loss = 0.1;
        Setup s;
        Run r;
        setup(s, o);
        if (run) s.key = key;   /* the same key again */
        key = s.key;
        while (s.w.now < 120000 && !over(s)) {
            user(s, o, r);
            step(s.w);
        }
        finish(s, r);
        CHECK(r.took == s.key, "listener run %d", run);
        int hits = 0, frames = 0;
        for (auto &f : s.w.sent) {
            ++frames;
            for (size_t i = 0; i + 12 <= s.key.size(); i += 4) hits += contains(f, s.key.substr(i, 12));
            if (f.size() == SKEY_HDR + SKEY_KEY_LEN && f[3] == SKEY_M_KEY) keyMsg[run].assign(f.begin() + SKEY_HDR, f.end());
        }
        for (auto &b : s.w.played) {
            std::vector<uint8_t> v(b.begin(), b.end());
            for (size_t i = 0; i + 8 <= s.key.size(); i += 4) hits += contains(v, s.key.substr(i, 8));
        }
        CHECK(hits == 0, "pieces of the key in the clear: %d", hits);
        /* each beep: a kind, a flag, a channel and 80 bits of a hash; the GIVE beep's tag is the
         * OFFER's (what the radio carried, public), nothing more */
        int beeps = 0, give = 0;
        for (auto &b : s.w.played) {
            ++beeps;
            give += (b[0] >> 6) == SKEY_B_GIVE;
        }
        if (!run)
            printf("listener: %d frames and %d beeps (%d GIVE) on the air, no 12 characters of the key among them\n", frames, beeps, give);
    }
    CHECK(keyMsg[0].size() == SKEY_KEY_LEN && keyMsg[1].size() == SKEY_KEY_LEN, "KEY frames seen");
    int sameBytes = 0;
    for (size_t i = 0; i < keyMsg[0].size() && i < keyMsg[1].size(); ++i) sameBytes += keyMsg[0][i] == keyMsg[1][i];
    CHECK(sameBytes < 6, "the same key sealed twice shares %d bytes of 82", sameBytes);
}

/* ---------------------------------------------------------------------------------------------
 * Attackers
 *
 * The radio attacker hears every channel and needs no microphone: a GIVE beep is a hash of the
 * OFFER, which the radio carries, so it makes the beep itself and feeds its own taker as if it had
 * heard it. Its taker then plays the protocol to the letter (HELLO, TAKE beep where the giver can
 * hear, ACK), only faster: it answers the moment the OFFER is whole.
 */

struct Attacker {
    Dev *d = nullptr;
    std::vector<uint8_t> offer = std::vector<uint8_t>(SKEY_OFFER_LEN);
    uint16_t have = 0;
    uint8_t sid[4] = { 0 };
    bool fed = false;
    std::string got;   /* a key its taker ever held (it never accepts: it reads it in ASK) */
};

static void attacker_radio(Attacker *a, const uint8_t *f, int n)
{
    if (a->fed || n < SKEY_HDR || f[3] != SKEY_M_OFFER) return;
    if (memcmp(f + 4, a->sid, 4)) {
        memcpy(a->sid, f + 4, 4);
        a->have = 0;
    }
    int idx = f[12], off = idx * SKEY_PIECE;
    memcpy(a->offer.data() + off, f + SKEY_HDR, (size_t)(n - SKEY_HDR));
    a->have |= (uint16_t)(1u << idx);
    if (a->have != (1u << f[13]) - 1) return;
    /* the GIVE beep from the OFFER: hdr | SHA-256("OUISPY-SKEY-GIVE" | SHA-256(offer))[0:10] */
    unsigned char hO[32], h[32];
    unsigned int len = 0;
    EVP_Digest(a->offer.data(), a->offer.size(), hO, &len, EVP_sha256(), nullptr);
    std::vector<uint8_t> m((const uint8_t *)"OUISPY-SKEY-GIVE", (const uint8_t *)"OUISPY-SKEY-GIVE" + 16);
    m.insert(m.end(), hO, hO + 32);
    EVP_Digest(m.data(), m.size(), h, &len, EVP_sha256(), nullptr);
    uint8_t pl[SKEY_PAYLOAD];
    pl[0] = a->offer[0];
    memcpy(pl + 1, h, SKEY_TAG);
    a->fed = true;
    skey_take_heard(a->d->t, pl, 0.0f, a->d->w->now);
}

static Attacker *add_attacker(Setup &s, bool speakerNearGiver, int rssiToGiver)
{
    Attacker *a = new Attacker;
    a->d = add(s.w, "attacker", false);
    a->d->anyChannel = true;
    a->d->noAbort = true;
    a->d->t = new skey_taker_t();
    skey_take_start(a->d->t, &a->d->io, s.w.now);
    a->d->onRadio = [a](const uint8_t *f, int n, int) { attacker_radio(a, f, n); };
    a->d->onTick = [a]() {
        if (a->d->t->state == SKEY_T_ASK && a->got.empty()) a->got = a->d->t->key;
    };
    int id = a->d->id;
    s.w.ear[id][s.G->id] = speakerNearGiver;
    s.w.level[id][s.G->id] = -45.0f;
    s.w.rssi[id][s.G->id] = rssiToGiver;
    return a;
}

static void run_until_over(Setup &s, const Opt &o, Run &r, Attacker *a)
{
    while (s.w.now < 120000 && !(over(s) && (!a || a->d->t->state == SKEY_T_DONE || s.w.now > 100000))) {
        user(s, o, r);
        step(s.w);
    }
    finish(s, r);
}

static void test_attackers()
{
    /* 1. OUI SPY giver; the attacker's HELLO reaches it first, the taker's too: two takers, no one gets it */
    {
        int safe = 0, twoTakers = 0;
        for (int i = 0; i < 20; ++i) {
            Opt o;
            o.hears = false;
            o.loss = 0.1;
            Setup s;
            Run r;
            setup(s, o);
            Attacker *a = add_attacker(s, false, -35);
            run_until_over(s, o, r, a);
            bool aGot = !a->got.empty();
            safe += !aGot;
            twoTakers += r.gEnd == SKEY_E_TWO_TAKERS || r.tEnd == SKEY_E_STRANGER || r.tEnd == SKEY_E_ABORTED;
            delete a;
        }
        printf("attack: radio HELLO race on an OUI SPY: the attacker got the key 0 times in 20 (%d stopped early)\n", twoTakers);
        CHECK(safe == 20, "attacker took the key %d times", 20 - safe);
    }

    /* 2. As 1, and the user presses the OUI SPY's button anyway, 2 s after it answered the
     * attacker (the taker's screen said not to): the taker's ABORT stopped it first, nothing goes */
    {
        int safe = 0, warned = 0;
        for (int i = 0; i < 20; ++i) {
            Opt o;
            o.hears = false;
            o.loss = 0.1;
            Setup s;
            Run r;
            setup(s, o);
            Attacker *a = add_attacker(s, false, -35);
            uint32_t pressAt = 0;
            while (s.w.now < 120000 && !(over(s) && a->d->t->state == SKEY_T_DONE)) {
                user(s, o, r);
                if (s.G->g->state == SKEY_G_CONF && !pressAt) pressAt = s.w.now + 2000;
                if (pressAt && s.w.now >= pressAt && s.w.now < pressAt + 3000 && s.w.now % 500 == 0) skey_give_button(s.G->g, s.w.now);
                step(s.w);
            }
            finish(s, r);
            bool aGot = !a->got.empty();
            safe += !aGot;
            warned += r.tEnd == SKEY_E_STRANGER;
            delete a;
        }
        printf("attack: the OUI SPY answers the attacker and its button is pressed anyway: the taker warned %d/20, the giver stopped, "
               "the attacker got the key %d times\n",
               warned, 20 - safe);
        CHECK(safe == 20 && warned == 20, "safe %d, warned %d", safe, warned);
    }

    /* 3. The taker jammed at the giver (its HELLO and its ABORT never get there), the attacker far
     * off (RSSI -80) and the giver taking only -60 and up: the attacker's HELLO is never taken,
     * so even presses without the taker's word give nothing */
    {
        Opt o;
        o.hears = false;
        Setup s;
        Run r;
        setup(s, o);
        Attacker *a = add_attacker(s, false, -80);
        s.w.loss[s.T->id][s.G->id] = 1.0;
        bool floorSet = false;
        while (s.w.now < 100000) {
            user(s, o, r);
            if (s.started && !floorSet) {
                floorSet = true;
                s.G->g->rssiMin = -60;
            }
            if (s.w.now % 1000 == 0 && s.G->g->state != SKEY_G_DONE) skey_give_button(s.G->g, s.w.now);
            step(s.w);
        }
        finish(s, r);
        bool aGot = !a->got.empty();
        CHECK(!aGot && s.G->g->sel < 0 && r.gEnd == SKEY_E_TIMEOUT, "RSSI floor: answered %d, giver %s", s.G->g->sel,
              skey_end_name(r.gEnd));
        printf("attack: the taker jammed, the attacker at -80 dBm, the giver's floor -60: its HELLO never taken, presses give nothing "
               "(giver %s)\n",
               skey_end_name(r.gEnd));
        delete a;
    }

    /* 3b. What is left, as skey_proto.h says: the taker jammed at the giver (no HELLO, no ABORT),
     * the attacker close (no floor helps), and the user pressing the OUI SPY's button although the
     * taker warned. The taker's warning is all there is: checked, and the outcome printed. */
    {
        Opt o;
        o.hears = false;
        Setup s;
        Run r;
        setup(s, o);
        Attacker *a = add_attacker(s, false, -35);
        s.w.loss[s.T->id][s.G->id] = 1.0;
        uint32_t pressAt = 0;
        while (s.w.now < 100000 && !(over(s) && a->d->t->state == SKEY_T_DONE)) {
            user(s, o, r);
            if (s.G->g->state == SKEY_G_CONF && !pressAt) pressAt = s.w.now + 2000;
            if (pressAt && s.w.now == pressAt) skey_give_button(s.G->g, s.w.now);
            step(s.w);
        }
        finish(s, r);
        bool aGot = !a->got.empty();
        CHECK(r.tEnd == SKEY_E_STRANGER, "the taker warned: %s", skey_end_name(r.tEnd));
        CHECK(!aGot || a->got == r.key, "what the attacker holds is the key, if anything");
        printf("residual: taker jammed at the giver, attacker close, button pressed against the warning: the taker said '%s'; "
               "the attacker %s the key\n",
               skey_end_name(r.tEnd), aGot ? "got" : "did not get");
        delete a;
    }

    /* 4. Recon giver; the attacker plays its own TAKE beep near the giver: two TAKE beeps, stop */
    {
        int safe = 0, stopped = 0, taken = 0;
        for (int i = 0; i < 20; ++i) {
            Opt o;
            o.loss = 0.1;
            Setup s;
            Run r;
            setup(s, o);
            Attacker *a = add_attacker(s, true, -35);
            run_until_over(s, o, r, a);
            bool aGot = !a->got.empty();
            safe += !aGot;
            stopped += r.gEnd == SKEY_E_TWO_TAKERS || r.gEnd == SKEY_E_ABORTED;
            taken += r.took == r.key;
            delete a;
        }
        printf("attack: a speaker near a Recon giver plays its own TAKE beep: stopped %d/20, the taker got it %d, the attacker 0\n",
               stopped, taken);
        CHECK(safe == 20, "attacker took the key %d times", 20 - safe);
    }

    /* 5. Recon giver; the attacker's HELLO, its speaker out of earshot: the giver answers the
     * taker's beep only; the taker gets the key, the attacker nothing */
    {
        int ok = 0, safe = 0;
        for (int i = 0; i < 20; ++i) {
            Opt o;
            o.loss = 0.1;
            Setup s;
            Run r;
            setup(s, o);
            Attacker *a = add_attacker(s, false, -35);
            run_until_over(s, o, r, a);
            bool aGot = !a->got.empty();
            safe += !aGot;
            ok += r.took == r.key;
            delete a;
        }
        printf("attack: a radio-only attacker against a Recon giver: the taker got the key %d/20, the attacker 0\n", ok);
        CHECK(safe == 20 && ok == 20, "ok %d safe %d", ok, safe);
    }

    /* 6. A fake giver: an OUI SPY of the attacker's, with the attacker's key, beeps near the taker
     * before the real one; the real giver's beep comes while the taker shows the wrong key: two
     * givers, nothing taken. And an OFFER with the real sid but the attacker's keys: never believed. */
    {
        Opt o;
        o.giveAt = 4000;
        o.acceptDelay = 6000;   /* a user who reads the fingerprint */
        Setup s;
        Run r;
        setup(s, o);
        Dev *F = add(s.w, "fake giver", false);
        F->g = new skey_giver_t();
        s.w.ear[F->id][s.T->id] = true;
        std::string fakeKey = made_key();
        skey_give_start(F->g, &F->io, fakeKey.c_str(), 6, 6, false, s.w.now);
        F->onTick = [F]() {
            if (skey_give_ready(F->g, F->w->now)) skey_give_button(F->g, F->w->now);
        };
        bool sawFake = false;
        while (s.w.now < 120000 && !over(s)) {
            user(s, o, r);
            if (s.T->t->state == SKEY_T_ASK && !strcmp(s.T->t->key, fakeKey.c_str())) sawFake = true;
            step(s.w);
        }
        finish(s, r);
        CHECK(r.took.empty() && r.tEnd == SKEY_E_TWO_GIVERS, "fake giver: taker %s, took %s", skey_end_name(r.tEnd),
              r.took.empty() ? "nothing" : (r.took == fakeKey ? "THE FAKE KEY" : "the real key"));
        printf("attack: a fake giver beeps first (its key shown: %s), then the real one: taker %s, nothing taken\n", sawFake ? "yes" : "no",
               skey_end_name(r.tEnd));
    }
    {
        /* the attacker sends OFFER pieces with the real session's sid and its own keys, all along */
        int ok = 0;
        for (int i = 0; i < 10; ++i) {
            Opt o;
            o.loss = 0.1;
            Setup s;
            Run r;
            setup(s, o);
            Dev *F = add(s.w, "offer forger", false);
            F->anyChannel = true;
            std::vector<uint8_t> junk(SKEY_OFFER_LEN);
            for (auto &b : junk) b = (uint8_t)g_rng();
            int cur = 0;
            F->onTick = [&s, F, &junk, &cur]() {
                if (!s.started || s.G->g->state == SKEY_G_DONE || s.w.now % 30) return;
                uint8_t f[SKEY_FRAME_MAX];
                int idx = cur++ % 6, off = idx * SKEY_PIECE, n = std::min(SKEY_PIECE, SKEY_OFFER_LEN - off);
                f[0] = 'O', f[1] = 'K', f[2] = SKEY_VER, f[3] = SKEY_M_OFFER;
                memcpy(f + 4, s.G->g->sid, 4);
                memset(f + 8, 0, 4);
                f[12] = (uint8_t)idx, f[13] = 6;
                junk[0] = s.G->g->offer[0];
                memcpy(f + SKEY_HDR, junk.data() + off, (size_t)n);
                io_send(F, f, SKEY_HDR + n);
            };
            while (s.w.now < 120000 && !over(s)) {
                user(s, o, r);
                step(s.w);
            }
            finish(s, r);
            ok += r.took == r.key;
        }
        printf("attack: forged OFFER pieces under the real sid, one every 30 ms: the taker still got the real key %d/10\n", ok);
        CHECK(ok >= 8, "forged offers: %d/10", ok);
    }

    /* 7. Replay: a whole session's frames and beeps, recorded, played to a new taker and a new
     * giver at the same pace: the taker answers the old OFFER, but the old CONF and KEY are for
     * the old tid (stop); the giver's new session matches nothing old */
    {
        Opt o;
        o.loss = 0.0;
        Setup rec;
        Run r0;
        setup(rec, o);
        struct Ev {
            uint32_t at;
            int kind;   /* 0 frame, 1 beep */
            std::vector<uint8_t> data;
        };
        std::vector<Ev> evs;
        size_t sentSeen = 0, beepSeen = 0;
        while (rec.w.now < 120000 && !over(rec)) {
            user(rec, o, r0);
            step(rec.w);
            for (; sentSeen < rec.w.sent.size(); ++sentSeen) evs.push_back({ rec.w.now, 0, rec.w.sent[sentSeen] });
            for (; beepSeen < rec.w.beeps.size(); ++beepSeen)
                evs.push_back({ rec.w.now, 1, std::vector<uint8_t>(rec.w.beeps[beepSeen].pl.begin(), rec.w.beeps[beepSeen].pl.end()) });
        }
        finish(rec, r0);
        CHECK(r0.took == r0.key, "the recorded session");

        /* a new taker, the old session played at it from a speaker and a radio */
        World w;
        Dev *T = add(w, "new taker", true);
        T->t = new skey_taker_t();
        T->channel = 1;
        Dev *P = add(w, "player", false);
        P->anyChannel = true;
        w.ear[P->id][T->id] = true;
        skey_take_start(T->t, &T->io, 0);
        size_t k = 0;
        bool asked = false;
        while (w.now < 120000 && T->t->state != SKEY_T_DONE) {
            for (; k < evs.size() && evs[k].at <= w.now; ++k) {
                if (evs[k].kind == 0) {
                    /* only the giver's frames: a replayed taker would be someone else */
                    if (evs[k].data[3] == SKEY_M_OFFER || evs[k].data[3] == SKEY_M_CONF || evs[k].data[3] == SKEY_M_KEY) {
                        int ch = P->channel;
                        P->channel = 6;
                        io_send(P, evs[k].data.data(), (int)evs[k].data.size());
                        P->channel = ch;
                    }
                } else if ((evs[k].data[0] >> 6) == SKEY_B_GIVE)
                    io_beep(P, evs[k].data.data());
            }
            asked |= T->t->state == SKEY_T_ASK;
            step(w);
        }
        CHECK(!asked && T->t->end != SKEY_E_TAKEN, "replay to a taker: %s", skey_end_name(T->t->end));
        printf("replay: the old session played to a new taker: %s, no key\n", skey_end_name(T->t->end));

        /* a new giver (new keys, new sid), the old taker's frames and beeps played at it */
        World w2;
        Dev *G = add(w2, "new giver", true);
        G->g = new skey_giver_t();
        Dev *P2 = add(w2, "player", false);
        w2.ear[P2->id][G->id] = true;
        std::string key2 = made_key();
        skey_give_start(G->g, &G->io, key2.c_str(), 6, 6, true, 0);
        k = 0;
        while (w2.now < 100000 && G->g->state != SKEY_G_DONE) {
            for (; k < evs.size() && evs[k].at <= w2.now; ++k) {
                if (evs[k].kind == 0) {
                    if (evs[k].data[3] == SKEY_M_HELLO || evs[k].data[3] == SKEY_M_ACK) io_send(P2, evs[k].data.data(), (int)evs[k].data.size());
                } else if ((evs[k].data[0] >> 6) == SKEY_B_TAKE)
                    io_beep(P2, evs[k].data.data());
            }
            step(w2);
        }
        CHECK(G->g->sel < 0 && G->g->end != SKEY_E_GIVEN, "replay to a giver: answered %d, %s", G->g->sel, skey_end_name(G->g->end));
        printf("replay: the old taker played to a new giver: answered no one (%s)\n", skey_end_name(G->g->end));
    }

    /* 8. Floors: a GIVE beep heard at -75 dBFS (a board across the room) is not heard by a taker
     * whose floor is -60; the one held next to it is */
    {
        Opt o;
        o.giveAt = 3000;
        Setup s;
        Run r;
        setup(s, o);
        s.T->t->levelMin = -60.0f;
        Dev *F = add(s.w, "far giver", false);
        F->g = new skey_giver_t();
        s.w.ear[F->id][s.T->id] = true;
        s.w.level[F->id][s.T->id] = -75.0f;
        std::string farKey = made_key();
        skey_give_start(F->g, &F->io, farKey.c_str(), 6, 6, false, 0);
        while (s.w.now < 120000 && !over(s)) {
            user(s, o, r);
            step(s.w);
        }
        finish(s, r);
        CHECK(r.took == r.key, "with a far giver beeping: taker %s", skey_end_name(r.tEnd));
        printf("floor: a giver across the room (-75 dBFS) beeping too; the taker's floor -60: the near one's key taken: %s\n",
               r.took == r.key ? "yes" : "no");
    }

    /* 9. A tampered KEY (one bit) is let go; the real one opens: the giver's KEY frames reach the
     * taker only through a relay that flips a bit in the first */
    {
        Opt o;
        Setup s;
        Run r;
        setup(s, o);
        Dev *M = add(s.w, "bit flipper", false);
        M->anyChannel = true;
        M->channel = 6;
        int gid = s.G->id, tid = s.T->id;
        s.w.drop = [gid, tid](int from, int to, const uint8_t *f, int) { return from == gid && to == tid && f[3] == SKEY_M_KEY; };
        int flipped = 0, passed = 0;
        M->onRadio = [M, &flipped, &passed](const uint8_t *f, int n, int) {
            if (n != SKEY_HDR + SKEY_KEY_LEN || f[3] != SKEY_M_KEY) return;
            std::vector<uint8_t> v(f, f + n);
            if (!flipped) v[SKEY_HDR + 5] ^= 0x10, ++flipped;
            else ++passed;
            io_send(M, v.data(), n);
        };
        while (s.w.now < 120000 && !over(s)) {
            user(s, o, r);
            step(s.w);
        }
        finish(s, r);
        CHECK(flipped && passed && r.took == r.key, "a flipped KEY: %s (flipped %d, passed %d)", skey_end_name(r.tEnd), flipped, passed);
        printf("tamper: a KEY with one bit flipped let go, the next one opened: %s\n", r.took == r.key ? "yes" : "no");
    }
}

int main()
{
    printf("frames: OFFER %d bytes (%d pieces), HELLO %d (%d), CONF %d (%d), KEY %d, ACK %d; a frame at most %d bytes\n", SKEY_OFFER_LEN,
           (SKEY_OFFER_LEN + SKEY_PIECE - 1) / SKEY_PIECE, SKEY_HELLO_LEN, (SKEY_HELLO_LEN + SKEY_PIECE - 1) / SKEY_PIECE, SKEY_CONF_LEN,
           (SKEY_CONF_LEN + SKEY_PIECE - 1) / SKEY_PIECE, SKEY_KEY_LEN, SKEY_ACK_LEN, SKEY_FRAME_MAX);
    printf("state: giver %zu bytes, taker %zu bytes\n", sizeof(skey_giver_t), sizeof(skey_taker_t));
    test_handover();
    test_listener();
    test_attackers();
    printf("%d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
