/**
 * doom_ctl.h - how the Recon is held, its two buttons and a finger on its glass, as DOOM's controls
 * (app_doom.cpp). Plain C, no hardware, tested on the host (test/host/doom/doom_ctl_test.cpp).
 *
 * THE TILT. Left or right: turn (with USR1 held: step sideways). Forward (the top edge away, down): walk
 * ahead; back: walk back. The further the faster, up to a run, one curve without a step; nothing within a few
 * degrees of the middle. The middle is how the Recon was held as play started, close to the position picked
 * on the start screen, standing on its bottom edge or lying on its back, and again each time play goes on
 * after DOOM's menu (doom_tilt_centre).
 *   up       which way is up, seen from the Recon: the motion sensor's turn rate carries it along at once,
 *            its accelerometer keeps it true (doom_up_step, every 10 ms on the shell's touch task). The
 *            accelerometer alone was either late (smoothed) or shook with the hand.
 *   turning  is how far the screen's left-right edge is off level, whichever way the screen leans: the same
 *            in both positions, and at no angle does it jump from one side to the other.
 *   walking  is how far the top edge has gone over, measured round the screen's left-right edge. Held on its
 *            side that edge points up and says nothing, and half a turn from the middle ahead and back meet:
 *            walking goes out smoothly toward both, so it never jumps either.
 *   the sensor sits the same way on every Recon: its -X is the screen's up, the screen not flipped, and its Z
 *            points out of the back (seen in play on a Recon, 2026-12-12).
 *
 * THE BUTTONS AND THE GLASS. USR1 is the upper button, USR2 the lower, whichever way up the screen is. What
 * each does depends on where the game is (DOOM_AT_*, the game's word once a tic):
 *
 *                 in play                      in DOOM's menus          a question     the title           dead, the tally
 *   USR1          open, on the press;          up                       yes            opens the menu      goes on
 *                 held: tilt steps sideways
 *   ... held 2 s  the main menu                back one: the menu       no             out of DOOM         the main menu
 *                                              before it; from the
 *                                              first one the game, with
 *                                              none on out of DOOM
 *   ... held 4 s  out of DOOM, the game saved: from anywhere (doom_pad_t.leave)
 *   USR2          fires, on the press, for as  down                     no             opens the menu;     goes on
 *                 long as it is held                                                   twice: leaves
 *   ... held 2 s  asks whether to leave (the                                           asks whether to     asks whether to
 *                 game: not in a fight)                                                leave               leave
 *   held 0.5 s    (as above)                   picks, each button
 *   a touch                                    the line under it,       the answer     opens the menu      goes on
 *                                              held 0.5 s: picks        under it
 *   ... held still 2 s, 4 s: as USR1
 *   ... on the Recon's bar, from DOOM_BAR_Y down: what it says there (doom_pad_t.news), wherever the game is
 *   a swipe       left, right: the weapon      right: back one
 *                 before, the next one
 *                 up: the map. Down: the menu                                                              down: the menu
 *   a tap on the  brings its keys (DOOM_AT_KEYS): from DOOM_KEYS_Y down a finger works those, over them it
 *   level map     swipes as ever, or moves the map where that does not follow the player; a tap there sends
 *                 them away
 *
 * A button moves the menu's highlight as it is let go, so a hold picks what was highlighted all along; USR1,
 * which goes out when it is held on, picks as it is let go after its half second. In play nothing waits: a
 * press fires or opens the moment it is seen. Whatever is down as the game comes to another place (a pick that
 * starts a level, a swipe that opens the menu) does nothing more until it is let go: a hold that ends in a
 * menu fires no shot. Only the way out goes on counting, from where the hold began; in play from where the tilt
 * last stepped sideways for real (DOOM_STEP_HARD) or USR2 last shot: who dodges with USR1 held is not thrown into
 * a menu, and who keeps it held after that gets there as well. However the Recon is held, USR1 leads out.
 *
 * How it gets here: the shell's button timer (every 5 ms) and its touch task (every 10 ms) each write what
 * changed, with its time, into a short log (doom_in_look, doom_in_finger); the game's task reads both once a
 * tic (doom_hands_read), so a slow picture loses no press and turns none into a hold. A full log takes the
 * next change later, as it is by then: nothing sticks.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------- the tilt */
/* What the tilt feels like, in numbers (`doom tilt` sets each of them while it is played). */
typedef struct {
    float dead;                         /* degrees: nothing happens within this of the middle */
    float turn, walk;                   /* this far from the middle it turns as fast as it does, runs */
    float turnCurve, walkCurve;         /* 1: in proportion; more: finer by the middle, quicker by the end */
    float turnTop, walkTop;             /* % of DOOM's own quick turn (246 degrees a second), of its run */
} doom_nums_t;
#define DOOM_NUMS { 2.5f, 24, 18, 1.7f, 1.4f, 100, 100 }

