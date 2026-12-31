// north_test: true north from a few steps of steady walking (lib/recon_shell/src/north_core.c), fed as
// fox_fix.cpp feeds it: a look every 100 ms at the GPS in use (its fix, speed and course) and the IMU's
// yaw, through walks made up with noise. The phone's GPS (fixes back-dated by their age) and the Recon's
// onboard receiver alone (RMC's speed and course, each fix as it arrives, no phone at all) under the
// same rule. A steady walk learns within 4.5 to 6 s and again every 4.5 s or more, each north within
// 4 deg of the truth (the course a few degrees out at each fix) (around north too, and with the yaw's count many turns along); a noiseless walk
// exactly. Standing, a slow walk, spinning while walking or standing, a long curve, a weaving course,
// a GPS that gives no course, a poor fix, fixes that stop coming (the last one still in use) and too
// few fixes never learn; after a turn, nothing until a new steady run has gone 4.5 s; a stalled loop
// starts a new run. Bad numbers never learn.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <vector>

#include "north_core.h"

static int fails = 0, checks = 0;
static int s_learns;        // learns checked against the truth with noise
static double s_worst;      // and the furthest any was from it, deg
#define CHECK(c)                                                    \
    do {                                                            \
        checks++;                                                   \
        if (!(c)) {                                                 \
            fails++;                                                \
            printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c);      \
        }                                                           \
    } while (0)

static double wrap180(double d)
{
    d = fmod(d, 360.0);
    if (d >= 180) d -= 360;
    if (d < -180) d += 360;
    return d;
}

struct Rng {
    uint64_t s;
    double u()
    {
        s ^= s << 13, s ^= s >> 7, s ^= s << 17;
        return (double)(s >> 11) * (1.0 / 9007199254740992.0);
    }
    double pm(double a) { return (2 * u() - 1) * a; }
};

// A walk: what the world does at t seconds, and how the GPS and the IMU tell it.
struct Walk {
    std::function<double(double)> heading = [](double) { return 62.0; };   // where the Recon points, deg true (a running count)
    std::function<double(double)> course;                                   // where it goes (default: where it points)
    std::function<double(double)> speed = [](double) { return 1.3; };      // m/s
    double north = 137.3;          // the IMU's offset: yaw = heading - north (+ drift)
    double drift = 0;              // deg/s the gyro drifts
    double yaw_base = 0;           // the yaw's running count, turns along
    bool phone = true;             // phone: fixes back-dated by their age; onboard: taken as they arrive
    double fix_every = 1.0, crs_noise = 3, yaw_noise = 1.5, spd_noise = 0.1, acc = 5;
    bool has_course = true;        // false: a GPS that gives no course (an older C5)
    double secs = 30;
    double gap_from = -1, gap_to = -1;       // no fixes taken in this span
    double stall_from = -1, stall_to = -1;   // no looks in this span (the shell loop stalled)
};

struct Learn {
    double t;                      // s into the walk
    float north, metres;
};

