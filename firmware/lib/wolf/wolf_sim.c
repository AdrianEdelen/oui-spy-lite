/**
 * wolf_sim.c - Wolfenstein 3D's game: how guards stand, walk, see, hear, chase, shoot and die, how doors and secret
 * walls move, what a man can do, and one step of all of it (wolf_sim.h).
 *
 * WL_STATE, WL_ACT1, WL_ACT2, WL_AGENT, WL_PLAY and WL_GAME, in their order, with their names where they still do the
 * same. Wolfenstein 3D, (C) 1992 Id Software, Inc.; Wolf4SDL (C) 2007-2011 Moritz "Ripper" Kroll; Intenseflow (C)
 * 2010-2026 Fabian Greffrath. GPL, version 2 or any later one (LICENSE).
 *
 * The first version played its demos a little otherwise than Wolf4SDL plays the game (a guard by a door, a dog's bite
 * out of the corner of an eye): W->demo says which.
 */
#include "wolf_sim.h"

#include <string.h>

#ifdef WOLF_HOST
#define ONE _Thread_local               /* the host tests play several games at once */
#else
#define ONE
#endif

/* The game a call is about; the man whose turn it is, and his object; the man a guard is after. One task at a time. */
static ONE wolf_t *W;
static ONE wolf_man_t *P, *T;
static ONE wolf_ob_t *Po;
static ONE int tics;

#define OB(i)       (&W->ob[i])
#define NR(o)       ((uint16_t)((o) - W->ob))
#define SEAT(m)     ((int)((m) - W->man))
#define TO(m)       (OB((m)->ob))       /* a man's object */
#define MATCH       (W->seats > 1)
#define LIVES(m)    ((m)->in && (!MATCH || (m)->health > 0))      /* (alone he plays on to the end of the step he dies in) */
#define EACH(m)     for (wolf_man_t *m = W->man; m < W->man + W->seats; m++) if (m->in)
#define IS_OB(a)    ((a) >= 256)
#define MARK(o)     ((uint16_t)(256 + NR(o)))
#define OF(a)       (OB((a) - 256))
#define SPOT(p, tx, ty) (W->plane[p][((ty) << 6) + (tx)])
#define ABS(x)      ((x) < 0 ? -(x) : (x))

#define AREATILE        107
#define AMBUSHTILE      106
#define ICONARROWS      90
#define PUSHABLETILE    98
#define EXITTILE        99
#define ELEVATORTILE    21
#define ALTELEVATORTILE 107
#define MINACTORDIST    0x10000
#define MINSIGHT        0x18000
#define RUNSPEED        6000
#define MOVESCALE       150
#define BACKMOVESCALE   100
#define ANGLESCALE      20
#define SPDPATROL       512
#define SPDDOG          1500
#define BJRUNSPEED      2048
#define BJJUMPSPEED     680
#define OPENTICS        300
#define EXTRAPOINTS     40000
#define STARTAMMO       8
#define BACK_TICS       (30 * 70)       /* (a match) what was taken comes back after this */
#define DEAD_TICS       (3 * 70)        /* ... and a man, at the latest ... */
#define DEAD_LEAST      40              /* ... at a press not before this */
#define SAFE_TICS       105             /* ... and then nothing hurts him for this long */

static int32_t mul(int32_t a, int32_t b) { return (int32_t)(((int64_t)a * b + 0x8000) >> 16); }

/* ----------------------------------------------------------------- what happened */

static void tell(int what, int n, int who, int by, int32_t x, int32_t y) {
    if (W->evs < WOLF_EVS) W->ev[W->evs++] = (wolf_ev_t){ (uint8_t)what, (uint8_t)n, (uint8_t)who, (uint8_t)by, x, y };
}
static void sound_ob(int snd, const wolf_ob_t *o) { tell(WOLF_EV_SOUND, snd, 255, 255, o->x, o->y); }
static void sound_tile(int snd, int tx, int ty) { tell(WOLF_EV_SOUND, snd, 255, 255, (tx << 16) + 0x8000, (ty << 16) + 0x8000); }
static void sound_own(int snd, const wolf_man_t *m) { tell(WOLF_EV_OWN, snd, SEAT(m), 255, 0, 0); }
static void sound_all(int snd) { tell(WOLF_EV_OWN, snd, 255, 255, 0, 0); }

/* ------------------------------------------------------------------- the dice */

static const uint8_t rndtable[256] = {
    0,   8, 109, 220, 222, 241, 149, 107,  75, 248, 254, 140,  16,  66,  74,  21,
    211,  47,  80, 242, 154,  27, 205, 128, 161,  89,  77,  36,  95, 110,  85,  48,
    212, 140, 211, 249,  22,  79, 200,  50,  28, 188,  52, 140, 202, 120,  68, 145,
    62,  70, 184, 190,  91, 197, 152, 224, 149, 104,  25, 178, 252, 182, 202, 182,
    141, 197,   4,  81, 181, 242, 145,  42,  39, 227, 156, 198, 225, 193, 219,  93,
    122, 175, 249,   0, 175, 143,  70, 239,  46, 246, 163,  53, 163, 109, 168, 135,
    2, 235,  25,  92,  20, 145, 138,  77,  69, 166,  78, 176, 173, 212, 166, 113,
    94, 161,  41,  50, 239,  49, 111, 164,  70,  60,   2,  37, 171,  75, 136, 156,
    11,  56,  42, 146, 138, 229,  73, 146,  77,  61,  98, 196, 135, 106,  63, 197,
    195,  86,  96, 203, 113, 101, 170, 247, 181, 113,  80, 250, 108,   7, 255, 237,
    129, 226,  79, 107, 112, 166, 103, 241,  24, 223, 239, 120, 198,  58,  60,  82,
    128,   3, 184,  66, 143, 224, 145, 224,  81, 206, 163,  45,  63,  90, 168, 114,
    59,  33, 159,  95,  28, 139, 123,  98, 125, 196,  15,  70, 194, 253,  54,  14,
    109, 226,  71,  17, 161,  93, 186,  87, 244, 138,  20,  52, 123, 251,  26,  36,
    17,  46,  52, 231, 232,  76,  31, 221,  84,  37, 216, 165, 212, 106, 197, 242,
    98,  43,  39, 175, 254, 145, 190,  84, 118, 222, 187, 136, 120, 163, 236, 249,
};
static int rnd(void) { return rndtable[++W->rnd]; }

/* ------------------------------------------------------------------ the states */

enum { TH_NONE, TH_STAND, TH_PATH, TH_CHASE, TH_DOG, TH_BJRUN, TH_BJJUMP, TH_PLAYER, TH_ATTACK };
enum { A_NONE, A_SCREAM, A_SHOOT, A_BITE, A_YELL, A_DONE };
enum {
    S_NULL, S_PLAYER, S_ATTACK,
    S_GRDSTAND, S_GRDPATH1, S_GRDPATH1S, S_GRDPATH2, S_GRDPATH3, S_GRDPATH3S, S_GRDPATH4, S_GRDPAIN, S_GRDPAIN1,
    S_GRDSHOOT1, S_GRDSHOOT2, S_GRDSHOOT3, S_GRDCHASE1, S_GRDCHASE1S, S_GRDCHASE2, S_GRDCHASE3, S_GRDCHASE3S, S_GRDCHASE4,
    S_GRDDIE1, S_GRDDIE2, S_GRDDIE3, S_GRDDIE4,
    S_DOGPATH1, S_DOGPATH1S, S_DOGPATH2, S_DOGPATH3, S_DOGPATH3S, S_DOGPATH4,
    S_DOGJUMP1, S_DOGJUMP2, S_DOGJUMP3, S_DOGJUMP4, S_DOGJUMP5,
    S_DOGCHASE1, S_DOGCHASE1S, S_DOGCHASE2, S_DOGCHASE3, S_DOGCHASE3S, S_DOGCHASE4,
    S_DOGDIE1, S_DOGDIE2, S_DOGDIE3, S_DOGDEAD,
    S_SSSTAND, S_SSPATH1, S_SSPATH1S, S_SSPATH2, S_SSPATH3, S_SSPATH3S, S_SSPATH4, S_SSPAIN, S_SSPAIN1,
    S_SSSHOOT1, S_SSSHOOT2, S_SSSHOOT3, S_SSSHOOT4, S_SSSHOOT5, S_SSSHOOT6, S_SSSHOOT7, S_SSSHOOT8, S_SSSHOOT9,
    S_SSCHASE1, S_SSCHASE1S, S_SSCHASE2, S_SSCHASE3, S_SSCHASE3S, S_SSCHASE4,
    S_SSDIE1, S_SSDIE2, S_SSDIE3, S_SSDIE4,
    S_BOSSSTAND, S_BOSSCHASE1, S_BOSSCHASE1S, S_BOSSCHASE2, S_BOSSCHASE3, S_BOSSCHASE3S, S_BOSSCHASE4,
    S_BOSSDIE1, S_BOSSDIE2, S_BOSSDIE3, S_BOSSDIE4,
    S_BOSSSHOOT1, S_BOSSSHOOT2, S_BOSSSHOOT3, S_BOSSSHOOT4, S_BOSSSHOOT5, S_BOSSSHOOT6, S_BOSSSHOOT7, S_BOSSSHOOT8,
    S_BJRUN1, S_BJRUN1S, S_BJRUN2, S_BJRUN3, S_BJRUN3S, S_BJRUN4, S_BJJUMP1, S_BJJUMP2, S_BJJUMP3, S_BJJUMP4,
    S_COUNT
};
typedef struct { uint8_t turns; int16_t shape, tics; uint8_t think, action, next; } state_t;
static const state_t states[S_COUNT] = {
    [S_PLAYER] = { 0, 0, 0, TH_PLAYER, 0, S_NULL },
    [S_ATTACK] = { 0, 0, 0, TH_ATTACK, 0, S_NULL },

    [S_GRDSTAND] = { 1, 50, 0, TH_STAND, 0, S_GRDSTAND },
    [S_GRDPATH1] = { 1, 58, 20, TH_PATH, 0, S_GRDPATH1S },
    [S_GRDPATH1S] = { 1, 58, 5, 0, 0, S_GRDPATH2 },
    [S_GRDPATH2] = { 1, 66, 15, TH_PATH, 0, S_GRDPATH3 },
    [S_GRDPATH3] = { 1, 74, 20, TH_PATH, 0, S_GRDPATH3S },
    [S_GRDPATH3S] = { 1, 74, 5, 0, 0, S_GRDPATH4 },
    [S_GRDPATH4] = { 1, 82, 15, TH_PATH, 0, S_GRDPATH1 },
    [S_GRDPAIN] = { 2, 90, 10, 0, 0, S_GRDCHASE1 },
    [S_GRDPAIN1] = { 2, 94, 10, 0, 0, S_GRDCHASE1 },
    [S_GRDSHOOT1] = { 0, 96, 20, 0, 0, S_GRDSHOOT2 },
    [S_GRDSHOOT2] = { 0, 97, 20, 0, A_SHOOT, S_GRDSHOOT3 },
    [S_GRDSHOOT3] = { 0, 98, 20, 0, 0, S_GRDCHASE1 },
    [S_GRDCHASE1] = { 1, 58, 10, TH_CHASE, 0, S_GRDCHASE1S },
    [S_GRDCHASE1S] = { 1, 58, 3, 0, 0, S_GRDCHASE2 },
    [S_GRDCHASE2] = { 1, 66, 8, TH_CHASE, 0, S_GRDCHASE3 },
    [S_GRDCHASE3] = { 1, 74, 10, TH_CHASE, 0, S_GRDCHASE3S },
    [S_GRDCHASE3S] = { 1, 74, 3, 0, 0, S_GRDCHASE4 },
    [S_GRDCHASE4] = { 1, 82, 8, TH_CHASE, 0, S_GRDCHASE1 },
    [S_GRDDIE1] = { 0, 91, 15, 0, A_SCREAM, S_GRDDIE2 },
    [S_GRDDIE2] = { 0, 92, 15, 0, 0, S_GRDDIE3 },
    [S_GRDDIE3] = { 0, 93, 15, 0, 0, S_GRDDIE4 },
    [S_GRDDIE4] = { 0, 95, 0, 0, 0, S_GRDDIE4 },

    [S_DOGPATH1] = { 1, 99, 20, TH_PATH, 0, S_DOGPATH1S },
    [S_DOGPATH1S] = { 1, 99, 5, 0, 0, S_DOGPATH2 },
    [S_DOGPATH2] = { 1, 107, 15, TH_PATH, 0, S_DOGPATH3 },
    [S_DOGPATH3] = { 1, 115, 20, TH_PATH, 0, S_DOGPATH3S },
    [S_DOGPATH3S] = { 1, 115, 5, 0, 0, S_DOGPATH4 },
    [S_DOGPATH4] = { 1, 123, 15, TH_PATH, 0, S_DOGPATH1 },
    [S_DOGJUMP1] = { 0, 135, 10, 0, 0, S_DOGJUMP2 },
    [S_DOGJUMP2] = { 0, 136, 10, 0, A_BITE, S_DOGJUMP3 },
    [S_DOGJUMP3] = { 0, 137, 10, 0, 0, S_DOGJUMP4 },
    [S_DOGJUMP4] = { 0, 135, 10, 0, 0, S_DOGJUMP5 },
    [S_DOGJUMP5] = { 0, 99, 10, 0, 0, S_DOGCHASE1 },
    [S_DOGCHASE1] = { 1, 99, 10, TH_DOG, 0, S_DOGCHASE1S },
    [S_DOGCHASE1S] = { 1, 99, 3, 0, 0, S_DOGCHASE2 },
    [S_DOGCHASE2] = { 1, 107, 8, TH_DOG, 0, S_DOGCHASE3 },
    [S_DOGCHASE3] = { 1, 115, 10, TH_DOG, 0, S_DOGCHASE3S },
    [S_DOGCHASE3S] = { 1, 115, 3, 0, 0, S_DOGCHASE4 },
    [S_DOGCHASE4] = { 1, 123, 8, TH_DOG, 0, S_DOGCHASE1 },
    [S_DOGDIE1] = { 0, 131, 15, 0, A_SCREAM, S_DOGDIE2 },
    [S_DOGDIE2] = { 0, 132, 15, 0, 0, S_DOGDIE3 },
    [S_DOGDIE3] = { 0, 133, 15, 0, 0, S_DOGDEAD },
    [S_DOGDEAD] = { 0, 134, 15, 0, 0, S_DOGDEAD },

    [S_SSSTAND] = { 1, 138, 0, TH_STAND, 0, S_SSSTAND },
    [S_SSPATH1] = { 1, 146, 20, TH_PATH, 0, S_SSPATH1S },
    [S_SSPATH1S] = { 1, 146, 5, 0, 0, S_SSPATH2 },
    [S_SSPATH2] = { 1, 154, 15, TH_PATH, 0, S_SSPATH3 },
    [S_SSPATH3] = { 1, 162, 20, TH_PATH, 0, S_SSPATH3S },
    [S_SSPATH3S] = { 1, 162, 5, 0, 0, S_SSPATH4 },
    [S_SSPATH4] = { 1, 170, 15, TH_PATH, 0, S_SSPATH1 },
    [S_SSPAIN] = { 2, 178, 10, 0, 0, S_SSCHASE1 },
    [S_SSPAIN1] = { 2, 182, 10, 0, 0, S_SSCHASE1 },
    [S_SSSHOOT1] = { 0, 184, 20, 0, 0, S_SSSHOOT2 },
    [S_SSSHOOT2] = { 0, 185, 20, 0, A_SHOOT, S_SSSHOOT3 },
    [S_SSSHOOT3] = { 0, 186, 10, 0, 0, S_SSSHOOT4 },
    [S_SSSHOOT4] = { 0, 185, 10, 0, A_SHOOT, S_SSSHOOT5 },
    [S_SSSHOOT5] = { 0, 186, 10, 0, 0, S_SSSHOOT6 },
    [S_SSSHOOT6] = { 0, 185, 10, 0, A_SHOOT, S_SSSHOOT7 },
    [S_SSSHOOT7] = { 0, 186, 10, 0, 0, S_SSSHOOT8 },
    [S_SSSHOOT8] = { 0, 185, 10, 0, A_SHOOT, S_SSSHOOT9 },
    [S_SSSHOOT9] = { 0, 186, 10, 0, 0, S_SSCHASE1 },
    [S_SSCHASE1] = { 1, 146, 10, TH_CHASE, 0, S_SSCHASE1S },
    [S_SSCHASE1S] = { 1, 146, 3, 0, 0, S_SSCHASE2 },
    [S_SSCHASE2] = { 1, 154, 8, TH_CHASE, 0, S_SSCHASE3 },
    [S_SSCHASE3] = { 1, 162, 10, TH_CHASE, 0, S_SSCHASE3S },
    [S_SSCHASE3S] = { 1, 162, 3, 0, 0, S_SSCHASE4 },
    [S_SSCHASE4] = { 1, 170, 8, TH_CHASE, 0, S_SSCHASE1 },
    [S_SSDIE1] = { 0, 179, 15, 0, A_SCREAM, S_SSDIE2 },
    [S_SSDIE2] = { 0, 180, 15, 0, 0, S_SSDIE3 },
    [S_SSDIE3] = { 0, 181, 15, 0, 0, S_SSDIE4 },
    [S_SSDIE4] = { 0, 183, 0, 0, 0, S_SSDIE4 },

    [S_BOSSSTAND] = { 0, 296, 0, TH_STAND, 0, S_BOSSSTAND },
    [S_BOSSCHASE1] = { 0, 296, 10, TH_CHASE, 0, S_BOSSCHASE1S },
    [S_BOSSCHASE1S] = { 0, 296, 3, 0, 0, S_BOSSCHASE2 },
    [S_BOSSCHASE2] = { 0, 297, 8, TH_CHASE, 0, S_BOSSCHASE3 },
    [S_BOSSCHASE3] = { 0, 298, 10, TH_CHASE, 0, S_BOSSCHASE3S },
    [S_BOSSCHASE3S] = { 0, 298, 3, 0, 0, S_BOSSCHASE4 },
    [S_BOSSCHASE4] = { 0, 299, 8, TH_CHASE, 0, S_BOSSCHASE1 },
    [S_BOSSDIE1] = { 0, 304, 15, 0, A_SCREAM, S_BOSSDIE2 },
    [S_BOSSDIE2] = { 0, 305, 15, 0, 0, S_BOSSDIE3 },
    [S_BOSSDIE3] = { 0, 306, 15, 0, 0, S_BOSSDIE4 },
    [S_BOSSDIE4] = { 0, 303, 0, 0, 0, S_BOSSDIE4 },
    [S_BOSSSHOOT1] = { 0, 300, 30, 0, 0, S_BOSSSHOOT2 },
    [S_BOSSSHOOT2] = { 0, 301, 10, 0, A_SHOOT, S_BOSSSHOOT3 },
    [S_BOSSSHOOT3] = { 0, 302, 10, 0, A_SHOOT, S_BOSSSHOOT4 },
    [S_BOSSSHOOT4] = { 0, 301, 10, 0, A_SHOOT, S_BOSSSHOOT5 },
    [S_BOSSSHOOT5] = { 0, 302, 10, 0, A_SHOOT, S_BOSSSHOOT6 },
    [S_BOSSSHOOT6] = { 0, 301, 10, 0, A_SHOOT, S_BOSSSHOOT7 },
    [S_BOSSSHOOT7] = { 0, 302, 10, 0, A_SHOOT, S_BOSSSHOOT8 },
    [S_BOSSSHOOT8] = { 0, 300, 10, 0, 0, S_BOSSCHASE1 },

    [S_BJRUN1] = { 0, 408, 12, TH_BJRUN, 0, S_BJRUN1S },
    [S_BJRUN1S] = { 0, 408, 3, 0, 0, S_BJRUN2 },
    [S_BJRUN2] = { 0, 409, 8, TH_BJRUN, 0, S_BJRUN3 },
    [S_BJRUN3] = { 0, 410, 12, TH_BJRUN, 0, S_BJRUN3S },
    [S_BJRUN3S] = { 0, 410, 3, 0, 0, S_BJRUN4 },
    [S_BJRUN4] = { 0, 411, 8, TH_BJRUN, 0, S_BJRUN1 },
    [S_BJJUMP1] = { 0, 412, 14, TH_BJJUMP, 0, S_BJJUMP2 },
    [S_BJJUMP2] = { 0, 413, 14, TH_BJJUMP, A_YELL, S_BJJUMP3 },
    [S_BJJUMP3] = { 0, 414, 14, TH_BJJUMP, 0, S_BJJUMP4 },
    [S_BJJUMP4] = { 0, 415, 300, 0, A_DONE, S_BJJUMP4 },
};

