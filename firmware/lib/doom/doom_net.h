/**
 * doom_net.h - DOOM between 2 to 4 Recons: what they say to each other, and when each may run its next tic. Plain C,
 * no engine, no radio, no clock of its own: doom_port.c gives it the time, the packets that came and the player's
 * moves, and takes from it the packets to send and everyone's moves for the next tic. Tested on the host, by itself
 * (test/host/doom/doom_net_test.cpp) and with whole games (doom_match_test.cpp).
 *
 * In step. Every Recon runs the whole game. A tic is run only when every player's move for it is there, so it is the
 * same one on all of them; only the moves go over the air, 5 bytes a tic.
 *   the delay    a move is made a few tics before it is due (doom_net_t.delay, 1 .. DOOM_NET_SLOW), each Recon its
 *                own number: the others say how long its moves took to get to them, at the worst.
 *   loss         a packet holds all of a player's moves that not everyone has said to have, so one that gets through
 *                makes good for all that did not. Nothing is ever asked for again.
 *   passing on   what one Recon cannot hear from another, a third one that has it sends along.
 *   the clock    the lowest seat's. The others follow it, a millisecond a tic at most; the way there and back is
 *                measured, so nobody's moves are due sooner than another's.
 *   staying away a tic whose moves are not there stands still, the clock with it after DOOM_NET_LAG tics. Then it goes
 *                on, quickly up to where the clock is. Who waits for whom: doom_net_waits.
 *
 * Out of it. Who leaves says with which tic (doom_net_bye). Each says whom he hears, and passes that on of those the
 * others do not hear, so all know the way to all; a way counts only where both ends hear each other. To whom there was
 * none for DOOM_NET_GONE ms is taken out by the others, all at the same tic: the lowest of them asks, from then on none
 * takes a move of his any more and each says how far it has them; the furthest is the tic, and who lacks some gets them
 * from who has them. Several who are away go together, when everyone who is there has given up each of them: until then
 * one of them may play on with somebody here, further than is known. Two who lose each other wait longer
 * (DOOM_NET_ALONE): no third one is held up. So does one who hears nobody at all, for it is he who is away: the others
 * put him out, not he them, and as he hears the first of them again, the rest have a moment to be heard too. Where a
 * match fell apart and its parts hear each other again, the larger one is the match, or the one with the lowest seat;
 * who is not in it hears so (DOOM_NET_LOST) and says so.
 *
 * In step for sure. Every 32 tics each says a sum over its game. Whoever hears one that differs from his, with the same
 * players in, says so, and the clock's owner has the level begun again, on all of them at the same tic, with its score.
 *
 * A packet that says something to all who are to run tic T is safe to say it with a move for T: nobody can run T
 * without that move. That is how "begin again at T" reaches everyone in time.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DOOM_NET_VERSION 4              /* to go up with any change here, in the port or the engine that can alter a tic */
#define DOOM_NET_PACKET 0xD2            /* a packet's first byte */
#define DOOM_MEET_PACKET 0xD1           /* ... of one of those that bring a match together (doom_meet.h) */
#define DOOM_SEATS      4
#define DOOM_NET_MOST   200             /* a packet, bytes at most (ESP-NOW takes 250, what seals one 20 of them) */
#define DOOM_NET_RING   64              /* moves kept, of each player */
#define DOOM_NET_TIC    1000            /* the clock's unit: a thousandth of a tic; 35 of them a millisecond */
#define DOOM_NET_LAG    8               /* tics the clock goes on when one cannot be run */
#ifndef DOOM_NET_SLACK
#define DOOM_NET_SLACK  6               /* eighths of a tic a move may come late at its worst: nobody sees that */
#endif
#define DOOM_NET_SLOW   12              /* tics a move is made ahead at most */
#define DOOM_NET_GONE   3000            /* ms without a way to him: out, where others play on */
#define DOOM_NET_ALONE  10000           /* ... where there are only the two */
#define DOOM_NET_LOAD   15000           /* ms everyone has to load the first level */

/* A player's move for a tic: ticcmd_t without what a match has no use for. */
typedef struct { int8_t ahead, side; int16_t turn; uint8_t buttons; } doom_move_t;

/* What is played. */
enum { DOOM_COOP, DOOM_DEATHMATCH, DOOM_ALTDEATH };           /* ALTDEATH: what was taken comes back */
typedef struct { uint8_t kind, episode, map, skill, monsters, minutes; } doom_rules_t;

enum { DOOM_NET_NONE, DOOM_NET_IN, DOOM_NET_ASKED, DOOM_NET_OUT };    /* a seat: nobody's; plays; is being taken out; is out */
enum { DOOM_NET_OFF, DOOM_NET_PLAYS, DOOM_NET_LEFT, DOOM_NET_LOST };  /* this Recon: LEFT by itself; LOST: the others went on without it */

