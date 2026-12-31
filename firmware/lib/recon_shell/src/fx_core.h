#pragma once
/**
 * fx_core.h - the Recon's two NeoPixels as lights with a look: LED1 on the front and LED2 on the
 * back (both on the C5's GPIO23, chained), each lighting its side's art. The display (S3) says what
 * they show in a few bytes over the link (link_proto.h LINK_T_FX) and the C5 animates them itself,
 * so no frame of colour ever crosses the link:
 *
 *   SCENE  the look of the screen in front: for each side a pattern, two colours, a period and a
 *          phase. Front and back each have their own, so they play together rather than mirror.
 *          A new scene fades in over FX_XFADE_MS from the old one.
 *   EVENT  a one-shot over the scene: a glint for a tap, a sweep for a page, a swell for a mode
 *          opening, blinks and police-light swaps for detections. A higher or equal priority
 *          replaces the one playing; a lower one waits for nothing and is dropped.
 *
 * Colours are full scale (0-255, the design's); the level of SETTINGS > LED (LINK_CMD_LED: 0 off,
 * 1 low, 2 medium, 3 high) scales them last, to FX_PEAK at most per channel, so every look and
 * event follows the one brightness setting. Envelopes are squared (a gamma of 2): a breath spends
 * its time low, as an eye expects, and never quite goes dark (FX_FLOOR).
 *
 * Everything is a function of the time given: no state but the scene, the event and when they came.
 * Random looks (FLAME, SPARKLE, GEIGER) hash the time, so a render is repeatable. Integer maths only
 * (the C5 has no FPU). Plain C99, header only: the scanner (sky-spy-c5) and the S3 take it from here,
 * C5VRX keeps a copy in firmware/c5vrx/main/ that must stay identical (test/host/fx_test.cpp checks).
 * Host-tested: test/host/fx_test.cpp.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FX_FRONT 0
#define FX_BACK  1
#define FX_SIDES 2

/* A side's pattern. */
#define FX_P_OFF      0   /* dark */
#define FX_P_SOLID    1   /* a, steady */
#define FX_P_BREATHE  2   /* a, a slow swell and fall once a period, never quite dark */
#define FX_P_PULSE    3   /* a, a quick rise and a long fall once a period: a sonar ping */
#define FX_P_HEART    4   /* a, two beats then a rest once a period */
#define FX_P_BLEND    5   /* a and b in turn, gliding from one to the other */
#define FX_P_FLAME    6   /* a over b, flickering like a flame (b the embers) */
#define FX_P_SPARKLE  7   /* a, dim, with b glinting at random about once a period */
#define FX_P_STROBE   8   /* a, a short flash once a period, dark between */
#define FX_P_GEIGER   9   /* a, random clicks about once a period (a shorter period: faster) */
#define FX_P_STATUS  10   /* the C5 image's own status light (C5VRX: FPV's signal); a breath of a elsewhere */
#define FX_P_COUNT   11

/* An event's shape. */
#define FX_E_NONE     0
#define FX_E_GLINT    1   /* a flashes up over the scene and falls off over the period (a tap) */
#define FX_E_BLINK    2   /* count flashes of a, a period each, dark between (the scene held off) */
#define FX_E_SWEEP    3   /* a passes from the front to the back over the period (FX_EF_REVERSE: back to front) */
#define FX_E_SWELL    4   /* a rises over the scene and falls back once over the period */
#define FX_E_ALT      5   /* a on the front and b on the back, then swapped, count times a period each */
#define FX_E_DIP      6   /* the scene dims to dark and back over the period */
#define FX_E_COUNT    7

/* An event's sides (and flags). */
#define FX_EF_FRONT   0x01u
#define FX_EF_BACK    0x02u
#define FX_EF_BOTH    0x03u
#define FX_EF_REVERSE 0x04u

#define FX_LEVELS      4
#define FX_FLOOR       24      /* of 255: the lowest a breath, a ping or a heartbeat goes */
#define FX_XFADE_MS    300     /* a new scene fades in over this */
#define FX_PERIOD_MIN  40
#define FX_PERIOD_MAX  20000
#define FX_EVENT_MAX_MS 4000   /* the longest an event plays, whatever it asks */
#define FX_COUNT_MAX   16