int wolf_shape(const wolf_ob_t *o, int *turns) {
    const state_t *s = &states[o->state < S_COUNT ? o->state : 0];
    *turns = s->turns;
    return s->shape;
}

int wolf_state_tics(const wolf_ob_t *o) { return states[o->state < S_COUNT ? o->state : 0].tics; }

static void NewState(wolf_ob_t *ob, int state) {
    ob->state = (uint8_t)state;
    ob->ticcount = states[state].tics;
}

/* --------------------------------------------------------------- the list of objects */

static wolf_ob_t *GetNewActor(void) {
    if (W->freeOb == WOLF_NONE) return NULL;
    wolf_ob_t *ob = OB(W->freeOb);
    const uint16_t nr = W->freeOb;
    W->freeOb = ob->prev;
    memset(ob, 0, sizeof *ob);
    ob->next = WOLF_NONE;
    ob->prev = W->last;
    if (W->last != WOLF_NONE) OB(W->last)->next = nr; else W->first = nr;
    W->last = nr;
    W->obs++;
    return ob;
}

static void RemoveObj(wolf_ob_t *gone) {
    const uint16_t nr = NR(gone);
    gone->state = S_NULL;
    if (nr == W->last) W->last = gone->prev; else OB(gone->next)->prev = gone->prev;
    if (nr == W->first) W->first = gone->next; else OB(gone->prev)->next = gone->next;
    gone->prev = W->freeOb;
    W->freeOb = nr;
    W->obs--;
}

/* NULL: there are too many. */
static wolf_ob_t *SpawnNewObj(int tx, int ty, int state) {
    wolf_ob_t *ob = GetNewActor();
    if (!ob) return NULL;
    ob->state = (uint8_t)state;
    const int t = states[state].tics;
    ob->ticcount = t ? (int16_t)(W->demo ? rnd() % t : rnd() % t + 1) : 0;
    ob->tilex = (uint8_t)tx;
    ob->tiley = (uint8_t)ty;
    ob->x = (tx << 16) + WOLF_TILE / 2;
    ob->y = (ty << 16) + WOLF_TILE / 2;
    ob->dir = WOLF_NODIR;
    W->at[tx][ty] = MARK(ob);
    ob->area = (uint8_t)(SPOT(0, tx, ty) - AREATILE);
    return ob;
}

/* ------------------------------------------------------------------- the rooms */

static bool hears(const wolf_man_t *m, int area) { return area < WOLF_AREAS && m->area[area]; }
static bool anyone(int area) {
    EACH(m) if (hears(m, area)) return true;
    return false;
}

static void ConnectMan(wolf_man_t *m) {
    const int from = TO(m)->area;
    if (from >= WOLF_AREAS) return;
    uint8_t todo[WOLF_AREAS];
    int n = 0;
    memset(m->area, 0, sizeof m->area);
    m->area[from] = 1;
    todo[n++] = (uint8_t)from;
    while (n) {
        const int a = todo[--n];
        for (int i = 0; i < WOLF_AREAS; i++)
            if (W->connect[a][i] && !m->area[i]) { m->area[i] = 1; todo[n++] = (uint8_t)i; }
    }
}
static void ConnectAreas(void) { EACH(m) ConnectMan(m); }

/* ------------------------------------------------------------------ the things */

typedef struct { uint8_t item; uint16_t flags; } info_t;
static const info_t info[] = {                  /* its picture: 2 + its line */
    { WOLF_T_NOTHING, 0 }, { WOLF_T_BLOCK, 0 }, { WOLF_T_BLOCK, 0 }, { WOLF_T_BLOCK, WOLF_F_BRIGHT },          /* puddle, barrel, table, floor lamp */
    { WOLF_T_NOTHING, WOLF_F_BRIGHT }, { WOLF_T_BLOCK, 0 }, { WOLF_T_ALPO, 0 }, { WOLF_T_BLOCK, 0 },           /* chandelier, hanged man, dog food, red pillar */
    { WOLF_T_BLOCK, 0 }, { WOLF_T_NOTHING, 0 }, { WOLF_T_BLOCK, 0 }, { WOLF_T_BLOCK, 0 },                      /* tree, skeleton, sink, plant */
    { WOLF_T_BLOCK, 0 }, { WOLF_T_BLOCK, 0 }, { WOLF_T_NOTHING, WOLF_F_BRIGHT }, { WOLF_T_NOTHING, 0 },        /* urn, bare table, ceiling light, pans */
    { WOLF_T_BLOCK, 0 }, { WOLF_T_BLOCK, 0 }, { WOLF_T_BLOCK, 0 }, { WOLF_T_NOTHING, 0 },                      /* armour, cage, cage with a skeleton, bones */
    { WOLF_T_GOLD, 0 }, { WOLF_T_SILVER, 0 }, { WOLF_T_BLOCK, 0 }, { WOLF_T_NOTHING, 0 },                      /* gold key, silver key, stuff, stuff */
    { WOLF_T_FOOD, 0 }, { WOLF_T_FIRSTAID, 0 }, { WOLF_T_CLIP, 0 }, { WOLF_T_MACHINE, 0 },
    { WOLF_T_CHAIN, 0 }, { WOLF_T_CROSS, 0 }, { WOLF_T_CHALICE, 0 }, { WOLF_T_BIBLE, 0 },
    { WOLF_T_CROWN, 0 }, { WOLF_T_FULL, WOLF_F_BRIGHT }, { WOLF_T_GIBS, 0 }, { WOLF_T_BLOCK, 0 },              /* ..., barrel */
    { WOLF_T_BLOCK, 0 }, { WOLF_T_BLOCK, 0 }, { WOLF_T_GIBS, 0 }, { WOLF_T_BLOCK, 0 },                         /* well, empty well, gibs, flag */
    { WOLF_T_BLOCK, 0 }, { WOLF_T_NOTHING, 0 }, { WOLF_T_NOTHING, 0 }, { WOLF_T_NOTHING, 0 },                  /* call Apogee, junk */
    { WOLF_T_NOTHING, 0 }, { WOLF_T_BLOCK, 0 }, { WOLF_T_BLOCK, 0 }, { WOLF_T_NOTHING, 0 },                    /* pots, stove, spears, vines */
    { WOLF_T_CLIP2, 0 },                                                                                        /* what a guard has left in his: a clip's picture */
};
#define INFOS ((int)(sizeof info / sizeof info[0]))
static int picture(int line) { return 2 + (line == 48 ? 26 : line); }
int wolf_thing_is(int line) { return line >= 0 && line < INFOS ? info[line].item : WOLF_T_NOTHING; }

