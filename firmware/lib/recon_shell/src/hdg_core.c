/*
 * hdg_core.c - the HDG line (hdg_core.h).
 */
#include "hdg_core.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

int hdg_north_kind(const char *how)
{
    if (how && !strcmp(how, "walk")) return HDG_NORTH_WALK;
    if (how && !strcmp(how, "set")) return HDG_NORTH_SET;
    return HDG_NORTH_NONE;
}

int hdg_tenths(double deg)
{
    if (!isfinite(deg)) return 0;
    double t = fmod(deg, 360.0);          /* -360 < t < 360, the sign of deg */
    if (t < 0) t += 360.0;                /* 0 <= t <= 360: a hair under 0 comes out as 360 */
    long r = lround(t * 10.0);            /* 0 .. 3600 */
    return (int)(r % 3600);               /* 3600 (359.95 and up) is 0 again */
}

size_t hdg_format(char *out, size_t cap, float rel, int north, float off, uint32_t age_ms, bool still)
{
    static const char *const k_north[] = { "none", "walk", "set" };
    if (north != HDG_NORTH_WALK && north != HDG_NORTH_SET) north = HDG_NORTH_NONE;
    char deg[24] = "null";
    if (north != HDG_NORTH_NONE && isfinite(rel) && isfinite(off)) {
        int t = hdg_tenths((double)rel + (double)off);
        snprintf(deg, sizeof deg, "%d.%d", t / 10, t % 10);
    }
    int r = hdg_tenths(rel);
    long age = north != HDG_NORTH_NONE ? (long)(age_ms / 1000u) : -1L;
    int n = snprintf(out, cap, "HDG {\"deg\":%s,\"rel\":%d.%d,\"north\":\"%s\",\"age\":%ld,\"still\":%s}", deg,
                     r / 10, r % 10, k_north[north], age, still ? "true" : "false");
    if (n < 0 || (size_t)n >= cap) {
        if (cap) out[0] = 0;
        return 0;
    }
    return (size_t)n;
}
