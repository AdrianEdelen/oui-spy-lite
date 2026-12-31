/**
 * doom_feel.h - what happens in DOOM as the Recon's motor and its two lights show it: one line of a table for
 * each event (doom_feel.c), the motor's mixer, and the health meter on the back. Plain C, no hardware and
 * nothing kept here (its state is its callers'), tested on the host (test/host/doom/doom_feel_test.cpp).
 * doom_port.c says what happened and how near or how hard, haptic.cpp runs the mixer, app_doom.cpp and
 * feedback.cpp pass the lights on to the C5.
 *
 *   how strong   0 .. 255 (doom_fx_power). Out in the level it goes by how far from the player it is, as the
 *                game works it out for its sounds: nothing from the event's reach on out, from there up the
 *                faster the nearer, all of it within DOOM_NEAR units. (The marine is 56 units high and 32
 *                wide; a big room is 1,000 across.) A hit goes by its damage, a landing by its speed, a wall
 *                pushed against by how hard. The player's own shots, bumps and finds are always whole.
 *   the motor    each event is a buzz: held, then fading out; the weakest of it and the whole of it are in the
 *                table, and its strength lies between. The strongest of those running has the motor. A wall
 *                scraped along is a brick's face under a hand, far less than the bump before it: the same rough
 *                buzz again each tic, running on as one, grain after grain without a beat to it. Under
 *                DOOM_FLOOR it would only whine, so it is off. SETTINGS > VIBRATE scales all of it, OFF is
 *                none. Over 80 % of full for 0.3 s at the longest, and over time 80 % at most: what the motor
 *                is rated for (haptic.h).
 *   the front    the light of the room the player is in (doom_room, from the picture and how light the place
 *                is: it flickers, blinks and goes dark with the lamps there), and what flies at him, in its own
 *                colour, the brighter the nearer. Over it a flash for each event, on the front light alone: his
 *                own shots fire, a barrel green, an enemy's shot in the colour of what it throws (the event's
 *                tint); one that matters more keeps the light for its time (doom_flash_gate). In a match whoever he
 *                gets flashes in that marine's colour, and his own death is lit in the colour of who did it.
 *   the back     the health, all the time a level runs: green at 100 through yellow and orange to red; a red
 *                heartbeat from 25 down, the quicker the less is left; over 100 cyan to blue; white while
 *                invulnerable; dark when dead.
 *   the title    both lights burn (as on the start screen). Its own games, which play by themselves with no menu up,
 *                are felt like any other: lights, motor and all. While a match is made, both breathe in the colour
 *                of this player's marine: who is who, before it begins.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    DOOM_FX_NONE,
    /* the player's own */
    DOOM_FX_PISTOL, DOOM_FX_SHOTGUN, DOOM_FX_SUPER, DOOM_FX_CHAINGUN, DOOM_FX_ROCKET, DOOM_FX_PLASMA,
    DOOM_FX_CHARGE, DOOM_FX_BFG, DOOM_FX_FIST, DOOM_FX_PUNCH, DOOM_FX_SAW, DOOM_FX_SAWHIT,
    /* out in the level, by distance */
    DOOM_FX_BARREL, DOOM_FX_BLAST, DOOM_FX_ENEMY, DOOM_FX_BALL, DOOM_FX_BURST, DOOM_FX_CLAW, DOOM_FX_STEPS,
    DOOM_FX_DOOR, DOOM_FX_LIFT, DOOM_FX_FLOOR, DOOM_FX_SWITCH, DOOM_FX_TELEPORT,
    /* to the player */
    DOOM_FX_HURT, DOOM_FX_LAND, DOOM_FX_BUMP, DOOM_FX_GRIND, DOOM_FX_LOCKED, DOOM_FX_EMPTY, DOOM_FX_DEATH,
    DOOM_FX_FRAG,                              /* a match: he got one of the others */
    /* found */
    DOOM_FX_ITEM, DOOM_FX_WEAPON, DOOM_FX_BLUEKEY, DOOM_FX_YELLOWKEY, DOOM_FX_REDKEY, DOOM_FX_SPHERE,
    DOOM_FX_INVULN, DOOM_FX_BERSERK, DOOM_FX_BLUR, DOOM_FX_SUIT, DOOM_FX_MAP, DOOM_FX_GOGGLES, DOOM_FX_SECRET,
    /* the level's end, its tally; a menu */
    DOOM_FX_DONE, DOOM_FX_TICK, DOOM_FX_ROW, DOOM_FX_MOVE, DOOM_FX_PICK,
    DOOM_FX_COUNT
};

const char *doom_fx_name(int fx);              /* "pistol" ...; NULL past the last */
int doom_fx_find(const char *name);            /* DOOM_FX_NONE: no such */

#define DOOM_NEAR 64