static bool SpawnStatic(int tx, int ty, int line) {
    if (W->things >= WOLF_THINGS - 1) return false;
    wolf_thing_t *t = &W->thing[W->things++];
    memset(t, 0, sizeof *t);
    t->shape = (int16_t)picture(line);
    t->x = (uint8_t)tx;
    t->y = (uint8_t)ty;
    t->is = (uint8_t)line;
    switch (info[line].item) {
        case WOLF_T_BLOCK: W->at[tx][ty] = 64; break;
        case WOLF_T_NOTHING: break;
        case WOLF_T_CROSS: case WOLF_T_CHALICE: case WOLF_T_BIBLE: case WOLF_T_CROWN: case WOLF_T_FULL:
            W->treasuresAll++;
            /* fall through */
        default:
            t->flags = WOLF_F_BONUS;
            t->item = info[line].item;
    }
    t->flags |= info[line].flags;
    return true;
}

static void PlaceItemType(int item, int tx, int ty) {
    int line = 0;
    while (line < INFOS && info[line].item != item) line++;
    if (line == INFOS) return;
    wolf_thing_t *t = W->thing;
    for (;; t++) {
        if (t == W->thing + W->things) {
            if (W->things >= WOLF_THINGS) return;
            W->things++;
            break;
        }
        if (t->shape == -1 && !t->back) break;
    }
    memset(t, 0, sizeof *t);
    t->shape = (int16_t)picture(line);
    t->x = (uint8_t)tx;
    t->y = (uint8_t)ty;
    t->flags = WOLF_F_BONUS | info[line].flags | (MATCH ? WOLF_F_DROPPED : 0);
    t->item = info[line].item;
    t->is = (uint8_t)line;
}

/* ------------------------------------------------------------------- the doors */

static bool SpawnDoor(int tx, int ty, bool vertical, int lock) {
    if (W->doors == WOLF_DOORS) return false;
    const int n = W->doors++;
    W->doorpos[n] = 0;
    W->door[n] = (wolf_door_t){ .x = (uint8_t)tx, .y = (uint8_t)ty, .vertical = vertical, .lock = (uint8_t)lock, .action = WOLF_DOOR_CLOSED };
    W->at[tx][ty] = (uint16_t)(n | 0x80);
    W->tile[tx][ty] = (uint8_t)(n | 0x80);
    if (vertical) {
        SPOT(0, tx, ty) = SPOT(0, tx - 1, ty);
        W->tile[tx][ty - 1] |= 0x40;
        W->tile[tx][ty + 1] |= 0x40;
    } else {
        SPOT(0, tx, ty) = SPOT(0, tx, ty - 1);
        W->tile[tx - 1][ty] |= 0x40;
        W->tile[tx + 1][ty] |= 0x40;
    }
    return true;
}

static void OpenDoor(int n) {
    if (W->door[n].action == WOLF_DOOR_OPEN) W->door[n].ticcount = 0;
    else W->door[n].action = WOLF_DOOR_OPENING;
}

static void CloseDoor(int n) {
    const wolf_door_t *d = &W->door[n];
    const int tx = d->x, ty = d->y;
    if (W->at[tx][ty]) return;
    EACH(m) {
        const wolf_ob_t *o = TO(m);
        if (o->tilex == tx && o->tiley == ty) return;
        if (d->vertical) {
            if (o->tiley == ty && (((o->x + WOLF_MAN) >> 16) == tx || ((o->x - WOLF_MAN) >> 16) == tx)) return;
        } else if (o->tilex == tx && (((o->y + WOLF_MAN) >> 16) == ty || ((o->y - WOLF_MAN) >> 16) == ty)) return;
    }
    if (d->vertical) {
        uint16_t a = W->at[tx - 1][ty];
        if (IS_OB(a) && ((OF(a)->x + WOLF_MAN) >> 16) == tx) return;
        a = W->at[tx + 1][ty];
        if (IS_OB(a) && ((OF(a)->x - WOLF_MAN) >> 16) == tx) return;
    } else {
        uint16_t a = W->at[tx][ty - 1];
        if (IS_OB(a) && ((OF(a)->y + WOLF_MAN) >> 16) == ty) return;
        a = W->at[tx][ty + 1];
        if (IS_OB(a) && ((OF(a)->y - WOLF_MAN) >> 16) == ty) return;
    }
    if (anyone(SPOT(0, tx, ty) - AREATILE)) sound_tile(WOLF_SND_CLOSEDOOR, tx, ty);
    W->door[n].action = WOLF_DOOR_CLOSING;
    W->at[tx][ty] = (uint16_t)(n | 0x80);
}

static void OperateDoor(int n) {
    const int lock = W->door[n].lock;
    if (lock >= 1 && lock <= 4 && !(P->keys & (1 << (lock - 1)))) {
        sound_own(WOLF_SND_NOWAY, P);
        tell(WOLF_EV_LOCKED, lock, SEAT(P), 255, 0, 0);
        return;
    }
    if (W->door[n].action == WOLF_DOOR_CLOSED || W->door[n].action == WOLF_DOOR_CLOSING) OpenDoor(n);
    else CloseDoor(n);
}

static void door_areas(const wolf_door_t *d, unsigned area[2]) {
    if (d->vertical) { area[0] = SPOT(0, d->x + 1, d->y); area[1] = SPOT(0, d->x - 1, d->y); }
    else { area[0] = SPOT(0, d->x, d->y - 1); area[1] = SPOT(0, d->x, d->y + 1); }
    area[0] -= AREATILE;
    area[1] -= AREATILE;
}

static void DoorOpening(int n) {
    wolf_door_t *d = &W->door[n];
    int32_t position = W->doorpos[n];
    if (!position) {
        unsigned a[2];
        door_areas(d, a);
        if (a[0] < WOLF_AREAS && a[1] < WOLF_AREAS) {
            W->connect[a[0]][a[1]]++;
            W->connect[a[1]][a[0]]++;
            ConnectAreas();
            if (anyone((int)a[0])) sound_tile(WOLF_SND_OPENDOOR, d->x, d->y);
        }
    }
    position += tics << 10;
    if (position >= 0xffff) {
        position = 0xffff;
        d->ticcount = 0;
        d->action = WOLF_DOOR_OPEN;
        W->at[d->x][d->y] = 0;
    }
    W->doorpos[n] = (uint16_t)position;
}

static void DoorClosing(int n) {
    wolf_door_t *d = &W->door[n];
    bool in = W->at[d->x][d->y] != (n | 0x80);
    EACH(m) if (TO(m)->tilex == d->x && TO(m)->tiley == d->y) in = true;
    if (in) { OpenDoor(n); return; }
    int32_t position = W->doorpos[n] - (tics << 10);
    if (position <= 0) {
        unsigned a[2];
        position = 0;
        d->action = WOLF_DOOR_CLOSED;
        door_areas(d, a);
        if (a[0] < WOLF_AREAS && a[1] < WOLF_AREAS) {
            W->connect[a[0]][a[1]]--;
            W->connect[a[1]][a[0]]--;
            ConnectAreas();
        }
    }
    W->doorpos[n] = (uint16_t)position;
}

static void MoveDoors(void) {
    if (W->won != 255) return;
    for (int n = 0; n < W->doors; n++) switch (W->door[n].action) {
        case WOLF_DOOR_OPEN: if ((W->door[n].ticcount += (int16_t)tics) >= OPENTICS) CloseDoor(n); break;
        case WOLF_DOOR_OPENING: DoorOpening(n); break;
        case WOLF_DOOR_CLOSING: DoorClosing(n); break;
    }
}

/* ------------------------------------------------------------- the walls that give way */

static const int8_t dirs[4][2] = { { 0, -1 }, { 1, 0 }, { 0, 1 }, { -1, 0 } };

/* A man is in the way there (a match: the original's one man is never on a tile that far ahead). */
static bool stands(int tx, int ty) {
    EACH(m) {
        const wolf_ob_t *o = TO(m);
        if (((o->x - WOLF_MAN) >> 16) <= tx && tx <= ((o->x + WOLF_MAN) >> 16)
            && ((o->y - WOLF_MAN) >> 16) <= ty && ty <= ((o->y + WOLF_MAN) >> 16)) return true;
    }
    return false;
}

static void PushWall(int cx, int cy, int dir) {
    if (W->pwall) return;
    const int old = W->tile[cx][cy];
    if (!old) return;
    const int dx = dirs[dir][0], dy = dirs[dir][1];
    if (W->at[cx + dx][cy + dy] || (MATCH && stands(cx + dx, cy + dy))) {
        sound_own(WOLF_SND_NOWAY, P);
        return;
    }
    W->at[cx + dx][cy + dy] = W->tile[cx + dx][cy + dy] = (uint8_t)old;
    W->secrets++;
    W->pwallx = (uint16_t)cx;
    W->pwally = (uint16_t)cy;
    W->pwalldir = (uint8_t)dir;
    W->pwall = 1;
    W->pwallpos = 0;
    W->pwalltile = W->tile[cx][cy];
    W->pwallman = (uint8_t)SEAT(P);
    W->tile[cx][cy] = 64;
    W->tile[cx + dx][cy + dy] = 64;
    SPOT(1, cx, cy) = 0;
    SPOT(0, cx, cy) = SPOT(0, Po->tilex, Po->tiley);
    if (MATCH) sound_tile(WOLF_SND_PUSHWALL, cx, cy); else sound_own(WOLF_SND_PUSHWALL, P);
    tell(WOLF_EV_PUSH, 0, SEAT(P), 255, (cx << 16) + 0x8000, (cy << 16) + 0x8000);
}

static void MovePWalls(void) {
    if (!W->pwall) return;
    const int block = W->pwall / 128;
    const int dx = dirs[W->pwalldir][0], dy = dirs[W->pwalldir][1];
    W->pwall = (uint16_t)(W->pwall + tics);
    if (W->pwall / 128 != block) {
        const int old = W->pwalltile;
        W->tile[W->pwallx][W->pwally] = 0;
        W->at[W->pwallx][W->pwally] = 0;
        SPOT(0, W->pwallx, W->pwally) = (uint16_t)(TO(&W->man[W->pwallman])->area + AREATILE);
        if (W->pwall >= 256) {          /* two tiles: that is all */
            W->pwall = 0;
            W->tile[W->pwallx + dx][W->pwally + dy] = (uint8_t)old;
            return;
        }
        W->pwallx = (uint16_t)(W->pwallx + dx);
        W->pwally = (uint16_t)(W->pwally + dy);
        if (W->at[W->pwallx + dx][W->pwally + dy] || stands(W->pwallx + dx, W->pwally + dy)) {
            W->pwall = 0;
            W->tile[W->pwallx][W->pwally] = (uint8_t)old;
            return;
        }
        W->at[W->pwallx + dx][W->pwally + dy] = W->tile[W->pwallx + dx][W->pwally + dy] = (uint8_t)old;
        W->tile[W->pwallx + dx][W->pwally + dy] = 64;
    }
    W->pwallpos = (W->pwall / 2) & 63;
    tell(WOLF_EV_PUSHING, 0, 255, 255, (W->pwallx << 16) + 0x8000 + dx * (W->pwallpos << 10), (W->pwally << 16) + 0x8000 + dy * (W->pwallpos << 10));
}

/* ---------------------------------------------------------------- who a guard is after */

static int far(const wolf_ob_t *a, const wolf_ob_t *b) {
    const int dx = ABS(a->tilex - b->tilex), dy = ABS(a->tiley - b->tiley);
    return dx > dy ? dx : dy;
}

/* T, from now on: the one he is after, and where there are several, another one who is much nearer, or the next where
 * that one is dead. */
static void choose(wolf_ob_t *ob) {
    T = &W->man[ob->after];
    if (!MATCH) return;
    int best = LIVES(T) ? far(ob, TO(T)) - 3 : 1000;
    EACH(m) {
        if (!LIVES(m) || m == T || !hears(m, ob->area)) continue;
        const int d = far(ob, TO(m));
        if (d < best) { best = d; ob->after = (uint8_t)SEAT(m); }
    }
    T = &W->man[ob->after];
}

/* ------------------------------------------------------------------- from tile to tile */

static const uint8_t opposite[9] = { WOLF_WEST, WOLF_SOUTHWEST, WOLF_SOUTH, WOLF_SOUTHEAST, WOLF_EAST, WOLF_NORTHEAST, WOLF_NORTH, WOLF_NORTHWEST, WOLF_NODIR };

/* The way between two of the four, if they are not one line. */
static int diagonal(int a, int b) {
    static const int8_t of[4][4] = {                    /* east, north, west, south */
        { WOLF_NODIR, WOLF_NORTHEAST, WOLF_NODIR, WOLF_SOUTHEAST }, { WOLF_NORTHEAST, WOLF_NODIR, WOLF_NORTHWEST, WOLF_NODIR },
        { WOLF_NODIR, WOLF_NORTHWEST, WOLF_NODIR, WOLF_SOUTHWEST }, { WOLF_SOUTHEAST, WOLF_NODIR, WOLF_SOUTHWEST, WOLF_NODIR },
    };
    if ((a | b) & 1 || a > WOLF_SOUTH || b > WOLF_SOUTH) return WOLF_NODIR;
    return of[a / 2][b / 2];
}

static const int8_t step8[8][2] = { { 1, 0 }, { 1, -1 }, { 0, -1 }, { -1, -1 }, { -1, 0 }, { -1, 1 }, { 0, 1 }, { 1, 1 } };

static bool blocked(int tx, int ty) {                   /* CHECKDIAG: for a corner, a dog */
    const uint16_t a = W->at[tx][ty];
    return a && (!IS_OB(a) || (OF(a)->flags & WOLF_F_SHOOT));
}

