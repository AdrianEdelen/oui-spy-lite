// mr60_agree_test: the radar kit's agreement (sensor-node/src/mr60_core.c; mr60_core.h, "The agreement"),
// the user: "we can have no false positives on mmwave detection", then "important".
//
// A simulated Seeed MR60BHA2 sends its frames (presence word, people, distance, heart and breathing,
// phases) at its own pace, each a byte at a time through the kit's own parser, and what the kit would
// report is read every 10 ms: someone there (mr60_present, which the LED, the SENSE and TRACK frames, the
// Grove block and the detection all follow), the people it reports, its SENSE text, Grove block and TRACK
// frame. Each "came" (nobody, then someone) is a detection, an alert and a notification on every board and
// app.
//
// Rooms with nobody in them, each run many times with other noise: empty; the radar's word blipping one
// frame at a time; a fan close by (its Doppler wild, a "heart rate" and "breathing" off it, garbage or a
// steady beat); an oscillating fan; a curtain swaying in a draught, and in gusts; ghosts hopping about the
// room; ghosts that hold still with garbage vitals close by; the radar's own start (a ghost walking in its
// first seconds); heart and breathing with no word, and far off; the link to the radar dropped and stale
// frames after it; its word stuck on with nothing placed; some at its slower pace. Every one: never a
// "came", nobody reported, for ten minutes a run.
//
// Real people: walking in at 1, 0.5 and 0.3 m/s, across its face, with noisy placings, with arm swing in
// its Doppler, at its slower pace; sitting close by since before it started (caught when it reads their
// heart and breathing); still far off since before it started (caught when they move); walking in and
// sitting ten minutes through the radar's "nobody" blips; its word only said on a change; two people; one
// beside a fan (the fan never reported); one through a room of ghosts and out again; one standing still
// whom it places in half its frames; one it stops placing as they sit still (held by its distance); one
// walking out with its word stuck on. Every one caught once, each time printed against the radar's own
// word; every one that leaves let go within MR60_LOSE_MS of the last placing, and never back.
//
// What it cannot tell from a person is printed too (LIMIT): something the radar calls a person that
// walks like one (a pet, a robot vacuum), and something living asleep close by.
//
// Run with "stress" for ten times the runs (a few hours of each room), "soak N" for N runs of each room.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "mr60_core.h"
#include "sense_core.h"

static int fails = 0, checks = 0;
#define CHECK(c)                                                    \
    do {                                                            \
        checks++;                                                   \
        if (!(c)) {                                                 \
            fails++;                                                \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);      \
        }                                                           \
    } while (0)
