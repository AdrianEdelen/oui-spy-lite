/* doom_feel.c - DOOM's events on the Recon's motor and lights (doom_feel.h). Used while no game's own memory is
 * there too (doom_window.h), so nothing here is ever written: tables, and its callers' state. */
#if defined(RB_DOOM) && RB_DOOM

#include "doom_feel.h"

#include <stddef.h>
#include <string.h>

/* An event. lo, hi: how far (near is whole), how hard; 0, 0: always whole. The buzz at its weakest and whole,
 * the flash at its shortest and whole. rank: what matters more keeps the front light, for `keep` ms. */
typedef struct {
    const char *name;
    int16_t lo, hi;
    doom_buzz_t weak, full;
    uint16_t ms0;
    doom_flash_t light;
    uint8_t rank;
    uint16_t keep;
} row_t;

#define FIRE    { 255, 105, 8 }                 /* his own guns, rockets */
#define SHOT    { 255, 150, 25 }                /* a muzzle out there */
#define SLIME   { 70, 255, 10 }                 /* what the barrels hold */
#define GOLD    { 255, 170, 0 }
#define RED     { 255, 0, 0 }
#define GREEN   { 30, 255, 40 }
#define WHITE   { 255, 255, 255 }
#define NONE    { 0, 0, 0, 0 }
#define DARK    0, { 0 }, 0, 0
#define GLINT(c, ms)     { DOOM_L_GLINT, 1, false, c, c, ms }
#define BLINK(n, c, ms)  { DOOM_L_BLINK, n, false, c, c, ms }