/* He goes to the next tile in his direction: false, he cannot. A door is opened, and he waits for it (distance < 0). */
static bool TryWalk(wolf_ob_t *ob) {
    if (ob->dir == WOLF_NODIR) {
        if (ob->is != WOLF_IS_BODY) return false;
    } else {
        const int dx = step8[ob->dir][0], dy = step8[ob->dir][1], tx = ob->tilex + dx, ty = ob->tiley + dy;
        int door = -1;
        if (ob->is == WOLF_IS_BODY) {
        } else if (dx && dy) {
            if (blocked(tx, ty) || blocked(tx, ob->tiley) || blocked(ob->tilex, ty)) return false;
        } else if (ob->is == WOLF_IS_DOG) {
            if (blocked(tx, ty)) return false;
        } else {
            const uint16_t a = W->at[tx][ty];
            if (a) {
                if (a < 128) return false;
                if (!IS_OB(a)) {
                    if (!W->demo) {
                        door = a & 127;
                        OpenDoor(door);
                        ob->distance = -door - 1;
                        return true;
                    }
                    door = a & 63;
                } else if (OF(a)->flags & WOLF_F_SHOOT) return false;
            }
        }
        ob->tilex = (uint8_t)tx;
        ob->tiley = (uint8_t)ty;
        if (door != -1) {               /* (the first version: he is on the door's tile already) */
            OpenDoor(door);
            ob->distance = -door - 1;
            return true;
        }
    }
    ob->area = (uint8_t)(SPOT(0, ob->tilex, ob->tiley) - AREATILE);
    ob->distance = WOLF_TILE;
    return true;
}

static void SelectDodgeDir(wolf_ob_t *ob) {
    int turnaround, dirtry[5], t;
    if (ob->flags & WOLF_F_FIRST) {
        turnaround = WOLF_NODIR;
        ob->flags &= (uint16_t)~WOLF_F_FIRST;
    } else turnaround = opposite[ob->dir];

    const int deltax = TO(T)->tilex - ob->tilex, deltay = TO(T)->tiley - ob->tiley;
    if (deltax > 0) { dirtry[1] = WOLF_EAST; dirtry[3] = WOLF_WEST; } else { dirtry[1] = WOLF_WEST; dirtry[3] = WOLF_EAST; }
    if (deltay > 0) { dirtry[2] = WOLF_SOUTH; dirtry[4] = WOLF_NORTH; } else { dirtry[2] = WOLF_NORTH; dirtry[4] = WOLF_SOUTH; }
    const bool wider = ABS(deltax) > ABS(deltay), other = rnd() < 128;
    if (wider != other) {
        t = dirtry[1]; dirtry[1] = dirtry[2]; dirtry[2] = t;
        t = dirtry[3]; dirtry[3] = dirtry[4]; dirtry[4] = t;
    }
    dirtry[0] = diagonal(dirtry[1], dirtry[2]);
    for (int i = 0; i < 5; i++) {
        if (dirtry[i] == WOLF_NODIR || dirtry[i] == turnaround) continue;
        ob->dir = (uint8_t)dirtry[i];
        if (TryWalk(ob)) return;
    }
    if (turnaround != WOLF_NODIR) {
        ob->dir = (uint8_t)turnaround;
        if (TryWalk(ob)) return;
    }
    ob->dir = WOLF_NODIR;
}

static void SelectChaseDir(wolf_ob_t *ob) {
    const int olddir = ob->dir, turnaround = opposite[olddir];
    const int deltax = TO(T)->tilex - ob->tilex, deltay = TO(T)->tiley - ob->tiley;
    int d1 = deltax > 0 ? WOLF_EAST : deltax < 0 ? WOLF_WEST : WOLF_NODIR, d2 = deltay > 0 ? WOLF_SOUTH : deltay < 0 ? WOLF_NORTH : WOLF_NODIR;
    if (ABS(deltay) > ABS(deltax)) { const int t = d1; d1 = d2; d2 = t; }
    if (d1 == turnaround) d1 = WOLF_NODIR;
    if (d2 == turnaround) d2 = WOLF_NODIR;
#define TRY(d) do { ob->dir = (uint8_t)(d); if (TryWalk(ob)) return; } while (0)
    if (d1 != WOLF_NODIR) TRY(d1);
    if (d2 != WOLF_NODIR) TRY(d2);
    if (olddir != WOLF_NODIR) TRY(olddir);
    if (rnd() > 128) {
        for (int t = WOLF_NORTH; t <= WOLF_WEST; t++) if (t != turnaround) TRY(t);
    } else {
        for (int t = WOLF_WEST; t >= WOLF_NORTH; t--) if (t != turnaround) TRY(t);
    }
    if (turnaround != WOLF_NODIR) TRY(turnaround);
#undef TRY
    ob->dir = WOLF_NODIR;
}

static void MoveObj(wolf_ob_t *ob, int32_t move) {
    if (ob->dir == WOLF_NODIR) return;
    const int32_t dx = step8[ob->dir][0] * move, dy = step8[ob->dir][1] * move;
    ob->x += dx;
    ob->y += dy;
    if (!ob->hidden) EACH(m) {          /* not on top of a man (hidden: he comes closer until he sees him) */
        if (!LIVES(m) || !hears(m, ob->area)) continue;
        const int32_t x = ob->x - TO(m)->x, y = ob->y - TO(m)->y;
        if (x < -MINACTORDIST || x > MINACTORDIST || y < -MINACTORDIST || y > MINACTORDIST) continue;
        ob->x -= dx;
        ob->y -= dy;
        return;
    }
    ob->distance -= move;
}

/* -------------------------------------------------------------------- in whose sight */

/* Nothing between him and T. */
static bool CheckLine(const wolf_ob_t *ob) {
    const int x1 = ob->x >> 8, y1 = ob->y >> 8, xt1 = x1 >> 8, yt1 = y1 >> 8;
    const int x2 = T->plux, y2 = T->pluy;
    int xt2 = TO(T)->tilex, yt2 = TO(T)->tiley;

    if (xt2 != xt1) {
        const int xstep = xt2 > xt1 ? 1 : -1, partial = xt2 > xt1 ? 256 - (x1 & 0xff) : x1 & 0xff;
        const int off = ABS(x2 - x1);
        int ystep = off ? (int)(((int32_t)(y2 - y1) * 256) / off) : 0;
        if (ystep > 0x7fff) ystep = 0x7fff; else if (ystep < -0x7fff) ystep = -0x7fff;
        int yfrac = y1 + ((ystep * partial) >> 8);
        xt2 += xstep;
        for (int x = xt1 + xstep; x != xt2; x += xstep) {
            const int y = yfrac >> 8;
            yfrac += ystep;
            const unsigned value = W->tile[x & 63][y & 63];
            if (!value) continue;
            if (value < 128) return false;
            if ((unsigned)(yfrac - ystep / 2) > W->doorpos[value & 0x3f]) return false;
        }
    }
    if (yt2 != yt1) {
        const int ystep = yt2 > yt1 ? 1 : -1, partial = yt2 > yt1 ? 256 - (y1 & 0xff) : y1 & 0xff;
        const int off = ABS(y2 - y1);
        int xstep = off ? (int)(((int32_t)(x2 - x1) * 256) / off) : 0;
        if (xstep > 0x7fff) xstep = 0x7fff; else if (xstep < -0x7fff) xstep = -0x7fff;
        int xfrac = x1 + ((xstep * partial) >> 8);
        yt2 += ystep;
        for (int y = yt1 + ystep; y != yt2; y += ystep) {
            const int x = xfrac >> 8;
            xfrac += xstep;
            const unsigned value = W->tile[x & 63][y & 63];
            if (!value) continue;
            if (value < 128) return false;
            if ((unsigned)(xfrac - xstep / 2) > W->doorpos[value & 0x3f]) return false;
        }
    }
    return true;
}

static bool CheckSight(const wolf_ob_t *ob) {
    if (!hears(T, ob->area)) return false;
    const int32_t dx = TO(T)->x - ob->x, dy = TO(T)->y - ob->y;
    if (dx > -MINSIGHT && dx < MINSIGHT && dy > -MINSIGHT && dy < MINSIGHT) return true;
    switch (ob->dir) {
        case WOLF_NORTH: if (dy > 0) return false; break;
        case WOLF_EAST: if (dx < 0) return false; break;
        case WOLF_SOUTH: if (dy < 0) return false; break;
        case WOLF_WEST: if (dx > 0) return false; break;
        /* (the first version's guards saw all round while they walked aslant) */
        case WOLF_NORTHWEST: if (!W->demo && dy > -dx) return false; break;
        case WOLF_NORTHEAST: if (!W->demo && dy > dx) return false; break;
        case WOLF_SOUTHWEST: if (!W->demo && dx > dy) return false; break;
        case WOLF_SOUTHEAST: if (!W->demo && -dx > dy) return false; break;
        default: break;
    }
    return CheckLine(ob);
}

static void FirstSighting(wolf_ob_t *ob) {
    switch (ob->is) {
        case WOLF_IS_GUARD: sound_ob(WOLF_SND_HALT, ob); NewState(ob, S_GRDCHASE1); ob->speed *= 3; break;
        case WOLF_IS_SS: sound_ob(WOLF_SND_SCHUTZAD, ob); NewState(ob, S_SSCHASE1); ob->speed *= 4; break;
        case WOLF_IS_DOG: sound_ob(WOLF_SND_DOGBARK, ob); NewState(ob, S_DOGCHASE1); ob->speed *= 2; break;
        case WOLF_IS_BOSS: sound_all(WOLF_SND_GUTENTAG); NewState(ob, S_BOSSCHASE1); ob->speed = SPDPATROL * 3; break;
        default: break;
    }
    if (ob->distance < 0) ob->distance = 0;             /* never mind the door */
    ob->flags |= WOLF_F_ATTACK | WOLF_F_FIRST;
}

/* Has he seen or heard somebody? It takes him a moment; then he is after him. */
static bool SightPlayer(wolf_ob_t *ob) {
    if (ob->temp2) {
        ob->temp2 = (int16_t)(ob->temp2 - tics);
        if (ob->temp2 > 0) return false;
        ob->temp2 = 0;
        T = &W->man[ob->after];
    } else {
        int best = 1000, who = -1;
        EACH(m) {
            if (!LIVES(m) || !hears(m, ob->area)) continue;
            T = m;
            if (!(m->noise && !(ob->flags & WOLF_F_AMBUSH)) && !CheckSight(ob)) continue;
            const int d = far(ob, TO(m));
            if (d < best) { best = d; who = SEAT(m); }
        }
        if (who < 0) return false;
        ob->after = (uint8_t)who;
        T = &W->man[who];
        ob->flags &= (uint16_t)~WOLF_F_AMBUSH;
        switch (ob->is) {
            case WOLF_IS_GUARD: ob->temp2 = (int16_t)(1 + rnd() / 4); break;
            case WOLF_IS_SS: ob->temp2 = (int16_t)(1 + rnd() / 6); break;
            case WOLF_IS_DOG: ob->temp2 = (int16_t)(1 + rnd() / 8); break;
            case WOLF_IS_BOSS: ob->temp2 = 1; break;
            default: break;
        }
        return false;
    }
    FirstSighting(ob);
    return true;
}

/* ------------------------------------------------------------------ what a man has */

static void GiveExtraMan(wolf_man_t *m) {
    if (m->lives < 9) m->lives++;
    sound_own(WOLF_SND_BONUS1UP, m);
    tell(WOLF_EV_EXTRA, 0, SEAT(m), 255, 0, 0);
}
static void GivePoints(wolf_man_t *m, int32_t points) {
    m->score += points;
    while (m->score >= m->nextextra) {
        m->nextextra += EXTRAPOINTS;
        GiveExtraMan(m);
    }
}
static void HealSelf(wolf_man_t *m, int points) {
    m->health = (int16_t)(m->health + points);
    if (m->health > 100) m->health = 100;
}
static void GiveAmmo(wolf_man_t *m, int ammo) {
    if (!m->ammo && !m->attackframe) m->weapon = m->chosen;
    m->ammo = (int16_t)(m->ammo + ammo);
    if (m->ammo > 99) m->ammo = 99;
}
static void GiveWeapon(wolf_man_t *m, int weapon) {
    GiveAmmo(m, 6);
    if (m->best < weapon) m->best = m->weapon = m->chosen = (uint8_t)weapon;
}

/* By: the seat of who did it, 255 a guard. */
static void TakeDamage(wolf_man_t *m, int points, const wolf_ob_t *from, int by) {
    if (W->won != 255 || (MATCH && (m->health <= 0 || (m->safe && W->time < m->safe)))) return;
    if (W->skill == 0 && by == 255) points >>= 2;
    m->health = (int16_t)(m->health - points);
    m->damage = (int16_t)(m->damage + points);
    m->killerOb = NR(from);
    tell(WOLF_EV_HURT, points > 255 ? 255 : points, SEAT(m), by, from->x, from->y);
    if (m->health > 0) return;
    m->health = 0;
    m->killer = (uint8_t)by;
    if (!MATCH) W->play = WOLF_DIED;
}

/* ------------------------------------------------------------------- who is hit */

static void KillActor(wolf_ob_t *ob, wolf_man_t *by) {
    const int tx = ob->tilex = (uint8_t)(ob->x >> 16), ty = ob->tiley = (uint8_t)(ob->y >> 16);
    switch (ob->is) {
        case WOLF_IS_GUARD:
            GivePoints(by, 100);
            NewState(ob, S_GRDDIE1);
            PlaceItemType(WOLF_T_CLIP2, tx, ty);
            break;
        case WOLF_IS_SS:
            GivePoints(by, 500);
            NewState(ob, S_SSDIE1);
            PlaceItemType(by->best < WOLF_MACHINE ? WOLF_T_MACHINE : WOLF_T_CLIP2, tx, ty);
            break;
        case WOLF_IS_DOG:
            GivePoints(by, 200);
            NewState(ob, S_DOGDIE1);
            break;
        case WOLF_IS_BOSS:
            GivePoints(by, 5000);
            NewState(ob, S_BOSSDIE1);
            PlaceItemType(WOLF_T_GOLD, tx, ty);
            break;
        default: break;
    }
    W->kills++;
    ob->flags &= (uint16_t)~WOLF_F_SHOOT;
    W->at[ob->tilex][ob->tiley] = 0;
    ob->flags |= WOLF_F_NONMARK;
    tell(WOLF_EV_KILL, ob->is, SEAT(by), 255, ob->x, ob->y);
}

