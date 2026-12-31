/**
 * wolf_sim.h - Wolfenstein 3D's game by itself: one level with everyone in it, run a step at a time. Plain C, no
 * screen, no sound, no files, no clock, nothing kept outside wolf_t. Tested on the host against the original
 * (test/host/wolf/wolf_sim_test.c): the game's own four recorded demos come out the same to the last bit, step by step.
 *
 * Wolfenstein 3D, (C) 1992 Id Software, Inc. This is its game code (WL_STATE, WL_ACT1, WL_ACT2, WL_AGENT, WL_PLAY,
 * WL_GAME, WL_DRAW) as Wolf4SDL (C) 2007-2011 Moritz "Ripper" Kroll and Intenseflow (C) 2010-2026 Fabian Greffrath
 * carry it on, written anew in C for the Recon in 2026. GPL, version 2 or any later one (LICENSE).
 *
 * What is in it is the free first episode, Escape from Wolfenstein: guards, dogs, the SS, Hans Grosse, and the man
 * himself on his way out. What the other episodes need is not.
 *
 * What is new is that there may be up to four players (a match, doom_net.h). With one, everything is as it was. With
 * more, the same step has to come out the same on every Recon: no float, no clock, no pointer in wolf_t, and whoever
 * of them holds it, all of them are run alike. So:
 *   a man        is one player: wolf_man_t, and an object like any other (man[i].ob).
 *   who a guard  is after: wolf_ob_t.after, the one he saw or heard, then the nearest living one, or who hits him.
 *   what is seen by a man (his shots go for it, he picks it up) is worked out at each step's end, for each of them.
 *   in co-op     shots pass through friends, keys and the guns of the level stay for the others, the rest goes once.
 *   deathmatch   the others are fair game; a thing lies where each guard would stand; who is hit by whom counts.
 * A man who dies in a match lies there, and comes back after a while or as he presses a button.
 */
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define WOLF_SEATS      4
#define WOLF_SIZE       64              /* a level is this many tiles wide and tall */
#define WOLF_OBS        150             /* men, guards, dogs */
#define WOLF_THINGS     400             /* lamps, food, guns */
#define WOLF_DOORS      64
#define WOLF_AREAS      37
#define WOLF_ANGLES     360
#define WOLF_FINE       3600
#define WOLF_WIDE       320             /* rays a man looks with ... */
#define WOLF_WIDE_DEMO  304             /* ... and looked with, as the demos were recorded */
#define WOLF_TILE       0x10000         /* a tile, in the units of x and y */
#define WOLF_MAN        0x5800          /* ... half a man */
#define WOLF_NONE       0xffff

/* The buttons, a bit each; the first eight as a demo has them. */
enum {
    WOLF_B_FIRE = 1, WOLF_B_STRAFE = 2, WOLF_B_RUN = 4, WOLF_B_USE = 8,
    WOLF_B_KNIFE = 16, WOLF_B_PISTOL = 32, WOLF_B_MACHINE = 64, WOLF_B_CHAIN = 128,
    WOLF_B_NEXT = 256, WOLF_B_PREV = 512,
};
enum { WOLF_KNIFE, WOLF_PISTOL, WOLF_MACHINE, WOLF_CHAIN };
enum { WOLF_EAST, WOLF_NORTHEAST, WOLF_NORTH, WOLF_NORTHWEST, WOLF_WEST, WOLF_SOUTHWEST, WOLF_SOUTH, WOLF_SOUTHEAST, WOLF_NODIR };
enum { WOLF_N, WOLF_E, WOLF_S, WOLF_W };                       /* the four a wall is pushed in */
enum { WOLF_IS_MAN, WOLF_IS_BODY, WOLF_IS_GUARD, WOLF_IS_SS, WOLF_IS_DOG, WOLF_IS_BOSS, WOLF_IS_BJ };
enum {                                                          /* wolf_ob_t.flags, wolf_thing_t.flags: the original's */
    WOLF_F_SHOOT = 1, WOLF_F_BONUS = 2, WOLF_F_NEVERMARK = 4, WOLF_F_SEEN = 8, WOLF_F_ATTACK = 16, WOLF_F_FIRST = 32,
    WOLF_F_AMBUSH = 64, WOLF_F_NONMARK = 128, WOLF_F_BRIGHT = 256,
    WOLF_F_DROPPED = 0x4000,                                    /* (a match) fell from a guard: gone once it is taken */
};
enum { WOLF_DOOR_OPEN, WOLF_DOOR_CLOSED, WOLF_DOOR_OPENING, WOLF_DOOR_CLOSING };
enum {                                                          /* what a thing is, taken */
    WOLF_T_NOTHING, WOLF_T_BLOCK, WOLF_T_GIBS, WOLF_T_ALPO, WOLF_T_FIRSTAID, WOLF_T_GOLD, WOLF_T_SILVER,
    WOLF_T_CLIP, WOLF_T_CLIP2, WOLF_T_MACHINE, WOLF_T_CHAIN, WOLF_T_FOOD, WOLF_T_FULL,
    WOLF_T_CROSS, WOLF_T_CHALICE, WOLF_T_BIBLE, WOLF_T_CROWN,
};
enum { WOLF_STILL, WOLF_COMPLETED, WOLF_DIED, WOLF_SECRET, WOLF_VICTORY };     /* wolf_t.play */
enum { WOLF_SINGLE, WOLF_COOP, WOLF_DEATHMATCH, WOLF_ALTDEATH };                /* wolf_t.kind */