static const row_t k[DOOM_FX_COUNT] = {
    /* the player's own:          the weakest               the whole of it        the front light             rank, keep */
    [DOOM_FX_PISTOL]   = { "pistol",   0, 0, NONE, { 247, 247, 90, 50 },     150, GLINT(FIRE, 170), 2, 0 },
    [DOOM_FX_SHOTGUN]  = { "shotgun",  0, 0, NONE, { 247, 247, 130, 90 },    260, GLINT(FIRE, 280), 2, 0 },
    [DOOM_FX_SUPER]    = { "super",    0, 0, NONE, { 247, 247, 190, 130 },   340, GLINT(FIRE, 360), 2, 0 },
    [DOOM_FX_CHAINGUN] = { "chaingun", 0, 0, NONE, { 247, 247, 75, 30 },     110, GLINT(FIRE, 120), 2, 0 },
    [DOOM_FX_ROCKET]   = { "rocket",   0, 0, NONE, { 247, 247, 160, 160 },   340, GLINT(FIRE, 340), 2, 60 },
    [DOOM_FX_PLASMA]   = { "plasma",   0, 0, NONE, { 247, 247, 50, 30 },     110, GLINT(((doom_rgb_t){ 30, 90, 255 }), 110), 2, 0 },
    [DOOM_FX_CHARGE]   = { "charge",   0, 0, NONE, { 110, 190, 860, 0 },     860, { DOOM_L_SWELL, 1, false, { 10, 120, 20 }, { 0 }, 1700 }, 2, 800 },
    [DOOM_FX_BFG]      = { "bfg",      0, 0, NONE, { 247, 247, 290, 350 },   700, GLINT(GREEN, 700), 4, 250 },
    [DOOM_FX_FIST]     = { "fist",     0, 0, NONE, { 170, 170, 40, 0 },      DARK },
    [DOOM_FX_PUNCH]    = { "punch",    0, 0, NONE, { 247, 247, 80, 50 },     90, GLINT(WHITE, 90), 2, 0 },
    [DOOM_FX_SAW]      = { "saw",      0, 0, NONE, { 190, 190, 125, 40 },    DARK },
    [DOOM_FX_SAWHIT]   = { "sawhit",   0, 0, NONE, { 240, 240, 100, 60 },    110, GLINT(FIRE, 110), 2, 0 },

    /* out in the level: from lo units on in */
    [DOOM_FX_BARREL]   = { "barrel", 1120, DOOM_NEAR, { 150, 150, 60, 60 }, { 247, 247, 300, 420 }, 400, GLINT(SLIME, 900), 4, 250 },
    [DOOM_FX_BLAST]    = { "blast",  1000, DOOM_NEAR, { 140, 140, 45, 40 }, { 247, 247, 220, 280 }, 250, GLINT(FIRE, 500), 4, 150 },
    [DOOM_FX_ENEMY]    = { "enemy",  1000, DOOM_NEAR, { 150, 150, 40, 0 },  { 247, 247, 80, 45 },   110, GLINT(SHOT, 160), 1, 0 },
    [DOOM_FX_BALL]     = { "ball",    800, DOOM_NEAR, { 150, 150, 36, 0 },  { 225, 225, 70, 45 },   130, GLINT(((doom_rgb_t){ 255, 60, 10 }), 220), 1, 0 },
    [DOOM_FX_BURST]    = { "burst",   500, DOOM_NEAR, { 150, 150, 36, 0 },  { 240, 240, 95, 70 },   150, GLINT(((doom_rgb_t){ 255, 60, 10 }), 300), 1, 0 },
    [DOOM_FX_CLAW]     = { "claw",    200, DOOM_NEAR, { 170, 170, 40, 0 },  { 240, 240, 75, 45 },   DARK },
    [DOOM_FX_STEPS]    = { "steps",  1000, DOOM_NEAR, { 150, 150, 40, 30 }, { 240, 240, 130, 110 }, DARK },
    [DOOM_FX_DOOR]     = { "door",    400, DOOM_NEAR, { 145, 145, 35, 0 },  { 195, 195, 75, 40 },   DARK },
    [DOOM_FX_LIFT]     = { "lift",    500, DOOM_NEAR, { 145, 145, 35, 0 },  { 210, 210, 95, 60 },   DARK },
    [DOOM_FX_FLOOR]    = { "floor",   400, DOOM_NEAR, { 115, 115, 235, 0 }, { 165, 165, 235, 40 },  DARK },
    [DOOM_FX_SWITCH]   = { "switch",  200, DOOM_NEAR, { 160, 160, 30, 0 },  { 195, 195, 45, 0 },    70, GLINT(WHITE, 90), 1, 0 },
    [DOOM_FX_TELEPORT] = { "teleport", 300, DOOM_NEAR, { 130, 130, 40, 40 }, { 210, 210, 120, 220 }, 250, GLINT(GREEN, 600), 4, 200 },

    /* to the player: by the damage; by the speed, 8 units a tic is a step too high; by the push, 156 is a run
     * straight at the wall. An empty gun is a click, over before a shot's buzz is up to speed. */
    [DOOM_FX_HURT]     = { "hurt",     0, 40, { 247, 247, 150, 60 }, { 247, 247, 290, 240 }, 220, GLINT(RED, 1000), 5, 140 },
    [DOOM_FX_LAND]     = { "land",     8, 28, { 220, 220, 70, 50 }, { 247, 247, 200, 160 }, DARK },
    [DOOM_FX_BUMP]     = { "bump",     0, 0, NONE, { 205, 205, 55, 0 },      DARK },
    [DOOM_FX_GRIND]    = { "grind",    15, 110, { 112, 112, 130, 30, 60 }, { 121, 121, 130, 40, 42 }, DARK },
    [DOOM_FX_LOCKED]   = { "locked",   0, 0, NONE, { 190, 190, 60, 0 },      120, GLINT(RED, 150), 1, 0 },
    [DOOM_FX_EMPTY]    = { "empty",    0, 0, NONE, { 247, 247, 22, 0 },      DARK },
    [DOOM_FX_DEATH]    = { "death",    0, 0, NONE, { 247, 247, 300, 900 },   2600, GLINT(RED, 2600), 7, 2200 },
    [DOOM_FX_FRAG]     = { "frag",     0, 0, NONE, { 247, 247, 290, 420 },   110, BLINK(4, WHITE, 110), 6, 430 },

    [DOOM_FX_ITEM]     = { "item",     0, 0, NONE, { 170, 170, 36, 0 },      200, GLINT(GOLD, 200), 3, 60 },
    [DOOM_FX_WEAPON]   = { "weapon",   0, 0, NONE, { 195, 195, 70, 50 },     150, BLINK(2, GOLD, 150), 4, 280 },
    [DOOM_FX_BLUEKEY]  = { "bluekey",  0, 0, NONE, { 195, 195, 55, 40 },     170, BLINK(3, ((doom_rgb_t){ 0, 60, 255 }), 170), 5, 480 },
    [DOOM_FX_YELLOWKEY] = { "yellowkey", 0, 0, NONE, { 195, 195, 55, 40 },   170, BLINK(3, ((doom_rgb_t){ 255, 200, 0 }), 170), 5, 480 },
    [DOOM_FX_REDKEY]   = { "redkey",   0, 0, NONE, { 195, 195, 55, 40 },     170, BLINK(3, RED, 170), 5, 480 },
    [DOOM_FX_SPHERE]   = { "sphere",   0, 0, NONE, { 204, 204, 100, 200 },   900, { DOOM_L_SWELL, 1, false, { 0, 90, 255 }, { 0 }, 900 }, 5, 700 },
    [DOOM_FX_INVULN]   = { "invuln",   0, 0, NONE, { 204, 204, 100, 200 },   900, { DOOM_L_SWELL, 1, false, WHITE, { 0 }, 900 }, 5, 700 },
    [DOOM_FX_BERSERK]  = { "berserk",  0, 0, NONE, { 230, 230, 140, 260 },   900, { DOOM_L_SWELL, 1, false, RED, { 0 }, 900 }, 5, 700 },
    [DOOM_FX_BLUR]     = { "blur",     0, 0, NONE, { 204, 204, 100, 200 },   900, { DOOM_L_SWELL, 1, false, { 150, 30, 255 }, { 0 }, 900 }, 5, 700 },
    [DOOM_FX_SUIT]     = { "suit",     0, 0, NONE, { 204, 204, 100, 200 },   900, { DOOM_L_SWELL, 1, false, GREEN, { 0 }, 900 }, 5, 700 },
    [DOOM_FX_MAP]      = { "map",      0, 0, NONE, { 204, 204, 100, 200 },   900, { DOOM_L_SWELL, 1, false, { 0, 200, 255 }, { 0 }, 900 }, 5, 700 },
    [DOOM_FX_GOGGLES]  = { "goggles",  0, 0, NONE, { 204, 204, 100, 200 },   900, { DOOM_L_SWELL, 1, false, { 255, 255, 150 }, { 0 }, 900 }, 5, 700 },
    [DOOM_FX_SECRET]   = { "secret",   0, 0, NONE, { 190, 190, 90, 120 },    140, BLINK(4, ((doom_rgb_t){ 170, 40, 255 }), 140), 5, 500 },

    [DOOM_FX_DONE]     = { "done",     0, 0, NONE, { 235, 235, 220, 600 },   220, { DOOM_L_ALT, 6, true, GOLD, { 255, 40, 0 }, 220 }, 7, 1300 },
    [DOOM_FX_TICK]     = { "tick",     0, 0, NONE, { 160, 160, 20, 0 },      60, GLINT(((doom_rgb_t){ 150, 100, 20 }), 60), 1, 0 },
    [DOOM_FX_ROW]      = { "row",      0, 0, NONE, { 235, 235, 75, 60 },     300, GLINT(GOLD, 300), 3, 100 },
    [DOOM_FX_MOVE]     = { "move",     0, 0, NONE, { 165, 165, 20, 0 },      90, GLINT(((doom_rgb_t){ 160, 20, 0 }), 90), 1, 0 },
    [DOOM_FX_PICK]     = { "pick",     0, 0, NONE, { 195, 195, 40, 0 },      200, GLINT(RED, 200), 3, 60 },
};

