/**
 * thermal_opts.cpp - a thermal camera's options, kept (thermal_opts.h).
 */
#include "thermal_opts.h"

#include <string.h>

#include "thermal_img.h"

#ifdef ARDUINO
#include <Preferences.h>
#endif

#define TH_OPT_VER 1u        /* the blob's first byte: another layout, the defaults */

void thermal_opts_defaults(thermal_opts_t *o)
{
    memset(o, 0, sizeof *o);
    o->pal = TH_PAL_HEAT;
    o->mark = TH_MARK_ALL;
    o->blocky = 0;
    o->orient = THERMAL_ORIENT_DEFAULT;
    o->area = TH_AREA_WHOLE;
    o->rate = TH_RATE_DEF;
    o->noise = TH_NOISE_DEF;
    o->lights = TH_LIGHTS_CROSS;
    o->hiAt = TH_ALARM_HI_DEF;
    o->loAt = TH_ALARM_LO_DEF;
}

bool thermal_opts_fix(thermal_opts_t *o)
{
    thermal_opts_t d;
    thermal_opts_defaults(&d);
    bool ok = true;
#define FIX(f, bad)                                                                                                    \
    if (bad) {                                                                                                         \
        o->f = d.f;                                                                                                    \
        ok = false;                                                                                                    \
    }
    FIX(pal, o->pal >= TH_PALS)
    FIX(mark, o->mark >= TH_MARKS)
    FIX(blocky, o->blocky > 1)
    FIX(orient, o->orient & ~(THERMAL_MIRROR | THERMAL_FLIP))
    FIX(area, o->area >= TH_AREAS)
    FIX(rate, o->rate > TH_RATE_MAX)
    FIX(noise, o->noise > TH_NOISE_MAX)
    FIX(lights, o->lights >= TH_LIGHTS_N)
    FIX(hiOn, o->hiOn > 1)
    FIX(loOn, o->loOn > 1)
    FIX(hiAt, o->hiAt < TH_ALARM_MIN || o->hiAt > TH_ALARM_MAX)
    FIX(loAt, o->loAt < TH_ALARM_MIN || o->loAt > TH_ALARM_MAX)
#undef FIX
    return ok;
}

static thermal_opts_t s_o;
static bool s_loaded;

const thermal_opts_t *thermal_opts(void)
{
    if (s_loaded) return &s_o;
    s_loaded = true;
    thermal_opts_defaults(&s_o);
#ifdef ARDUINO
    Preferences p;
    if (p.begin("recon-ui", true)) {
        uint8_t b[1 + sizeof(thermal_opts_t)];
        if (p.getBytesLength("thOpt") == sizeof b && p.getBytes("thOpt", b, sizeof b) == sizeof b && b[0] == TH_OPT_VER)
            memcpy(&s_o, b + 1, sizeof s_o);
        p.end();
    }
#endif
    thermal_opts_fix(&s_o);
    return &s_o;
}

void thermal_opts_set(const thermal_opts_t *o)
{
    thermal_opts();                             /* the kept ones first: a change is against them */
    thermal_opts_t n = *o;
    thermal_opts_fix(&n);
    if (!memcmp(&n, &s_o, sizeof n)) return;
    s_o = n;
#ifdef ARDUINO
    Preferences p;
    if (p.begin("recon-ui", false)) {
        uint8_t b[1 + sizeof(thermal_opts_t)];
        b[0] = TH_OPT_VER;
        memcpy(b + 1, &s_o, sizeof s_o);
        p.putBytes("thOpt", b, sizeof b);
        p.end();
    }
#endif
}