/* The brightest a channel goes at each level: C5VRX's status light's. */
static const uint8_t k_fx_peak[FX_LEVELS] = { 0, 14, 38, 96 };

typedef struct { uint8_t r, g, b; } fx_rgb_t;

typedef struct {
    uint8_t pat;        /* FX_P_* */
    fx_rgb_t a, b;      /* full scale */
    uint16_t period;    /* ms, FX_PERIOD_MIN .. FX_PERIOD_MAX */
    uint8_t phase;      /* where in the period it starts, of 256 */
} fx_side_t;

typedef struct { fx_side_t s[FX_SIDES]; } fx_scene_t;

typedef struct {
    uint8_t shape;      /* FX_E_* */
    uint8_t sides;      /* FX_EF_* */
    uint8_t prio;       /* a higher or equal one replaces the one playing */
    uint8_t count;      /* BLINK, ALT: how many, 1 .. FX_COUNT_MAX */
    fx_rgb_t a, b;
    uint16_t period;    /* ms */
} fx_event_t;

/* The engine: one per C5 image. */
typedef struct {
    fx_scene_t cur, prev;       /* the scene, and the one it fades in from */
    uint32_t cur_ms;            /* when cur came */
    bool have;                  /* a scene came from the display (else the image's own default) */
    fx_event_t ev;
    uint32_t ev_ms;
    bool ev_on;
    uint8_t level;              /* 0 .. 3 */
    bool status_on;             /* the image has a status light of its own (C5VRX) */
    fx_rgb_t status[FX_SIDES];  /* FX_P_STATUS: the image's own, full scale */
} fx_t;

/* ------------------------------------------------------------ the wire */
/* LINK_T_FX payloads (link_proto.h): a version byte, then the fields in order, periods little
 * endian. A longer payload (a later version's extra fields) is read as far as this one knows. */
#define FX_WIRE_VERSION 1u
#define FX_SIDE_LEN     10
#define FX_SCENE_LEN    (1 + FX_SIDES * FX_SIDE_LEN)   /* 21 */
#define FX_EVENT_LEN    13

static inline int fx_scene_pack(const fx_scene_t *s, uint8_t *p)
{
    int n = 0;
    p[n++] = FX_WIRE_VERSION;
    for (int i = 0; i < FX_SIDES; ++i) {
        const fx_side_t *d = &s->s[i];
        p[n++] = d->pat;
        p[n++] = d->a.r; p[n++] = d->a.g; p[n++] = d->a.b;
        p[n++] = d->b.r; p[n++] = d->b.g; p[n++] = d->b.b;
        p[n++] = (uint8_t)(d->period & 0xffu);
        p[n++] = (uint8_t)(d->period >> 8);
        p[n++] = d->phase;
    }
    return n;
}

static inline bool fx_rgb_eq(fx_rgb_t a, fx_rgb_t b) { return a.r == b.r && a.g == b.g && a.b == b.b; }

static inline bool fx_scene_eq(const fx_scene_t *x, const fx_scene_t *y)
{
    for (int i = 0; i < FX_SIDES; ++i) {
        const fx_side_t *a = &x->s[i], *b = &y->s[i];
        if (a->pat != b->pat || !fx_rgb_eq(a->a, b->a) || !fx_rgb_eq(a->b, b->b) || a->period != b->period ||
            a->phase != b->phase)
            return false;
    }
    return true;
}

static inline uint16_t fx_period_ok(uint16_t ms)
{
    return ms < FX_PERIOD_MIN ? FX_PERIOD_MIN : ms > FX_PERIOD_MAX ? FX_PERIOD_MAX : ms;
}