/* ... as DOOM's MOUSE SENSITIVITY would have it, 0 .. 9: at 5 as it is, over that less tilt is enough. */
void doom_tilt_sense(doom_nums_t *k, int sense);

#define DOOM_NEAR_DEG       60.0f       /* held this close to the position picked, as it is held is the middle;
                                         * further off (picked while reading, then laid down): the position's own */
#define DOOM_NEAR_ROLL_DEG  30.0f       /* ... and its left-right edge this close to level */

enum { DOOM_ON_BOTTOM, DOOM_ON_BACK };  /* the two starting positions: upright, the screen to the player; flat, the screen up */

/* up after dt seconds: a the accelerometer (g; at rest 1 g, up), w the turn rate (deg/s), the sensor's own
 * three axes. Start it as {0, 0, 0}. */
void doom_up_step(float up[3], const float a[3], const float w[3], float dt);

typedef struct {
    bool flipped;                       /* shell_flipped(): the screen the other way up */
    uint8_t pos;                        /* DOOM_ON_BOTTOM, DOOM_ON_BACK */
    float roll0, pitch0;                /* the middle, degrees */
} doom_tilt_t;

/* As it is held now is the middle (or the position's own: DOOM_NEAR_DEG). */
void doom_tilt_centre(doom_tilt_t *t, const float up[3]);
/* turn -256 (left) .. 256 (right), walk -256 (back) .. 256 (ahead), more where a top speed is over 100 %.
 * deg (may be NULL): the two angles from the middle. */
void doom_tilt_read(const doom_tilt_t *t, const doom_nums_t *k, const float up[3], int16_t *turn, int16_t *walk, float deg[2]);

/* ---------------------------------------------------- the buttons and the glass */
#define DOOM_BOUNCE_MS  20
#define DOOM_HOLD_MS    500             /* a hold: what is highlighted is picked */
#define DOOM_AGAIN_MS   200             /* ... and held on, on a slider, it steps this often */
#define DOOM_TWICE_MS   320             /* the shell's double (button_core.h) */
#define DOOM_OUT_MS     2000            /* USR1 or a finger held this long: back one, from the game to DOOM's main menu (doom_pad_t.home) ... */
#define DOOM_EXIT_MS    4000            /* ... and this long: out of DOOM */
#define DOOM_STEP_HARD  64              /* ... USR1 in play counted from its last step this fast (the tilt's 0 .. 256: a quarter of
                                         * it, 12 degrees off level). A hand that is not quite level is no step */
#define DOOM_QUIT_MS    2000            /* USR2 held this long in the game: whether to leave it (doom_pad_t.held) */
#define DOOM_SIDE_MS    200             /* USR1 held this long: the tilt steps sideways */
#define DOOM_SIDE_PX    26              /* a swipe to a side, 3.4 mm, as soon as the finger is this far ... */
#define DOOM_FLICK_PX   13              /* ... or this far as it lifts */
#define DOOM_TALL_PX    44              /* a swipe up or down */
#define DOOM_BACK_PX    60              /* a menu's swipe back: a longer one, the finger may be finding a line */
#define DOOM_REST_PX    10              /* a finger that moves no further than this holds still */
#define DOOM_MID_X      160             /* the middle of the screen, left to right (DOOM_W / 2) */
#define DOOM_REST_MS    120             /* ... this long, where a held finger steps sideways (doom_hands_t.sides) */
#define DOOM_BACK_MS    250             /* a page of cells side by side: a swipe back is a quick one, a slow one finds a cell */
#define DOOM_BAR_Y      147             /* the Recon's own bar: from this row to the foot of the screen; the game is above it */
#define DOOM_BAR_NEAR   124             /* ... something is said there: a touch from this row on is on it, but in a menu and on the map's keys */
#define DOOM_KEYS_Y     83              /* the level map's keys: from this row to the bar */
#define DOOM_LOG        16

/* Where the game is. */
enum {
    DOOM_AT_NOWHERE,                    /* nothing to do: one picture melts into the next */
    DOOM_AT_TITLE,                      /* the title and its demos */
    DOOM_AT_MENU,                       /* DOOM's menus */
    DOOM_AT_SLIDER,                     /* ... on a line with a slider */
    DOOM_AT_ASK,                        /* DOOM asks: yes or no */
    DOOM_AT_PLAY,
    DOOM_AT_DEAD,
    DOOM_AT_BETWEEN,                    /* the tally, the map between levels, the story */
    DOOM_AT_KEYS,                       /* in play, the level map with its keys on the glass (line 1: a finger moves the map) */
    DOOM_AT_GRID,                       /* a menu with its cells side by side */
};