static const row_t *row(int fx) { return fx > DOOM_FX_NONE && fx < DOOM_FX_COUNT ? &k[fx] : NULL; }
static int mix(int a, int b, int t) { return a + (b - a) * t / 255; }

const char *doom_fx_name(int fx) { return row(fx) ? k[fx].name : NULL; }

int doom_fx_find(const char *name)
{
    for (int i = 1; i < DOOM_FX_COUNT; ++i)
        if (!strcmp(k[i].name, name)) return i;
    return DOOM_FX_NONE;
}

int doom_fx_reach(int fx) { return row(fx) && k[fx].lo > k[fx].hi ? k[fx].lo : 0; }

int doom_fx_power(int fx, int how)
{
    const row_t *r = row(fx);
    if (!r) return 0;
    if (r->lo == r->hi) return 255;
    if (r->lo < r->hi) {                                /* harder is more */
        const int p = how <= r->lo ? 0 : how >= r->hi ? 255 : (how - r->lo) * 255 / (r->hi - r->lo);
        return p ? p : 1;
    }
    if (how >= r->lo) return 0;                         /* nearer is more, and the more the nearer */
    if (how <= r->hi) return 255;
    const int q = (r->lo - how) * 255 / (r->lo - r->hi), p = (q * q / 255 + q) / 2;
    return p ? p : 1;
}

