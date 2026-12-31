#pragma once
// dash_track.h - a drone's path on the Recon's own map (rb_dash.cpp, drawn by app_dash.cpp):
// plain functions, nothing from Arduino, so the host tests check them
// (test/host/dash_track_test.cpp).
//
// The map kept the last 24 points of each drone, about the last half minute of a flight, where
// drone-mesh-mapper draws every fix of it. Now the whole flight is kept:
//  - a point once the drone has moved 3 m from the last one (a hovering drone's GPS noise is
//    not a path);
//  - a new flight after 5 min with no fix (the phone app's flight gap, local_mesh.dart), counted
//    from the last fix taken, not the last point: a drone hovering for ten minutes is still on
//    the same flight;
//  - a fix older than the newest one taken (another node's late report of it, its time in the
//    report's extension) moves neither the drone nor its path: drone-mesh-mapper draws such a
//    fix where it lands, and its line zigzags back (the app has dropped them since 0.2.220);
//  - a point the drone reached after 10 s or more with no fix is marked (nobody saw the drone fly
//    the stretch to it, the straight line is a guess); the map draws the whole path as one solid
//    line all the same, as the user wants a drone's track;
//  - past DASH_TRK_MAX points every other point of the older half goes, so the whole flight
//    stays drawn, its start included, ever coarser at the old end.
#include <math.h>
#include <stddef.h>
#include <stdint.h>

#define DASH_TRK_MOVE_M    3.0
#define DASH_TRK_FLIGHT_MS 300000UL   // 5 min with no fix: the next fix starts a new flight
#define DASH_TRK_GAP_MS    10000UL    // 10 s with no fix: the stretch is not seen
#define DASH_TRK_MAX       8000       // points kept a flight (12 B each, PSRAM)
#define DASH_TRK_FIRST     64         // the first allocation, doubled as the flight grows
#define DASH_TRK_LATE_DS   300        // tenths: a fix up to 30 s older than the newest is late

struct DashTrkPt {
    int32_t lat7, lon7;   // 1e-7 degrees, as the mesh carries them (a float is 0.7 m out here)
    uint8_t gap;          // the drone reached it after 10 s or more with no fix
};

struct DashTrk {
    DashTrkPt *pt;        // the flight's points, oldest first (the caller's allocator)
    uint32_t n, cap;
    uint32_t lastFixMs;   // millis() of the newest fix taken, 0: none yet
    uint32_t flights;     // flights begun (the first fix is the first)
    uint16_t best;        // the newest fix time taken, tenths of a second past the hour
    uint8_t haveBest;     // best is set
    uint8_t runs;         // the drone's fix clock was seen to move forward
};

typedef void *(*dash_trk_realloc_t)(void *p, size_t n);

// Metres between two points (haversine).
static inline double dash_trk_dist_m(double la1, double lo1, double la2, double lo2)
{
    const double r = 6371000.0, k = M_PI / 180.0;
    double dla = (la2 - la1) * k, dlo = (lo2 - lo1) * k;
    double a = sin(dla / 2) * sin(dla / 2) + cos(la1 * k) * cos(la2 * k) * sin(dlo / 2) * sin(dlo / 2);
    return 2 * r * atan2(sqrt(a), sqrt(1 - a));
}

// Whether a fix taken at fixDs (tenths of a second past the UTC hour; 0xFFFF or 36000 and up:
// the drone gave none) is late: older than the newest one taken, once the drone's clock was
// seen to move (one that never moves it is taken as its reports come). A clock set back 30 s
// or more is taken, and the order starts again from it. The hour's turn is no step back.
// (local_mesh.dart _staleFix, in tenths.)
static inline bool dash_trk_late(DashTrk *t, uint16_t fixDs)
{
    if (fixDs >= 36000) return false;
    if (!t->haveBest) {
        t->best = fixDs;
        t->haveBest = 1;
        return false;
    }
    int d = ((int)fixDs - (int)t->best + 54000) % 36000 - 18000;   // tenths newer than the newest
    if (d > 0) {
        if (d < 6000) t->runs = 1;
        t->best = fixDs;
        return false;
    }
    if (t->runs && d > -DASH_TRK_LATE_DS) return true;
    if (d <= -DASH_TRK_LATE_DS) t->best = fixDs;
    return false;
}

// Thins the older half: every other point of it goes (the first stays), their gap marks
// carried to the next point kept.
static inline void dash_trk_thin(DashTrk *t)
{
    if (t->n < 4) return;
    uint32_t half = t->n / 2, w = 1;
    uint8_t carry = 0;
    for (uint32_t r = 1; r < t->n; ++r) {
        if (r < half && (r % 2) == 1) {
            carry |= t->pt[r].gap;
            continue;
        }
        t->pt[w] = t->pt[r];
        t->pt[w].gap |= carry;
        carry = 0;
        ++w;
    }
    t->n = w;
}

// A fix taken (not late) at nowMs: the drone's path moves on. Returns true when the path
// changed (a point added, or a new flight begun).
static inline bool dash_trk_add(DashTrk *t, double lat, double lon, uint32_t nowMs, dash_trk_realloc_t ra)
{
    if (!nowMs) nowMs = 1;
    bool had = t->lastFixMs != 0;
    uint32_t since = had ? nowMs - t->lastFixMs : 0;
    t->lastFixMs = nowMs;
    bool changed = false;
    if (!had || since > DASH_TRK_FLIGHT_MS) {
        t->n = 0;
        t->flights++;
        changed = true;
    }
    if (t->n && dash_trk_dist_m(t->pt[t->n - 1].lat7 / 1e7, t->pt[t->n - 1].lon7 / 1e7, lat, lon) <= DASH_TRK_MOVE_M)
        return changed;   // hovering, or the same fix again
    if (t->n >= DASH_TRK_MAX) dash_trk_thin(t);
    if (t->n >= t->cap) {
        uint32_t want = t->cap ? t->cap * 2 : DASH_TRK_FIRST;
        if (want > DASH_TRK_MAX) want = DASH_TRK_MAX;
        DashTrkPt *np = want > t->cap ? (DashTrkPt *)ra(t->pt, (size_t)want * sizeof(DashTrkPt)) : NULL;
        if (np) {
            t->pt = np;
            t->cap = want;
        } else if (t->n >= 4) {
            dash_trk_thin(t);   // no more memory: coarser, never shorter
        } else {
            return changed;
        }
    }
    DashTrkPt &p = t->pt[t->n++];
    p.lat7 = (int32_t)lround(lat * 1e7);
    p.lon7 = (int32_t)lround(lon * 1e7);
    p.gap = (had && t->n > 1 && since >= DASH_TRK_GAP_MS) ? 1 : 0;
    return true;
}

// The path's memory back (the drone forgotten).
static inline void dash_trk_free(DashTrk *t, void (*fr)(void *))
{
    if (t->pt) fr(t->pt);
    t->pt = NULL;
    t->n = t->cap = 0;
}
