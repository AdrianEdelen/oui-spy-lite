/*
 * fox_feel_core.c - FOXHUNTER's spin sweep felt and shown (fox_feel_core.h).
 */
#include "fox_feel_core.h"

#include <math.h>

static float wrap360(float d)
{
    d = fmodf(d, 360.0f);
    return d < 0 ? d + 360.0f : d;
}

/* The smoothed bins at a heading: read between the two bins either side of it (bin i is centred on
 * i * FSW_BIN_DEG); one of them unheard, the other; neither, the nearer heard bin within FF_NEAR_BINS. */
static bool at_heading(const int8_t *s, float rel, float *v)
{
    if (!isfinite(rel)) return false;                     /* no heading (a NAN would index anywhere) */
    float x = wrap360(rel) / (float)FSW_BIN_DEG;
    int i0 = (int)floorf(x);
    float f = x - (float)i0;
    i0 %= FSW_BINS;
    int i1 = (i0 + 1) % FSW_BINS;
    bool h0 = s[i0] != FSW_EMPTY, h1 = s[i1] != FSW_EMPTY;
    if (h0 && h1) {
        *v = (float)s[i0] + (float)(s[i1] - s[i0]) * f;
        return true;
    }
    if (h0 || h1) {
        *v = h0 ? s[i0] : s[i1];
        return true;
    }
    for (int k = 1; k <= FF_NEAR_BINS; ++k) {
        int l = (i0 - k + FSW_BINS) % FSW_BINS, r = (i1 + k) % FSW_BINS;
        bool hl = s[l] != FSW_EMPTY, hr = s[r] != FSW_EMPTY;
        if (hl && hr) {                                   /* l is f + k bins back, r 1 - f + k ahead */
            *v = f <= 0.5f ? s[l] : s[r];
            return true;
        }
        if (hl || hr) {
            *v = hl ? s[l] : s[r];
            return true;
        }
    }
    return false;
}

int ff_level(const ff_in_t *in)
{
    float v = 0;
    bool have = in->fix && in->smooth && at_heading(in->smooth, in->rel, &v);
    if (!have && in->rssi < 0 && in->rssi_age <= FF_LIVE_MS) {
        v = (float)in->rssi;
        have = true;
    }
    if (!have) return -1;
    float lo = in->fix ? (float)in->floor : (float)FF_ABS_LO;
    float hi = in->fix ? (float)in->peak : (float)FF_ABS_HI;
    if (hi - lo < (float)FF_SPAN_MIN_DB) hi = lo + (float)FF_SPAN_MIN_DB;
    float l = (v - lo) / (hi - lo);
    if (!(l > 0.0f)) return 0;                            /* the floor or under (and never a NAN) */
    if (l >= 1.0f) return 255;
    return (int)lroundf(l * 255.0f);
}

bool ff_spot(bool was, bool fix, int turned, float turn)
{
    if (!fix) return false;
    float a = fabsf(turn);
    if (!(a <= 180.0f)) return false;                     /* a NAN turn: no bearing to face */
    if (was) return a <= (float)FF_SPOT_OUT_DEG;
    return turned >= FF_SPOT_TURNED && a <= (float)FF_SPOT_IN_DEG;
}