#define CHECKM(c, ...)                                              \
    do {                                                            \
        checks++;                                                   \
        if (!(c)) {                                                 \
            fails++;                                                \
            printf("FAIL %s:%d %s: ", __FILE__, __LINE__, #c);      \
            printf(__VA_ARGS__);                                    \
            printf("\n");                                           \
        }                                                           \
    } while (0)

static const float DOP = 0.1728f;   /* one Doppler step, m/s */
static const float PI = 3.14159265f;

static void putf(uint8_t *d, float f)
{
    uint32_t u;
    memcpy(&u, &f, 4);
    for (int i = 0; i < 4; i++) d[i] = (uint8_t)(u >> (8 * i));
}

static void putu(uint8_t *d, uint32_t u)
{
    for (int i = 0; i < 4; i++) d[i] = (uint8_t)(u >> (8 * i));
}

/* ------------------------------------------------------------------ the simulated radar */
struct Tg {
    float x, y, v;   /* metres across its face, metres out from it, m/s (+ away) */
};

/* What the radar says at a moment: nothing at all (its link dropped), its word (-1: says none), where it
 * places people (three at most, the first three), its distance, its heart and breathing rates (NAN: none);
 * whether the real person is among those it places. */
struct World {
    bool silent = false;
    int word = 0;
    std::vector<Tg> tg;
    float dist = NAN, hr = NAN, br = NAN;
    bool person = false;
};

/* How often it says each (ms); its word only on a change (as some radars do). The kit's loop held up
 * stall_ms of every stall_every from stall_from (its other work): what the radar says meanwhile waits in
 * its UART buffer and is read in one go after, every byte at that moment. */
struct Pace {
    uint32_t pres = 250, tg = 100, dist = 200, vit = 1000, phase = 50;
    bool on_change = false;
    uint32_t stall_every = 0, stall_ms = 0, stall_from = 0;
};

static Pace held_up(uint32_t every, uint32_t ms, uint32_t from = 0)
{
    Pace p;
    p.stall_every = every, p.stall_ms = ms, p.stall_from = from;
    return p;
}

static Pace slow_pace()
{
    Pace p;
    p.tg = 200, p.pres = 1000, p.dist = 500;
    return p;
}

typedef std::function<void(uint32_t t, std::mt19937 &g, World &w)> Scene;

/* The kit's UART buffer for the radar and the most its loop reads at a time (sensor-node/src/main.cpp:
 * Serial0.setRxBufferSize, radarTick's budget): bytes past a full buffer are lost. */
static const size_t KIT_RX = 2048, KIT_READ = 1024;

struct Radar {
    mr60_t m;
    uint16_t id = 1;
    std::vector<uint8_t> q;   /* waiting in the kit's buffer */
    uint32_t lost = 0;
    void frame(uint16_t type, const uint8_t *d, uint16_t len, uint32_t)
    {
        uint8_t f[8 + MR60_DATA_MAX + 1];
        size_t n = mr60_frame(f, sizeof f, id++, type, d, len);
        for (size_t i = 0; i < n; i++) {
            if (q.size() < KIT_RX) q.push_back(f[i]);
            else lost++;
        }
    }
    /* the kit's loop: what waits, read at now, KIT_READ at most */
    void read(uint32_t now)
    {
        size_t n = q.size() < KIT_READ ? q.size() : KIT_READ;
        for (size_t i = 0; i < n; i++) mr60_feed(&m, q[i], now);
        q.erase(q.begin(), q.begin() + (long)n);
    }
    void pres(int on, uint32_t now)
    {
        uint8_t d[2] = {(uint8_t)on, 0};
        frame(MR60_T_PRESENCE, d, 2, now);
    }
    void rate(uint16_t type, float v, uint32_t now)
    {
        uint8_t d[4];
        putf(d, v);
        frame(type, d, 4, now);
    }
    void dist(float metres, uint32_t now)
    {
        uint8_t d[8];
        putu(d, 1);
        putf(d + 4, metres * 100.0f);
        frame(MR60_T_DISTANCE, d, 8, now);
    }
    void tg(const std::vector<Tg> &p, uint32_t now)
    {
        uint8_t d[4 + 16 * 3];
        int n = p.size() < 3 ? (int)p.size() : 3;
        putu(d, (uint32_t)n);
        for (int i = 0; i < n; i++) {
            putf(d + 4 + 16 * i, p[i].x);
            putf(d + 8 + 16 * i, p[i].y);
            putu(d + 12 + 16 * i, (uint32_t)(int32_t)lroundf(p[i].v / DOP));
            putu(d + 16 + 16 * i, (uint32_t)i);
        }
        frame(MR60_T_TARGETS, d, (uint16_t)(4 + 16 * n), now);
    }
    void phase(uint32_t now)
    {
        uint8_t d[12];
        putf(d, 0.1f), putf(d + 4, 0.05f), putf(d + 8, 0.01f);
        frame(MR60_T_PHASES, d, 12, now);
    }
};

static float gauss(std::mt19937 &g, float s)
{
    std::normal_distribution<float> n(0.0f, s);
    return n(g);
}

static float uni(std::mt19937 &g, float lo, float hi)
{
    std::uniform_real_distribution<float> u(lo, hi);
    return u(g);
}

/* What a run of a scene came to: each came and went (the kit's clock, ms), the most people it reported,
 * whether its outputs ever disagreed with someone there, the alerts (a came after five minutes empty, the
 * kit's DET_NEW_GAP_MS, or the first), when it last placed the real person. */
struct Run {
    std::vector<uint32_t> came, went;
    int most = 0;
    int alerts = 0;
    bool outs_ok = true;
    uint32_t last_person = 0;
    uint32_t agreed = 0, lost = 0;   /* the kit's own counts: times someone agreed, times let go */
    uint32_t bytes_lost = 0;         /* lost to a full buffer while its loop was held up */
};

static const uint32_t T0 = 1000;   /* the kit's clock at the radar's first frame */

/* Runs scene for ms from the radar's first frame (scene time 0 = kit time T0), every 10 ms. each, when
 * given, sees the kit after each step. */
static Run run(const Scene &scene, uint32_t ms, uint32_t seed, Pace p = Pace(),
               const std::function<void(uint32_t t, const mr60_t &m)> &each = nullptr)
{
    Radar r;
    mr60_init(&r.m);
    std::mt19937 g(seed);
    Run out;
    uint32_t np = 0, nt = 0, nd = 0, nv = 0, nph = 0;
    int said = -2, was = 0;
    uint32_t gone_at = 0;
    for (uint32_t s = 0; s < ms; s += 10) {
        uint32_t t = T0 + s;
        World w;
        scene(s, g, w);
        if (!w.silent) {
            if (w.word >= 0 && (p.on_change ? w.word != said : s >= np)) {
                r.pres(w.word, t);
                said = w.word;
                np = s + p.pres;
            }
            if (s >= nt) {
                r.tg(w.tg, t);
                nt = s + p.tg;
                if (w.person) out.last_person = t;
            }
            if (s >= nd && !std::isnan(w.dist)) r.dist(w.dist, t), nd = s + p.dist;
            if (s >= nv) {
                if (!std::isnan(w.hr)) r.rate(MR60_T_HEART, w.hr, t);
                if (!std::isnan(w.br)) r.rate(MR60_T_BREATH, w.br, t);
                nv = s + p.vit;
            }
            if (s >= nph) r.phase(t), nph = s + p.phase;
        }
        bool stalled = p.stall_ms && s >= p.stall_from && (s - p.stall_from) % p.stall_every < p.stall_ms;
        if (stalled) {   /* the kit's loop held up: it reads nothing, says nothing */
            if (each) each(t, r.m);
            continue;
        }
        r.read(t);
        int now = mr60_present(&r.m, t);
        if (now && !was) {
            out.came.push_back(t);
            if (!gone_at || t - gone_at >= 300000) out.alerts++;
        }
        if (!now && was) out.went.push_back(t), gone_at = t;
        was = now;
        if (s % 100 == 0) {   /* what goes out: the same as someone there */
            float pp[MR60_TRK_MAX][3];
            int n = mr60_people(&r.m, t, pp, MR60_TRK_MAX);
            if (n > out.most) out.most = n;
            char text[SENSE_TEXT_MAX + 1];
            size_t tn = mr60_text(&r.m, t, -1, text, sizeof text);
            grove_radar_t gr;
            memset(&gr, 0, sizeof gr);
            mr60_grove(&r.m, t, -1, &gr);
            sense_track_t tk;
            memset(&tk, 0, sizeof tk);
            mr60_track(&r.m, t, &tk);
            bool said1 = tn && strstr(text, "\"pres\":1") != nullptr;
            if (said1 != (now == 1) || gr.pres != now || tk.pres != now || (!now && (n || gr.ntg || tk.ntg || gr.n || tk.n)))
                out.outs_ok = false;
        }
        if (each) each(t, r.m);
    }
    out.agreed = r.m.n_ok[MR60_OK_MOVED] + r.m.n_ok[MR60_OK_VITALS] + r.m.n_ok[MR60_OK_SAME];
    out.lost = r.m.n_lose;
    out.bytes_lost = r.lost;
    return out;
}

/* ------------------------------------------------------------------ rooms with nobody in them */
static void empty(uint32_t, std::mt19937 &, World &w) { w.word = 0; }

/* the radar's word blipping "someone" one frame now and then, a ghost placed with it */
static Scene blips()
{
    auto next = std::make_shared<uint32_t>(3000);
    return [next](uint32_t t, std::mt19937 &g, World &w) {
        if (t == 0) *next = 3000;
        w.word = 0;
        if (t >= *next && t < *next + 250) {
            w.word = 1;
            w.tg.push_back({uni(g, -2, 2), uni(g, 0.5f, 5), uni(g, -1, 1)});
        }
        if (t >= *next + 250) *next = t + (uint32_t)uni(g, 2000, 9000);
    };
}

/* a fan close by, its word on all the time (as bad as it gets): placed where it stands, its blades' Doppler
 * wild, the radar reading a "heart rate" and "breathing" off it */
static void fan_near(uint32_t, std::mt19937 &g, World &w)
{
    w.word = 1;
    w.tg.push_back({0.25f + gauss(g, 0.12f), 1.1f + gauss(g, 0.12f), uni(g, -3, 3)});
    w.dist = 1.12f + gauss(g, 0.08f);
    w.hr = uni(g, 40, 150);
    w.br = uni(g, 6, 35);
}

/* the same fan, the radar reading a steady beat off its blades as a heart rate and breathing */
static void fan_beat(uint32_t, std::mt19937 &g, World &w)
{
    w.word = 1;
    w.tg.push_back({0.25f + gauss(g, 0.05f), 1.0f + gauss(g, 0.05f), uni(g, -3, 3)});
    w.dist = 1.03f + gauss(g, 0.03f);
    w.hr = 72 + gauss(g, 0.8f);
    w.br = 18 + gauss(g, 0.4f);
}

/* an oscillating fan 2.5 m off: its head sweeping 12 s a turn, its blades' Doppler */
static void fan_swing(uint32_t t, std::mt19937 &g, World &w)
{
    float a = 2 * PI * (float)t / 12000.0f;
    w.word = 1;
    w.tg.push_back({0.3f * sinf(a) + gauss(g, 0.08f), 2.5f + 0.05f * cosf(a) + gauss(g, 0.08f), uni(g, -2.5f, 2.5f)});
    w.dist = 2.5f + gauss(g, 0.1f);
}

/* a curtain swaying in a draught 3.4 m off, its word on four fifths of the time */
static Scene curtain()
{
    auto on = std::make_shared<int>(1);
    auto flip = std::make_shared<uint32_t>(4000);
    return [on, flip](uint32_t t, std::mt19937 &g, World &w) {
        if (t == 0) *on = 1, *flip = 4000;
        if (t >= *flip) {
            *on = uni(g, 0, 1) < 0.8f;
            *flip = t + (uint32_t)uni(g, 2000, 8000);
        }
        float a = 2 * PI * (float)t / 3000.0f;
        w.word = *on;
        float x = -1.5f + 0.15f * sinf(a), y = 3.0f;
        float vx = 0.15f * 2 * PI / 3.0f * cosf(a);
        w.tg.push_back({x + gauss(g, 0.06f), y + gauss(g, 0.06f), vx * x / sqrtf(x * x + y * y) + gauss(g, 0.05f)});
        w.dist = sqrtf(x * x + y * y) + gauss(g, 0.05f);
    };
}

/* a curtain 2.2 m off in gusts: every few seconds it billows 0.35 m toward the radar in 0.7 s and falls back
 * in 1.5 s, the radar saying someone while it moves */
static Scene gusts()
{
    auto at = std::make_shared<uint32_t>(5000);
    return [at](uint32_t t, std::mt19937 &g, World &w) {
        if (t == 0) *at = 5000;
        float x = 1.0f, y0 = 2.0f, y = y0, v = 0;
        w.word = 0;
        if (t >= *at) {
            uint32_t k = t - *at;
            if (k < 700) y = y0 - 0.35f * (float)k / 700.0f, v = -0.5f, w.word = 1;
            else if (k < 2200) y = y0 - 0.35f + 0.35f * (float)(k - 700) / 1500.0f, v = 0.23f, w.word = 1;
            else *at = t + (uint32_t)uni(g, 4000, 12000);
        }
        w.tg.push_back({x + gauss(g, 0.05f), y + gauss(g, 0.05f), v * y / sqrtf(x * x + y * y) + gauss(g, 0.05f)});
        w.dist = sqrtf(x * x + y * y);
    };
}

/* ghosts (multipath, its own noise) hopping about the room, up to three placed at once with what is there */
static void add_ghosts(std::mt19937 &g, World &w)
{
    int n = (int)uni(g, 0, 3.99f);
    for (int i = 0; i < n && w.tg.size() < 3; i++) {
        float r = uni(g, 0.5f, 6.0f), a = uni(g, -PI / 3, PI / 3);
        w.tg.push_back({r * sinf(a), r * cosf(a), uni(g, -2, 2)});
    }
    if (std::isnan(w.dist)) w.dist = uni(g, 0.5f, 6.0f);
}

/* ghosts and nothing else, its word on all the time */
static void ghosts(uint32_t, std::mt19937 &g, World &w)
{
    w.word = 1;
    add_ghosts(g, w);
}

/* ghosts that hold still (a reflection off a cabinet, a chair close by), its word on and off, the radar
 * reading garbage heart and breathing off the near one */
static void ghosts_still(uint32_t t, std::mt19937 &g, World &w)
{
    w.word = (t / 3000) % 2 == 0;
    w.tg.push_back({0.2f + gauss(g, 0.02f), 1.0f + gauss(g, 0.02f), 0});
    w.tg.push_back({-2.0f + gauss(g, 0.03f), 4.0f + gauss(g, 0.03f), 0});
    w.dist = 1.02f + gauss(g, 0.02f);
    w.hr = uni(g, 40, 150);
    w.br = uni(g, 6, 35);
}

/* its own start: for its first 4.5 s it says someone and places a ghost walking straight at 1 m/s with a
 * heart rate; then nobody */
static void start_garbage(uint32_t t, std::mt19937 &g, World &w)
{
    if (t < 4500) {
        w.word = 1;
        float y = 5.0f - (float)t / 1000.0f;
        w.tg.push_back({0.2f + gauss(g, 0.03f), y + gauss(g, 0.03f), -1.0f});
        w.dist = y;
        w.hr = 70 + gauss(g, 1), w.br = 15 + gauss(g, 0.5f);
    } else {
        w.word = 0;
    }
}

/* heart and breathing as a person's, steady, with no word at all; then with its word on but placed still
 * 4 m off */
static void vitals_alone(uint32_t t, std::mt19937 &g, World &w)
{
    w.hr = 68 + gauss(g, 1.5f);
    w.br = 14 + gauss(g, 0.5f);
    w.dist = 1.0f + gauss(g, 0.03f);
    if (t < 300000) {
        w.word = -1;
    } else {
        w.word = 1;
        w.tg.push_back({0.5f + gauss(g, 0.02f), 4.0f + gauss(g, 0.02f), 0});
        w.dist = 4.0f;
    }
}

/* its link dropped and stale frames after: empty 20 s, silent 3.5 s, then its old word "someone" and the
 * person it last placed walking for 3.5 s (stale, from before), then nobody; again every 40 s */
static void stale(uint32_t t, std::mt19937 &g, World &w)
{
    uint32_t k = t % 40000;
    if (k < 20000) {
        w.word = 0;
    } else if (k < 23500) {
        w.silent = true;
    } else if (k < 27000) {
        w.word = 1;
        float y = 4.0f - (float)(k - 23500) / 1000.0f;
        w.tg.push_back({-0.5f + gauss(g, 0.03f), y + gauss(g, 0.03f), -1.0f});
        w.dist = y;
    } else {
        w.word = 0;
    }
}

/* its word stuck on "someone" with nothing placed */
static void stuck(uint32_t, std::mt19937 &, World &w) { w.word = 1; }

/* ------------------------------------------------------------------ real people */
/* Someone walking in from (x0, y0) to (x1, y1) at speed (m/s), from scene time at, then standing there;
 * its word "someone" 300 ms after they came into view (the radar's own); placed with noise sd; their
 * Doppler their speed toward or away (in its steps, as it reports it), swing (m/s) of arm and leg either
 * way on top; a blip of "nobody" now and then while they stand (1.2 s every 20 s, as on the bench). */
struct Walk {
    float x0, y0, x1, y1, speed;
    uint32_t at;
    float sd = 0.05f;
    bool blips = true;
    float swing = 0;
    float px(uint32_t t, float *y, float *v) const
    {
        float dx = x1 - x0, dy = y1 - y0, len = sqrtf(dx * dx + dy * dy);
        float s = (float)(t - at) / 1000.0f * speed;
        bool moving = s < len;
        if (!moving) s = len;
        float x = x0 + dx * s / len;
        *y = y0 + dy * s / len;
        float r = sqrtf(x * x + *y * *y);
        *v = moving ? (dx * x + dy * *y) / (len * r) * speed : 0.0f;
        return x;
    }
    bool there(uint32_t t) const { return t >= at; }
    bool inside(uint32_t t) const   /* inside its cone (55 degrees: its 60, less a margin) */
    {
        float y, v;
        float x = px(t, &y, &v);
        return fabsf(atan2f(x, y)) < 55 * PI / 180;
    }
    int word(uint32_t t) const
    {
        if (t < at + 300) return 0;
        if (blips && t > at + 15000 && (t - at) % 20000 < 1200) return 0;
        return 1;
    }
};

static void put_walk(const Walk &k, uint32_t t, std::mt19937 &g, World &w)
{
    if (!k.there(t)) return;
    float y, v;
    float x = k.px(t, &y, &v);
    /* the Doppler as it reports it: their speed, a step either way now and then, their swing */
    float dv = v + (uni(g, 0, 1) < 0.1f ? (uni(g, 0, 1) < 0.5f ? -DOP : DOP) : 0.0f);
    if (k.swing > 0 && v != 0) dv += uni(g, -k.swing, k.swing);
    w.tg.push_back({x + gauss(g, k.sd), y + gauss(g, k.sd), dv});
    w.person = true;
    float r = sqrtf(x * x + y * y) + gauss(g, k.sd);
    if (std::isnan(w.dist) || r < w.dist) w.dist = r;
}

static Scene walking(Walk k)
{
    return [k](uint32_t t, std::mt19937 &g, World &w) {
        w.word = k.word(t);
        put_walk(k, t, g, w);
    };
}

/* sitting still 0.9 m off since before it started; its heart and breathing read from 30 s on */
static void sitter(uint32_t t, std::mt19937 &g, World &w)
{
    w.word = 1;
    w.tg.push_back({0.1f + gauss(g, 0.03f), 0.9f + gauss(g, 0.03f), uni(g, 0, 1) < 0.05f ? DOP : 0.0f});
    w.person = true;
    w.dist = 0.91f + gauss(g, 0.02f);
    if (t >= 30000) {
        w.hr = 66 + 3 * sinf((float)t / 9000.0f) + gauss(g, 1.5f);
        w.br = 14 + sinf((float)t / 13000.0f) + gauss(g, 0.4f);
    }
}

/* still 3 m off since before it started; at 25 s they shift 0.9 m (0.5 m/s) */
static void still_far(uint32_t t, std::mt19937 &g, World &w)
{
    Walk k{0.5f, 3.0f, -0.3f, 3.4f, 0.5f, 25000};
    k.blips = false;
    w.word = 1;
    if (t < 25000) {
        w.tg.push_back({0.5f + gauss(g, 0.04f), 3.0f + gauss(g, 0.04f), 0});
        w.person = true;
        w.dist = 3.04f;
    } else {
        put_walk(k, t, g, w);
    }
}

/* one walking in beside a running fan */
static Scene with_fan(Walk k)
{
    return [k](uint32_t t, std::mt19937 &g, World &w) {
        w.word = 1;   /* the fan keeps it on anyway */
        put_walk(k, t, g, w);
        w.tg.push_back({-1.0f + gauss(g, 0.12f), 2.0f + gauss(g, 0.12f), uni(g, -3, 3)});
    };
}

/* walks in at 10 s, stays 10 s, walks out of its cone; its word stays on 20 s after (or ghosts keep it on) */
static Scene walk_out(bool ghosted)
{
    return [ghosted](uint32_t t, std::mt19937 &g, World &w) {
        Walk in{1.0f, 5.0f, 0.3f, 2.0f, 1.0f, 10000}, out{0.3f, 2.0f, 4.0f, 2.0f, 1.0f, 25000};
        in.blips = out.blips = false;
        w.word = ghosted || (t >= 10300 && t < 60000) ? 1 : 0;
        if (t < 25000) put_walk(in, t, g, w);
        else if (out.inside(t)) put_walk(out, t, g, w);
        if (ghosted) add_ghosts(g, w);
    };
}

/* walks in and stands 2.5 m off; standing, it places them in only half its frames */
static void patchy(uint32_t t, std::mt19937 &g, World &w)
{
    Walk k{1.0f, 5.5f, 0.3f, 2.5f, 1.0f, 10000};
    k.blips = false;
    w.word = k.word(t);
    if (t < 14000 || uni(g, 0, 1) < 0.5f) put_walk(k, t, g, w);
}

/* walks in and sits 3 m off; from 20 s it places them no more (it may stop placing someone who holds
 * still), its word and its distance on them; at 300 s they get up and walk out, its word on 30 s more */
static void unplaced(uint32_t t, std::mt19937 &g, World &w)
{
    Walk in{1.0f, 5.5f, 0.2f, 3.0f, 1.0f, 10000}, out{0.2f, 3.0f, 6.0f, 3.5f, 1.0f, 300000};
    in.blips = out.blips = false;
    if (t < 300000) {
        w.word = in.word(t);
        if (t < 20000) put_walk(in, t, g, w);
        else w.dist = 3.0f + gauss(g, 0.05f);
    } else {
        w.word = t < 330000 ? 1 : 0;
        if (out.inside(t)) put_walk(out, t, g, w);
    }
}

/* ------------------------------------------------------------------ the checks */
static int SEEDS_EMPTY = 10, SEEDS_PERSON = 10;

static void nobody_there(const char *name, const Scene &scene, int seeds, Pace p = Pace())
{
    const uint32_t ms = 600000;
    int came = 0, alerts = 0, most = 0;
    bool outs = true;
    for (int s = 1; s <= seeds; s++) {
        Run r = run(scene, ms, (uint32_t)(s * 7919 + strlen(name)), p);
        came += (int)r.came.size(), alerts += r.alerts;
        if (r.most > most) most = r.most;
        outs = outs && r.outs_ok;
    }
    CHECKM(came == 0 && alerts == 0 && most == 0 && outs, "%s: came %d alerts %d people %d", name, came, alerts, most);
    printf("AGREE nobody   %-44s %5.1f h: came %d, alerts %d, people reported %d\n", name,
           (double)ms * seeds / 3600000.0, came, alerts, most);
}

/* What a real person must come to: caught once (came times) at word_ms + bound_ms at the latest, never
 * before the radar's word at word_ms (scene time); seen_ms, when they came into view. */
struct Want {
    uint32_t seen_ms, word_ms, bound_ms;
    int came = 1;
};

static double median(std::vector<double> v)
{
    std::sort(v.begin(), v.end());
    return v.empty() ? NAN : v[v.size() / 2];
}

static std::vector<Run> someone(const char *name, const Scene &scene, uint32_t ms, Want want, Pace p = Pace())
{
    std::vector<Run> runs;
    std::vector<double> aw, as;
    int missed = 0, late = 0, twice = 0, outs = 0;
    for (int s = 0; s < SEEDS_PERSON; s++) {
        Run r = run(scene, ms, 104729 + (uint32_t)strlen(name) + 31 * (uint32_t)s, p);
        runs.push_back(r);
        if (r.came.empty()) {
            missed++;
            continue;
        }
        double w = ((double)r.came[0] - T0 - want.word_ms) / 1000.0;
        aw.push_back(w);
        as.push_back(((double)r.came[0] - T0 - want.seen_ms) / 1000.0);
        if (r.came[0] - T0 < want.word_ms || r.came[0] - T0 > want.word_ms + want.bound_ms) late++;
        if ((int)r.came.size() != want.came) twice++;
        if (!r.outs_ok) outs++;
    }
    CHECKM(missed == 0 && late == 0 && twice == 0 && outs == 0, "%s: missed %d, outside its bound %d, came other than %d times %d, outputs %d",
           name, missed, late, want.came, twice, outs);
    std::vector<double> sorted = aw;
    std::sort(sorted.begin(), sorted.end());
    if (!sorted.empty())
        printf("AGREE someone  %-44s after its word %5.2f %5.2f %5.2f s (fastest, median, slowest), %5.2f s after into view\n",
               name, sorted.front(), median(aw), sorted.back(), median(as));
    return runs;
}

/* Gone: each run let go once within MR60_LOSE_MS of the last placing (and MR60_HOLD_WIN_MS: a ghost right
 * where they were heading holds them no longer, and a frame), never back. */
static void gone(const char *name, const std::vector<Run> &runs, uint32_t word_off_ms)
{
    int bad = 0;
    std::vector<double> after;
    for (const Run &r : runs) {
        if (r.went.size() != 1 || r.came.size() != 1 || r.went[0] > r.last_person + MR60_LOSE_MS + MR60_HOLD_WIN_MS + 250) {
            bad++;
            continue;
        }
        after.push_back(((double)r.went[0] - r.last_person) / 1000.0);
    }
    CHECKM(bad == 0, "%s: %d runs held on or came back", name, bad);
    std::sort(after.begin(), after.end());
    if (!after.empty()) {
        printf("AGREE gone     %-44s %5.2f %5.2f %5.2f s after it last placed them", name, after.front(), median(after), after.back());
        if (word_off_ms) printf(" (its word on %.1f s more)", ((double)word_off_ms + T0 - runs[0].last_person) / 1000.0);
        printf("\n");
    }
}

/* held: one came, never went, through to the end; the kit agreed them once and never let them go (no
 * flicker between two samples) */
static void held(const char *name, const std::vector<Run> &runs)
{
    int bad = 0;
    for (const Run &r : runs) bad += r.came.size() != 1 || !r.went.empty() || r.agreed != 1 || r.lost != 0;
    CHECKM(bad == 0, "%s: %d runs let them go", name, bad);
    printf("AGREE held     %-44s %d of %d runs held throughout\n", name, (int)runs.size() - bad, (int)runs.size());
}

/* What it cannot tell from a person: printed, not checked. */
static void limit(const char *name, const Scene &scene, uint32_t ms, uint32_t word_ms)
{
    Run r = run(scene, ms, 7, Pace());
    if (r.came.empty()) printf("LIMIT          %-44s not caught\n", name);
    else printf("LIMIT          %-44s caught as a person, %.2f s after its word\n", name, ((double)r.came[0] - T0 - word_ms) / 1000.0);
}

/* The radar's own clock rules: nothing in its first seconds, its old word dropped after its link drops. */
static void warm_rules()
{
    /* someone walking in as it starts: not before MR60_WARM_MS, then as soon as they agree after it */
    Walk k{0.0f, 6.0f, 0.0f, 0.8f, 0.8f, 1000};
    k.blips = false;
    Run r = run(walking(k), 15000, 3);
    CHECK(!r.came.empty() && r.came[0] - T0 >= MR60_WARM_MS && r.came[0] - T0 <= MR60_WARM_MS + 1500);
    /* standing still since before it started, its word on: never in the warm, never after without more */
    Walk st{0.4f, 2.0f, 0.4f, 2.0f, 1.0f, 0};
    st.blips = false;
    r = run(walking(st), 60000, 4);
    CHECK(r.came.empty());
    /* a person agreed, then its link drops 3.5 s: gone at once with nothing placing them, not back in
     * its warm, back once they move again */
    Walk w{1.0f, 5.5f, 0.2f, 1.5f, 1.0f, 8000};
    w.blips = false;
    auto drop = [w](uint32_t t, std::mt19937 &g, World &o) {
        if (t >= 20000 && t < 23500) {
            o.silent = true;
            return;
        }
        o.word = w.word(t);
        if (t < 30000) {
            put_walk(w, t, g, o);
        } else {
            Walk on{0.2f, 1.5f, -0.8f, 2.5f, 0.8f, 30000};
            on.blips = false;
            put_walk(on, t, g, o);
        }
    };
    uint32_t warm_bad = 0;
    r = run(drop, 40000, 5, Pace(), [&](uint32_t t, const mr60_t &m) {
        if (t >= T0 + 23500 && t < T0 + 23500 + MR60_WARM_MS && mr60_present(&m, t)) warm_bad++;
    });
    CHECK(warm_bad == 0);
    CHECK(r.came.size() == 2 && r.went.size() == 1);
    CHECK(r.went.size() == 1 && r.went[0] - T0 <= 20000 + MR60_LOSE_MS + 10);
    CHECK(r.came.size() == 2 && r.came[1] - T0 >= 30000);
    printf("AGREE warm     nothing in its first %.0f s, nor in its first %.0f s after its link dropped\n", MR60_WARM_MS / 1000.0,
           MR60_WARM_MS / 1000.0);
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "stress")) SEEDS_EMPTY = 100, SEEDS_PERSON = 100;
    if (argc > 2 && !strcmp(argv[1], "soak")) SEEDS_EMPTY = atoi(argv[2]);   /* rooms only, that many runs */
    const int E = SEEDS_EMPTY;
    printf("Rooms with nobody in them (%d runs of 10 min each, other noise each run):\n", E);
    nobody_there("empty", empty, E);
    nobody_there("its word blipping, a ghost with it", blips(), E);
    nobody_there("fan close by, garbage vitals off it", fan_near, E);
    nobody_there("fan close by, a steady beat off it", fan_beat, E);
    nobody_there("oscillating fan", fan_swing, E);
    nobody_there("curtain in a draught", curtain(), E);
    nobody_there("curtain in gusts", gusts(), E);
    nobody_there("ghosts hopping about", ghosts, E);
    nobody_there("still ghosts, garbage vitals close", ghosts_still, E);
    nobody_there("its own start", start_garbage, E);
    nobody_there("vitals alone, then far off", vitals_alone, E);
    nobody_there("link dropped, stale frames after", stale, E);
    nobody_there("its word stuck on, nothing placed", stuck, E);
    nobody_there("fan close by, its slower pace", fan_near, E, slow_pace());
    nobody_there("ghosts hopping, its slower pace", ghosts, E, slow_pace());
    nobody_there("curtain in gusts, its slower pace", gusts(), E, slow_pace());
    /* the kit's loop held up (its other work): frames read in one go after, all at one moment */
    nobody_there("its word blipping, kit held up 0.3 s in 2", blips(), E, held_up(2000, 300));
    nobody_there("fan close by, kit held up 0.3 s in 2", fan_near, E, held_up(2000, 300));
    nobody_there("curtain in a draught, kit held up 0.3 s in 2", curtain(), E, held_up(2000, 300));
    nobody_there("ghosts hopping, kit held up 0.3 s in 2", ghosts, E, held_up(2000, 300));
    nobody_there("still ghosts, kit held up 0.3 s in 2", ghosts_still, E, held_up(2000, 300));
    nobody_there("ghosts hopping, kit held up 2.5 s in 20", ghosts, E, held_up(20000, 2500));

    printf("Real people (%d runs each; from 10 s on, after its first seconds):\n", SEEDS_PERSON);
    Walk w1{1.0f, 5.5f, 0.2f, 1.5f, 1.0f, 10000};
    someone("walking in at 1 m/s", walking(w1), 40000, {10000, 10300, 1500});
    Walk w2 = w1;
    w2.speed = 0.5f;
    someone("walking in at 0.5 m/s", walking(w2), 40000, {10000, 10300, 2000});
    Walk w3 = w1;
    w3.speed = 0.3f;
    someone("walking in at 0.3 m/s", walking(w3), 60000, {10000, 10300, 3000});
    Walk w4{-2.5f, 3.0f, 2.5f, 3.0f, 1.0f, 10000};
    someone("crossing its face at 3 m, 1 m/s", walking(w4), 30000, {10000, 10300, 1500});
    Walk w5 = w1;
    w5.sd = 0.15f;
    someone("walking in, placings 15 cm out", walking(w5), 40000, {10000, 10300, 2500});
    Walk w6 = w1;
    w6.swing = 1.5f;
    someone("walking in, arm swing 1.5 m/s in its Doppler", walking(w6), 40000, {10000, 10300, 2000});
    Walk w7 = w4;
    w7.swing = 1.5f;
    someone("crossing, arm swing 1.5 m/s in its Doppler", walking(w7), 30000, {10000, 10300, 2000});
    Walk w8 = w1;
    w8.blips = false;   /* (at its slower pace its blips are two "nobody" frames: gone and back, as its word says) */
    someone("walking in at 1 m/s, its slower pace", walking(w8), 40000, {10000, 10300, 2500}, slow_pace());
    held("sitting 0.9 m off, held by its track and vitals",
         someone("sitting 0.9 m off since before it started", sitter, 120000, {0, 5000, 40000}));
    someone("still 3 m off since before it started", still_far, 40000, {25000, 25000, 2500});
    held("walked in, sitting 10 min, its blips",
         someone("walked in, sitting 10 min, its blips", walking(w1), 620000, {10000, 10300, 1500}));
    Pace ch;
    ch.on_change = true;
    Walk w9 = w1;
    w9.blips = false;
    someone("walking in, its word only on a change", walking(w9), 40000, {10000, 10300, 1500}, ch);
    Walk a{1.0f, 5.5f, 0.2f, 1.5f, 1.0f, 10000}, b{-2.0f, 5.0f, -0.8f, 2.0f, 1.0f, 15000};
    a.blips = b.blips = false;
    std::vector<Run> two = someone("two walking in, 5 s apart",
                                   [a, b](uint32_t t, std::mt19937 &g, World &w) {
                                       w.word = a.word(t);
                                       put_walk(a, t, g, w);
                                       put_walk(b, t, g, w);
                                   },
                                   40000, {10000, 10300, 1500});
    int both = 0;
    for (const Run &r : two) both += r.most == 2;
    CHECK(both == (int)two.size());
    Walk wf{1.5f, 5.0f, 1.0f, 1.5f, 1.0f, 10000};
    wf.blips = false;
    int fan_drawn = 0;
    run(with_fan(wf), 60000, 11, Pace(), [&](uint32_t t, const mr60_t &m) {
        float pp[MR60_TRK_MAX][3];
        int n = mr60_people(&m, t, pp, MR60_TRK_MAX);
        for (int i = 0; i < n; i++)
            if (hypotf(pp[i][0] + 1.0f, pp[i][1] - 2.0f) < 0.6f) fan_drawn++;
    });
    CHECK(fan_drawn == 0);
    someone("walking in beside a running fan", with_fan(wf), 40000, {10000, 10000, 1800});
    printf("AGREE fan      %-44s reported as a person %d times in a minute\n", "the fan beside them", fan_drawn);
    gone("walked out, its word stuck on", someone("walks in, walks out, its word stuck on", walk_out(false), 120000, {10000, 10300, 1500}),
         60000);
    gone("walked out of a room of ghosts", someone("walks in through a room of ghosts", walk_out(true), 600000, {10000, 10000, 2000}), 0);
    held("standing, placed in half its frames", someone("walks in, stands, placed half the time", patchy, 600000, {10000, 10300, 1500}));
    gone("got up and walked out after", someone("sits 3 m off, then it places them no more", unplaced, 360000, {10000, 10300, 1500}),
         330000);
    /* the kit's loop held up: still caught, still held */
    someone("walking in, kit held up 0.3 s in 2", walking(w1), 40000, {10000, 10300, 2000}, held_up(2000, 300));
    std::vector<Run> full = someone("walking in, kit held up 2.5 s as they come", walking(w1), 60000, {10000, 10300, 4000},
                                    held_up(20000, 2500, 10500));
    int overflowed = 0;
    for (const Run &r : full) overflowed += r.bytes_lost > 0;
    CHECK(overflowed == (int)full.size());   /* its buffer did fill: frames were lost */
    held("sitting 0.9 m off, kit held up 0.3 s in 2",
         someone("sitting 0.9 m off, kit held up 0.3 s in 2", sitter, 120000, {0, 5000, 40000}, held_up(2000, 300)));
    held("walked in, sitting 10 min, kit held up 0.3 s in 2",
         someone("walked in, sitting 10 min, kit held up 0.3 s in 2", walking(w1), 620000, {10000, 10300, 2000}, held_up(2000, 300)));
    held("walked in, sitting 10 min, kit held up 2.5 s in 20",
         someone("walked in, sitting 10 min, kit held up 2.5 s in 20", walking(w1), 620000, {10000, 10300, 1500}, held_up(20000, 2500, 15000)));

    printf("What it cannot tell from a person:\n");
    Walk pet{-1.5f, 4.0f, 1.5f, 1.0f, 0.6f, 10000};
    pet.blips = false;
    limit("a pet or a robot vacuum on the move", walking(pet), 30000, 10300);
    limit("something alive asleep 1 m off", [](uint32_t, std::mt19937 &g, World &w) {
        w.word = 1;
        w.tg.push_back({0.2f + gauss(g, 0.02f), 1.0f + gauss(g, 0.02f), 0});
        w.dist = 1.02f;
        w.hr = 90 + gauss(g, 1.5f);
        w.br = 22 + gauss(g, 0.5f);
    }, 60000, 5000);

    warm_rules();

    printf("%d/%d checks passed\n", checks - fails, checks);
    return fails ? 1 : 0;
}