/* How strong, 0 (nothing) .. 255. how: for what is out in the level the distance in DOOM's units, for HURT the
 * damage, for LAND the speed (units a tic), for GRIND what the wall takes of the push (hundredths of a unit a
 * tic); else it says nothing. */
int doom_fx_power(int fx, int how);
/* From this far it is felt, in DOOM's units; 0: it is the player's own, always. */
int doom_fx_reach(int fx);

/* ------------------------------------------------------------- the motor */
#define DOOM_FLOOR    100       /* of 255: under this the motor does not turn */
#define DOOM_FULL     247       /* 97 %, what it may have for a moment (feedback_core.h FB_ALERT_DUTY) ... */
#define DOOM_FULL_MS  300       /* ... this long */
#define DOOM_STEADY   204       /* 80 %, what it may have for good (haptic.cpp HIGH) */
#define DOOM_KICK     191       /* from rest it starts with at least this ... */
#define DOOM_KICK_MS  8         /* ... this long */
#define DOOM_VOICES   8

/* from .. duty over hold ms, then out over fade. rough: grains of it, up to this much under that in between, and it goes
 * on as one when it comes again before it is over. */
typedef struct { uint8_t from, duty; uint16_t hold, fade; uint8_t rough; } doom_buzz_t;
bool doom_fx_buzz(int fx, int power, doom_buzz_t *b);                          /* false: none */

typedef struct {
    struct { doom_buzz_t b; uint32_t t; bool on; } v[DOOM_VOICES];
    uint32_t t;                 /* the last look ... */
    uint32_t kick;              /* ... the kick's end */
    int32_t over, heat;         /* ms over 80 %; by how much, duty x ms, going down again while it is under */
    uint8_t duty;               /* what it gave last */
} doom_mix_t;                   /* all 0 to start */

void doom_mix_add(doom_mix_t *m, const doom_buzz_t *b, uint32_t now);
bool doom_mix_on(const doom_mix_t *m);                                         /* one is running */
/* The motor's duty now, of 255; 0: at rest. level: SETTINGS > VIBRATE, 0 off .. 3 high. */
int doom_mix_duty(doom_mix_t *m, int level, uint32_t now);

/* ------------------------------------------------------------ the lights */
/* fx_core.h's shapes and patterns by its own numbers (feedback.cpp holds the two together). */
enum { DOOM_L_NONE, DOOM_L_GLINT, DOOM_L_BLINK, DOOM_L_SWEEP, DOOM_L_SWELL, DOOM_L_ALT };
enum { DOOM_G_OFF, DOOM_G_SOLID, DOOM_G_BREATHE, DOOM_G_PULSE, DOOM_G_HEART, DOOM_G_BLEND, DOOM_G_FLAME };

typedef struct { uint8_t r, g, b; } doom_rgb_t;
typedef struct { uint8_t shape, count; bool both; doom_rgb_t a, b; uint16_t ms; } doom_flash_t;    /* both: the back too */
typedef struct { uint8_t pat, phase; doom_rgb_t a, b; uint16_t ms; } doom_glow_t;

/* false: none. tint: what it is in (a fireball's own colour); black: the table's. */
bool doom_fx_flash(int fx, int power, doom_rgb_t tint, doom_flash_t *f);

typedef struct { uint8_t rank; uint32_t last, until; } doom_gate_t;            /* all 0 to start */
bool doom_flash_gate(doom_gate_t *g, int fx, uint32_t now);                    /* it gets the light */

/* A colour as a lamp has it: of sum (red, green and blue of what was looked at, added up), the hue at full, the
 * stronger for being taken out of its grey. */
doom_rgb_t doom_lamp(const uint32_t sum[3]);
/* What the room's light is like. hue: doom_lamp's of the view; light: the place's own, 0 .. 255 (DOOM's sectors). */
doom_rgb_t doom_room(doom_rgb_t hue, int light);
/* ... with something that flies near, in its colour: near 0 .. 255, on top of him. */
doom_rgb_t doom_room_shot(doom_rgb_t room, doom_rgb_t shot, int near);
/* ... and under a flash, t ms into it: it gives way, so that the flash is in its own colour, and comes back. */
doom_rgb_t doom_room_under(doom_rgb_t room, uint32_t t, uint32_t ms);

/* The marines of a match, 0 .. 3, as a lamp has them: green, indigo, brown, red. */
doom_rgb_t doom_marine(int seat);

/* What a level shows all the time: front [0], back [1]. */
typedef struct {
    bool burn;                  /* the title, the menus over it and over its demos */
    bool dead;
    int health;
    int invuln;                 /* tics left of it, 0 none */
    doom_rgb_t room;            /* the front, as above */
    doom_rgb_t marine;          /* while it burns and a match is made: this player's; black: none yet */
} doom_vitals_t;
void doom_vitals_glow(const doom_vitals_t *l, doom_glow_t g[2]);

#ifdef __cplusplus
}
#endif
