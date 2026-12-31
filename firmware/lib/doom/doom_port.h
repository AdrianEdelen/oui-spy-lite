/**
 * doom_port.h - DOOM (PureDOOM.h, as its author ships it) run on a task of its own for the Recon's DOOM
 * module (lib/recon_shell/src/app_doom.cpp). This file is all the two know of each other: what the game
 * needs of the board (doom_host_t), what it is fed (doom_pad_t, doom_ctl.h), what it draws (DOOM_W x DOOM_H),
 * what it sounds like (doom_snd.h), and what happens in it, for the motor and the lights (doom_feel.h).
 *
 *   doom_wad_check   is this a game file DOOM can run, all of it there? Plain words if not.
 *   doom_port_run    one game, from start to finish: it loads, plays, saves on the way out, gives back
 *                    everything it took, returns. It draws and waits through the host's calls only, all of
 *                    them on the caller's task.
 *
 * The engine keeps its state in its own statics, so one game runs at a time, and each run has to start
 * from fresh ones: on the board app_doom.cpp maps them in for the run (doom_window.h), the host tests load
 * a fresh copy of the library for each.
 *
 * The picture. DOOM draws 320 x 200; the Recon's screen has 320 x 147 over its own bar, which stays on as in
 * every module (what the Recon finds rolls by there):
 *   in play          the view is 115 rows of its own (nothing squeezed: less floor and ceiling at its edges),
 *                    the weapon kept whole on the status bar, and that bar under it, every row of it, so its
 *                    numbers read as DOOM drew them. SCREEN SIZE at its largest: the view over all 147 rows,
 *                    the health, armour and ammo numbers over it.
 *   whole pictures   the title, the help, the tally and the map between levels: the 200 rows squeezed into
 *                    147, each row of the screen the mean of the rows it covers.
 *   the story        its letters at DOOM's size, rolled up a line at a time as it is typed.
 *   menus            their letters and pictures at DOOM's size (the main menu's logo at two thirds), laid out
 *                    anew, the picture behind them darker.
 *
 * It starts as DOOM does, with its title, the main menu up on it: NEW GAME, LOAD GAME and the rest. The game as it
 * was left is LOAD GAME's first line, over DOOM's own six.
 *
 * The menus are DOOM's, all of them, worked with the Recon's two buttons or a finger (doom_ctl.h): its
 * questions, which ask for a y or an n, say which button gives which, OPTIONS is as DOOM had it (its MOUSE
 * SENSITIVITY the tilt's) with LIGHT, how light the picture is, and a page of DOOM's cheat codes, SAVE GAME names a
 * game by its level. A
 * slider is set by dragging along it, or by holding USR2, which turns it up step by step and from its end back to
 * its start. The level map's keys (zoom, follow, grid, marks) come up at a tap on it. USR2 held for two seconds
 * in the game asks whether to leave it (DOOM's own question, F10 on a PC), but not in a fight. USR1 or a
 * finger held for two seconds goes back one: from the game to DOOM's main menu, from a menu to the one before it, from
 * the main menu to the game or, with none on, out of DOOM; for four out of DOOM from anywhere, the game saved.
 * An empty weapon stays in the hand: only a swipe takes another (DOOM drops to the fist).
 *
 * Between two to four Recons: NEW GAME has DEATHMATCH and CO-OP under the episodes. Their page finds the others that
 * have it up, says what will be played, and START begins it on all of them.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "doom_ctl.h"
#include "doom_feel.h"
#include "doom_snd.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DOOM_W 320
#define DOOM_H 147

enum { DOOM_GO, DOOM_HOLD, DOOM_LEAVE };                    /* what the host wants now */
enum { DOOM_LEFT, DOOM_QUIT, DOOM_FAILED, DOOM_THERE };     /* how a run ended (THERE: for what `news` asked about) */
enum {                                                      /* where the game is (doom_host_t.state) */
    DOOM_ST_LOADING,    /* its own first picture is up */
    DOOM_ST_TITLE,      /* the title and the demos */
    DOOM_ST_MENU,
    DOOM_ST_PLAY,
    DOOM_ST_BETWEEN,    /* between levels, the story */
};

enum {                                                      /* the radio for a match (doom_host_t.air) */
    DOOM_AIR_OFF,
    DOOM_AIR_WAITS,     /* it is coming on */
    DOOM_AIR_ON,
    DOOM_AIR_NOKEY,     /* no fleet key on this Recon: nothing goes out in the clear */
    DOOM_AIR_BUSY,      /* it is in use for something else */
};