static std::vector<Learn> walk(const Walk &W, uint64_t seed)
{
    Rng r{ seed * 0x9E3779B97F4A7C15ull + 1 };
    struct Fix { double taken, arrives; float mps, crs; };
    std::vector<Fix> fixes;
    for (double tf = 0; tf <= W.secs; tf += W.fix_every) {
        if (W.gap_from >= 0 && tf >= W.gap_from && tf < W.gap_to) continue;
        Fix f;
        f.taken = tf;
        f.arrives = tf + (W.phone ? 0.2 + r.u() * 0.5 : 0.03 + r.u() * 0.06);
        f.mps = (float)fmax(0.0, W.speed(tf) + r.pm(W.spd_noise));
        double c = (W.course ? W.course(tf) : W.heading(tf)) + r.pm(W.crs_noise);
        f.crs = W.has_course ? (float)fmod(fmod(c, 360.0) + 360.0, 360.0) : -1.0f;
        fixes.push_back(f);
    }
    const uint32_t t0 = 100000;    // millis() at the walk's start
    const double fresh = W.phone ? 10.0 : 5.0;   // rb_gps.cpp: how long the fix in use stays in use
    north_walk_t w;
    north_walk_reset(&w);
    std::vector<Learn> out;
    size_t k = 0;
    bool have = false;
    for (int i = 0; i * 0.1 <= W.secs; i++) {
        double t = i * 0.1;
        while (k < fixes.size() && fixes[k].arrives <= t) k++, have = true;
        if (W.stall_from >= 0 && t >= W.stall_from && t < W.stall_to) continue;
        const Fix *f = have ? &fixes[k - 1] : nullptr;
        int motion = f && t - f->arrives < fresh;   // gpsMotion: a fix in use, with a speed (its course may be none)
        uint32_t ms = t0 + (uint32_t)lround(t * 1000);
        uint32_t fix_ms = f ? t0 + (uint32_t)lround((W.phone ? f->taken : f->arrives) * 1000) : 0;
        float yaw = (float)(W.yaw_base + W.heading(t) - W.north + W.drift * t + r.pm(W.yaw_noise));
        float north = -1, metres = -1;
        if (north_walk_look(&w, ms, motion, f ? f->mps : -1, f ? f->crs : -1, fix_ms, (float)W.acc, yaw, &north,
                            &metres))
            out.push_back({ t, north, metres });
    }
    return out;
}

// Every learn within tol of the truth (the offset at the run's middle when the gyro drifts), apart by
// NORTH_WALK_MS at least; how many.
static int all_near(const Walk &W, const std::vector<Learn> &L, double tol, const char *what)
{
    int bad = 0;
    for (size_t i = 0; i < L.size(); i++) {
        double truth = W.north - W.drift * (L[i].t - NORTH_WALK_MS / 2000.0);
        double off = wrap180(L[i].north - truth);
        if (tol > 1) s_learns++, s_worst = fmax(s_worst, fabs(off));
        if (fabs(off) > tol || L[i].north < 0 || L[i].north >= 360) {
            if (bad++ < 3) printf("  %s: at %.1f s north %.2f, the truth %.2f\n", what, L[i].t, L[i].north, truth);
        }
        if (i && L[i].t - L[i - 1].t < NORTH_WALK_MS / 1000.0 - 1e-6) {
            if (bad++ < 3) printf("  %s: learns %.1f s apart\n", what, L[i].t - L[i - 1].t);
        }
    }
    return bad;
}