static void DamageActor(wolf_ob_t *ob, int damage, wolf_man_t *by) {
    by->noise = true;
    if (ob->is == WOLF_IS_MAN) {
        TakeDamage(&W->man[ob->after], damage, TO(by), SEAT(by));
        return;
    }
    if (!(ob->flags & WOLF_F_ATTACK)) damage <<= 1;     /* he did not expect it */
    ob->hitpoints = (int16_t)(ob->hitpoints - damage);
    if (MATCH) ob->after = (uint8_t)SEAT(by);
    if (ob->hitpoints <= 0) { KillActor(ob, by); return; }
    if (!(ob->flags & WOLF_F_ATTACK)) FirstSighting(ob);
    if (ob->is == WOLF_IS_GUARD) NewState(ob, ob->hitpoints & 1 ? S_GRDPAIN : S_GRDPAIN1);
    else if (ob->is == WOLF_IS_SS) NewState(ob, ob->hitpoints & 1 ? S_SSPAIN : S_SSPAIN1);
}

/* ---------------------------------------------------------------- how a man goes */

static bool TryMove(const wolf_ob_t *ob, int32_t wasx, int32_t wasy) {
    int xl = (ob->x - WOLF_MAN) >> 16, yl = (ob->y - WOLF_MAN) >> 16, xh = (ob->x + WOLF_MAN) >> 16, yh = (ob->y + WOLF_MAN) >> 16;
    for (int y = yl; y <= yh; y++) for (int x = xl; x <= xh; x++) {
        const uint16_t a = W->at[x][y];
        if (!a || IS_OB(a)) continue;
        if (W->tile[x][y] != 64 || x != W->pwallx || y != W->pwally) return false;
        switch (W->pwalldir) {          /* the back of a wall that moves away */
            case WOLF_N: if (ob->y - WOLF_MAN <= (W->pwally << 16) + ((63 - W->pwallpos) << 10)) return false; break;
            case WOLF_W: if (ob->x - WOLF_MAN <= (W->pwallx << 16) + ((63 - W->pwallpos) << 10)) return false; break;
            case WOLF_E: if (ob->x + WOLF_MAN >= (W->pwallx << 16) + (W->pwallpos << 10)) return false; break;
            case WOLF_S: if (ob->y + WOLF_MAN >= (W->pwally << 16) + (W->pwallpos << 10)) return false; break;
        }
    }
    if (yl > 0) yl--;
    if (yh < WOLF_SIZE - 1) yh++;
    if (xl > 0) xl--;
    if (xh < WOLF_SIZE - 1) xh++;
    for (int y = yl; y <= yh; y++) for (int x = xl; x <= xh; x++) {
        const uint16_t a = W->at[x][y];
        if (!IS_OB(a) || OF(a) == ob || !(OF(a)->flags & WOLF_F_SHOOT)) continue;
        const int32_t dx = ob->x - OF(a)->x, dy = ob->y - OF(a)->y;
        if (dx < -MINACTORDIST || dx > MINACTORDIST || dy < -MINACTORDIST || dy > MINACTORDIST) continue;
        return false;
    }
    if (W->kind >= WOLF_DEATHMATCH) EACH(m) {           /* nobody walks through another one; friends do */
        const wolf_ob_t *o = TO(m);
        if (o == ob || !LIVES(m)) continue;
        const int32_t dx = ABS(ob->x - o->x), dy = ABS(ob->y - o->y), d = dx > dy ? dx : dy;
        const int32_t ex = ABS(wasx - o->x), ey = ABS(wasy - o->y), e = ex > ey ? ex : ey;
        if (d < WOLF_MAN * 2 && d < e) return false;    /* (who stands in him already may go) */
    }
    return true;
}

static void ClipMove(wolf_ob_t *ob, int32_t xmove, int32_t ymove) {
    const int32_t x = ob->x, y = ob->y;
    ob->x = x + xmove;
    ob->y = y + ymove;
    if (TryMove(ob, x, y)) return;
    const int32_t want = ABS(xmove) > ABS(ymove) ? ABS(xmove) : ABS(ymove);
    int32_t went = 0;
    ob->x = x + xmove;
    ob->y = y;
    if (TryMove(ob, x, y)) went = ABS(xmove);
    else {
        ob->x = x;
        ob->y = y + ymove;
        if (TryMove(ob, x, y)) went = ABS(ymove);
        else ob->y = y;
    }
    const int32_t took = (want == went ? (ABS(xmove) < ABS(ymove) ? ABS(xmove) : ABS(ymove)) : want) >> 8;
    tell(WOLF_EV_BUMP, took > 255 ? 255 : took, SEAT(P), 255, ob->x, ob->y);
}

static void SpawnBJVictory(void) {
    wolf_ob_t *ob = SpawnNewObj(Po->tilex, Po->tiley + 1, S_BJRUN1);
    if (!ob) { W->play = WOLF_VICTORY; return; }
    ob->x = Po->x;
    ob->y = Po->y;
    ob->is = WOLF_IS_BJ;
    ob->dir = WOLF_NORTH;
    ob->temp1 = 6;                      /* tiles to run */
}

static int32_t by_frac(int32_t a, int32_t b) {          /* (the first version's way to multiply) */
    bool neg = false;
    if (b == 65536) b = 65535;
    else if (b == -65536) { b = 65535; neg = true; }
    else if (b < 0) { b = -b; neg = true; }
    if (a < 0) { a = -a; neg = !neg; }
    const int32_t r = (int32_t)(((int64_t)a * b) >> 16);
    return neg ? -r : r;
}

static void Thrust(int angle, int32_t speed) {
    P->thrust += speed;
    if (speed >= WOLF_MAN * 2) speed = WOLF_MAN * 2 - 1;
    const int32_t c = wolf_sin[angle + 90], s = wolf_sin[angle];
    ClipMove(Po, W->demo ? by_frac(speed, c) : mul(speed, c), W->demo ? -by_frac(speed, s) : -mul(speed, s));
    Po->tilex = (uint8_t)(Po->x >> 16);
    Po->tiley = (uint8_t)(Po->y >> 16);
    Po->area = (uint8_t)(SPOT(0, Po->tilex, Po->tiley) - AREATILE);
    if (SPOT(1, Po->tilex, Po->tiley) == EXITTILE && W->won == 255) {
        SpawnBJVictory();
        W->won = (uint8_t)SEAT(P);
    }
}

/* ---------------------------------------------------------------- what a man does */

static const struct { int8_t tics, attack, frame; } attackinfo[4][4] = {        /* attack: 1 a shot, 2 the knife, 3 and 4 again as long as he fires */
    { { 6, 0, 1 }, { 6, 2, 2 }, { 6, 0, 3 }, { 6, -1, 4 } },
    { { 6, 0, 1 }, { 6, 1, 2 }, { 6, 0, 3 }, { 6, -1, 4 } },
    { { 6, 0, 1 }, { 6, 1, 2 }, { 6, 3, 3 }, { 6, -1, 4 } },
    { { 6, 0, 1 }, { 6, 1, 2 }, { 6, 4, 3 }, { 6, -1, 4 } },
};

static void UpdateFace(void) {
    if (P->facetimes > 0) {
        P->facetimes -= W->demo ? 1 : tics;
        return;
    }
    P->facecount += tics;
    if (P->facecount > rnd()) {
        P->face = (uint8_t)(rnd() >> 6);
        if (P->face == 3) P->face = 1;
        P->facecount = 0;
    }
}

#define DOWN(b)     (P->buttons & (b))
#define HELD(b)     (P->held & (b))
#define PRESSED(b)  (DOWN(b) && !HELD(b))

static void CheckWeaponChange(void) {
    int to = -1;
    if (!P->ammo && W->demo) return;                    /* (the first version: the knife, with nothing to shoot) */
    if (PRESSED(WOLF_B_NEXT)) to = P->weapon + 1 > P->best ? 0 : P->weapon + 1;
    else if (PRESSED(WOLF_B_PREV)) to = P->weapon ? P->weapon - 1 : P->best;
    else for (int i = 0; i <= P->best; i++) if (DOWN(WOLF_B_KNIFE << i)) { to = i; break; }
    if (to != -1) P->weapon = P->chosen = (uint8_t)to;
}

static int round360(int a) { return a >= WOLF_ANGLES ? a - WOLF_ANGLES : a < 0 ? a + WOLF_ANGLES : a; }

static void ControlMovement(wolf_ob_t *ob) {
    P->thrust = 0;
    if (DOWN(WOLF_B_STRAFE)) {
        if (P->cx > 0) Thrust(round360(ob->angle - 90), P->cx * MOVESCALE);
        else if (P->cx < 0) Thrust(round360(ob->angle + 90), -P->cx * MOVESCALE);
    } else {
        P->anglefrac = (int16_t)(P->anglefrac + P->cx);
        const int units = P->anglefrac / ANGLESCALE;
        P->anglefrac = (int16_t)(P->anglefrac - units * ANGLESCALE);
        ob->angle = (int16_t)round360(ob->angle - units);
    }
    if (P->cy < 0) Thrust(ob->angle, -P->cy * MOVESCALE);
    else if (P->cy > 0) Thrust(round360(ob->angle + 180), P->cy * BACKMOVESCALE);
}

/* Where he is, for who looks at him. */
static void is_at(void) {
    P->plux = (uint16_t)(Po->x >> 8);
    P->pluy = (uint16_t)(Po->y >> 8);
    Po->tilex = (uint8_t)(Po->x >> 16);
    Po->tiley = (uint8_t)(Po->y >> 16);
}

static void Cmd_Fire(void) {
    P->held |= WOLF_B_FIRE;
    if (!W->demo && P->weapon != WOLF_KNIFE && !P->ammo) {              /* it stays in his hand, and clicks */
        tell(WOLF_EV_EMPTY, P->weapon, SEAT(P), 255, 0, 0);
        return;
    }
    Po->state = S_ATTACK;
    P->attackframe = 0;
    P->attackcount = attackinfo[P->weapon][0].tics;
    P->weaponframe = (uint8_t)attackinfo[P->weapon][0].frame;
}

static void Cmd_Use(void) {
    int cx = Po->tilex, cy = Po->tiley, dir;
    bool lift = false;
    if (Po->angle < WOLF_ANGLES / 8 || Po->angle > 7 * WOLF_ANGLES / 8) { cx++; dir = WOLF_E; lift = true; }
    else if (Po->angle < 3 * WOLF_ANGLES / 8) { cy--; dir = WOLF_N; }
    else if (Po->angle < 5 * WOLF_ANGLES / 8) { cx--; dir = WOLF_W; lift = true; }
    else { cy++; dir = WOLF_S; }
    const int n = W->tile[cx][cy];
    if (SPOT(1, cx, cy) == PUSHABLETILE) { PushWall(cx, cy, dir); return; }
    if (!HELD(WOLF_B_USE) && n == ELEVATORTILE && lift) {
        P->held |= WOLF_B_USE;
        W->tile[cx][cy]++;
        W->play = SPOT(0, Po->tilex, Po->tiley) == ALTELEVATORTILE ? WOLF_SECRET : WOLF_COMPLETED;
        sound_all(WOLF_SND_LEVELDONE);
        tell(WOLF_EV_SWITCH, 0, SEAT(P), 255, (cx << 16) + 0x8000, (cy << 16) + 0x8000);
    } else if (!HELD(WOLF_B_USE) && n & 0x80) {
        P->held |= WOLF_B_USE;
        OperateDoor(n & ~0x80);
    } else sound_own(WOLF_SND_DONOTHING, P);
}

/* Who may be hit by him, and is in front of his gun: the nearest of them under `most`. */
static wolf_ob_t *aimed(int32_t *most) {
    const int me = SEAT(P);
    const wolf_lens_t *lens = W->demo ? &wolf_lens_demo : &wolf_lens;
    wolf_ob_t *best = NULL;
    for (uint16_t i = W->first; i != WOLF_NONE; i = OB(i)->next) {
        wolf_ob_t *o = OB(i);
        if (o == Po || !(o->flags & WOLF_F_SHOOT) || !(o->seen & (1 << me)) || ABS(o->viewx[me] - lens->centre) >= lens->near) continue;
        if (o->ahead[me] < *most) { *most = o->ahead[me]; best = o; }
    }
    return best;
}

static bool KnifeAttack(void) {
    int32_t dist = 0x7fffffff;
    sound_own(WOLF_SND_ATKKNIFE, P);
    wolf_ob_t *o = aimed(&dist);
    if (!o || dist > 0x18000) return false;
    DamageActor(o, rnd() >> 4, P);
    return true;
}

static bool GunAttack(void) {
    static const uint8_t snd[4] = { 0, WOLF_SND_ATKPISTOL, WOLF_SND_ATKMACHINEGUN, WOLF_SND_ATKGATLING };
    if (MATCH) sound_ob(snd[P->weapon], Po); else sound_own(snd[P->weapon], P);
    P->noise = true;
    int32_t dist = 0x7fffffff;
    wolf_ob_t *o;
    wolf_man_t *const was = T;
    T = P;                              /* (the line is drawn from him to the man) */
    for (;;) {
        /* As the original goes about it: the nearest; where a wall is between, the next one still nearer: so none. */
        o = aimed(&dist);
        if (!o || CheckLine(o)) break;
    }
    T = was;
    if (!o) return false;
    const int d = far(o, Po);
    int damage;
    if (d < 2) damage = rnd() / 4;
    else if (d < 4) damage = rnd() / 6;
    else {
        if (rnd() / 12 < d) return false;
        damage = rnd() / 6;
    }
    DamageActor(o, damage, P);
    return true;
}