/* false: too short, or a version before this one's first. Patterns it does not know are dark. */
static inline bool fx_scene_unpack(const uint8_t *p, int len, fx_scene_t *s)
{
    if (!p || len < FX_SCENE_LEN || p[0] < FX_WIRE_VERSION) return false;
    const uint8_t *q = p + 1;
    for (int i = 0; i < FX_SIDES; ++i, q += FX_SIDE_LEN) {
        fx_side_t *d = &s->s[i];
        d->pat = q[0] < FX_P_COUNT ? q[0] : FX_P_OFF;
        d->a.r = q[1]; d->a.g = q[2]; d->a.b = q[3];
        d->b.r = q[4]; d->b.g = q[5]; d->b.b = q[6];
        d->period = fx_period_ok((uint16_t)(q[7] | (q[8] << 8)));
        d->phase = q[9];
    }
    return true;
}

static inline int fx_event_pack(const fx_event_t *e, uint8_t *p)
{
    int n = 0;
    p[n++] = FX_WIRE_VERSION;
    p[n++] = e->shape;
    p[n++] = e->sides;
    p[n++] = e->prio;
    p[n++] = e->count;
    p[n++] = e->a.r; p[n++] = e->a.g; p[n++] = e->a.b;
    p[n++] = e->b.r; p[n++] = e->b.g; p[n++] = e->b.b;
    p[n++] = (uint8_t)(e->period & 0xffu);
    p[n++] = (uint8_t)(e->period >> 8);
    return n;
}

static inline bool fx_event_unpack(const uint8_t *p, int len, fx_event_t *e)
{
    if (!p || len < FX_EVENT_LEN || p[0] < FX_WIRE_VERSION) return false;
    if (p[1] == FX_E_NONE || p[1] >= FX_E_COUNT) return false;
    e->shape = p[1];
    e->sides = p[2] & (FX_EF_BOTH | FX_EF_REVERSE);
    if (!(e->sides & FX_EF_BOTH)) e->sides |= FX_EF_BOTH;
    e->prio = p[3];
    e->count = p[4] < 1 ? 1 : p[4] > FX_COUNT_MAX ? FX_COUNT_MAX : p[4];
    e->a.r = p[5]; e->a.g = p[6]; e->a.b = p[7];
    e->b.r = p[8]; e->b.g = p[9]; e->b.b = p[10];
    e->period = fx_period_ok((uint16_t)(p[11] | (p[12] << 8)));
    return true;
}

/* How long an event plays, ms (never over FX_EVENT_MAX_MS). */
static inline uint32_t fx_event_ms(const fx_event_t *e)
{
    uint32_t ms = e->period;
    if (e->shape == FX_E_BLINK || e->shape == FX_E_ALT) ms *= e->count ? e->count : 1;
    return ms > FX_EVENT_MAX_MS ? FX_EVENT_MAX_MS : ms;
}

/* ------------------------------------------------------------ maths */
/* A raised cosine over 256 steps: 0 at 0, 255 at 128, back to 0. */
static inline uint8_t fx_wave(uint8_t x)
{
    /* a quarter sine, 0 .. 255 over 0 .. 64 */
    static const uint8_t q[65] = {
        0,   6,   13,  19,  25,  31,  37,  44,  50,  56,  62,  68,  74,  80,  86,  92,  98,
        103, 109, 115, 120, 126, 131, 136, 142, 147, 152, 157, 162, 167, 171, 176, 180, 185,
        189, 193, 197, 201, 205, 208, 212, 215, 219, 222, 225, 228, 231, 233, 236, 238, 240,
        242, 244, 246, 247, 249, 250, 251, 252, 253, 254, 254, 255, 255, 255,
    };
    /* (1 - cos)/2 = sin^2: the sine at half the angle, x/2 steps of the quarter table (an odd x
     * between two of them) */
    unsigned h = x / 2u;                                   /* 0 .. 127: half a turn of the sine */
    unsigned s0 = h <= 64u ? q[h] : q[128u - h];
    unsigned s1 = h + 1u <= 64u ? q[h + 1u] : q[127u - h];
    unsigned s = (x & 1u) ? (s0 + s1 + 1u) / 2u : s0;
    return (uint8_t)((s * s + 127u) / 255u);
}

