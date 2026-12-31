/**
 * doom_meet.h - how Recons find each other for a match (doom_net.h) and all begin it at once. Plain C like that one: no
 * engine, no radio, no clock of its own. doom_port.c has it while DEATHMATCH's or CO-OP's page is up. Tested on the host
 * (test/host/doom/doom_meet_test.cpp).
 *
 * Whoever has the page up says so four times a second. The first one there holds the match: what is played is his to
 * say, and he starts it. Who comes later hears him and is in, DOOM_SEATS of them in all; the order is their colour. Two
 * who opened it at the same time, or out of earshot of each other: the one with the lower number holds it. He goes: the
 * next in his list takes over, with what was going to be played.
 *
 * In are only those who can play the same game: the same page, the same game file, the same rules (DOOM_NET_VERSION).
 * Who is there but does not fit is told of, and why (doom_meet_t.odd).
 *
 * START: the holder says it, with the list and the match's number, until all of them play (doom_meet_done: the engine
 * hears their moves). Who is on that list and hears it begins, once.
 */
#pragma once

#include "doom_net.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DOOM_NAME       12              /* what a Recon is called, with its end */
#define DOOM_MEET_LOOK  700             /* ms of listening, before one who hears nobody holds it himself */
#define DOOM_MEET_LOST  4000            /* ms without a word from him: not there any more */
#define DOOM_MEET_CALLS 12000           /* ms the holder goes on saying START at most */

typedef struct { uint32_t id; uint16_t run; } doom_who_t;     /* a Recon, and which time it has the page up */

enum { DOOM_MEET_OFF, DOOM_MEET_LOOKS, DOOM_MEET_HOLDS, DOOM_MEET_WITH, DOOM_MEET_BYE };
enum {
    DOOM_ODD_NONE,
    DOOM_ODD_FULL,                      /* four are in, this one is not */
    DOOM_ODD_PAGE,                      /* he has the other page up */
    DOOM_ODD_FILE,                      /* he has another game file */
    DOOM_ODD_BUILD,                     /* ... another version of this */
    DOOM_ODD_PLAYS,                     /* a match is on already */
};

typedef struct doom_meet {
    uint8_t is;                         /* DOOM_MEET_* */
    uint8_t kind;                       /* the page: DOOM_COOP or DOOM_DEATHMATCH */
    uint32_t wad;                       /* the game file's sum */
    doom_who_t me;
    char name[DOOM_NAME];
    doom_rules_t rules;                 /* what will be played: the holder's */
    uint8_t n, seat;                    /* who is in, the holder first: the seats, and so the colours; this one's */
    doom_who_t who[DOOM_SEATS];
    char names[DOOM_SEATS][DOOM_NAME];
    uint8_t odd;                        /* DOOM_ODD_*, as long as it is so; and who ("": not known) */
    char oddName[DOOM_NAME];

    uint32_t ms, until;                 /* LOOKS: how long still */
    uint32_t without;                   /* WITH: since when the holder's list has been without this one; 0: it is on it */
    doom_who_t host;                    /* ... him */
    struct { doom_who_t who, with; uint32_t at; uint8_t is; char name[DOOM_NAME]; } seen[8];      /* who fits, and what he is; OFF: nobody */
    uint32_t oddAt, saidAt;
    uint8_t byes;
    /* START */
    bool calls;                         /* the holder says it */
    bool begins;                        /* it is this one's to begin (doom_meet_begins) */
    uint16_t match;
    uint32_t callsAt;
} doom_meet_t;

/* The page comes up. me.run: another number each time; rules: what is played if this one comes to hold it. */
void doom_meet_open(doom_meet_t *m, int kind, uint32_t wad, doom_who_t me, const char *name, const doom_rules_t *rules, uint32_t now);
/* It is left, and the others are told: go on with tick and out until it is DOOM_MEET_OFF. (Again is nothing more.) */
void doom_meet_close(doom_meet_t *m);

/* A packet came; all of them may be given to it. */
void doom_meet_in(doom_meet_t *m, const uint8_t *p, int len, uint32_t now);
/* Call these often. A packet to send now, into to (DOOM_NET_MOST); 0: none. */
void doom_meet_tick(doom_meet_t *m, uint32_t now);
int doom_meet_out(doom_meet_t *m, uint8_t *to, uint32_t now);

/* The holder: what is played now. False: it is not his to say. */
bool doom_meet_set(doom_meet_t *m, const doom_rules_t *rules);
/* ... START. match: a number nobody had lately. False: not his to say, or he is alone. */
bool doom_meet_start(doom_meet_t *m, uint16_t match, uint32_t now);
/* The match begins now: true, once. Its number is m->match, this one's seat m->seat, how many m->n, what m->rules. */
bool doom_meet_begins(doom_meet_t *m);
/* All of them play, or nothing came of it: no more of START. */
void doom_meet_done(doom_meet_t *m);

#ifdef __cplusplus
}
#endif