static void VictorySpin(void) {
    if (Po->angle > 270) { Po->angle = (int16_t)(Po->angle - tics * 3); if (Po->angle < 270) Po->angle = 270; }
    else if (Po->angle < 270) { Po->angle = (int16_t)(Po->angle + tics * 3); if (Po->angle > 270) Po->angle = 270; }
    const int32_t to = ((Po->tiley - 5) << 16) - 0x3000;
    if (Po->y > to) {
        Po->y -= tics * 4096;
        if (Po->y < to) Po->y = to;
    }
}

static void T_Attack(wolf_ob_t *ob) {
    UpdateFace();
    if (W->won != 255) { if (W->won == SEAT(P)) VictorySpin(); return; }
    if (PRESSED(WOLF_B_USE)) P->buttons &= (uint16_t)~WOLF_B_USE;
    if (PRESSED(WOLF_B_FIRE)) P->buttons &= (uint16_t)~WOLF_B_FIRE;
    ControlMovement(ob);
    if (W->won != 255) return;
    is_at();
    P->attackcount = (int16_t)(P->attackcount - tics);
    while (P->attackcount <= 0) {
        const int8_t t = attackinfo[P->weapon][P->attackframe].tics, what = attackinfo[P->weapon][P->attackframe].attack;
        bool shoots = what == 1;
        if (what == -1) {
            ob->state = S_PLAYER;
            if (!P->ammo && W->demo) P->weapon = WOLF_KNIFE;
            else P->weapon = P->chosen;
            P->attackframe = P->weaponframe = 0;
            return;
        }
        if (what == 4 && P->ammo) {
            if (DOWN(WOLF_B_FIRE)) P->attackframe = (uint8_t)(P->attackframe - 2);
            shoots = true;
        }
        if (shoots) {
            if (!P->ammo) P->attackframe++;             /* (the chain gun alone gets here) */
            else {
                const bool hit = GunAttack();
                P->ammo--;
                tell(WOLF_EV_FIRE, P->weapon, SEAT(P), 255, hit, 0);
            }
        } else if (what == 2) {
            const bool hit = KnifeAttack();
            tell(WOLF_EV_FIRE, WOLF_KNIFE, SEAT(P), 255, hit, 0);
        } else if (what == 3 && P->ammo && DOWN(WOLF_B_FIRE)) P->attackframe = (uint8_t)(P->attackframe - 2);
        P->attackcount = (int16_t)(P->attackcount + t);
        P->attackframe++;
        P->weaponframe = (uint8_t)attackinfo[P->weapon][P->attackframe & 3].frame;
    }
}

static void T_Player(wolf_ob_t *ob) {
    if (W->won != 255) { if (W->won == SEAT(P)) VictorySpin(); return; }
    UpdateFace();
    CheckWeaponChange();
    if (DOWN(WOLF_B_USE)) Cmd_Use();
    if (PRESSED(WOLF_B_FIRE)) Cmd_Fire();
    ControlMovement(ob);
    if (W->won != 255) return;
    is_at();
}

/* ------------------------------------------------------------- what a guard does */

static void to_middle(wolf_ob_t *ob) {
    ob->x = (ob->tilex << 16) + WOLF_TILE / 2;
    ob->y = (ob->tiley << 16) + WOLF_TILE / 2;
}

/* He waits for a door to open. False: still. */
static bool door_is_open(wolf_ob_t *ob) {
    const int n = -ob->distance - 1;
    OpenDoor(n);
    if (W->door[n].action != WOLF_DOOR_OPEN) return false;
    ob->distance = WOLF_TILE;
    if (!W->demo) TryWalk(ob);
    return true;
}

static void T_Chase(wolf_ob_t *ob) {
    if (W->won != 255) return;
    bool dodge = false;
    if (CheckLine(ob)) {
        ob->hidden = false;
        const int dist = far(ob, TO(T));
        int chance;
        if (W->demo) chance = !dist || (dist == 1 && ob->distance < 0x4000) ? 300 : (tics << 4) / dist;
        else {
            chance = dist ? (tics << 4) / dist : 300;
            if (dist == 1 && ABS(ob->x - TO(T)->x) < 0x14000 && ABS(ob->y - TO(T)->y) < 0x14000) chance = 300;
        }
        if (!LIVES(T)) chance = 0;
        if (rnd() < chance) {
            if (ob->is == WOLF_IS_GUARD) NewState(ob, S_GRDSHOOT1);
            else if (ob->is == WOLF_IS_SS) NewState(ob, S_SSSHOOT1);
            else if (ob->is == WOLF_IS_BOSS) NewState(ob, S_BOSSSHOOT1);
            return;
        }
        dodge = true;
    } else ob->hidden = true;

    if (ob->dir == WOLF_NODIR) {
        if (dodge) SelectDodgeDir(ob); else SelectChaseDir(ob);
        if (ob->dir == WOLF_NODIR) return;
    }
    int32_t move = ob->speed * tics;
    while (move) {
        if (ob->distance < 0 && !door_is_open(ob)) return;
        if (move < ob->distance) { MoveObj(ob, move); break; }
        to_middle(ob);
        move -= ob->distance;
        if (dodge) SelectDodgeDir(ob); else SelectChaseDir(ob);
        if (ob->dir == WOLF_NODIR) return;
    }
}

static void T_DogChase(wolf_ob_t *ob) {
    if (ob->dir == WOLF_NODIR) {
        SelectDodgeDir(ob);
        if (ob->dir == WOLF_NODIR) return;
    }
    int32_t move = ob->speed * tics;
    while (move) {
        if (LIVES(T) && ABS(TO(T)->x - ob->x) - move <= MINACTORDIST && ABS(TO(T)->y - ob->y) - move <= MINACTORDIST) {
            NewState(ob, S_DOGJUMP1);
            return;
        }
        if (move < ob->distance) { MoveObj(ob, move); break; }
        to_middle(ob);
        move -= ob->distance;
        SelectDodgeDir(ob);
        if (ob->dir == WOLF_NODIR) return;
    }
}

static void SelectPathDir(wolf_ob_t *ob) {
    const unsigned spot = (unsigned)SPOT(1, ob->tilex, ob->tiley) - ICONARROWS;
    if (spot < 8) ob->dir = (uint8_t)spot;
    ob->distance = WOLF_TILE;
    if (!TryWalk(ob)) ob->dir = WOLF_NODIR;
}

static void T_Path(wolf_ob_t *ob) {
    if (SightPlayer(ob)) return;
    if (ob->dir == WOLF_NODIR) {
        SelectPathDir(ob);
        if (ob->dir == WOLF_NODIR) return;
    }
    int32_t move = ob->speed * tics;
    while (move) {
        if (ob->distance < 0 && !door_is_open(ob)) return;
        if (move < ob->distance) { MoveObj(ob, move); break; }
        to_middle(ob);
        move -= ob->distance;
        SelectPathDir(ob);
        if (ob->dir == WOLF_NODIR) return;
    }
}

static void T_Shoot(wolf_ob_t *ob) {
    if (!hears(T, ob->area)) return;
    if (LIVES(T) && CheckLine(ob)) {
        int dist = far(ob, TO(T));
        if (ob->is == WOLF_IS_SS || ob->is == WOLF_IS_BOSS) dist = dist * 2 / 3;
        const int each = ob->seen & (1 << SEAT(T)) ? 16 : 8;            /* he sees it coming */
        const int hitchance = (T->thrust >= RUNSPEED ? 160 : 256) - dist * each;
        if (rnd() < hitchance) TakeDamage(T, dist < 2 ? rnd() >> 2 : dist < 4 ? rnd() >> 3 : rnd() >> 4, ob, 255);
    }
    sound_ob(ob->is == WOLF_IS_SS ? WOLF_SND_SSFIRE : ob->is == WOLF_IS_BOSS ? WOLF_SND_BOSSFIRE : WOLF_SND_NAZIFIRE, ob);
    tell(WOLF_EV_SHOT, ob->is, SEAT(T), 255, ob->x, ob->y);
}

static void T_Bite(wolf_ob_t *ob) {
    sound_ob(WOLF_SND_DOGATTACK, ob);
    if (!LIVES(T)) return;
    if (ABS(TO(T)->x - ob->x) - WOLF_TILE <= MINACTORDIST && ABS(TO(T)->y - ob->y) - WOLF_TILE <= MINACTORDIST && rnd() < 180)
        TakeDamage(T, rnd() >> 4, ob, 255);
}

static void A_DeathScream(wolf_ob_t *ob) {
    switch (ob->is) {
        case WOLF_IS_GUARD: sound_ob(rnd() % 2 ? WOLF_SND_DEATHSCREAM2 : WOLF_SND_DEATHSCREAM1, ob); break;
        case WOLF_IS_SS: sound_ob(WOLF_SND_LEBEN, ob); break;
        case WOLF_IS_DOG: sound_ob(WOLF_SND_DOGDEATH, ob); break;
        case WOLF_IS_BOSS: sound_all(WOLF_SND_MUTTI); break;
        default: break;
    }
}

static void T_BJRun(wolf_ob_t *ob) {
    int32_t move = BJRUNSPEED * tics;
    while (move) {
        if (move < ob->distance) { MoveObj(ob, move); break; }
        to_middle(ob);
        move -= ob->distance;
        SelectPathDir(ob);
        if (!--ob->temp1) { NewState(ob, S_BJJUMP1); return; }
    }
}

/* ------------------------------------------------------- (a match) dying, and coming back */

static bool free_tile(int tx, int ty) {
    if (tx < 1 || ty < 1 || tx > 62 || ty > 62 || W->at[tx][ty] || W->tile[tx][ty] || SPOT(0, tx, ty) < AREATILE) return false;
    EACH(m) if (TO(m)->tilex == tx && TO(m)->tiley == ty && LIVES(m)) return false;
    return true;
}

/* The nearest free tile from there that one can walk to without a door. */
static void free_near(int *tx, int *ty) {
    uint8_t seen[WOLF_SIZE][8], todo[128][2];
    int n = 0, i = 0;
    memset(seen, 0, sizeof seen);
    todo[n][0] = (uint8_t)*tx;
    todo[n++][1] = (uint8_t)*ty;
    seen[*tx][*ty >> 3] |= (uint8_t)(1 << (*ty & 7));
    for (; i < n; i++) {
        const int x = todo[i][0], y = todo[i][1];
        if (free_tile(x, y)) { *tx = x; *ty = y; return; }
        for (int d = 0; d < 4; d++) {
            const int ax = x + dirs[d][0], ay = y + dirs[d][1];
            if (ax < 1 || ay < 1 || ax > 62 || ay > 62 || W->tile[ax][ay] || (seen[ax][ay >> 3] & (1 << (ay & 7))) || n == 128) continue;
            seen[ax][ay >> 3] |= (uint8_t)(1 << (ay & 7));
            todo[n][0] = (uint8_t)ax;
            todo[n++][1] = (uint8_t)ay;
        }
    }
}

static void kit(wolf_man_t *m) {                        /* what one begins a life with */
    m->health = 100;
    m->weapon = m->best = m->chosen = WOLF_PISTOL;
    m->ammo = STARTAMMO;
    m->attackframe = m->weaponframe = 0;
    m->attackcount = 0;
    m->damage = m->bonus = 0;
}

static void SpawnPlayer(wolf_man_t *m, int tx, int ty, int dir) {
    wolf_ob_t *ob = TO(m);
    ob->is = WOLF_IS_MAN;
    ob->after = (uint8_t)SEAT(m);
    ob->active = true;
    ob->tilex = (uint8_t)tx;
    ob->tiley = (uint8_t)ty;
    ob->area = (uint8_t)(SPOT(0, tx, ty) - AREATILE);
    ob->x = (tx << 16) + WOLF_TILE / 2;
    ob->y = (ty << 16) + WOLF_TILE / 2;
    ob->state = S_PLAYER;
    ob->angle = (int16_t)((1 - dir) * 90);
    if (ob->angle < 0) ob->angle = (int16_t)(ob->angle + WOLF_ANGLES);
    ob->flags = WOLF_F_NEVERMARK | (W->kind >= WOLF_DEATHMATCH ? WOLF_F_SHOOT : 0);
    m->plux = (uint16_t)(ob->x >> 8);
    m->pluy = (uint16_t)(ob->y >> 8);
    m->thrust = 0;
    m->anglefrac = 0;
    ConnectMan(m);
}

/* (A match) where this one comes into the level: in co-op where it begins, else far from the others. */
/* How far each place to begin is from the nearest of the others, in steps from tile to tile, through doors: 0, nobody
 * gets there from where they are (or nobody is). */
static void way_to(const wolf_man_t *m, uint8_t far[64]) {
    uint64_t open[WOLF_SIZE], seen[WOLF_SIZE], at[WOLF_SIZE], was[WOLF_SIZE], any = 0;
    memset(far, 0, 64);
    memset(at, 0, sizeof at);
    for (int x = 0; x < WOLF_SIZE; x++) {
        open[x] = 0;
        for (int y = 0; y < WOLF_SIZE; y++) if (!W->at[x][y] || W->at[x][y] >= 128) open[x] |= 1ull << y;
    }
    EACH(o) if (o != m && LIVES(o)) at[TO(o)->tilex] |= 1ull << TO(o)->tiley;
    memcpy(seen, at, sizeof seen);
    for (int n = 1; n < 255; n++) {
        memcpy(was, at, sizeof was);
        any = 0;
        for (int x = 0; x < WOLF_SIZE; x++) {
            at[x] = (was[x] << 1 | was[x] >> 1 | (x ? was[x - 1] : 0) | (x + 1 < WOLF_SIZE ? was[x + 1] : 0)) & open[x] & ~seen[x];
            seen[x] |= at[x];
            any |= at[x];
        }
        if (!any) return;
        for (int i = 0; i < W->starts; i++) if (at[W->start[i][0]] >> (W->start[i][1] & 63) & 1) far[i] = (uint8_t)n;
    }
}

