// drone_pick_test.cpp - SKY SPY's drones on the map (lib/recon_shell/src/drone_pick_core.c): live as
// SKY SPY's header counts it (heard within the time given, 60 s: DASH_LIVE_MS), never a minute
// longer; SKY SPY's list order (first heard most lately at the top, then by address), across the
// clock's wrap; the map opening on the first live drone with a position, else the first live one;
// next and previous round the ends, every live drone once a lap, from a drone gone quiet or gone
// from the table to the one after where it was; the header's count; the band's lines for every case
// (no live drone, a quiet one, one with no position yet, no GPS fix here, its pilot), whole at the
// band's 32 characters for the widest values there are, never cut at any width, nothing lost.
//
//   test/host/run_tests.sh
#include "drone_pick_core.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <string>
#include <vector>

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

static const uint32_t LIVE = 60000;   /* DASH_LIVE_MS */
static const int COLS = 32;           /* the band: 266 px less its edges, 8 px a character at size 2 */

struct D {
    std::string key;
    uint32_t first, last;
    bool pos;
};

static std::vector<dp_drone_t> view(const std::vector<D> &v)
{
    std::vector<dp_drone_t> o;
    for (const D &d : v) o.push_back({ d.key.c_str(), d.first, d.last, d.pos });
    return o;
}

static std::string lower(std::string s)
{
    for (char &c : s) c = (char)tolower((unsigned char)c);
    return s;
}

/* The model: the live ones, sorted as SKY SPY lists them. */
static std::vector<int> model(const std::vector<D> &v, uint32_t now)
{
    std::vector<int> o;
    for (int i = 0; i < (int)v.size(); ++i)
        if (now - v[i].last < LIVE) o.push_back(i);
    std::stable_sort(o.begin(), o.end(), [&](int a, int b) {
        uint32_t aa = now - v[a].first, ab = now - v[b].first;
        if (aa != ab) return aa < ab;
        return lower(v[a].key) < lower(v[b].key);
    });
    return o;
}

static std::vector<int> order(const std::vector<D> &v, uint32_t now)
{
    std::vector<dp_drone_t> d = view(v);
    int out[DP_MAX];
    int k = dp_order(d.data(), (int)d.size(), now, LIVE, out);
    return std::vector<int>(out, out + k);
}

static int step(const std::vector<D> &v, uint32_t now, const char *cur, uint32_t cf, int dir)
{
    std::vector<dp_drone_t> d = view(v);
    return dp_step(d.data(), (int)d.size(), now, LIVE, cur, cf, dir);
}

static int first(const std::vector<D> &v, uint32_t now)
{
    std::vector<dp_drone_t> d = view(v);
    return dp_first(d.data(), (int)d.size(), now, LIVE);
}

static int place(const std::vector<D> &v, uint32_t now, const char *cur, int *count)
{
    std::vector<dp_drone_t> d = view(v);
    return dp_place(d.data(), (int)d.size(), now, LIVE, cur, count);
}

/* The band: its lines joined by '|', and each line's ink as a letter. */
static std::string band(const dp_info_t &in, std::string *inks = nullptr, int cols = COLS)
{
    char l[DP_LINES][DP_LINE_LEN];
    uint8_t ink[DP_LINES];
    int n = dp_lines(&in, cols, l, ink);
    std::string s;
    if (inks) inks->clear();
    for (int i = 0; i < n; ++i) {
        if (i) s += '|';
        s += l[i];
        if (inks) *inks += "NQDOPH"[ink[i]];   /* name, quiet, data, nOte, pilot, head */
    }
    return s;
}

static std::string words(const std::string &s)
{
    std::string o;
    bool sp = true;
    for (char c : s) {
        if (c == ' ' || c == '|') {
            if (!sp) o += ' ';
            sp = true;
        } else {
            o += c;
            sp = false;
        }
    }
    while (!o.empty() && o.back() == ' ') o.pop_back();
    return o;
}