static inline uint8_t fx_lerp8(uint8_t a, uint8_t b, uint8_t t)
{
    return (uint8_t)(a + ((int)(b - a) * t + (b >= a ? 127 : -127)) / 255);
}

static inline fx_rgb_t fx_mix(fx_rgb_t a, fx_rgb_t b, uint8_t t)
{
    fx_rgb_t o = { fx_lerp8(a.r, b.r, t), fx_lerp8(a.g, b.g, t), fx_lerp8(a.b, b.b, t) };
    return o;
}

static inline fx_rgb_t fx_dim(fx_rgb_t c, uint8_t v)
{
    fx_rgb_t o = { (uint8_t)((c.r * v + 127) / 255), (uint8_t)((c.g * v + 127) / 255), (uint8_t)((c.b * v + 127) / 255) };
    return o;
}

static inline fx_rgb_t fx_add(fx_rgb_t a, fx_rgb_t b)
{
    int r = a.r + b.r, g = a.g + b.g, bl = a.b + b.b;
    fx_rgb_t o = { (uint8_t)(r > 255 ? 255 : r), (uint8_t)(g > 255 ? 255 : g), (uint8_t)(bl > 255 ? 255 : bl) };
    return o;
}

/* A brightness 0 .. 255 squared (the gamma of 2), kept at or over the floor. */
static inline uint8_t fx_gamma_floor(uint8_t v, uint8_t floor)
{
    return (uint8_t)(floor + ((255 - floor) * ((v * v + 127) / 255) + 127) / 255);
}

static inline uint32_t fx_hash(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7feb352du;
    x ^= x >> 15;
    x *= 0x846ca68bu;
    x ^= x >> 16;
    return x;
}

/* Smooth noise 0 .. 255 at time t, changing over about `slot` ms (value noise, eased). */
static inline uint8_t fx_noise(uint32_t seed, uint32_t t, uint32_t slot)
{
    uint32_t k = t / slot, f = (t % slot) * 256u / slot;
    uint8_t a = (uint8_t)fx_hash(seed ^ (k * 2654435761u)), b = (uint8_t)fx_hash(seed ^ ((k + 1u) * 2654435761u));
    uint8_t e = fx_wave((uint8_t)(f / 2u));                  /* eased 0 .. 255 over the slot */
    return fx_lerp8(a, b, e);
}

/* Where t is in a period, of 256. */
static inline uint8_t fx_phase(uint32_t t, uint16_t period, uint8_t phase)
{
    uint32_t p = period ? period : 1000u;
    uint32_t at = (t + (uint32_t)phase * p / 256u) % p;
    return (uint8_t)(at * 256u / p);
}