typedef struct {
    int32_t x, y, speed, distance;      /* distance: to the tile it goes to; under 0 the door -distance-1 is to open */
    int16_t ticcount, hitpoints, angle, temp1, temp2;
    uint16_t flags;
    uint16_t next, prev;                /* in the list; WOLF_NONE: the end */
    uint8_t is, state;                  /* WOLF_IS_*; wolf_state's line, 0: none (to be taken out) */
    uint8_t dir, area, tilex, tiley;
    bool active, hidden;
    uint8_t after;                      /* the man it is after, or the one it is */
    uint8_t seen;                       /* a bit for each man who sees it ... */
    int16_t viewx[WOLF_SEATS];          /* ... where, 0 .. WOLF_WIDE; and how far ahead of him */
    int32_t ahead[WOLF_SEATS];
} wolf_ob_t;

typedef struct {
    uint8_t x, y, item, is;             /* item: WOLF_T_*; is: its line in the list of things */
    int16_t shape;                      /* its picture; -1: there is none (any more) */
    uint16_t flags;
    uint32_t back;                      /* (a match) when it comes back, W->time; 0: it does not */
    uint8_t has;                        /* (a match) a bit for each man who took his share of it */
    uint8_t pad[3];
} wolf_thing_t;

typedef struct { uint8_t x, y, vertical, lock, action, pad; int16_t ticcount; } wolf_door_t;

typedef struct {                        /* what a player does in a step; x, y: for the whole step, up to +-100 a tic */
    int16_t x, y;
    uint16_t buttons;
} wolf_in_t;

typedef struct {
    bool in;                            /* plays */
    bool noise;                         /* he was loud in this step */
    uint16_t ob;
    int16_t health, lives, ammo, keys;
    uint8_t weapon, best, chosen;
    uint8_t face;                       /* which of the three */
    uint8_t attackframe, weaponframe;
    int16_t attackcount;
    int16_t damage, bonus;              /* the red, the yellow left to see */
    int32_t score, oldscore, nextextra;
    int32_t cx, cy;
    uint16_t buttons, held;
    int32_t thrust;                     /* how fast he went in this step */
    uint16_t plux, pluy;
    int16_t anglefrac;
    uint8_t killer;                     /* who got him: a seat, or 255 not one of them ... */
    uint16_t killerOb;                  /* ... and what */
    int32_t facecount, facetimes;
    uint32_t dead;                      /* (a match) when he died, W->time + 1; 0: he lives */
    uint32_t safe;                      /* (a match) nothing hurts him until then: he has just come back */
    uint8_t area[WOLF_AREAS];           /* the rooms he can be heard in, and see into */
    uint8_t pad[3];
} wolf_man_t;

/* What happened in a step, for the sound, the motor and the lights. */
enum {
    WOLF_EV_SOUND,                      /* n: WOLF_SND_*, at x, y, for who is near */
    WOLF_EV_OWN,                        /* ... for man `who` alone (255: for all) */
    WOLF_EV_BUMP,                       /* `who` walks into a wall; n: how much of his step it takes, 1/256 tile */
    WOLF_EV_FIRE,                       /* `who` fires; n: the gun (WOLF_KNIFE ..), x: 1 it hit somebody */
    WOLF_EV_EMPTY,                      /* ... and there is nothing in it */
    WOLF_EV_HURT,                       /* n: by this much; x, y: from there; by: a seat or 255 */
    WOLF_EV_DEATH,
    WOLF_EV_GOT,                        /* n: WOLF_T_* */
    WOLF_EV_LOCKED,
    WOLF_EV_SWITCH,                     /* the lift */
    WOLF_EV_PUSH,                       /* a wall gives way, at x, y ... */
    WOLF_EV_PUSHING,                    /* ... and moves */
    WOLF_EV_SHOT,                       /* a guard fires, at x, y; n: WOLF_IS_* */
    WOLF_EV_KILL,                       /* `who` got one; n: WOLF_IS_*, by: the seat that was, or 255 */
    WOLF_EV_BORN,                       /* (a match) he is back */
    WOLF_EV_EXTRA,                      /* one more life */
};
typedef struct { uint8_t what, n, who, by; int32_t x, y; } wolf_ev_t;
#define WOLF_EVS 48