int main()
{
    // ---- a steady walk, the phone's GPS: learns in 4.5 to 6 s, again every 4.5 s or more, within 3 deg
    for (uint64_t s = 1; s <= 40; s++) {
        Walk W;
        W.north = 360.0 * Rng{ s * 0x9E3779B97F4A7C15ull + 7 }.u();
        W.heading = [s](double) { return 17.0 + 7.3 * (double)s; };
        std::vector<Learn> L = walk(W, s);
        CHECK(L.size() >= 5 && L[0].t >= 4.5 && L[0].t < 6.0);
        CHECK(all_near(W, L, 4.0, "phone walk") == 0);
        CHECK(L.size() && L[0].metres > 1.3 * 4.5 * 0.85 && L[0].metres < 1.3 * 6.0 * 1.15);
    }
    // ---- the same on the Recon's onboard GPS alone: RMC's speed and course, each fix as it arrives
    for (uint64_t s = 1; s <= 40; s++) {
        Walk W;
        W.phone = false;
        W.north = 360.0 * Rng{ (s + 100) * 0x9E3779B97F4A7C15ull + 7 }.u();
        W.heading = [s](double) { return 300.0 - 6.1 * (double)s; };
        W.speed = [](double) { return 1.0; };
        W.crs_noise = 4;
        W.acc = 6;   // its hdop x 5
        std::vector<Learn> L = walk(W, s + 100);
        CHECK(L.size() >= 5 && L[0].t >= 4.5 && L[0].t < 6.0);
        CHECK(all_near(W, L, 4.0, "onboard walk") == 0);
    }
    // ---- around north: courses either side of 0, the yaw's count twenty turns along, north near 360
    for (bool phone : { true, false }) {
        Walk W;
        W.phone = phone;
        W.heading = [](double) { return 0.5; };
        W.yaw_base = 7200;
        W.north = 359.2;
        std::vector<Learn> L = walk(W, phone ? 7 : 8);
        CHECK(L.size() >= 5 && all_near(W, L, 4.0, "around north") == 0);
    }
    // ---- no noise: the course exactly (true heading = yaw + north reads it)
    {
        Walk W;
        W.heading = [](double) { return 200.0; };
        W.north = 123.4;
        W.yaw_base = -1080;
        W.crs_noise = W.yaw_noise = W.spd_noise = 0;
        std::vector<Learn> L = walk(W, 3);
        CHECK(L.size() >= 5 && all_near(W, L, 0.01, "exact") == 0);
        CHECK(L.size() && fabs(wrap180(W.yaw_base + 200.0 - 123.4 + L[0].north - 200.0)) < 0.01);
    }
    // ---- the gyro drifting half a degree a second: north as it was at the run's middle
    {
        Walk W;
        W.drift = 0.5;
        std::vector<Learn> L = walk(W, 4);
        CHECK(L.size() >= 5 && all_near(W, L, 4.0, "drift") == 0);
    }
    // ---- running (3 m/s) learns too; a fix of 15 m does, of 30 m never
    {
        Walk W;
        W.speed = [](double) { return 3.0; };
        CHECK(walk(W, 5).size() >= 5);
        W.speed = [](double) { return 1.3; };
        W.acc = 15;
        CHECK(walk(W, 5).size() >= 5);
        W.acc = 30;
        CHECK(walk(W, 5).empty());
    }

    // ---- never: standing (the course random or none), a slow walk, spins, a curve, a weaving course
    for (bool phone : { true, false }) {
        for (uint64_t s = 1; s <= 10; s++) {
            Walk W;
            W.phone = phone;
            W.secs = 60;
            W.speed = [](double) { return 0.25; };
            W.spd_noise = 0.2;
            W.crs_noise = 180;                                   // a still GPS's course: anywhere
            CHECK(walk(W, s).empty());
            W.has_course = false;
            CHECK(walk(W, s).empty());
            W.has_course = true;
            W.crs_noise = 0;                                     // or held where it was
            CHECK(walk(W, s).empty());
            // a slow walk, steady as can be
            W.speed = [](double) { return 0.6; };
            W.spd_noise = 0.05;
            W.crs_noise = 2;
            CHECK(walk(W, s).empty());
            // spinning on the spot
            W.speed = [](double) { return 0.2; };
            W.heading = [](double t) { return 62.0 + 90.0 * t; };
            CHECK(walk(W, s).empty());
            // spinning the Recon while walking a straight line
            W.speed = [](double) { return 1.3; };
            W.course = [](double) { return 62.0; };
            W.heading = [](double t) { return 62.0 + 40.0 * t; };
            CHECK(walk(W, s).empty());
            // a long curve, the Recon pointed ahead: 8 deg a second
            W.course = nullptr;
            W.heading = [](double t) { return 62.0 + 8.0 * t; };
            CHECK(walk(W, s).empty());
            // a weaving course (+-15 deg every 6 s), the Recon held steady, or following it
            W.heading = [](double) { return 62.0; };
            W.course = [](double t) { return 62.0 + 15.0 * sin(2 * M_PI * t / 6.0); };
            CHECK(walk(W, s).empty());
            W.heading = W.course;
            W.course = nullptr;
            CHECK(walk(W, s).empty());
        }
    }
    // ---- no course from the GPS in use (an older C5): nothing, however steady (the 20 m learner's)
    {
        Walk W;
        W.phone = false;
        W.has_course = false;
        CHECK(walk(W, 9).empty());
    }
    // ---- the fixes stop at 3 s and the last stays in use (10 s on the phone, 5 onboard): nothing
    for (bool phone : { true, false }) {
        Walk W;
        W.phone = phone;
        W.gap_from = 3;
        W.gap_to = 1e9;
        W.secs = 14;
        CHECK(walk(W, 10).empty());
    }
    // ---- few fixes: one in 2 s learns once four are in; one in 3.5 s never
    {
        Walk W;
        W.fix_every = 2.0;
        std::vector<Learn> L = walk(W, 11);
        CHECK(!L.empty() && L[0].t >= 6.0 && all_near(W, L, 4.0, "sparse") == 0);
        W.fix_every = 3.5;
        CHECK(walk(W, 11).empty());
    }
    // ---- a turn: east, then 90 deg left over 2 s at 15 s, then north. The course lagging the turn
    // by a second as a phone's does. Nothing from 15.5 s until a new run has gone 4.5 s.
    for (bool phone : { true, false }) {
        Walk W;
        W.phone = phone;
        W.heading = [](double t) { return t < 15 ? 90.0 : t < 17 ? 90.0 - 45.0 * (t - 15) : 0.0; };
        W.course = [W](double t) { return W.heading(t - 1.0); };
        std::vector<Learn> L = walk(W, 12);
        int before = 0, after = 0, between = 0;
        for (const Learn &l : L) {
            if (l.t <= 15.5) before++;
            else if (l.t < 17.0 + 4.5) between++;
            else after++;
        }
        CHECK(before >= 2 && after >= 1 && between == 0);
        CHECK(all_near(W, L, 4.0, "turn") == 0);
    }
    // ---- the loop stalls 4 s mid-walk: a new run after it, nothing that spans the stall
    {
        Walk W;
        W.stall_from = 10;
        W.stall_to = 14;
        std::vector<Learn> L = walk(W, 13);
        int across = 0, after = 0;
        for (const Learn &l : L) {
            if (l.t >= 14 && l.t < 14 + 4.5) across++;
            if (l.t >= 18.5) after++;
        }
        CHECK(across == 0 && after >= 2 && all_near(W, L, 4.0, "stall") == 0);
    }

    // ---- bad numbers: no learn, and the run starts over
    {
        north_walk_t w;
        north_walk_reset(&w);
        float n = -1, m = -1;
        const float nan = NAN, inf = INFINITY;
        uint32_t ms = 5000;
        for (int i = 0; i < 100; i++, ms += 100) {   // 10 s of steady walking, but every 7th look is bad
            float crs = 40, yaw = 10, mps = 1.2f;
            switch (i % 7) {
            case 3: crs = nan; break;
            case 6: yaw = inf; break;
            default: break;
            }
            CHECK(!north_walk_look(&w, ms, 1, mps, crs, ms - 300, 5, yaw, &n, &m));
        }
        CHECK(n == -1 && m == -1);
        for (float crs : { -1.0f, 360.5f, nan })
            CHECK(!north_walk_look(&w, ms, 1, 1.2f, crs, ms, 5, 0, &n, &m) && !w.on);
        CHECK(!north_walk_look(&w, ms, 1, nan, 40, ms, 5, 0, &n, &m) && !w.on);
        CHECK(!north_walk_look(&w, ms, 1, 1.2f, 40, ms, nan, 0, &n, &m) && !w.on);
        CHECK(!north_walk_look(&w, ms, 0, 1.2f, 40, ms, 5, 0, &n, &m) && !w.on);   // no motion
        // a run with nowhere to put the answer still learns, and then runs on
        int got = 0;
        for (int i = 0; i < 100; i++, ms += 100) got += north_walk_look(&w, ms, 1, 1.2f, 40, ms - ms % 1000, 5, 10, nullptr, nullptr);
        CHECK(got == 2);
        // a fix taken just after the look (it came in as the look was taken) is not stale
        north_walk_reset(&w);
        got = 0;
        for (int i = 0; i < 60; i++, ms += 100) {
            uint32_t fix = ms - ms % 1000 + 1000;   // up to a second ahead
            got += north_walk_look(&w, ms, 1, 1.2f, 40, fix, 5, 10, &n, nullptr);
        }
        CHECK(got == 1 && fabs(wrap180(n - 30.0)) < 0.01);
    }

    printf("%d checks, %d failed; %d noisy learns, the furthest %.2f deg from the truth\n", checks, fails, s_learns, s_worst);
    return fails ? 1 : 0;
}
