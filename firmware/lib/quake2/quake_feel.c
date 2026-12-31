/**
 * quake_feel.c - what happens in Quake 2 for the motor and the lights, as DOOM's is (doom_feel.h): most of it is told by
 * its sound, which says what it is, whose and where; the hurt, the wall and the room by looking.
 *
 * Quake 2, (C) 1997-2001 Id Software, Inc. GPL, version 2 or any later one (LICENSE).
 */
#if defined(RB_QUAKE) && RB_QUAKE

#include "q2/client/client.h"
#include "quake_int.h"

#include <strings.h>

static const doom_rgb_t DARK_ = { 0, 0, 0 }, BLUE_ = { 60, 130, 255 }, LIME_ = { 60, 255, 40 }, GOLD_ = { 255, 190, 20 };

static struct {
    int health;                         /* as it was, -1: not known yet */
    int level;
    uint32_t wall, hit, shoved;         /* he pushes against something since; the last fight; the last hurt */
    bool bumped;
    float fast;                         /* as fast as he was, units a second */
    bool seat;                          /* whose colours a match has him in */
} F;

void quake_feel(int fx, int how, doom_rgb_t tint) { if (H->fx) H->fx(H->ctx, fx, how, tint); }

enum { BY_ME = 1, BY_ALL = 2, BY_OTHERS = 4, FIGHT = 8 };       /* whose: the player's own, anybody's by how far, all the others' by how far */
#define NO_TINT 0
typedef struct { const char *name; uint8_t who, fx, tint; } told_t;
static const told_t k[] = {             /* the first that fits; a name is the start of its file's */
    { "weapons/blastf1a",   BY_ME | FIGHT,     DOOM_FX_PISTOL,   3 },
    { "weapons/hyprbf1a",   BY_ME | FIGHT,     DOOM_FX_PLASMA,   3 },
    { "weapons/shotgf1b",   BY_ME | FIGHT,     DOOM_FX_SHOTGUN,  0 },
    { "weapons/sshotf1b",   BY_ME | FIGHT,     DOOM_FX_SUPER,    0 },
    { "weapons/machgf",     BY_ME | FIGHT,     DOOM_FX_CHAINGUN, 0 },
    { "weapons/grenlf1a",   BY_ME | FIGHT,     DOOM_FX_ROCKET,   0 },
    { "weapons/rocklf1a",   BY_ME | FIGHT,     DOOM_FX_ROCKET,   0 },
    { "weapons/railgf1a",   BY_ME | FIGHT,     DOOM_FX_ROCKET,   1 },
    { "weapons/bfg__f1y",   BY_ME | FIGHT,     DOOM_FX_BFG,      0 },
    { "weapons/hgrent1a",   BY_ME | FIGHT,     DOOM_FX_FIST,     0 },
    { "weapons/noammo",     BY_ME,             DOOM_FX_EMPTY,    0 },
    { "weapons/blastf1a",   BY_OTHERS | FIGHT, DOOM_FX_ENEMY,    3 },
    { "weapons/hyprbf1a",   BY_OTHERS | FIGHT, DOOM_FX_ENEMY,    3 },
    { "weapons/railgf1a",   BY_OTHERS | FIGHT, DOOM_FX_ENEMY,    1 },
    { "weapons/bfg__f1y",   BY_OTHERS | FIGHT, DOOM_FX_ENEMY,    2 },
    { "weapons/bfg__x1b",   BY_ALL | FIGHT,    DOOM_FX_BLAST,    2 },
    { "weapons/rocklx1a",   BY_ALL | FIGHT,    DOOM_FX_BLAST,    0 },
    { "weapons/grenlx1a",   BY_ALL | FIGHT,    DOOM_FX_BLAST,    0 },
    { "weapons/hgrenx1a",   BY_ALL | FIGHT,    DOOM_FX_BLAST,    0 },
    { "weapons/xpld_wat",   BY_ALL | FIGHT,    DOOM_FX_BLAST,    1 },
    { "weapons/lashit",     BY_ALL,            DOOM_FX_BURST,    3 },
    { "weapons/shotgf1b",   BY_OTHERS | FIGHT, DOOM_FX_ENEMY,    0 },
    { "weapons/sshotf1b",   BY_OTHERS | FIGHT, DOOM_FX_ENEMY,    0 },
    { "weapons/machgf",     BY_OTHERS | FIGHT, DOOM_FX_ENEMY,    0 },
    { "weapons/grenlf1a",   BY_OTHERS | FIGHT, DOOM_FX_ENEMY,    0 },
    { "weapons/rocklf1a",   BY_OTHERS | FIGHT, DOOM_FX_ENEMY,    0 },
    { "world/explod",       BY_ALL,            DOOM_FX_BLAST,    0 },
    { "soldier/solatck",    BY_ALL | FIGHT,    DOOM_FX_ENEMY,    0 },
    { "infantry/infatck1",  BY_ALL | FIGHT,    DOOM_FX_ENEMY,    0 },
    { "infantry/melee2",    BY_ALL | FIGHT,    DOOM_FX_CLAW,     0 },
    { "gunner/gunatck",     BY_ALL | FIGHT,    DOOM_FX_ENEMY,    0 },
    { "berserk/attack",     BY_ALL | FIGHT,    DOOM_FX_CLAW,     0 },
    { "parasite/paratck",   BY_ALL | FIGHT,    DOOM_FX_CLAW,     0 },
    { "flyer/flyatck3",     BY_ALL | FIGHT,    DOOM_FX_ENEMY,    3 },
    { "flyer/flyatck",      BY_ALL | FIGHT,    DOOM_FX_CLAW,     0 },
    { "tank/tnkatck",       BY_ALL | FIGHT,    DOOM_FX_ENEMY,    3 },
    { "tank/tnkatk2",       BY_ALL | FIGHT,    DOOM_FX_ENEMY,    0 },
    { "tank/rocket",        BY_ALL | FIGHT,    DOOM_FX_ENEMY,    0 },
    { "tank/step",          BY_ALL,            DOOM_FX_STEPS,    0 },
    { "tank/thud",          BY_ALL,            DOOM_FX_STEPS,    0 },
    { "doors/dr1_strt",     BY_ALL,            DOOM_FX_DOOR,     0 },
    { "doors/dr1_end",      BY_ALL,            DOOM_FX_DOOR,     0 },
    { "plats/pt1_strt",     BY_ALL,            DOOM_FX_LIFT,     0 },
    { "plats/pt1_end",      BY_ALL,            DOOM_FX_LIFT,     0 },
    { "switches/",          BY_ALL,            DOOM_FX_SWITCH,   0 },
    { "misc/tele1",         BY_ALL,            DOOM_FX_TELEPORT, 2 },
    { "misc/bigtele",       BY_ALL,            DOOM_FX_TELEPORT, 2 },
    { "misc/keytry",        BY_ME,             DOOM_FX_LOCKED,   0 },
    { "misc/keyuse",        BY_ME,             DOOM_FX_SWITCH,   0 },
    { "misc/secret",        BY_ME,             DOOM_FX_SECRET,   0 },
    { "misc/w_pkup",        BY_ME,             DOOM_FX_WEAPON,   0 },
    { "misc/am_pkup",       BY_ME,             DOOM_FX_ITEM,     0 },
    { "misc/ar",            BY_ME,             DOOM_FX_ITEM,     2 },
    { "misc/power1",        BY_ME,             DOOM_FX_SWITCH,   0 },
    { "items/damage.",      BY_ME,             DOOM_FX_BERSERK,  0 },
    { "items/protect.",     BY_ME,             DOOM_FX_INVULN,   0 },
    { "items/m_health",     BY_ME,             DOOM_FX_SPHERE,   0 },
    { "items/pkup",         BY_ME,             DOOM_FX_WEAPON,   0 },
    { "items/",             BY_ME,             DOOM_FX_ITEM,     0 },
    { "player/male/death",  BY_ME,             DOOM_FX_DEATH,    0 },
    { "player/male/fall",   BY_ME,             DOOM_FX_LAND,     20 },
    { "player/land1",       BY_ME,             DOOM_FX_LAND,     11 },
    { "player/watr_in",     BY_ME,             DOOM_FX_LAND,     12 },
    { "misc/udeath",        BY_ALL,            DOOM_FX_BURST,    0 },
};