#define NEAR 10                         /* not before his gun, and not at the other end of the castle */
#define FAR  22
static void born(wolf_man_t *m) {
    int tx = W->start[0][0], ty = W->start[0][1] & 63, dir = W->start[0][1] >> 6;
    if (W->kind >= WOLF_DEATHMATCH) {
        uint8_t far[64];
        int best = 0, n = 0, pick = (rnd() * 256 + rnd()) % W->starts;
        way_to(m, far);
        for (int i = 0; i < W->starts; i++) {           /* the ones that do, or, with none, the one that nearly does */
            if (!far[i] || !free_tile(W->start[i][0], W->start[i][1] & 63)) continue;
            const int off = far[i] < NEAR ? 100 + NEAR - far[i] : far[i] > FAR ? far[i] - FAR : 0;
            if (!n || off < best) { n = 1; best = off; pick = i; }
            else if (off == best && rnd() % ++n == 0) pick = i;
        }
        tx = W->start[pick][0];
        ty = W->start[pick][1] & 63;
        dir = W->start[pick][1] >> 6;
    }
    free_near(&tx, &ty);
    SpawnPlayer(m, tx, ty, dir);
    m->dead = 0;
}

static void T_Dead(void) {                              /* a man who is down, each step */
    if (!P->dead) {
        wolf_ob_t *body = GetNewActor();
        P->dead = W->time + 1;
        Po->flags = WOLF_F_NEVERMARK;
        P->thrust = 0;
        P->attackframe = P->weaponframe = 0;
        Po->state = S_PLAYER;
        if (P->killer < WOLF_SEATS) {
            W->score[P->killer][SEAT(P)]++;
            if (P->killer != SEAT(P)) tell(WOLF_EV_KILL, WOLF_IS_MAN, P->killer, SEAT(P), Po->x, Po->y);
        }
        tell(WOLF_EV_DEATH, 0, SEAT(P), P->killer, OB(P->killerOb)->x, OB(P->killerOb)->y);
        sound_ob(WOLF_SND_PLAYERDEATH, Po);
        if (body) {                                     /* he lies there: the SS man's fall, in his colour */
            NewState(body, S_SSDIE2);
            body->is = WOLF_IS_BODY;
            body->after = (uint8_t)SEAT(P);
            body->active = true;
            body->x = Po->x;
            body->y = Po->y;
            body->tilex = Po->tilex;
            body->tiley = Po->tiley;
            body->area = Po->area;
            body->dir = WOLF_NODIR;
            body->flags = WOLF_F_NONMARK;
            const uint16_t old = W->bodies[W->body];
            if (old != WOLF_NONE) {
                if (W->at[OB(old)->tilex][OB(old)->tiley] == MARK(OB(old))) W->at[OB(old)->tilex][OB(old)->tiley] = 0;
                RemoveObj(OB(old));
            }
            W->bodies[W->body] = NR(body);
            W->body = (uint8_t)((W->body + 1) % 8);
        }
        return;
    }
    const uint32_t lies = W->time + 1 - P->dead;
    if (lies < DEAD_LEAST || (lies < DEAD_TICS && !PRESSED(WOLF_B_FIRE) && !PRESSED(WOLF_B_USE))) return;
    const int16_t keys = P->keys;
    kit(P);
    P->keys = keys;
    P->held |= WOLF_B_FIRE | WOLF_B_USE;
    P->safe = W->time + SAFE_TICS;
    born(P);
    tell(WOLF_EV_BORN, 0, SEAT(P), 255, Po->x, Po->y);
}

/* ------------------------------------------------------------------------ one step */

static bool think(wolf_ob_t *ob) {                      /* false: it is gone */
    switch (states[ob->state].think) {
        case TH_STAND: SightPlayer(ob); break;
        case TH_PATH: T_Path(ob); break;
        case TH_CHASE: T_Chase(ob); break;
        case TH_DOG: T_DogChase(ob); break;
        case TH_BJRUN: T_BJRun(ob); break;
        case TH_BJJUMP: MoveObj(ob, BJJUMPSPEED * tics); break;
        case TH_PLAYER: case TH_ATTACK:
            P = &W->man[ob->after];
            Po = ob;
            if (MATCH && P->health <= 0) T_Dead();
            else if (ob->state == S_ATTACK) T_Attack(ob);
            else T_Player(ob);
            break;
        default: break;
    }
    return ob->state != S_NULL;
}

static void DoActor(wolf_ob_t *ob) {
    if (!ob->active && !anyone(ob->area)) return;
    if (ob->flags & WOLF_F_ATTACK) choose(ob); else T = &W->man[ob->after];
    if (!(ob->flags & (WOLF_F_NONMARK | WOLF_F_NEVERMARK))) W->at[ob->tilex][ob->tiley] = 0;
    if (ob->ticcount) {
        ob->ticcount = (int16_t)(ob->ticcount - tics);
        while (ob->ticcount <= 0) {
            switch (states[ob->state].action) {
                case A_SCREAM: A_DeathScream(ob); break;
                case A_SHOOT: T_Shoot(ob); break;
                case A_BITE: T_Bite(ob); break;
                case A_YELL: sound_ob(WOLF_SND_YEAH, ob); break;
                case A_DONE: W->play = WOLF_VICTORY; break;
                default: break;
            }
            ob->state = states[ob->state].next;
            if (!states[ob->state].tics) { ob->ticcount = 0; break; }
            ob->ticcount = (int16_t)(ob->ticcount + states[ob->state].tics);
        }
    }
    if (!think(ob)) { RemoveObj(ob); return; }
    if (ob->flags & WOLF_F_NEVERMARK) return;
    if ((ob->flags & WOLF_F_NONMARK) && W->at[ob->tilex][ob->tiley]) return;
    W->at[ob->tilex][ob->tiley] = MARK(ob);
}

/* He has a thing in his reach. True: it is his now. */
static bool take(wolf_man_t *m, wolf_thing_t *t) {
    const int me = SEAT(m);
    const bool stays = MATCH && !(t->flags & WOLF_F_DROPPED)
        && (t->item == WOLF_T_GOLD || t->item == WOLF_T_SILVER || ((t->item == WOLF_T_MACHINE || t->item == WOLF_T_CHAIN) && W->kind != WOLF_ALTDEATH));
    if (stays && (t->has & (1 << me))) return false;
    switch (t->item) {
        case WOLF_T_FIRSTAID: if (m->health == 100) return false; sound_own(WOLF_SND_HEALTH2, m); HealSelf(m, 25); break;
        case WOLF_T_GOLD: case WOLF_T_SILVER: m->keys |= (int16_t)(1 << (t->item - WOLF_T_GOLD)); sound_own(WOLF_SND_GETKEY, m); break;
        case WOLF_T_CROSS: sound_own(WOLF_SND_BONUS1, m); GivePoints(m, 100); W->treasures++; break;
        case WOLF_T_CHALICE: sound_own(WOLF_SND_BONUS2, m); GivePoints(m, 500); W->treasures++; break;
        case WOLF_T_BIBLE: sound_own(WOLF_SND_BONUS3, m); GivePoints(m, 1000); W->treasures++; break;
        case WOLF_T_CROWN: sound_own(WOLF_SND_BONUS4, m); GivePoints(m, 5000); W->treasures++; break;
        case WOLF_T_CLIP: if (m->ammo == 99) return false; sound_own(WOLF_SND_GETAMMO, m); GiveAmmo(m, 8); break;
        case WOLF_T_CLIP2: if (m->ammo == 99) return false; sound_own(WOLF_SND_GETAMMO, m); GiveAmmo(m, 4); break;
        case WOLF_T_MACHINE: sound_own(WOLF_SND_GETMACHINE, m); GiveWeapon(m, WOLF_MACHINE); break;
        case WOLF_T_CHAIN:
            sound_own(WOLF_SND_GETGATLING, m);
            m->facetimes = W->demo ? 38 : 38 * 4;
            GiveWeapon(m, WOLF_CHAIN);
            m->facecount = 0;
            break;
        case WOLF_T_FULL:
            sound_own(WOLF_SND_BONUS1UP, m);
            HealSelf(m, 99);
            GiveAmmo(m, 25);
            GiveExtraMan(m);
            W->treasures++;
            break;
        case WOLF_T_FOOD: if (m->health == 100) return false; sound_own(WOLF_SND_HEALTH1, m); HealSelf(m, 10); break;
        case WOLF_T_ALPO: if (m->health == 100) return false; sound_own(WOLF_SND_HEALTH1, m); HealSelf(m, 4); break;
        case WOLF_T_GIBS: if (m->health > 10) return false; sound_own(WOLF_SND_SLURPIE, m); HealSelf(m, 1); break;
        default: break;
    }
    m->bonus = 18;
    tell(WOLF_EV_GOT, t->item, me, 255, (t->x << 16) + 0x8000, (t->y << 16) + 0x8000);
    if (stays) { t->has |= (uint8_t)(1 << me); return false; }
    if (W->again && !(t->flags & WOLF_F_DROPPED)) t->back = W->time + BACK_TICS;
    return true;
}

void wolf_look(const wolf_t *w, int me, wolf_spots_t *spots, wolf_post_t *posts) {
    const wolf_ob_t *const o = &w->ob[w->man[me].ob];
    const wolf_eye_t eye = { o->x, o->y, o->angle };
    wolf_cast(w, &eye, &wolf_lens, spots, posts);
    spots->is[o->tilex][o->tiley >> 5] |= 1u << (o->tiley & 31);
}

/* What a man sees at the end of a step: he takes what lies before him; whom he sees, and where. */
static void look(wolf_man_t *m, wolf_spots_t *spots, wolf_post_t *posts) {
    const wolf_lens_t *lens = W->demo ? &wolf_lens_demo : &wolf_lens;
    const wolf_ob_t *const o = TO(m);
    const wolf_eye_t eye = { o->x, o->y, o->angle };
    const int me = SEAT(m);
    wolf_cast(W, &eye, lens, spots, posts);
    spots->is[o->tilex][o->tiley >> 5] |= 1u << (o->tiley & 31);       /* whatever is on his own tile */

    const int32_t c = wolf_sin[eye.angle + 90], s = wolf_sin[eye.angle];
    const int32_t viewx = eye.x - mul(0x5700, c), viewy = eye.y + mul(0x5700, s);
    if (LIVES(m)) for (wolf_thing_t *t = W->thing; t < W->thing + W->things; t++) {
        if (t->shape == -1 || !(t->flags & WOLF_F_BONUS) || !(spots->is[t->x][t->y >> 5] & (1u << (t->y & 31)))) continue;
        const int32_t gx = (t->x << 16) + 0x8000 - viewx, gy = (t->y << 16) + 0x8000 - viewy;
        const int32_t nx = mul(gx, c) - mul(gy, s) - 0x2000;
        if (nx >= WOLF_TILE) continue;
        const int32_t ny = mul(gy, c) + mul(gx, s);
        if (ny > -WOLF_TILE / 2 && ny < WOLF_TILE / 2 && take(m, t)) t->shape = -1;
    }
    for (uint16_t i = W->first; i != WOLF_NONE; i = OB(i)->next) {
        wolf_ob_t *a = OB(i);
        if (a == o || (!states[a->state].shape && a->is != WOLF_IS_MAN)) continue;
        if (a->is == WOLF_IS_MAN && !LIVES(&W->man[a->after])) { a->seen &= (uint8_t)~(1 << me); continue; }
        bool in = false;
        for (int x = a->tilex - 1; x <= a->tilex + 1 && !in; x++) for (int y = a->tiley - 1; y <= a->tiley + 1; y++) {
            if (x < 0 || y < 0 || x > 63 || y > 63 || !(spots->is[x][y >> 5] & (1u << (y & 31)))) continue;
            if ((x == a->tilex && y == a->tiley) || !W->tile[x][y]) { in = true; break; }
        }
        if (!in) { a->seen &= (uint8_t)~(1 << me); continue; }
        a->active = true;
        const int32_t gx = a->x - viewx, gy = a->y - viewy;
        const int32_t nx = mul(gx, c) - mul(gy, s) - 0x4000, ny = mul(gy, c) + mul(gx, s);
        a->ahead[me] = nx;
        if (nx < WOLF_MAN) continue;                    /* too near to be drawn: as it was */
        a->viewx[me] = (int16_t)(uint16_t)(lens->centre + ny * lens->scale / nx);
        if (!(uint16_t)(lens->tall / (nx >> 8))) continue;
        a->seen |= (uint8_t)(1 << me);
    }
}

void wolf_step(wolf_t *w, const wolf_in_t in[WOLF_SEATS], int t, wolf_spots_t *spots, int me, wolf_post_t *posts) {
    W = w;
    tics = t;
    W->evs = 0;
    EACH(m) {
        const wolf_in_t *i = &in[SEAT(m)];
        m->held = m->buttons;
        m->buttons = i->buttons;
        m->cx = i->x;
        m->cy = i->y;
        m->noise = false;
    }
    P = T = &W->man[0];
    MoveDoors();
    MovePWalls();
    for (uint16_t i = W->first, next; i != WOLF_NONE; i = next) {
        DoActor(OB(i));
        next = OB(i)->next;
    }
    EACH(m) {
        m->bonus = (int16_t)(m->bonus > tics ? m->bonus - tics : 0);
        m->damage = (int16_t)(m->damage > tics ? m->damage - tics : 0);
    }
    if (W->again) for (wolf_thing_t *i = W->thing; i < W->thing + W->things; i++)
        if (i->back && W->time >= i->back) { i->back = 0; i->shape = (int16_t)picture(i->is); }
    EACH(m) look(m, spots, SEAT(m) == me ? posts : NULL);
    W->time += (uint32_t)tics;
}