/* ------------------------------------------------------------ a side */
/* The look of one side at time t, full scale. */
static inline fx_rgb_t fx_side_at(const fx_side_t *d, uint32_t t, int side, const fx_rgb_t *status)
{
    static const fx_rgb_t k_black = { 0, 0, 0 };
    uint8_t ph = fx_phase(t, d->period, d->phase);
    uint32_t seed = 0x9e3779b9u * (uint32_t)(side + 1);
    if (d->pat == FX_P_STATUS && status) return *status;
    /* (STATUS on an image with no status light of its own: a breath of a) */
    switch (d->pat == FX_P_STATUS ? FX_P_BREATHE : d->pat) {
    case FX_P_SOLID:
        return d->a;
    case FX_P_BREATHE:
        return fx_dim(d->a, fx_gamma_floor(fx_wave(ph), FX_FLOOR));
    case FX_P_PULSE: {
        uint8_t v;
        if (ph < 12) v = (uint8_t)(ph * 255 / 12);                          /* the ping */
        else v = (uint8_t)(255 - (ph - 12) * 255 / 244);                    /* and its long fade */
        return fx_dim(d->a, fx_gamma_floor(v, FX_FLOOR / 2));
    }
    case FX_P_HEART: {
        /* lub at 0, dub at 0.2 of the period (softer), a rest after */
        int v = 0;
        if (ph < 12) v = ph * 255 / 12;
        else if (ph < 40) v = 255 - (ph - 12) * 255 / 28;
        else if (ph < 52) v = (ph - 40) * 180 / 12;
        else if (ph < 84) v = 180 - (ph - 52) * 180 / 32;
        return fx_dim(d->a, fx_gamma_floor((uint8_t)v, FX_FLOOR));
    }
    case FX_P_BLEND:
        return fx_mix(d->a, d->b, fx_wave(ph));
    case FX_P_FLAME: {
        uint32_t slow = d->period / 8u < 40u ? 40u : d->period / 8u;
        uint8_t n1 = fx_noise(seed, t, slow), n2 = fx_noise(seed ^ 0x55u, t, 37u);
        uint8_t v = (uint8_t)(120 + (n1 * 100 + n2 * 35) / 255);           /* 120 .. 255 */
        return fx_dim(fx_mix(d->b, d->a, n1), fx_gamma_floor(v, FX_FLOOR));
    }
    case FX_P_SPARKLE: {
        /* 40 ms slots; a slot glints with a chance of one a period, and its glint fades over the next */
        uint32_t k = t / 40u, chance = 65536u * 40u / (d->period ? d->period : 1000u);
        fx_rgb_t base = fx_dim(d->a, 70);
        uint8_t g = 0;
        if ((fx_hash(seed ^ k) & 0xffffu) < chance) g = 255;
        else if (k && (fx_hash(seed ^ (k - 1u)) & 0xffffu) < chance) g = (uint8_t)(255 - (t % 40u) * 255 / 40u);
        fx_rgb_t gl = fx_dim(d->b, g);
        fx_rgb_t o = { base.r > gl.r ? base.r : gl.r, base.g > gl.g ? base.g : gl.g, base.b > gl.b ? base.b : gl.b };
        return o;
    }
    case FX_P_STROBE: {
        uint32_t p = d->period ? d->period : 1000u;
        uint32_t at = (t + (uint32_t)d->phase * p / 256u) % p;
        return at < 50u ? d->a : k_black;
    }
    case FX_P_GEIGER: {
        /* 25 ms slots, a click with a chance of one a period, ringing down over two more */
        uint32_t k = t / 25u, chance = 65536u * 25u / (d->period ? d->period : 1000u);
        if (chance > 65535u) chance = 65535u;
        uint8_t v = 16;                                                   /* the art just visible */
        if ((fx_hash(seed ^ k) & 0xffffu) < chance) v = 255;
        else if (k >= 1u && (fx_hash(seed ^ (k - 1u)) & 0xffffu) < chance) v = 90;
        else if (k >= 2u && (fx_hash(seed ^ (k - 2u)) & 0xffffu) < chance) v = 36;
        return fx_dim(d->a, v);
    }
    case FX_P_OFF:
    default:
        return k_black;
    }
}

/* ------------------------------------------------------------ the engine */
static inline void fx_init(fx_t *e, uint8_t level)
{
    memset(e, 0, sizeof(*e));
    e->level = level < FX_LEVELS ? level : 2;
}

/* A scene from the display; it fades in from what shows now. The same scene again changes nothing. */
static inline void fx_set_scene(fx_t *e, const fx_scene_t *s, uint32_t now)
{
    if (e->have && fx_scene_eq(&e->cur, s)) return;
    e->prev = e->cur;
    e->cur = *s;
    e->cur_ms = now;
    e->have = true;
}

/* An image's own scene (before the display sends one): no fade, `have` stays as it is. */
static inline void fx_default_scene(fx_t *e, const fx_scene_t *s)
{
    e->cur = e->prev = *s;
    e->cur_ms = 0;
}

static inline bool fx_event_live(const fx_t *e, uint32_t now)
{
    return e->ev_on && now - e->ev_ms < fx_event_ms(&e->ev);
}

/* An event: plays if nothing plays or it ranks at least as high as the one playing. */
static inline bool fx_fire(fx_t *e, const fx_event_t *ev, uint32_t now)
{
    if (fx_event_live(e, now) && ev->prio < e->ev.prio) return false;
    e->ev = *ev;
    e->ev_ms = now;
    e->ev_on = true;
    return true;
}