void quake_feel_sound(const char *name, int ent, const float *at) {
    if (cls.state != ca_active) return;
    const bool me = ent == cl.playernum + 1;
    for (unsigned i = 0; i < sizeof k / sizeof *k; i++) {
        const told_t *const t = &k[i];
        if (strncasecmp(name, t->name, strlen(t->name)) || (me && t->who & BY_OTHERS) || (!me && t->who & BY_ME)) continue;
        vec3_t d;
        VectorSubtract(at, cl.refdef.vieworg, d);
        const int far = me ? 0 : (int)VectorLength(d);
        if (t->who & FIGHT && far < 1200) F.hit = H->ms(H->ctx) | 1;
        const bool land = t->fx == DOOM_FX_LAND;
        quake_feel(t->fx, land ? t->tint : far, land ? DARK_ : t->tint == 1 ? BLUE_ : t->tint == 2 ? LIME_ : t->tint == 3 ? GOLD_ : DARK_);
        return;
    }
}

bool quake_feel_fights(void) { return F.hit && H->ms(H->ctx) - F.hit < 1500; }

/* Pushed against a wall: what he wants and what comes of it. */
static void wall(uint32_t now) {
    const pmove_state_t *const pm = &cl.frame.playerstate.pmove;
    const usercmd_t *const cmd = &cl.cmds[(cls.netchan.outgoing_sequence - 1) & (CMD_BACKUP - 1)];
    const float a = cl.viewangles[YAW] * (float)(M_PI / 180), c = cosf(a), s = sinf(a);
    float x = cmd->forwardmove * c + cmd->sidemove * s, y = cmd->forwardmove * s - cmd->sidemove * c;
    const float want = sqrtf(x * x + y * y), vx = pm->velocity[0] * 0.125f, vy = pm->velocity[1] * 0.125f;
    const float was = F.fast;
    F.fast = sqrtf(vx * vx + vy * vy);
    if (want < 60 || pm->pm_type != PM_NORMAL || !(pm->pm_flags & PMF_ON_GROUND) || pm->pm_flags & PMF_DUCKED) { F.wall = 0; F.bumped = false; return; }
    const float takes = want - (vx * x + vy * y) / want;                /* the part of the push the wall has */
    if (takes < want * 0.22f || takes < 40) { F.wall = 0; F.bumped = false; return; }
    if (!F.wall) F.wall = now;
    if (!F.bumped && (was > 120 && F.fast < was * 0.75f)) { F.bumped = true; quake_feel(DOOM_FX_BUMP, 0, DARK_); }
    if (now - F.wall < 250) return;                                      /* (he may only be getting under way) */
    if (!F.bumped) { F.bumped = true; quake_feel(DOOM_FX_BUMP, 0, DARK_); }
    quake_feel(DOOM_FX_GRIND, (int)(takes * 156 / 300), DARK_);
}

void quake_feel_frame(void) {
    const uint32_t now = H->ms(H->ctx) | 1;
    const int health = cl.frame.playerstate.stats[STAT_HEALTH];
    if (cls.state != ca_active || cls.disable_screen || cls.key_dest == key_menu || F.level != cl.servercount) {
        F.level = cl.servercount;
        F.health = -1;
        F.wall = 0;
        return;
    }
    if (F.health > 0 && health < F.health && !(health == F.health - 1 && health >= 100)) {        /* (over 100 it runs down by itself) */
        quake_feel(DOOM_FX_HURT, F.health - health, DARK_);
        F.hit = now;
    }
    F.health = health;
    if (!cl.attractloop && health > 0) wall(now);
}

#endif