typedef struct wolf {
    /* the rules, and where it is */
    uint8_t seats, kind, skill, map, episode;
    bool demo;                          /* a recorded one: as the original's first version played it */
    bool monsters, again;               /* (a match) with guards; what was taken comes back */
    uint8_t play;                       /* WOLF_STILL ..: how the level ends */
    uint8_t won;                        /* the man who walked out, 255 nobody */
    uint8_t rnd;
    int16_t secrets, treasures, kills, secretsAll, treasuresAll, killsAll;
    uint32_t time;                      /* tics since the level began, 70 a second */
    wolf_man_t man[WOLF_SEATS];
    int16_t score[WOLF_SEATS][WOLF_SEATS];      /* who got whom how often */

    wolf_ob_t ob[WOLF_OBS];
    uint16_t first, last, freeOb, obs;
    wolf_thing_t thing[WOLF_THINGS];
    uint16_t things;
    wolf_door_t door[WOLF_DOORS];
    uint16_t doorpos[WOLF_DOORS];       /* how far it is open */
    uint8_t doors;
    uint8_t connect[WOLF_AREAS][WOLF_AREAS];
    uint16_t pwall, pwallpos, pwallx, pwally;   /* a wall being pushed: how far, 0 .. 63 of a tile */
    uint8_t pwalldir, pwalltile, pwallman;
    uint16_t bodies[8];                 /* (a match) the last of the dead */
    uint8_t body;
    uint8_t starts, start[64][2];       /* (a match) where one may come back */

    uint16_t at[WOLF_SIZE][WOLF_SIZE];          /* who or what is on a tile: 0 nobody, under 256 a wall or a door, else 256 + the object */
    uint8_t tile[WOLF_SIZE][WOLF_SIZE];         /* what a ray runs into: 0 nothing, 0x80 a door, 0x40 its frame, 64 a moving wall */
    uint16_t plane[2][WOLF_SIZE * WOLF_SIZE];   /* the level as it is in the file, y first */

    /* not part of the game: what happened in this step */
    uint16_t evs;
    wolf_ev_t ev[WOLF_EVS];
} wolf_t;
#define WOLF_GAME_BYTES offsetof(wolf_t, evs)   /* a saved game, a sum: these */

/* ------------------------------------------------------------------ the eyes */

/* One of the 320 posts of what a man sees: how tall the wall is (an eighth of a pixel, over 320 wide), its picture's
 * page in the file and which of its 64 columns. */
typedef struct { uint16_t height; uint8_t page, column; } wolf_post_t;
typedef struct { int32_t x, y; int16_t angle; } wolf_eye_t;
typedef struct {                        /* how wide he looks: wolf_lens */
    int16_t wide, centre, near;         /* near: this close to the middle a shot goes for it */
    int32_t scale, tall;
    const int16_t *ray;                 /* each post's angle off the middle, tenths of a degree */
} wolf_lens_t;
extern const wolf_lens_t wolf_lens, wolf_lens_demo;
typedef struct { uint32_t is[WOLF_SIZE][2]; } wolf_spots_t;     /* the tiles he sees, a bit each: is[x], y */

/* What is seen from there: its tiles into spots, its walls into posts (NULL: not asked for). */
void wolf_cast(const wolf_t *w, const wolf_eye_t *eye, const wolf_lens_t *lens, wolf_spots_t *spots, wolf_post_t *posts);

/* ------------------------------------------------------------------ the game */

typedef struct { uint8_t seats, kind, skill, map; bool monsters, again, demo; uint32_t rnd; } wolf_rules_t;

/* A new game: every man as he begins one. */
void wolf_new(wolf_t *w, const wolf_rules_t *r);
/* Its level begins (w->map), from the two planes of the file (64 x 64 each, y first), which are copied. False: there is
 * no place to begin in it, or more in it than fits. */
bool wolf_level(wolf_t *w, const uint16_t *walls, const uint16_t *things);
/* One step of tics (2, a demo 4): what each man does. spots: to work in. posts: what man `me` sees at its end, through
 * wolf_lens (NULL: nobody asks). */
void wolf_step(wolf_t *w, const wolf_in_t in[WOLF_SEATS], int tics, wolf_spots_t *spots, int me, wolf_post_t *posts);
/* What man `me` sees now, through wolf_lens, for a picture: as wolf_step gives it, without a step. */
void wolf_look(const wolf_t *w, int me, wolf_spots_t *spots, wolf_post_t *posts);
/* (After WOLF_DIED, one player:) a life less. False: there was none. */
bool wolf_dies(wolf_t *w);
/* (After WOLF_COMPLETED, WOLF_SECRET:) on to the next one, w->map. */
void wolf_next(wolf_t *w);
/* Points for a man outside a level (its tally): with every 40,000 of them comes a life. */
void wolf_points(wolf_t *w, int seat, int32_t points);
/* A man leaves a match. */
void wolf_out(wolf_t *w, int seat);
/* The game's sum: the same on every Recon of a match. */
uint32_t wolf_sum(const wolf_t *w);