typedef struct {
    uint8_t is;                         /* DOOM_NET_NONE .. */
    int32_t out;                        /* ... OUT: the first tic without him */
    bool gone;                          /* ... which was run */
    int32_t got;                        /* the first tic his move is not here for */
    doom_move_t mv[DOOM_NET_RING];
    uint32_t heard, linked;             /* ms: from him; there was a way to him and back */
    bool spoke;                         /* ... in this match, ever */
    /* what he said last */
    int32_t run, has[DOOM_SEATS];
    uint8_t says[DOOM_SEATS];           /* each seat as he sees it */
    uint8_t hears;                      /* a bit for each he has heard in the last second */
    uint32_t saidAt;                    /* ... ms: by himself, or through others */
    uint32_t over;                      /* since when he has this one out; 0 not */
    uint32_t outAt;                     /* since when he is known to be out; 0 not */
    uint8_t delay;
    uint8_t needs;                      /* my moves' way to him at its worst lately, eighths of a tic */
    uint16_t stamp;                     /* his time, to be sent back; came at ... */
    uint32_t stampAt;
    bool stamped;
    /* his moves' way to me */
    uint8_t worst[4];                   /* ... in each of the last four half seconds */
    uint8_t checkNo;                    /* his last sum, the tic's number / 32 */
    uint32_t check;
    bool checked;                       /* ... still to be looked at */
} doom_seat_t;

typedef struct doom_net {
    uint8_t state;                      /* DOOM_NET_OFF .. */
    uint8_t me, seats;
    uint16_t match;                     /* this match's number: nobody else's packets */
    uint32_t ms, began, linksAt;
    uint8_t with;                       /* a bit for each to whom there is a way just now */
    int64_t clock;                      /* thousandths of a tic (a day has more than 31 bits of them) */
    bool held;                          /* ... it stands: DOOM_NET_LAG */
    int32_t run;                        /* the next tic to run */
    uint8_t going;                      /* ... a bit for each who goes with it, as it was given to the game */
    int32_t loaded;                     /* ... as the last level was loaded */
    uint8_t delay;
    doom_seat_t seat[DOOM_SEATS];       /* (seat[me].got: the first tic this player's move is not made for) */

    /* the clock's owner, as the others follow it */
    uint8_t owner;
    int32_t ahead;                      /* how far its clock is ahead: still to be made good */
    uint32_t best;                      /* the best look at it in this half second, against the time here */
    bool seen;
    uint32_t lookFrom;
    uint16_t way[2];                    /* there and back, ms, at its shortest: lately, and before that */
    uint32_t wayFrom;
    uint8_t echo;                       /* (the owner) whose time goes back next */

    uint32_t sent;                      /* ms */
    int32_t size;                       /* bytes of the last packets, sixteenths */
    int32_t told;                       /* moves made up to the last packet */
    uint32_t slowAt, quickAt;           /* the delay's last step up; since when it could be shorter */
    uint32_t bucketAt;
    uint32_t deaf;                      /* the moves' ways are not counted until then */

    uint32_t check[8];                  /* this game's own last sums, and after which tic */
    int32_t checkTic[8];
    uint8_t checks;
    int16_t score[DOOM_SEATS][DOOM_SEATS];
    uint8_t level;                      /* the one it is on, in the game's own number */

    uint8_t againNo;                    /* the level begins again: which time, 0 never */
    bool againDue;
    bool differs;                       /* another's sum was not this one's: said to all until it does */
    int32_t againTic;
    uint8_t againLevel;
    int16_t againScore[DOOM_SEATS][DOOM_SEATS];

    uint32_t stuck;                     /* since when the next tic is due and cannot be run; 0 not */
    uint32_t byeAt;

    /* for the console and the tests */
    uint32_t in, sentN, sentBytes, passed, stalls, stallMost, stallSum, drifts, lates;
} doom_net_t;

/* A match begins: seats players, this one is `me`; match: its number, the same on all; delay: to start with. */
void doom_net_begin(doom_net_t *n, uint16_t match, int me, int seats, int delay, uint32_t now);

/* A packet came. Anything else than one of this match is left alone. */
void doom_net_in(doom_net_t *n, const uint8_t *p, int len, uint32_t now);
/* Time goes by: call it often, every few ms. */
void doom_net_tick(doom_net_t *n, uint32_t now);
/* The player's moves that are to be made now (each time as the last one was: true until all are). */
bool doom_net_makes(const doom_net_t *n);
void doom_net_make(doom_net_t *n, const doom_move_t *mv);
/* A packet to send now, into to (DOOM_NET_MOST); 0: none yet. */
int doom_net_out(doom_net_t *n, uint8_t *to, uint32_t now);

/* The next tic, if it can be run now: everyone's move for it. goes: a bit for each seat that is out from this tic on;
 * plays: for each that plays it. again: a level is to begin anew first, this one, with againScore. */
typedef struct { doom_move_t mv[DOOM_SEATS]; uint8_t plays, goes, level; bool again; } doom_turn_t;
bool doom_net_next(doom_net_t *n, doom_turn_t *t);
/* ... it was run. */
void doom_net_ran(doom_net_t *n, uint32_t now);
/* Whether the game's sum is due now that it was, and here it is, with the level it is on and the score as it stands. */
bool doom_net_sums(const doom_net_t *n);
void doom_net_sum(doom_net_t *n, uint32_t sum, int level, const int16_t score[DOOM_SEATS][DOOM_SEATS]);
/* A level was loaded (all do so at the same tic): the clock begins again with it, ms from now. */
void doom_net_hold(doom_net_t *n, uint32_t ms, uint32_t now);

/* The seat the game waits for, and how long already; -1: it runs. */
int doom_net_waits(const doom_net_t *n, uint32_t *ms, uint32_t now);
/* This player leaves. The others need his last moves and to know it: go on with tick and out until doom_net_over. (So,
 * too, where he did not choose to: DOOM_NET_LOST.) */
void doom_net_bye(doom_net_t *n, uint32_t now);
bool doom_net_over(const doom_net_t *n, uint32_t now);
/* How many play on. */
int doom_net_players(const doom_net_t *n);

#ifdef __cplusplus
}
#endif