static size_t longest(const std::string &s)
{
    size_t best = 0, run = 0;
    for (char c : s) {
        run = c == ' ' ? 0 : run + 1;
        best = std::max(best, run);
    }
    return best;
}

static std::string bare(const std::string &s)
{
    std::string o;
    for (char c : s)
        if (c != ' ' && c != '|') o += c;
    return o;
}

static dp_info_t info(const char *name)
{
    dp_info_t in;
    memset(&in, 0, sizeof in);
    in.name = name;
    in.live = true;
    in.live_ms = LIVE;
    return in;
}

/* A point m metres north of lat, lon. */
static double north(double lat, double m) { return lat + m / 111194.93; }

int main()
{
    const uint32_t T = 5000000;

    /* 1. live: heard within the minute, as SKY SPY's "N LIVE" (now - last < DASH_LIVE_MS) */
    CHECK(dp_live(T, T, LIVE), "heard now: not live");
    CHECK(dp_live(T, T - 59999, LIVE), "heard 59.999 s ago: not live");
    CHECK(!dp_live(T, T - 60000, LIVE), "heard 60 s ago: live");
    CHECK(!dp_live(T, T - 3600000, LIVE), "heard an hour ago: live");
    CHECK(dp_live(20000, 0xFFFFFFFFu - 30000, LIVE), "heard 50 s before now across the clock's wrap: not live");
    CHECK(!dp_live(20000, 0xFFFFFFFFu - 50000, LIVE), "heard 70 s before now across the wrap: live");

    /* 2. the order: SKY SPY's list, first heard most lately at the top; quiet ones left out */
    std::vector<D> v = {
        { "aa:00:00:00:00:01", T - 50000, T - 1000, true },    /* first heard 50 s ago */
        { "aa:00:00:00:00:02", T - 10000, T - 2000, true },    /* 10 s ago: the top */
        { "aa:00:00:00:00:03", T - 90000, T - 61000, true },   /* quiet a minute and a second */
        { "aa:00:00:00:00:04", T - 30000, T - 500, false },    /* no position */
        { "aa:00:00:00:00:05", T - 30000, T - 100, true },     /* first heard with 04: after it by address */
    };
    std::vector<int> o = order(v, T);
    CHECK((o == std::vector<int>{ 1, 3, 4, 0 }), "order %d %d %d %d (%d)", o.size() > 0 ? o[0] : -1, o.size() > 1 ? o[1] : -1,
          o.size() > 2 ? o[2] : -1, o.size() > 3 ? o[3] : -1, (int)o.size());
    int count = -1;
    CHECK(place(v, T, "aa:00:00:00:00:02", &count) == 1 && count == 4, "the top one is not 1 of 4");
    CHECK(place(v, T, "AA:00:00:00:00:01", &count) == 4, "an address in capitals is not the same drone");
    CHECK(place(v, T, "aa:00:00:00:00:03", &count) == 0 && count == 4, "a quiet drone has a place among the live");
    CHECK(place(v, T, "", &count) == 0 && place(v, T, nullptr, &count) == 0, "no drone has a place");

    /* 3. the drone the map opens on: the first live one with a position */
    CHECK(first(v, T) == 1, "opens on %d, not the top one (it has a position)", first(v, T));
    std::vector<D> np = v;
    np[1].pos = false;
    CHECK(first(np, T) == 4, "with the top one placeless: %d, not the next with a position", first(np, T));
    for (D &d : np) d.pos = false;
    CHECK(first(np, T) == 1, "none with a position: %d, not the top one", first(np, T));
    std::vector<D> quiet = v;
    for (D &d : quiet) d.last = T - 61000;
    CHECK(first(quiet, T) == -1 && step(quiet, T, "aa:00:00:00:00:01", T - 50000, 1) == -1, "none live, yet one picked");
    CHECK(first({}, T) == -1 && step({}, T, nullptr, 0, -1) == -1, "an empty table, yet one picked");

    /* 4. next and previous, round the ends */
    CHECK(step(v, T, "aa:00:00:00:00:02", 0, 1) == 3, "next after the top");
    CHECK(step(v, T, "aa:00:00:00:00:01", 0, 1) == 1, "next after the last is not the top");
    CHECK(step(v, T, "aa:00:00:00:00:02", 0, -1) == 0, "previous before the top is not the last");
    CHECK(step(v, T, "aa:00:00:00:00:05", 0, -1) == 3, "previous");
    CHECK(step(v, T, nullptr, 0, 1) == 1 && step(v, T, "", 0, -1) == 0, "from none: the first, or the last");
    std::vector<D> one = { { "bb:00:00:00:00:01", T - 5000, T - 10, true } };
    CHECK(step(one, T, "bb:00:00:00:00:01", 0, 1) == 0 && step(one, T, "bb:00:00:00:00:01", 0, -1) == 0, "one drone: not itself");
    /* a drone gone quiet (03, first heard 90 s ago, under all of them): next the top, previous the last */
    CHECK(step(v, T, "aa:00:00:00:00:03", T - 90000, 1) == 1, "next from a quiet one at the bottom");
    CHECK(step(v, T, "aa:00:00:00:00:03", T - 90000, -1) == 0, "previous from a quiet one at the bottom");
    /* gone from the table, first heard 20 s ago: between 02 (10 s) and 04 (30 s) */
    CHECK(step(v, T, "cc:00:00:00:00:09", T - 20000, 1) == 3, "next from a gone drone is not the one under where it was");
    CHECK(step(v, T, "cc:00:00:00:00:09", T - 20000, -1) == 1, "previous from a gone drone is not the one over it");
    /* first heard with 04 and 05 (30 s), its address between theirs */
    CHECK(step(v, T, "aa:00:00:00:00:045", T - 30000, 1) == 4, "a gone drone's place by address");

    /* 5. random tables against the model: the order, and next / previous each a lap of every live one */
    srand(11);
    int bad = 0;
    for (int r = 0; r < 3000; ++r) {
        uint32_t now = (uint32_t)rand() * 7919u;   /* anywhere, the clock's wrap included */
        int n = rand() % 14;
        std::vector<D> t;
        std::vector<int> used;                     /* DASH keys each drone once */
        for (int i = 0; i < n; ++i) {
            int id;
            do id = rand() % 40;
            while (std::find(used.begin(), used.end(), id) != used.end());
            used.push_back(id);
            char k[24];
            snprintf(k, sizeof k, "%s:%02x", rand() % 2 ? "AA" : "aa", id);
            uint32_t f = now - (uint32_t)(rand() % 200) * 1000u;   /* first-heard ties often */
            uint32_t l = now - (uint32_t)(rand() % 120000);
            t.push_back({ k, f, l, rand() % 3 != 0 });
        }
        std::vector<int> want = model(t, now), got = order(t, now);
        if (got != want) {
            ++bad;
            continue;
        }
        if (want.empty()) {
            if (first(t, now) != -1) ++bad;
            continue;
        }
        int f = first(t, now), wf = want[0];
        for (int i : want)
            if (t[i].pos) { wf = i; break; }
        if (f != wf) ++bad;
        for (int dir = -1; dir <= 1; dir += 2) {
            std::vector<int> seen;
            const char *cur = t[want[0]].key.c_str();
            for (size_t s = 0; s < want.size(); ++s) {
                int nx = step(t, now, cur, 0, dir);
                if (nx < 0) break;
                seen.push_back(nx);
                cur = t[nx].key.c_str();
            }
            /* a lap: every live drone once, in the order (reversed for previous), back at the start */
            std::vector<int> lap;
            for (size_t s = 1; s <= want.size(); ++s)
                lap.push_back(want[(dir > 0 ? s : want.size() - s) % want.size()]);
            /* duplicate addresses step as one: compare by address */
            bool same = seen.size() == lap.size();
            for (size_t s = 0; same && s < lap.size(); ++s) same = lower(t[seen[s]].key) == lower(t[lap[s]].key);
            if (!same) ++bad;
        }
    }
    CHECK(!bad, "%d of 3000 random tables differ from the model", bad);

    /* 6. distances as the map's scale bar writes them */
    char d[24];
    struct { double m; const char *s; } ds[] = { { 0, "0M" }, { 449.6, "450M" }, { 999.4, "999M" }, { 1000, "1.0KM" },
                                                { 1249, "1.2KM" }, { 9940, "9.9KM" }, { 10000, "10KM" },
                                                { 20015087, "20015KM" }, { NAN, "?" }, { -1, "?" } };
    for (auto &e : ds) {
        dp_dist(d, sizeof d, e.m);
        CHECK(!strcmp(d, e.s), "%.1f m written %s, not %s", e.m, d, e.s);
    }
    double m = dp_dist_m(51.5, -0.12, north(51.5, 450), -0.12);
    CHECK(fabs(m - 450) < 0.5, "450 m north measured %.2f m", m);
    CHECK(fabs(dp_dist_m(0, 0, 0, 180) - 20015086.8) < 1, "half the world measured %.1f m", dp_dist_m(0, 0, 0, 180));

    /* 7. the band */
    std::string inks;
    dp_info_t none = info(nullptr);
    CHECK(band(none, &inks) == "NO LIVE DRONES|NONE HEARD IN THE LAST 60S" && inks == "HO", "no drone: %s %s",
          band(none).c_str(), inks.c_str());

    const double la = 51.5, lo = -0.12;
    dp_info_t a = info("1581F5FBD239A00000BE");
    a.pos = true;
    a.lat = north(la, 450);
    a.lon = lo;
    a.alt = 120.9f;                     /* SKY SPY's row: 120M */
    a.spd = 12.4f;
    a.me = true;
    a.mlat = la;
    a.mlon = lo;
    a.pilot = true;
    a.plat = north(la, -300);
    a.plon = lo;
    CHECK(band(a, &inks) == "1581F5FBD239A00000BE|ALT 120M  12M/S  450M AWAY|PILOT 300M AWAY" && inks == "NDP",
          "a live drone: %s %s", band(a).c_str(), inks.c_str());
    dp_info_t b = a;
    b.me = false;                       /* this Recon without a fix: the pilot from the drone */
    CHECK(band(b, &inks) == "1581F5FBD239A00000BE|ALT 120M  12M/S  NO GPS FIX|PILOT 750M FROM THE DRONE" && inks == "NDP",
          "no fix here: %s", band(b).c_str());
    dp_info_t c = a;
    c.pos = false;                      /* nothing from it but its ID and its pilot */
    CHECK(band(c, &inks) == "1581F5FBD239A00000BE|NO POSITION FROM THIS DRONE YET|PILOT 300M AWAY" && inks == "NOP",
          "no position: %s %s", band(c).c_str(), inks.c_str());
    c.me = false;
    CHECK(band(c) == "1581F5FBD239A00000BE|NO POSITION FROM THIS DRONE YET|PILOT 51.49730 -0.12000", "no position, no fix: %s",
          band(c).c_str());
    dp_info_t q = a;
    q.live = false;                     /* gone quiet: when it was heard, and its pilot */
    q.ago_ms = 125000;
    CHECK(band(q, &inks) == "1581F5FBD239A00000BE|LAST HEARD 2M AGO|PILOT 300M AWAY" && inks == "QOP", "quiet: %s %s",
          band(q).c_str(), inks.c_str());
    dp_info_t e = a;
    e.pilot = false;                    /* no pilot sent: no line for it */
    e.alt = -12.7f;
    e.spd = NAN;
    CHECK(band(e) == "1581F5FBD239A00000BE|ALT -12M  0M/S  450M AWAY", "no pilot: %s", band(e).c_str());

    /* the widest of everything: never wider than the width, nothing lost; at the band's 32
     * characters, at most four lines for anything Remote ID can send (an altitude of -1000 to
     * 31767 m, a speed to 254.25 m/s) under a name DASH can give (23 characters at most) */
    const char *names[] = { "1581F5FBD239A00000BE", "aa:bb:cc:dd:ee:ff", "MY NEIGHBOURS BIG DRONE", "ABCDEFGHIJKLMNOPQRSTUVW",
                            "THIS NAME IS FAR LONGER THAN ANY ALIAS DASH KEEPS", "" };
    const float alts[] = { 0, -1e9f, 1e9f, NAN, 31767, -1000 };
    const float spds[] = { 0, 254.25f, 1e9f, NAN, -5 };
    const double far[][2] = { { 0.001, 0 }, { -89.9, 179.9 }, { 89.9, -179.9 }, { 0, 180 } };
    int wide = 0, lost = 0, tall = 0;
    for (const char *nm : names)
        for (float al : alts)
            for (float sp : spds)
                for (auto &f : far)
                    for (int k = 0; k < 16; ++k) {
                        dp_info_t x = info(nm);
                        x.live = k & 1;
                        x.pos = k & 2;
                        x.me = k & 4;
                        x.pilot = k & 8;
                        x.ago_ms = 86400000u * 40;
                        x.alt = al;
                        x.spd = sp;
                        x.mlat = f[0];
                        x.mlon = f[1];
                        x.plat = -f[0];
                        x.plon = -f[1];
                        for (int w = 8; w <= 60; ++w) {
                            char l[DP_LINES][DP_LINE_LEN];
                            uint8_t ik[DP_LINES];
                            int n = dp_lines(&x, w, l, ik);
                            std::string all;
                            for (int i = 0; i < n; ++i) {
                                if ((int)strlen(l[i]) > std::min(w, DP_LINE_LEN - 1)) ++wide;
                                all += std::string(i ? " " : "") + l[i];
                            }
                            bool real = strlen(nm) <= 23 && (isnan(al) || (al >= -1000 && al <= 31767)) &&
                                        (isnan(sp) || sp <= 254.25f);
                            if (w == COLS && real && (n == 0 || n > 4)) ++tall;
                            if (!n) continue;
                            /* the same lines at a width nothing wraps at: the words all there, or (a word
                             * longer than the width, split) every character of them in order */
                            std::string full = words(band(x, nullptr, DP_LINE_LEN - 1));
                            if (longest(full) <= (size_t)w ? words(all) != full : bare(all) != bare(full)) ++lost;
                        }
                    }
    CHECK(!wide, "%d lines wider than their width", wide);
    CHECK(!lost, "%d bands lost or changed words when wrapped", lost);
    CHECK(!tall, "%d bands at the band's 32 characters took more than four lines", tall);
    char l[DP_LINES][DP_LINE_LEN];
    uint8_t ik[DP_LINES];
    CHECK(dp_lines(&a, 7, l, ik) == 0, "a width under 8 is taken");

    /* 8. the header */
    char s[24];
    dp_status(s, sizeof s, 2, 3);
    CHECK(!strcmp(s, "2 OF 3 LIVE"), "%s", s);
    dp_status(s, sizeof s, 0, 3);
    CHECK(!strcmp(s, "3 LIVE"), "%s", s);
    dp_status(s, sizeof s, 0, 0);
    CHECK(!strcmp(s, "0 LIVE"), "%s", s);
    dp_status(s, sizeof s, 12, 12);
    CHECK(!strcmp(s, "12 OF 12 LIVE"), "%s", s);

    printf("drone_pick_test: %d checks, %d failed\n", checks, fails);
    return fails ? 1 : 0;
}