/* ------------------------------------------------------------- the motor */

bool doom_fx_buzz(int fx, int power, doom_buzz_t *b)
{
    const row_t *r = row(fx);
    if (!r || power <= 0 || !r->full.duty) return false;
    const doom_buzz_t *w = r->weak.duty ? &r->weak : &r->full, *f = &r->full;
    b->from = (uint8_t)mix(w->from, f->from, power);
    b->duty = (uint8_t)mix(w->duty, f->duty, power);
    b->hold = (uint16_t)mix(w->hold, f->hold, power);
    b->fade = (uint16_t)mix(w->fade, f->fade, power);
    b->rough = (uint8_t)mix(w->rough, f->rough, power);
    return true;
}

static int noise(uint32_t t, uint32_t slot)             /* 0 .. 255, a new value each slot and a smooth way there */
{
    uint32_t v[2];
    for (uint32_t i = 0; i < 2; ++i) {
        v[i] = (t / slot + i) * 2654435761u;
        v[i] = (v[i] ^ v[i] >> 15) * 2246822519u;
        v[i] = v[i] >> 13 & 255;
    }
    const int f = (int)(t % slot * 256 / slot), e = f * f * (768 - 2 * f) >> 16;
    return (int)v[0] + ((int)v[1] - (int)v[0]) * e / 256;
}

/* What is left of it t ms on, at now; -1: over. */
static int at(const doom_buzz_t *b, uint32_t t, uint32_t now)
{
    /* rough: it lets go of the motor and has it again some ten times a second, never twice the same */
    const int less = b->rough * (255 - noise(now, 18)) / 255;
    if (t < b->hold) return b->from + (b->duty - b->from) * (int)t / b->hold - less;
    t -= b->hold;
    if (t >= b->fade) return -1;
    const int d = (b->duty - less) * (int)(b->fade - t) / b->fade;
    return d < DOOM_FLOOR ? -1 : d;
}

static uint32_t past(uint32_t t, uint32_t now) { return (int32_t)(now - t) > 0 ? now - t : 0; }

void doom_mix_add(doom_mix_t *m, const doom_buzz_t *b, uint32_t now)
{
    int weakest = 0, least = 1 << 30;
    for (int i = 0; i < DOOM_VOICES; ++i) {             /* its own place, a free one, or the one with the least left to do */
        const int d = m->v[i].on ? at(&m->v[i].b, past(m->v[i].t, now), now) : -1;
        const int left = d < 0 ? -1 : b->rough && m->v[i].b.rough ? -2 : d * ((int)m->v[i].b.hold + m->v[i].b.fade - (int)past(m->v[i].t, now));
        if (left < least) least = left, weakest = i;
    }
    m->v[weakest].b = *b;
    m->v[weakest].t = now;
    m->v[weakest].on = true;
}