/* ---------------------------------------------------------------- what it looks like */

/* The picture of an object's state; turns: 0 one, 1 eight, seen from all sides, 2 as 1 for figures that only face you. */
int wolf_shape(const wolf_ob_t *o, int *turns);
int wolf_state_tics(const wolf_ob_t *o);
/* Which thing of the list is this (its line, 0 .. 47), and what it is when it is taken. */
int wolf_thing_is(int line);

/* The sounds, by the number each has in the game's file (AUDIOT's). */
enum {
    WOLF_SND_HITWALL = 0, WOLF_SND_SELECTWPN = 1, WOLF_SND_SELECTITEM = 2, WOLF_SND_MOVEGUN2 = 4, WOLF_SND_MOVEGUN1 = 5,
    WOLF_SND_NOWAY = 6, WOLF_SND_NAZIHITPLAYER = 7, WOLF_SND_PLAYERDEATH = 9, WOLF_SND_DOGDEATH = 10,
    WOLF_SND_ATKGATLING = 11, WOLF_SND_GETKEY = 12, WOLF_SND_NOITEM = 13, WOLF_SND_TAKEDAMAGE = 16,
    WOLF_SND_GAMEOVER = 17, WOLF_SND_OPENDOOR = 18, WOLF_SND_CLOSEDOOR = 19, WOLF_SND_DONOTHING = 20, WOLF_SND_HALT = 21,
    WOLF_SND_DEATHSCREAM2 = 22, WOLF_SND_ATKKNIFE = 23, WOLF_SND_ATKPISTOL = 24, WOLF_SND_DEATHSCREAM3 = 25,
    WOLF_SND_ATKMACHINEGUN = 26, WOLF_SND_HITENEMY = 27, WOLF_SND_SHOOTDOOR = 28, WOLF_SND_DEATHSCREAM1 = 29,
    WOLF_SND_GETMACHINE = 30, WOLF_SND_GETAMMO = 31, WOLF_SND_SHOOT = 32, WOLF_SND_HEALTH1 = 33, WOLF_SND_HEALTH2 = 34,
    WOLF_SND_BONUS1 = 35, WOLF_SND_BONUS2 = 36, WOLF_SND_BONUS3 = 37, WOLF_SND_GETGATLING = 38, WOLF_SND_ESCPRESSED = 39,
    WOLF_SND_LEVELDONE = 40, WOLF_SND_DOGBARK = 41, WOLF_SND_ENDBONUS1 = 42, WOLF_SND_ENDBONUS2 = 43,
    WOLF_SND_BONUS1UP = 44, WOLF_SND_BONUS4 = 45, WOLF_SND_PUSHWALL = 46, WOLF_SND_NOBONUS = 47,
    WOLF_SND_PERCENT100 = 48, WOLF_SND_BOSSACTIVE = 49, WOLF_SND_MUTTI = 50, WOLF_SND_SCHUTZAD = 51, WOLF_SND_AHHHG = 52,
    WOLF_SND_DIE = 53, WOLF_SND_EVA = 54, WOLF_SND_GUTENTAG = 55, WOLF_SND_LEBEN = 56, WOLF_SND_SCHEIST = 57,
    WOLF_SND_NAZIFIRE = 58, WOLF_SND_BOSSFIRE = 59, WOLF_SND_SSFIRE = 60, WOLF_SND_SLURPIE = 61, WOLF_SND_TOTHUND = 62,
    WOLF_SND_MEINGOTT = 63, WOLF_SND_SCHABBSHA = 64, WOLF_SND_HITLERHA = 65, WOLF_SND_SPION = 66,
    WOLF_SND_NEINSOVASS = 67, WOLF_SND_DOGATTACK = 68, WOLF_SND_FLAMETHROWER = 69, WOLF_SND_MECHSTEP = 70,
    WOLF_SND_GOOBS = 71, WOLF_SND_YEAH = 72,
    WOLF_SNDS = 87,
};

/* made by tools/wolf_tables.py */
extern const int32_t wolf_tan[WOLF_FINE / 4];
extern const int32_t wolf_sin[WOLF_ANGLES + WOLF_ANGLES / 4 + 1];
extern const uint8_t wolf_pal[768];     /* the 256 colours: red, green, blue, 0 .. 63 */

#ifdef __cplusplus
}
#endif
