/*
 * north_core.c - north from a few steps of steady walking (north_core.h).
 */
#include "north_core.h"

#include <math.h>
#include <stddef.h>

static float wrap360(float d)
{
    d = fmodf(d, 360.0f);
    if (d < 0) d += 360.0f;
    return d >= 360.0f ? 0.0f : d;   /* a hair under 0 can round up to 360 */
}

static float wrap180(float d)
{
    d = fmodf(d, 360.0f);
    if (d >= 180.0f) d -= 360.0f;
    else if (d < -180.0f) d += 360.0f;
    return d;
}

void north_walk_reset(north_walk_t *w) { w->on = 0; }

static void begin(north_walk_t *w, uint32_t ms, float crs, uint32_t fix_ms, float yaw)
{
    w->on = 1;
    w->fixes = 1;
    w->start_ms = w->last_ms = ms;
    w->fix_ms = fix_ms;
    w->crs0 = crs;
    w->yaw0 = yaw;
    w->clo = w->chi = w->ylo = w->yhi = 0;
    w->csum = w->ysum = 0;
    w->n = 1;
    w->metres = 0;
}

int north_walk_look(north_walk_t *w, uint32_t ms, int motion, float mps, float crs, uint32_t fix_ms, float acc,
                    float yaw, float *north, float *metres)
{
    int32_t age = (int32_t)(ms - fix_ms);
    if (age < 0) age = 0;                              /* a fix that came in as this look was taken */
    int walking = motion && isfinite(mps) && isfinite(crs) && isfinite(acc) && isfinite(yaw) &&
                  mps >= NORTH_WALK_MPS && crs >= 0.0f && crs <= 360.0f && acc <= NORTH_WALK_ACC_M &&
                  (uint32_t)age <= NORTH_WALK_GAP_MS;
    if (!walking) {                                    /* standing, too slow, no course, a stale fix */
        w->on = 0;
        return 0;
    }
    if (!w->on || ms - w->last_ms > NORTH_WALK_GAP_MS) {
        begin(w, ms, crs, fix_ms, yaw);
        return 0;
    }
    float dc = wrap180(crs - w->crs0), dy = yaw - w->yaw0;
    float clo = fminf(w->clo, dc), chi = fmaxf(w->chi, dc), ylo = fminf(w->ylo, dy), yhi = fmaxf(w->yhi, dy);
    if (chi - clo > NORTH_WALK_SPREAD || yhi - ylo > NORTH_WALK_SPREAD) {
        begin(w, ms, crs, fix_ms, yaw);                /* turned, or the course wandered: from here */
        return 0;
    }
    w->clo = clo;
    w->chi = chi;
    w->ylo = ylo;
    w->yhi = yhi;
    w->csum += dc;
    w->ysum += dy;
    w->n++;
    w->metres += mps * (float)(ms - w->last_ms) / 1000.0f;
    w->last_ms = ms;
    if (fix_ms != w->fix_ms) {
        w->fixes++;
        w->fix_ms = fix_ms;
    }
    if (ms - w->start_ms < NORTH_WALK_MS || w->fixes < NORTH_WALK_FIXES) return 0;
    float c = w->crs0 + w->csum / (float)w->n, y = w->yaw0 + w->ysum / (float)w->n;
    if (north) *north = wrap360(c - y);
    if (metres) *metres = w->metres;
    begin(w, ms, crs, fix_ms, yaw);                    /* the next needs a steady run of its own */
    return 1;
}