bool doom_mix_on(const doom_mix_t *m)
{
    for (int i = 0; i < DOOM_VOICES; ++i)
        if (m->v[i].on) return true;
    return false;
}

int doom_mix_duty(doom_mix_t *m, int level, uint32_t now)
{
    static const uint8_t top[4] = { 0, 170, 212, DOOM_FULL };                  /* OFF, LOW, MED, HIGH: the most of each */
    const int most = level < 0 || level > 3 ? 0 : top[level], dt = (int)past(m->t, now) > 50 ? 50 : (int)past(m->t, now);
    int d = 0;
    for (int i = 0; i < DOOM_VOICES; ++i) {
        if (!m->v[i].on) continue;
        const int v = at(&m->v[i].b, past(m->v[i].t, now), now);
        if (v < 0) m->v[i].on = false;
        else if (v > d) d = v;
    }
    if (d < DOOM_FLOOR || !most) d = 0;
    else d = DOOM_FLOOR + (d - DOOM_FLOOR) * (most - DOOM_FLOOR) / (DOOM_FULL - DOOM_FLOOR);
    if (d && !m->duty) m->kick = now + DOOM_KICK_MS;
    if (d && d < DOOM_KICK && past(now, m->kick)) d = DOOM_KICK;
    /* what it had since the last look, then what it may have now (the next look is 10 ms off at most) */
    m->heat += (m->duty - DOOM_STEADY) * dt;
    if (m->heat < 0) m->heat = 0;
    m->over = m->duty > DOOM_STEADY ? m->over + dt : 0;
    if (d > DOOM_STEADY && (m->over >= DOOM_FULL_MS - 10 || m->heat >= (DOOM_FULL - DOOM_STEADY) * (DOOM_FULL_MS - 10))) d = DOOM_STEADY;
    m->t = now;
    m->duty = (uint8_t)d;
    return d;
}

/* ------------------------------------------------------------ the lights */

static doom_rgb_t dim(doom_rgb_t c, int v)
{
    const doom_rgb_t o = { (uint8_t)(c.r * v / 255), (uint8_t)(c.g * v / 255), (uint8_t)(c.b * v / 255) };
    return o;
}

bool doom_fx_flash(int fx, int power, doom_rgb_t tint, doom_flash_t *f)
{
    const row_t *r = row(fx);
    if (!r || power <= 0 || !r->light.shape) return false;
    *f = r->light;
    if (tint.r | tint.g | tint.b) f->a = tint;
    f->ms = (uint16_t)mix(r->ms0, r->light.ms, power);
    if (r->lo > r->hi) f->a = dim(f->a, mix(70, 255, power));                  /* the further, the dimmer */
    return true;
}

bool doom_flash_gate(doom_gate_t *g, int fx, uint32_t now)
{
    const row_t *r = row(fx);
    if (!r || !r->light.shape) return false;
    if (r->rank < g->rank && past(now, g->until)) return false;
    if (r->rank <= g->rank && g->last && past(g->last, now) < 40) return false;          /* (the C5 hears no more than that) */
    g->rank = r->rank;
    g->last = now ? now : 1;
    g->until = now + r->keep;
    return true;
}

doom_rgb_t doom_lamp(const uint32_t sum[3])
{
    uint32_t v[3], lo = sum[0], hi = 0;
    for (int i = 1; i < 3; ++i)
        if (sum[i] < lo) lo = sum[i];
    for (int i = 0; i < 3; ++i) {
        v[i] = (sum[i] - lo / 4 * 3) >> 8;              /* (the sums: 24 bits of them at most) */
        if (v[i] > hi) hi = v[i];
    }
    if (!hi) return (doom_rgb_t){ 0, 0, 0 };
    return (doom_rgb_t){ (uint8_t)(v[0] * 255 / hi), (uint8_t)(v[1] * 255 / hi), (uint8_t)(v[2] * 255 / hi) };
}

