/* doom_opl.c - the music chip (doom_opl.h). How the chip works inside is known from its masks: the two tables in
 * its ROM, the envelope's steps off a common counter, the phase's 19 bits. */
#if defined(RB_DOOM) && RB_DOOM

#include "doom_opl.h"

#include <math.h>
#include <string.h>

enum { ATTACK, DECAY, SUSTAIN, RELEASE };
enum { OFF = 511 };
#define LOWEST 600                      /* nothing is left of a wave this far down */

void doom_opl_init(doom_opl_t *o)
{
    memset(o, 0, sizeof *o);
    for (int i = 0; i < 256; ++i) {
        const float s = -log2f(sinf((i + 0.5f) * 3.14159265f / 512));
        o->sine[i] = o->sine[511 - i] = (uint16_t)(s * 256 + 0.5f);
        o->exp[i] = (uint16_t)((1024 + (int)((exp2f((255 - i) / 256.0f) - 1) * 1024 + 0.5f)) << 1);
    }
    for (int i = 0; i < DOOM_OPL_VOICES; ++i)
        for (int k = 0; k < 2; ++k) {
            doom_opl_op_t *p = &o->v[i].op[k];
            p->env = OFF;
            p->stage = RELEASE;
            p->neg = 512;
        }
    o->tremShift = 4;
    o->vibShift = 1;
}

/* ------------------------------------------------------------ the registers */

static void steps(const doom_opl_t *o, doom_opl_voice_t *v)        /* the pitch, vibrato and all */
{
    static const uint8_t mult[16] = { 1, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 20, 24, 24, 30, 30 };
    for (int k = 0; k < 2; ++k) {
        doom_opl_op_t *p = &v->op[k];
        int num = v->num;
        if (p->r20 & 0x40) {
            int range = num >> 7 & 7;
            if (!(o->vib & 3)) range = 0;
            else if (o->vib & 1) range >>= 1;
            range >>= o->vibShift;
            num += o->vib & 4 ? -range : range;
        }
        p->step = (((uint32_t)num << v->block >> 1) * mult[p->r20 & 15]) >> 1;
    }
}

static void levels(doom_opl_voice_t *v)                            /* what is taken off whatever the envelope */
{
    static const uint8_t rom[16] = { 0, 32, 40, 45, 48, 51, 53, 55, 56, 58, 59, 60, 61, 62, 63, 64 };
    static const uint8_t shift[4] = { 8, 1, 2, 0 };
    int ksl = (rom[v->num >> 6] << 2) - ((8 - v->block) << 5);
    if (ksl < 0) ksl = 0;
    for (int k = 0; k < 2; ++k) {
        doom_opl_op_t *p = &v->op[k];
        p->base = (uint16_t)(((p->r40 & 63) << 2) + (ksl >> shift[p->r40 >> 6]));
    }
}

static void rates(doom_opl_voice_t *v)                             /* each stage's, quicker for a high note */
{
    for (int k = 0; k < 2; ++k) {
        doom_opl_op_t *p = &v->op[k];
        const uint8_t reg[4] = { (uint8_t)(p->r60 >> 4), p->r60 & 15, (uint8_t)(p->r20 & 0x20 ? 0 : p->r80 & 15), p->r80 & 15 };
        const int ks = p->r20 & 0x10 ? v->ksv : v->ksv >> 2;
        for (int i = 0; i < 4; ++i) {
            const int r = reg[i] * 4 + ks;
            p->rate[i] = (uint8_t)(!reg[i] ? 0 : r > 63 ? 60 + (r & 3) : r);
        }
        p->held = p->r80 >> 4 == 15 ? 31 : p->r80 >> 4;
    }
}

static void key(doom_opl_voice_t *v, bool on)
{
    if (on == v->key) return;
    v->key = on;
    for (int k = 0; k < 2; ++k) {
        doom_opl_op_t *p = &v->op[k];
        p->stage = on ? ATTACK : RELEASE;
        if (!on) continue;
        p->phase = 0;
        if (p->rate[ATTACK] >= 60) p->env = 0;
    }
}

static void tuned(doom_opl_t *o, doom_opl_voice_t *v)
{
    v->ksv = (uint8_t)(v->block << 1 | (v->num >> (o->split ? 8 : 9) & 1));
    steps(o, v);
    levels(v);
    rates(v);
}