static inline void fx_set_level(fx_t *e, uint8_t level)
{
    if (level < FX_LEVELS) e->level = level;
}

static inline fx_rgb_t fx_scene_side(const fx_t *e, const fx_scene_t *s, int side, uint32_t t)
{
    return fx_side_at(&s->s[side], t, side, e->status_on ? &e->status[side] : NULL);
}

/* The image's own status light for FX_P_STATUS sides (C5VRX: FPV's signal), full scale. */
static inline void fx_set_status(fx_t *e, fx_rgb_t front, fx_rgb_t back)
{
    e->status_on = true;
    e->status[FX_FRONT] = front;
    e->status[FX_BACK] = back;
}

/* The event over a side's scene colour at t ms into it. */
static inline fx_rgb_t fx_event_over(const fx_event_t *ev, uint32_t te, int side, fx_rgb_t sc)
{
    static const fx_rgb_t k_black = { 0, 0, 0 };
    uint8_t mask = side == FX_FRONT ? FX_EF_FRONT : FX_EF_BACK;
    uint32_t p = ev->period ? ev->period : 1u;
    if (ev->shape != FX_E_ALT && !(ev->sides & mask)) return sc;
    switch (ev->shape) {
    case FX_E_GLINT: {
        uint32_t left = te >= p ? 0u : 255u * (p - te) / p;            /* 255 -> 0 */
        return fx_add(sc, fx_dim(ev->a, (uint8_t)(left * left / 255u)));
    }
    case FX_E_BLINK: {
        uint32_t at = te % p;
        return at < p * 45u / 100u ? ev->a : k_black;
    }
    case FX_E_SWEEP: {
        /* a bell over 0.45 of the period, the first side's centred at 0.3, the second's at 0.65 */
        bool first = (side == FX_FRONT) != !!(ev->sides & FX_EF_REVERSE);
        int32_t c = (int32_t)(p * (first ? 30u : 65u) / 100u), w = (int32_t)(p * 45u / 200u);
        int32_t d = (int32_t)te - c;
        if (d < 0) d = -d;
        uint8_t v = d >= w ? 0 : fx_wave((uint8_t)(128 - d * 128 / w));
        return fx_mix(sc, ev->a, v);
    }
    case FX_E_SWELL:
        return fx_mix(sc, ev->a, fx_wave((uint8_t)(te * 256u / p)));
    case FX_E_ALT: {
        bool firstHalf = (te % p) < p / 2u;
        bool showA = firstHalf == (side == FX_FRONT);
        return showA ? ev->a : ev->b;
    }
    case FX_E_DIP:
        return fx_dim(sc, (uint8_t)(255 - fx_wave((uint8_t)(te * 256u / p))));
    default:
        return sc;
    }
}

/* What the two LEDs show at `now`, scaled to the level: out[FX_FRONT], out[FX_BACK]. */
static inline void fx_render(fx_t *e, uint32_t now, fx_rgb_t out[FX_SIDES])
{
    uint8_t peak = k_fx_peak[e->level < FX_LEVELS ? e->level : 2];
    uint32_t since = now - e->cur_ms;
    bool fading = e->cur_ms && since < FX_XFADE_MS;
    bool ev = fx_event_live(e, now);
    if (e->ev_on && !ev) e->ev_on = false;
    for (int s = 0; s < FX_SIDES; ++s) {
        fx_rgb_t c = fx_scene_side(e, &e->cur, s, now);
        if (fading) c = fx_mix(fx_scene_side(e, &e->prev, s, now), c, (uint8_t)(since * 255u / FX_XFADE_MS));
        if (ev) c = fx_event_over(&e->ev, now - e->ev_ms, s, c);
        out[s].r = (uint8_t)((c.r * peak + 127) / 255);
        out[s].g = (uint8_t)((c.g * peak + 127) / 255);
        out[s].b = (uint8_t)((c.b * peak + 127) / 255);
    }
}

#ifdef __cplusplus
}
#endif