doom_rgb_t doom_room(doom_rgb_t hue, int light)
{
    light = light < 0 ? 0 : light > 255 ? 255 : light;
    return dim(hue, light * (light + 255) / 510 * 166 / 255);   /* (the flashes stand out over it: two thirds at most) */
}

doom_rgb_t doom_room_shot(doom_rgb_t room, doom_rgb_t shot, int near)
{
    near = near < 0 ? 0 : near > 255 ? 255 : near;
    const int in = near * near / 255;
    return (doom_rgb_t){ (uint8_t)mix(room.r, shot.r, in), (uint8_t)mix(room.g, shot.g, in), (uint8_t)mix(room.b, shot.b, in) };
}

doom_rgb_t doom_room_under(doom_rgb_t room, uint32_t t, uint32_t ms)
{
    if (t >= ms) return room;
    const int left = (int)(255 * (ms - t) / ms);        /* (a glint goes as the square of it) */
    return dim(room, 255 - left * left / 255);
}

doom_rgb_t doom_marine(int seat)
{
    static const doom_rgb_t k[4] = { { 30, 255, 20 }, { 70, 50, 255 }, { 220, 80, 0 }, { 255, 0, 0 } };
    return k[seat & 3];
}

void doom_vitals_glow(const doom_vitals_t *l, doom_glow_t g[2])
{
    static const struct { int at; doom_rgb_t c; } m[] = {
        { 20, { 255, 0, 0 } }, { 35, { 255, 70, 0 } }, { 60, { 255, 170, 0 } }, { 80, { 150, 255, 0 } }, { 100, { 0, 255, 0 } },
        { 101, { 0, 230, 200 } }, { 200, { 0, 40, 255 } },
    };
    enum { M = sizeof m / sizeof *m, BLINKS = 4 * 32 };                         /* the game blinks them out like this */
    const uint16_t blink = 16 * 1000 / 35;
    memset(g, 0, 2 * sizeof *g);
    g[0].ms = g[1].ms = 1000;
    if (l->burn) {
        const bool made = l->marine.r | l->marine.g | l->marine.b;
        for (int i = 0; i < 2; ++i) g[i] = made ? (doom_glow_t){ DOOM_G_BREATHE, 0, l->marine, { 0 }, 2400 } : (doom_glow_t){ DOOM_G_FLAME, (uint8_t)(i * 128), { 255, 110, 10 }, { 130, 10, 0 }, 900 };
        return;
    }
    doom_glow_t *f = &g[0], *b = &g[1];
    if (l->room.r | l->room.g | l->room.b) f->pat = DOOM_G_SOLID, f->a = l->room;
    if (l->dead || l->health <= 0) return;

    if (l->invuln) {
        *b = (doom_glow_t){ l->invuln > BLINKS ? DOOM_G_SOLID : DOOM_G_PULSE, 0, WHITE, { 0 }, l->invuln > BLINKS ? 1000 : blink };
        return;
    }
    int i = 0;
    while (i < M - 1 && l->health >= m[i + 1].at) ++i;
    b->pat = DOOM_G_SOLID;
    b->a = m[i].c;
    if (i < M - 1 && l->health > m[i].at) {
        const int t = (l->health - m[i].at) * 255 / (m[i + 1].at - m[i].at);
        b->a.r = (uint8_t)mix(m[i].c.r, m[i + 1].c.r, t);
        b->a.g = (uint8_t)mix(m[i].c.g, m[i + 1].c.g, t);
        b->a.b = (uint8_t)mix(m[i].c.b, m[i + 1].c.b, t);
    }
    if (l->health <= 25) {                              /* a red heartbeat, quicker as it falls */
        b->pat = DOOM_G_HEART;
        b->a = (doom_rgb_t)RED;
        b->ms = (uint16_t)(400 + 28 * l->health);
    }
}

#endif /* RB_DOOM */