void doom_opl_write(doom_opl_t *o, uint8_t reg, uint8_t x)
{
    if (reg == 0x01) o->waves = x >> 5 & 1;
    if (reg == 0x08) o->split = x >> 6 & 1;
    if (reg == 0xbd) {
        o->tremShift = x & 0x80 ? 2 : 4;
        o->vibShift = x & 0x40 ? 0 : 1;
    }
    const int at = reg & 31, n = reg & 15;
    if (reg >= 0xa0 && reg < 0xc9 && n < DOOM_OPL_VOICES) {
        doom_opl_voice_t *v = &o->v[n];
        if (reg < 0xb0) {
            v->num = (uint16_t)((v->num & 0x300) | x);
            tuned(o, v);
        } else if (reg < 0xc0) {
            v->num = (uint16_t)((v->num & 0xff) | (x & 3) << 8);
            v->block = x >> 2 & 7;
            tuned(o, v);
            key(v, x >> 5 & 1);
        } else {
            v->feedback = x >> 1 & 7;
            v->add = x & 1;
        }
        return;
    }
    if (reg < 0x20 || (reg >= 0xa0 && reg < 0xe0) || at > 0x15 || (at & 7) > 5) return;
    doom_opl_voice_t *v = &o->v[(at >> 3) * 3 + (at & 7) % 3];
    doom_opl_op_t *p = &v->op[(at & 7) > 2];
    switch (reg >> 5) {
    case 1:
        p->r20 = x;
        steps(o, v);
        rates(v);
        break;
    case 2:
        p->r40 = x;
        levels(v);
        break;
    case 3:
        p->r60 = x;
        rates(v);
        break;
    case 4:
        p->r80 = x;
        rates(v);
        break;
    case 7: {
        const int w = o->waves ? x & 3 : 0;             /* a sine, half of it, both halves up, its rising quarters */
        p->mute = w == 1 ? 512 : w == 3 ? 256 : 0;
        p->neg = w ? 0 : 512;
    }
    }
}

/* ------------------------------------------------------------ the samples */

/* The envelopes move together, every other sample at most but for the quickest: a rate of 4 * hi + lo takes a
 * step every 2^(11 - hi) pairs of samples, four, five, six or seven of each eight of those. */
static const uint8_t k_steps[4] = { 0xaa, 0xba, 0xee, 0xfe };

/* Pairs of samples until this one may move, from pair t on: 0, in this one. */
static int rests(const doom_opl_op_t *p, uint32_t t)
{
    const int r = p->rate[p->stage], hi = r >> 2;
    if (!r || (p->env == OFF && p->stage != ATTACK)) return 1 << 20;
    if (hi >= 12) return 0;
    const uint32_t every = 1u << (11 - hi), left = -t & (every - 1);
    return (int)left;
}

/* One sample's step: second: the pair's second one. t: the pair. */
static void moves(doom_opl_op_t *p, uint32_t t, bool second)
{
    const int r = p->rate[p->stage], hi = r >> 2, lo = r & 3;
    int by = 0;
    if (p->stage == ATTACK && !p->env) {
        p->stage = DECAY;
        return;
    }
    if (p->stage == DECAY && p->env >> 4 == p->held) {
        p->stage = SUSTAIN;
        return;
    }
    if (!r) return;
    if (hi < 12) {
        if (second && !(t & ((1u << (11 - hi)) - 1))) by = k_steps[lo] >> (t >> (11 - hi) & 7) & 1;
    } else {
        static const uint8_t more[4] = { 0, 1, 5, 7 };                     /* (of each four pairs) */
        by = (hi & 3) + (more[lo] >> (t & 3) & 1);
        if (by > 3) by = 3;
        if (!by) by = second;
    }
    if (!by) return;
    if (p->stage == ATTACK) {
        if (r < 60) p->env = (uint16_t)((p->env + (~p->env >> (4 - by))) & OFF);
    } else {
        const int e = p->env + (1 << (by - 1));
        p->env = (uint16_t)(p->env >= 0x1f8 || e > OFF ? OFF : e);
    }
}

static uint32_t taken(const doom_opl_t *o, const doom_opl_op_t *p)          /* the envelope and the rest, in 1/256 of 6 dB */
{
    const int e = p->env + p->base + (p->r20 & 0x80 ? o->trem : 0);
    return (uint32_t)(e > LOWEST ? LOWEST : e) << 3;
}

