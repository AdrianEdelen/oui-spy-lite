/* doom_tune.c - the game's sound for the beeper (doom_tune.h). */
#if defined(RB_DOOM) && RB_DOOM

#include "doom_tune.h"

#include <math.h>
#include <string.h>

#include "doom_opl.h"

#define BLOCKS(ms) ((float)(ms) * DOOM_OPL_HZ / 1000 / DOOM_TUNE_N)        /* how many runs of DOOM_TUNE_N that is */
#define SWING      0.94f                /* of the way to either end: the rounding needs the rest */

/* Second order, as in the audio EQ cookbook (R. Bristow-Johnson). */
static void coefs(doom_biquad_t *q, float b0, float b1, float b2, float a0, float a1, float a2)
{
    q->b0 = b0 / a0;
    q->b1 = b1 / a0;
    q->b2 = b2 / a0;
    q->a1 = a1 / a0;
    q->a2 = a2 / a0;
}

void doom_tune_sets(doom_tune_t *t, const doom_tune_set_t *set)
{
    t->set = *set;
    float w = 6.2831853f * set->low / DOOM_OPL_HZ, c = cosf(w), a = sinf(w) * 0.70710678f;
    coefs(&t->low, (1 + c) / 2, -1 - c, (1 + c) / 2, 1 + a, -2 * c, 1 - a);
    const float g = powf(10, -set->note / 40);
    w = 6.2831853f * 4000 / DOOM_OPL_HZ, c = cosf(w), a = sinf(w) / (2 * 1.6f);
    coefs(&t->note, 1 + a * g, -2 * c, 1 - a * g, 1 + a / g, -2 * c, 1 - a / g);
    t->up = powf(10, set->gain / 20) / 32768;
    t->push = powf(10, set->push / 20);
}

void doom_tune_init(doom_tune_t *t, const doom_tune_set_t *set)
{
    memset(t, 0, sizeof *t);
    doom_tune_sets(t, set);
    t->room = t->held = t->loud = 1;
}

static inline float through(doom_biquad_t *q, float x)
{
    const float y = q->b0 * x + q->z1;
    q->z1 = q->b1 * x - q->a1 * y + q->z2;
    q->z2 = q->b2 * x - q->a2 * y;
    return y;
}

/* n of 32 bits on, in the middle. */
static inline uint32_t pulse(int n) { return n >= 32 ? ~0u : ((1u << n) - 1) << ((32 - n) >> 1); }

static void run(doom_tune_t *t, const int32_t *in, uint32_t *bits, int how)
{
    float next[DOOM_TUNE_N], most = 0;
    for (int i = 0; i < DOOM_TUNE_N; ++i) {
        next[i] = through(&t->note, through(&t->low, (float)in[i])) * t->up;
        const float a = fabsf(next[i]);
        if (a > most) most = a;
    }
    /* the limiter: by the end of these it is where the next ones need it, and comes up 40 dB a second */
    const float room = most > 1 ? 1 / most : 1, from = t->held, up = from * 1.006f;
    float to = t->room < room ? t->room : room;
    if (to > up) to = up;
    t->room = room;
    t->held = to;
    /* the ducking: down at once (15 ms), up again in 0.3 s */
    const float want = t->loud * (how == DOOM_TUNE_ON ? 1 : how == DOOM_TUNE_DUCK ? t->set.duck : 0), was = t->level;
    if (want < was) t->level = want + (was - want) * 0.7f < want + 0.001f ? want : want + (was - want) * 0.7f;
    else t->level = was + 1 / BLOCKS(300) > want ? want : was + 1 / BLOCKS(300);
    const float mid0 = t->mid, step = 1 / BLOCKS(20);
    if (how != DOOM_TUNE_OFF) t->mid = mid0 + step > 1 ? 1 : mid0 + step;
    else t->mid = mid0 - step < 0 ? 0 : mid0 - step;

    const float m1 = t->mid * 16 * 65536, m0 = mid0 * 16 * 65536;
    const float v0 = was * m0 * SWING, v1 = t->level * m1 * SWING;
    const float dm = (m1 - m0) / DOOM_TUNE_N, dv = (v1 - v0) / DOOM_TUNE_N, dh = (to - from) * t->push / DOOM_TUNE_N;
    float m = m0, v = v0, h = from * t->push;
    int32_t e1 = t->e1, e2 = t->e2;
    for (int i = 0; i < DOOM_TUNE_N; ++i) {
        m += dm;
        v += dv;
        h += dh;
        /* the tops rounded: what is small comes out 1.9 times as large, the largest (1, and what is pushed past it)
         * at the end, with no corner */
        float x = h * t->late[i];
        x = x > 1 ? 1 : x < -1 ? -1 : x;
        const float xx = x * x;
        const int32_t u = (int32_t)(m + v * x * (1.875f - xx * (1.25f - 0.375f * xx)));
        for (int k = 0; k < 2; ++k) {
            const int32_t w = u + 2 * e1 - e2;
            int n = (w + 32768) >> 16;
            n = n < 0 ? 0 : n > 32 ? 32 : n;
            e2 = e1;
            e1 = w - n * 65536;
            e1 = e1 < -65536 ? -65536 : e1 > 65536 ? 65536 : e1;
            *bits++ = pulse(n);
        }
    }
    if (!t->mid) e1 = e2 = 0;
    t->e1 = e1;
    t->e2 = e2;
    memcpy(t->late, next, sizeof next);
}

void doom_tune_run(doom_tune_t *t, const int32_t *in, uint32_t *bits, int n, int how)
{
    for (; n >= DOOM_TUNE_N; n -= DOOM_TUNE_N, in += DOOM_TUNE_N, bits += 2 * DOOM_TUNE_N) run(t, in, bits, how);
}

int doom_turn(doom_turn_t *t, bool off, bool mute, bool own, bool low, uint32_t now, bool *pin)
{
    const bool lost = mute || own;
    t->high = (uint16_t)(t->high << 1 | !low);
    if (own) t->own = true, t->last = now;
    else if (t->own && now - t->last >= DOOM_TURN_KEEP) t->own = false;
    if (lost) t->dip = true;
    else if (!(t->high & 15)) t->dip = false;                     /* (four blocks low: one of them is seen at the pin) */
    if (lost) *pin = false;
    else if (!(t->high >> (DOOM_TURN_WAY - 4) & 15)) *pin = !off; /* (four: we may be three late) */
    return off || lost || t->dip ? DOOM_TUNE_OFF : t->own ? DOOM_TUNE_DUCK : DOOM_TUNE_ON;
}

#endif /* RB_DOOM */