/* What the player asks for, once a tic (35 a second). The counts are since the last tic. */
typedef struct {
    int16_t turn, walk, side;           /* -256 .. 256: left / right, back / ahead, steps to the left / right */
    bool fire;                          /* USR2 is down, or was */
    bool strafe;                        /* USR1 is held: the tilt's turn is a side step (doom_pad_tilt) */
    bool useTap;                        /* USR1 released before it became a side step */
    uint8_t use;                        /* USR1 went down */
    int8_t weapon;                      /* + the next one, - the one before */
    uint8_t map, menu;                  /* swipes up; swipes down */
    uint16_t held;                      /* the game, its title: USR2 has been down this long, ms */
    int8_t step;                        /* in a menu: the highlight, - up, + down */
    uint8_t pick, again;                /* ... held; a slider held on. A question: a finger lifted at x, y */
    uint8_t back;                       /* ... out of it, one level */
    uint8_t home;                       /* held 2 s: back one, from the game to its main menu */
    bool going;                         /* ... and still held: at 4 s it leaves */
    uint8_t news;                       /* a tap on the Recon's bar */
    uint8_t yes, no;                    /* a question: the buttons' answers */
    int16_t x, y;                       /* ... a finger is, or was, here; -1: none */
    uint8_t tap;                        /* in play: a short touch that was no swipe, lifted at x, y */
    bool key;                           /* the map's keys: the finger at x, y came down on them, not on the map */
    int8_t rest;                        /* doom_hands_t.sides, in play: a finger held still on the left half (-1), the right (+1) */
    bool low;                           /* ... USR1 held past a tap: crouched while it is (no side step, never the way out) */
    uint8_t any;                        /* title, dead, between: a press or a touch */
    bool leave;                         /* held 4 s; title: USR2 twice */
} doom_pad_t;

typedef struct { uint32_t t; int16_t x, y; } doom_mark_t;      /* a finger at x, y, or lifted (-1); the buttons: y bit 0 USR1, bit 1 USR2 */
typedef struct { doom_mark_t m[DOOM_LOG]; volatile uint8_t put, got; } doom_log_t;     /* one task writes, one reads */

typedef struct doom_inputs {
    doom_log_t press, finger;
    /* since doom_in_fresh: where the logs stood, what was down */
    volatile uint8_t round, pressAt, fingerAt, was;
    /* the writers' own */
    struct { bool down; uint32_t t; } b[2];
    uint8_t told;
    bool on, landed, wait;
    int16_t x, y;
} doom_inputs_t;

/* The buttons and the glass are the game's from now on, after the shell's: what is down already is not for the
 * game, until it is let go. While neither writer below runs. */
void doom_in_fresh(doom_inputs_t *in, bool top, bool bot, bool finger, uint32_t now);
/* A look at both buttons, at now (ms, any start, wrapping). */
void doom_in_look(doom_inputs_t *in, bool top, bool bot, uint32_t now);
/* A look at the glass: one finger on it, at x, y. sure: false for a touch's first report, whose place may still
 * be the last touch's. */
void doom_in_finger(doom_inputs_t *in, bool down, bool sure, int x, int y, uint32_t now);

typedef struct {
    bool begun;
    uint8_t round, place;
    struct { bool down, spent, held, goes; uint32_t t, next; } b[2];
    struct { bool on, spent, key, pans, went, bar; int16_t x0, y0, rx, ry, x, y; uint32_t t0, t; } f;     /* where it landed, where it rests, where it is */
    struct { bool may; uint8_t stage; uint32_t t; } out[2];     /* USR1, the finger: on their way out, since t */
    bool once, second;                  /* title: USR2 once, this is the second */
    uint32_t onceT;
    int line;
    bool sides;                         /* the game's own (Quake 2): in play a finger held still is a side step (doom_pad_t.rest) and
                                         * USR1 held a crouch (doom_pad_t.low); neither is the way out there (a swipe down is) */
} doom_hands_t;                         /* all 0 to start */

/* What was done since the last call, for a game at `place` (DOOM_AT_*). line: any number for what is highlighted
 * in a menu (a finger's hold counts from when it came to its line, and while it lies still); turn: the tilt's, now;
 * news: the Recon's bar says something. */
void doom_hands_read(doom_hands_t *h, doom_inputs_t *in, int place, int line, int turn, bool news, uint32_t now, doom_pad_t *p);
/* ... and the tilt (doom_tilt_read) into the same. */
void doom_pad_tilt(doom_pad_t *p, int16_t turn, int16_t walk);

#ifdef __cplusplus
}
#endif