static inline int wave(const doom_opl_t *o, uint32_t at, uint32_t off, uint32_t mute, uint32_t neg)
{
    const uint32_t l = o->sine[at & 511] + off;
    const int s = o->exp[l & 255] >> (l >> 8);
    return at & mute ? 0 : at & neg ? ~s : s;
}

/* n samples of one voice, its envelopes as they are. */
static void sounds(const doom_opl_t *o, doom_opl_voice_t *v, int32_t *to, int n)
{
    doom_opl_op_t *m = &v->op[0], *c = &v->op[1];
    uint32_t mp = m->phase, cp = c->phase;
    const uint32_t ms = m->step, cs = c->step, mo = taken(o, m), co = taken(o, c);
    const uint32_t mm = m->mute, mn = m->neg, cm = c->mute, cn = c->neg;
    const int fb = 9 - v->feedback, fed = v->feedback ? -1 : 0;
    int a = v->last[0], b = v->last[1];
    if (v->add)
        for (int i = 0; i < n; ++i) {
            const int x = wave(o, (mp >> 9) + (uint32_t)((a + b) >> fb & fed), mo, mm, mn);
            b = a;
            a = x;
            mp += ms;
            to[i] += x + wave(o, cp >> 9, co, cm, cn);
            cp += cs;
        }
    else
        for (int i = 0; i < n; ++i) {
            const int x = wave(o, (mp >> 9) + (uint32_t)((a + b) >> fb & fed), mo, mm, mn);
            b = a;
            a = x;
            mp += ms;
            to[i] += wave(o, (cp >> 9) + (uint32_t)x, co, cm, cn);
            cp += cs;
        }
    m->phase = mp;
    c->phase = cp;
    v->last[0] = (int16_t)a;
    v->last[1] = (int16_t)b;
}

static bool silent(const doom_opl_voice_t *v)
{
    const doom_opl_op_t *m = &v->op[0], *c = &v->op[1];
    return c->env == OFF && c->stage != ATTACK && (!v->add || (m->env == OFF && m->stage != ATTACK));
}

static bool due(const doom_opl_op_t *p)                /* its stage is over */
{
    return (p->stage == ATTACK && !p->env) || (p->stage == DECAY && p->env >> 4 == p->held);
}

static void voice(const doom_opl_t *o, doom_opl_voice_t *v, int32_t *to, int n)
{
    doom_opl_op_t *m = &v->op[0], *c = &v->op[1];
    uint32_t t = o->t >> 1;
    while (n > 0) {
        if (silent(v)) {
            v->last[0] = v->last[1] = 0;
            return;
        }
        int a = rests(m, t), b = rests(c, t), k = a < b ? a : b;
        if (due(m) || due(c)) k = 0;
        if (k > n / 2) k = n / 2;
        if (k) {
            sounds(o, v, to, 2 * k);
            to += 2 * k;
            n -= 2 * k;
            t += (uint32_t)k;
            continue;
        }
        for (int s = 0; s < 2; ++s) {
            sounds(o, v, to++, 1);
            moves(m, t, s);
            moves(c, t, s);
        }
        n -= 2;
        ++t;
    }
}

void doom_opl_run(doom_opl_t *o, int32_t *to, int n)
{
    while (n > 0) {
        int k = 64 - (int)(o->t & 63);                 /* the tremolo steps every 64 samples, the vibrato every 1024 */
        if (k > n) k = n;
        for (int i = 0; i < DOOM_OPL_VOICES; ++i) voice(o, &o->v[i], to, k);
        o->t += (uint32_t)k;
        to += k;
        n -= k;
        if (o->t & 63) continue;
        o->tremPos = (uint8_t)(o->tremPos == 209 ? 0 : o->tremPos + 1);
        o->trem = (uint8_t)((o->tremPos < 105 ? o->tremPos : 210 - o->tremPos) >> o->tremShift);
        if (o->t & 1023) continue;
        o->vib = (o->vib + 1) & 7;
        for (int i = 0; i < DOOM_OPL_VOICES; ++i)
            if ((o->v[i].op[0].r20 | o->v[i].op[1].r20) & 0x40) steps(o, &o->v[i]);
    }
}

bool doom_opl_quiet(const doom_opl_t *o)
{
    for (int i = 0; i < DOOM_OPL_VOICES; ++i)
        if (!silent(&o->v[i])) return false;
    return true;
}

#endif /* RB_DOOM */