enum {                                                      /* where a picture's time goes (doom_host_t.spent) */
    DOOM_T_TICS,        /* the game's tics */
    DOOM_T_VIEW,        /* the level drawn, or the page */
    DOOM_T_MENU,        /* a menu drawn, to go over it */
    DOOM_T_WAIT,        /* the one before is still on its way to the glass */
    DOOM_T_ROWS,        /* its rows in the panel's colours */
    DOOM_TS,
};

typedef struct doom_host {
    void *ctx;

    /* Memory for the engine's big blocks (the board: PSRAM). Each one is given back. */
    void *(*mem)(void *ctx, size_t n);
    void (*mem_free)(void *ctx, void *p);
    size_t zone;                        /* bytes for DOOM's own heap: levels, pictures; more is smoother */

    /* The game file: n bytes of it from off, all or false. game and wad_id: doom_wad_check's. */
    uint32_t wad_size;
    uint32_t wad_id;                    /* which file, so a saved game goes with its own */
    uint8_t game;                       /* 1 shareware, 2 DOOM, 3 Ultimate, 4 DOOM II */
    bool (*wad_read)(void *ctx, uint32_t off, void *to, uint32_t n);

    /* Saved games, small files in the game's own folder. NULL: not there, no room. close: false if not all
     * of it is safe on the card (a file being written keeps its old contents until then). */
    void *(*open)(void *ctx, const char *name, bool write);
    int (*size)(void *ctx, void *f);
    bool (*seek)(void *ctx, void *f, int off);
    int (*read)(void *ctx, void *f, void *to, int n);
    int (*write)(void *ctx, void *f, const void *from, int n);
    bool (*close)(void *ctx, void *f);

    uint32_t (*ms)(void *ctx);
    void (*nap)(void *ctx, uint32_t ms);        /* gives the core to others */
    int (*want)(void *ctx);                     /* DOOM_GO, DOOM_HOLD, DOOM_LEAVE */
    void (*pad)(void *ctx, int at, int line, doom_pad_t *out);      /* once a tic: doom_hands_read's `place` and `line` */
    void (*centre)(void *ctx);                  /* play begins, or goes on after a menu: as it is held now is the middle */

    /* The picture: RGB565 in the panel's byte order, DOOM_W a row. turn: waits until the last one is on the
     * glass, so out may be written (false: stop waiting, the host wants something else). show: the rows that
     * changed, a bit each. */
    uint16_t *out;
    // Synchronous, optional. The host throttles the draw and owns the bitmap.
    void (*level_map)(void *ctx, void (*draw)(uint8_t *));
    bool (*turn)(void *ctx);
    void (*show)(void *ctx, const uint32_t rows[(DOOM_H + 31) / 32]);
    /* The host's bar, under the picture, was tapped: the question whether to leave the game for what it says there,
     * NULL nothing to ask (kept until the next one). May be NULL. */
    const char *(*news)(void *ctx);

    /* The air, for matches between Recons (doom_net.h, doom_meet.h). air: the radio is wanted, said over and over as
     * long as it is, or not any more; how it stands: DOOM_AIR_*. send: n bytes (DOOM_NET_MOST at most) to all of them.
     * recv: one of theirs into p, its length, 0 none, -1 one that does not open (another fleet's). The host seals and
     * opens them. dice: any number, another one each time. id, name: this Recon's own, and what the others call it. air NULL: there are no matches, the menus say none. */
    int (*air)(void *ctx, bool on);
    void (*send)(void *ctx, const void *p, int n);
    int (*recv)(void *ctx, void *p, int cap);
    uint32_t (*dice)(void *ctx);
    uint32_t id;
    char name[12];

    /* The sound: the game says here what plays (doom_snd.h), the host runs it, on a task of its own, as many
     * samples as the time that goes by. snd_hold(true) .. (false), a few microseconds apart: the game changes
     * something, that task keeps out. sounds: bytes there are for the game's recordings, all read as it starts
     * (535 KB in the shareware file); what does not fit is read off the card each time it is needed. NULL: none. */
    doom_snd_t *snd;
    void (*snd_hold)(void *ctx, bool on);
    size_t sounds;
    char say[9];                 /* asked for from outside: the recording of that name ("barexp"), ... */
    volatile bool says;          /* ... once; false again when it has begun */
    /* Something happened (DOOM_FX_*), how near or how hard (doom_fx_power), in what colour (black: its own).
     * May be NULL. */
    void (*fx)(void *ctx, int fx, int how, doom_rgb_t tint);
    /* What the two lights show from now on: front [0], back [1]. May be NULL. */
    void (*glow)(void *ctx, const doom_glow_t g[2]);

    /* Set by the host before the run, or while it runs. */
    volatile uint8_t gamma;             /* 0..2: DOOM's own brightness steps (its 0, 2 and 4); 3 to 5: lighter still, and softer */
    volatile uint8_t light;             /* the level lit this many steps more than it is (DOOM's steps, a gun's flash is 1 or 2) */
    volatile uint8_t low;               /* 1: half the columns (quicker) */

    /* Set by the run. */
    volatile uint8_t state;             /* DOOM_ST_* */
    volatile bool playing;              /* a game is on, the player's: leaving saves it */
    volatile uint8_t sense;             /* OPTIONS' MOUSE SENSITIVITY, 0 .. 9, DOOM's own 5 */
    volatile uint32_t tics, frames;     /* run, drawn */
    volatile uint32_t draw_us, tic_us;  /* the longest since the host last set them to 0 (us counts ms * 1000
                                         * where the host has no finer clock) */
    volatile uint32_t spent[DOOM_TS];   /* microseconds in each step of the pictures (DOOM_T_*), added up */
    /* The other core for a moment: fn(arg) begins there, or not at all if it is busy; helped: waits until it is
     * over; false: it has not begun, and will not any more. One at a time. false from help, or NULL: there is none.
     * later: the same, but for work that takes its time, the card's: no wait for it, the two settle between them when it
     * is over. wad_read may then be called from both. */
    bool (*help)(void *ctx, void (*fn)(void *arg), void *arg);
    bool (*helped)(void *ctx);
    bool (*later)(void *ctx, void (*fn)(void *arg), void *arg);
    uint32_t (*us)(void *ctx);          /* may be NULL */
    volatile uint32_t zone_low;         /* the least of the heap that was free or could be let go */
    struct {                            /* a match, for the host's console */
        volatile uint8_t is;            /* 0 none, 1 its page is up, 2 it is on */
        volatile uint8_t players, seat; /* there, or still in it; this one's place */
        volatile uint8_t delay;         /* tics from a move to the tic it is for */
        volatile uint32_t in, out;      /* packets */
        volatile uint32_t stands, longest;      /* so often it stood still for another's moves; ms */
        volatile uint32_t drifts;       /* so often the games were not the same, and the level began again */
    } match;
    uint32_t read_bytes, reads;         /* off the game file */
    bool saved;                         /* the game as it was left is on the card: LOAD GAME's first line */
    bool save_failed;                   /* one was to be saved and was not */
    char line[64];                      /* Quake 2: a line for its own console, from the host's ... */
    bool lined;                         /* ... (atomic) there is one; the game takes it and sets this back */
    char why[96];                       /* DOOM_FAILED: what happened, DOOM's own words */
    bool card_failed;                   /* ... the game file could not be read */
    bool no_memory;                     /* ... there was not enough memory */

    /* For a game with more than the memory holds (lib/quake2). The spare slot of the flash: readable as memory at slot,
     * erased and written in whole sectors of 4096; NULL: there is none to have. fast: a little of the memory inside the
     * chip, NULL none to spare. */
    const uint8_t *slot;
    size_t slot_size;
    bool (*slot_erase)(void *ctx, uint32_t at, uint32_t n);
    bool (*slot_write)(void *ctx, uint32_t at, const void *p, uint32_t n);
    void *(*fast)(void *ctx, size_t n);
    void (*fast_free)(void *ctx, void *p);
    char parts[200], worst[200];                    /* ... and for the console: what a picture is made of, in ms */
    uint16_t tune_track, tune_dry;      /* ... Quake 2's music: the one that plays, how often the card was too late for it */
    volatile uint16_t laid, lays;       /* set by the run, the first time: so much of it lies there, of so much; lays 0: nothing to lay */
} doom_host_t;

/* Which game a file is. */
enum { DOOM_WAD_OK, DOOM_WAD_NOT, DOOM_WAD_SHORT, DOOM_WAD_ADDON, DOOM_WAD_READ };
/* Looks through a game file's directory: DOOM_WAD_OK and its name ("DOOM SHAREWARE"), not a game file
 * (NOT), a piece of one (SHORT: its directory, or a piece of the game, lies past its end), an add-on that
 * needs the game itself (ADDON), or the card would not read (READ). buf: 4 KB or more to work in. */
int doom_wad_check(doom_host_t *h, void *buf, size_t cap, char *name, size_t namelen);

int doom_port_run(doom_host_t *h);

#ifdef __cplusplus
}
#endif