/* ------------------------------------------------------------------------ a level */

static bool SpawnStand(int is, int tx, int ty, int dir, int hitpoints) {
    wolf_ob_t *ob = SpawnNewObj(tx, ty, is == WOLF_IS_SS ? S_SSSTAND : S_GRDSTAND);
    if (!ob) return false;
    ob->speed = SPDPATROL;
    W->killsAll++;
    if (SPOT(0, tx, ty) == AMBUSHTILE) {                /* he waits until he sees somebody; what room it is, the tiles beside him say */
        unsigned tile = AMBUSHTILE;
        W->tile[tx][ty] = 0;
        if (SPOT(0, tx + 1, ty) >= AREATILE) tile = SPOT(0, tx + 1, ty);
        if (SPOT(0, tx, ty - 1) >= AREATILE) tile = SPOT(0, tx, ty - 1);
        if (SPOT(0, tx, ty + 1) >= AREATILE) tile = SPOT(0, tx, ty + 1);
        if (SPOT(0, tx - 1, ty) >= AREATILE) tile = SPOT(0, tx - 1, ty);
        SPOT(0, tx, ty) = (uint16_t)tile;
        ob->area = (uint8_t)(tile - AREATILE);
        ob->flags |= WOLF_F_AMBUSH;
    }
    ob->is = (uint8_t)is;
    ob->hitpoints = (int16_t)hitpoints;
    ob->dir = (uint8_t)(dir * 2);
    ob->flags |= WOLF_F_SHOOT;
    return true;
}

static bool SpawnPatrol(int is, int tx, int ty, int dir, int hitpoints) {
    wolf_ob_t *ob = SpawnNewObj(tx, ty, is == WOLF_IS_SS ? S_SSPATH1 : is == WOLF_IS_DOG ? S_DOGPATH1 : S_GRDPATH1);
    if (!ob) return false;
    ob->speed = is == WOLF_IS_DOG ? SPDDOG : SPDPATROL;
    W->killsAll++;
    ob->is = (uint8_t)is;
    ob->dir = (uint8_t)(dir * 2);
    ob->hitpoints = (int16_t)hitpoints;
    ob->distance = WOLF_TILE;
    ob->flags |= WOLF_F_SHOOT;
    ob->active = true;
    W->at[tx][ty] = 0;
    ob->tilex = (uint8_t)(tx + step8[dir * 2][0]);
    ob->tiley = (uint8_t)(ty + step8[dir * 2][1]);
    W->at[ob->tilex][ob->tiley] = MARK(ob);
    return true;
}

/* Who stands there, of the 36 codes for each of three skills: false, nobody. */
static bool guard_of(int code, int *is, int *dir, bool *patrols, int *skill) {
    *skill = 0;
    if (code == 214) { *is = WOLF_IS_BOSS; *dir = 0; *patrols = false; return true; }
    while (code >= 144 && *skill < 2) { code -= 36; ++*skill; }
    *dir = code & 3;
    if (code >= 108 && code <= 115) { *is = WOLF_IS_GUARD; *patrols = code >= 112; *dir = (code - 108) & 3; return true; }
    if (code >= 126 && code <= 133) { *is = WOLF_IS_SS; *patrols = code >= 130; *dir = (code - 126) & 3; return true; }
    if (code >= 134 && code <= 141) { *is = WOLF_IS_DOG; *patrols = code >= 138; *dir = (code - 134) & 3; return true; }
    return false;
}

static bool scan(int *starts) {
    static const int16_t boss[4] = { 850, 950, 1050, 1200 };
    const bool arena = W->kind >= WOLF_DEATHMATCH;
    for (int y = 0; y < WOLF_SIZE; y++) for (int x = 0; x < WOLF_SIZE; x++) {
        const int code = SPOT(1, x, y);
        int is, dir, skill;
        bool patrols;
        if (code >= 19 && code <= 22) {
            W->start[0][0] = (uint8_t)x;
            W->start[0][1] = (uint8_t)(y | (code - 19) << 6);
            *starts += 1;
        } else if (code >= 23 && code <= 72) {          /* (70 to 72: a clip, and two of another game) */
            if (code <= 71 && !SpawnStatic(x, y, code - 23)) return false;
        } else if (code == 98) W->secretsAll++;
        else if (code == 124) {
            wolf_ob_t *ob = SpawnNewObj(x, y, S_GRDDIE4);
            if (!ob) return false;
            if (!W->demo) ob->flags |= WOLF_F_NONMARK;
            ob->is = WOLF_IS_BODY;
        } else if (guard_of(code, &is, &dir, &patrols, &skill)) {
            if (arena && W->starts < 64 && is != WOLF_IS_BOSS) {
                W->start[W->starts][0] = (uint8_t)x;
                W->start[W->starts++][1] = (uint8_t)(y | (((5 - dir) & 3) << 6));
            }
            if (W->skill < skill + (skill ? 1 : 0)) continue;           /* (easy ones are there on every skill, then from 2, then 3) */
            if (!W->monsters) {
                if (SPOT(0, x, y) == AMBUSHTILE) { W->tile[x][y] = 0; W->at[x][y] = 0; }
                continue;
            }
            if (is == WOLF_IS_BOSS) {
                wolf_ob_t *ob = SpawnNewObj(x, y, S_BOSSSTAND);
                if (!ob) return false;
                ob->speed = SPDPATROL;
                ob->is = WOLF_IS_BOSS;
                ob->hitpoints = boss[W->skill & 3];
                ob->flags |= WOLF_F_SHOOT | WOLF_F_AMBUSH;
                W->killsAll++;
            } else {
                const int hitpoints = is == WOLF_IS_SS ? 100 : is == WOLF_IS_DOG ? 1 : 25;
                if (!(patrols || is == WOLF_IS_DOG ? SpawnPatrol(is, x, y, dir, hitpoints) : SpawnStand(is, x, y, dir, hitpoints))) return false;
            }
        }
    }
    return true;
}

/* (A deathmatch) where a guard would be, and none is: what he would leave. If that is more than fits, some of them all
 * over the level; what the dead drop needs some room, too. */
#define ROOM_LEFT 32
static void leavings(void) {
    int is, dir, skill, all = 0, n = 0, room = WOLF_THINGS - ROOM_LEFT - W->things;
    bool patrols;
    for (int pass = 0; pass < 2; pass++) for (int y = 0; y < WOLF_SIZE; y++) for (int x = 0; x < WOLF_SIZE; x++) {
        if (!guard_of(SPOT(1, x, y), &is, &dir, &patrols, &skill) || W->skill < skill + (skill ? 1 : 0)) continue;
        if (!pass) { all++; continue; }
        if (room < all && n * room / all == (n + 1) * room / all) { n++; continue; }
        n++;
        SpawnStatic(x, y, is == WOLF_IS_BOSS ? 28 : is == WOLF_IS_SS ? 27 : is == WOLF_IS_DOG ? 24 : (x * 7 + y * 3) % 5 == 0 ? 25 : 26);
    }
}

bool wolf_level(wolf_t *w, const uint16_t *walls, const uint16_t *things) {
    W = w;
    W->time = 0;
    W->play = WOLF_STILL;
    W->won = 255;
    W->secrets = W->treasures = W->kills = W->secretsAll = W->treasuresAll = W->killsAll = 0;
    W->pwall = W->pwallpos = W->pwallx = W->pwally = 0;
    W->pwalldir = W->pwalltile = W->pwallman = 0;
    W->evs = 0;
    if (W->demo) W->rnd = 0;

    if (walls != W->plane[0]) memcpy(W->plane[0], walls, sizeof W->plane[0]);
    if (things != W->plane[1]) memcpy(W->plane[1], things, sizeof W->plane[1]);
    for (int y = 0; y < WOLF_SIZE; y++) for (int x = 0; x < WOLF_SIZE; x++) {
        const uint16_t t = SPOT(0, x, y);
        W->tile[x][y] = t < AREATILE ? (uint8_t)t : 0;
        W->at[x][y] = t < AREATILE ? t : 0;
    }

    memset(W->ob, 0, sizeof W->ob);
    for (int i = 0; i < WOLF_OBS; i++) W->ob[i].prev = (uint16_t)(i + 1 < WOLF_OBS ? i + 1 : WOLF_NONE);
    W->freeOb = 0;
    W->first = W->last = WOLF_NONE;
    W->obs = 0;
    EACH(m) m->ob = NR(GetNewActor());
    memset(W->connect, 0, sizeof W->connect);
    memset(W->thing, 0, sizeof W->thing);
    memset(W->door, 0, sizeof W->door);
    memset(W->doorpos, 0, sizeof W->doorpos);
    W->things = 0;
    W->doors = 0;
    memset(W->bodies, 0xff, sizeof W->bodies);
    W->body = 0;

    for (int y = 0; y < WOLF_SIZE; y++) for (int x = 0; x < WOLF_SIZE; x++) {
        const int t = SPOT(0, x, y);
        if (t >= 90 && t <= 101 && !SpawnDoor(x, y, !(t & 1), (t - 90) / 2)) return false;
    }
    int starts = 0;
    W->starts = 1;
    memset(W->start, 0, sizeof W->start);
    if (!scan(&starts) || !starts) return false;
    if (W->kind >= WOLF_DEATHMATCH && !W->monsters) leavings();
    for (int y = 1; y < WOLF_SIZE - 1; y++) for (int x = 1; x < WOLF_SIZE - 1; x++) {           /* nobody waits there on this skill */
        if (SPOT(0, x, y) != AMBUSHTILE) continue;
        unsigned t = AMBUSHTILE;
        W->tile[x][y] = 0;
        if (W->at[x][y] == AMBUSHTILE) W->at[x][y] = 0;
        if (SPOT(0, x + 1, y) >= AREATILE) t = SPOT(0, x + 1, y);
        if (SPOT(0, x, y - 1) >= AREATILE) t = SPOT(0, x, y - 1);
        if (SPOT(0, x, y + 1) >= AREATILE) t = SPOT(0, x, y + 1);
        if (SPOT(0, x - 1, y) >= AREATILE) t = SPOT(0, x - 1, y);
        SPOT(0, x, y) = (uint16_t)t;
    }

    EACH(m) {
        m->facecount = m->facetimes = 0;
        m->buttons = m->held = 0;
        m->cx = m->cy = 0;
        m->damage = m->bonus = 0;
        m->killer = 255;
        m->killerOb = 0;
        m->dead = m->safe = 0;
        m->noise = false;
        m->attackframe = m->weaponframe = 0;
        m->attackcount = 0;
        memset(m->area, 0, sizeof m->area);
        if (MATCH) {
            if (m->health <= 0) kit(m);
            if (W->kind >= WOLF_DEATHMATCH) m->keys = 3;
        }
    }
    EACH(m) {
        if (MATCH) born(m);
        else SpawnPlayer(m, W->start[0][0], W->start[0][1] & 63, W->start[0][1] >> 6);
    }
    return true;
}

void wolf_new(wolf_t *w, const wolf_rules_t *r) {
    memset(w, 0, sizeof *w);
    W = w;
    W->seats = r->seats ? r->seats : 1;
    W->kind = r->kind;
    W->skill = r->skill;
    W->map = r->map;
    W->monsters = r->monsters;
    W->again = r->again;
    W->demo = r->demo;
    W->rnd = (uint8_t)r->rnd;
    W->won = 255;
    for (int i = 0; i < W->seats; i++) {
        wolf_man_t *m = &W->man[i];
        m->in = true;
        m->lives = 3;
        m->nextextra = EXTRAPOINTS;
        m->killer = 255;
        kit(m);
    }
}

bool wolf_dies(wolf_t *w) {
    W = w;
    wolf_man_t *m = &W->man[0];
    if (--m->lives < 0) return false;
    kit(m);
    m->keys = 0;
    m->score = m->oldscore;
    return true;
}

void wolf_next(wolf_t *w) {
    W = w;
    W->map = (uint8_t)(W->map == 9 ? 1 : W->play == WOLF_SECRET ? 9 : W->map + 1);
    EACH(m) {
        m->keys = 0;
        m->oldscore = m->score;
    }
}

void wolf_points(wolf_t *w, int seat, int32_t n) {
    W = w;
    W->evs = 0;
    GivePoints(&W->man[seat], n);
}

void wolf_out(wolf_t *w, int seat) {
    W = w;
    wolf_man_t *m = &W->man[seat];
    if (!m->in) return;
    m->in = false;
    RemoveObj(TO(m));
}

uint32_t wolf_sum(const wolf_t *w) {
    const uint32_t *p = (const uint32_t *)(const void *)w;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < WOLF_GAME_BYTES / 4; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}

#ifdef WOLF_HOST                        /* the tests': one of the guards hits him */
void wolf_test_hurt(wolf_t *w, int seat, int points);
void wolf_test_hurt(wolf_t *w, int seat, int points) {
    W = w;
    const wolf_ob_t *by = TO(&W->man[seat]);
    for (uint16_t i = W->first; i != WOLF_NONE; i = OB(i)->next) if (OB(i)->is == WOLF_IS_GUARD && OB(i)->hitpoints > 0) { by = OB(i); break; }
    TakeDamage(&W->man[seat], points, by, 255);
}
#endif
