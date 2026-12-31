/**
 * wolf_int.h - what wolf_port.c (the run, the game, its files), wolf_menu.c (menus and questions), wolf_page.c (the
 * title, the tally, the story) and wolf_match.c (two to four Recons) share. All of it lies in one block that is there
 * while the game runs.
 */
#pragma once
#include <setjmp.h>
#include <stdio.h>
#include <string.h>

#include "doom_meet.h"
#include "wolf_gfx.h"
#include "wolf_port.h"
#include "wolf_snd.h"
#include "wolf_view.h"

#define BEATS       35                  /* a second: the hands are looked at, two of the game's tics run */
#define TICS        2
#define TALL        DOOM_H
#define PAGE_TALL   200
#define VIEW_TALL   (TALL - WOLF_BAR_TALL)

/* Where it is. */
enum {
    ON_PC13, ON_TITLE, ON_CREDITS, ON_SCORES, ON_DEMO,          /* the round it goes by itself */
    ON_PSYCHED, ON_PLAY, ON_DYING, ON_DONE, ON_WIN, ON_STORY,
    ON_TABLE,                                                   /* a match: who got whom */
};
/* How the picture goes to the glass. */
enum { AS_IT_IS, WHOLE, ROLLED };

enum { M_NONE, M_MAIN, M_EPISODE, M_SKILL, M_SOUND, M_CONTROL, M_LOAD, M_SAVE, M_VIEW, M_READ, M_SCORES, M_LOBBY, M_LEVELS, M_SKILLS };

typedef struct { char name[16]; int32_t score; int16_t floor; } wolf_score_t;
#define SCORES 7
typedef struct { uint8_t kill, secret, treasure; uint16_t secs; } wolf_ratio_t;

#define SLOTS 10                        /* Save Game's */
typedef struct {                        /* the head of a saved game's file */
    uint32_t magic, size, sum;          /* size: of wolf_t's part, as this firmware has it */
    wolf_ratio_t ratio[WOLF_MAPS];
    int32_t score;
    uint8_t floor, skill, health, pad;
} wolf_head_t;

typedef struct {                        /* kept on the card */
    uint32_t magic;
    uint8_t effects, digital, music;    /* Sound's three */
    uint8_t sense, full, light;         /* Control's, Change View's */
    uint8_t read;                       /* Read This! was read */
    doom_rules_t rules[2];              /* co-op's, deathmatch's, as it was last */
} wolf_set_t;

typedef struct {
    jmp_buf out;
    int why;

    uint8_t *file[WOLF_FILES];
    uint32_t size[WOLF_FILES];
    wolf_data_t d;
    wolf_art_t art;
    wolf_set_t set;
    wolf_score_t score[SCORES];

    uint32_t beat, since;               /* the clock, in beats; when it came to where it is */
    uint8_t on, as;                     /* ON_*; how pix goes to the glass */
    int16_t roll;                       /* ROLLED: the first row of it that shows */
    bool started;                       /* the main menu has come up by itself once */
    uint8_t demo;                       /* the next one */
    const uint8_t *demoAt, *demoEnd;
    uint8_t *demoChunk;

    /* the game */
    wolf_t w;
    wolf_spots_t spots;
    wolf_post_t posts[WOLF_WIDE];
    wolf_ratio_t ratio[WOLF_MAPS];
    bool live;                          /* one is on, the player's */
    bool middle;                        /* the tilt's middle is to be taken as play goes on */
    uint8_t uses;                       /* presses of USR1 still to make */
    bool usewas;
    uint32_t fight;                     /* the beat something last fought */
    int16_t ammo;                       /* what there was before USR2 went down */
    bool dry;                           /* the empty gun has clicked */
    int fizz;                           /* ON_DYING: 0 turning, else how far it has turned red */
    uint32_t lfsr;
    char said[44];                      /* a line over the view */
    uint32_t saidAt;

    /* menus */
    uint8_t menu, line;                 /* M_*, 0 none; what is lit */
    uint8_t lines[16];                  /* ... on each of them, as it was left */
    uint32_t menuAt;                    /* the gun at it blinks */
    bool finger, beside, drag;
    uint8_t fingerWas;
    int16_t fingerX, fingerV;
    bool going;                         /* held on: out of the game in two seconds */
    uint8_t skill;
    const char *told;                   /* what came of a pick */
    uint32_t toldAt;
    struct { bool there, ours; int32_t score; uint8_t floor; } last;        /* the game as it was left; ours: this run's */
    struct { bool there; int32_t score; uint8_t floor, health; } slot[SLOTS];
    bool slots;                         /* those were looked at */

    /* a question */
    const char *ask;
    void (*answer)(bool yes);
    uint32_t askedAt;
    int8_t over;                        /* the answer a finger is on, -1 */
    bool held;                          /* USR2's, held: whether to leave */
    uint32_t bye;                       /* answered yes, then (us) */
    char words[160];

    /* pages */
    const char *text, *textEnd, *page;  /* what is read; where its page begins */
    uint8_t *textChunk;
    uint8_t pageNo, pagesN;
    uint32_t pageAt;
    int8_t mine;                        /* the new one among the scores, -1 none */
    bool ended;                         /* they are up because a game is over */
    struct { uint8_t stage; uint32_t until; int count, left; int32_t bonus; bool done; wolf_ratio_t r; int part; } tally;

    /* the picture */
    uint16_t lut[256], dim[256];
    uint8_t lit[768];                   /* the palette as light as it is set, 8 bits each */
    int16_t tint, light;                /* what lut is made for: the flash (-1: nothing yet), the light */
    bool pixStill;                      /* pix is what it was when it last went */
    uint32_t room[3];                   /* what the view is in, added up */
    uint8_t pix[WOLF_W * PAGE_TALL];
} wolf_run_t;

extern wolf_run_t *G;
extern doom_host_t *H;
extern wolf_snd_t *wolf_s;

#define WOLF_NET_VERSION 1              /* to go up with any change that can alter a step of a match */
#define WOLF_LIGHTS 7                   /* steps of Change View's Light: 0 as a PC had it ... */
#define WOLF_LIGHT  2                   /* ... as it comes */

/* wolf_port.c */
void wolf_stop(int why, const char *words);             /* out of whatever it is doing */
void wolf_go(int on);                                   /* there now */
void wolf_game(int kind, int skill);                    /* a new one */
void wolf_begin(void);                                  /* w.map's level, from its start */
bool wolf_save(const char *name), wolf_load(const char *name);
bool wolf_own_save(void);                               /* ... the game as it stands, Load Game's first line */
uint32_t wolf_us(void);
void wolf_slot(char to[13], int slot);
void wolf_slots(void);                                  /* what there is to load */
void wolf_settings_save(void);
void wolf_scores_save(void);
void wolf_say(const char *t);
void wolf_end(void);                                    /* the game that is on is over: back to the title */
bool wolf_fights(void);
int wolf_seat(void);                                    /* this Recon's man */
void wolf_quit(void);                                   /* asks whether to leave */
void wolf_feel(int fx, int how);                        /* DOOM_FX_* */
void wolf_tint_rgb(int shift, uint8_t rgb[3], int i);   /* colour i as it is lit now, under that flash */
bool wolf_hands(doom_pad_t *p);
wolf_in_t wolf_steers(const doom_pad_t *p);
void wolf_draw(void), wolf_lights(void), wolf_happened(void);
void wolf_turn(int beats);

/* wolf_menu.c */
void wolf_menu_open(int menu);
void wolf_menu_close(void);
int wolf_menu_place(void);                              /* DOOM_AT_* */
int wolf_menu_lit(void);
void wolf_menu_input(const doom_pad_t *p);
void wolf_menu_draw(void);
void wolf_ask(const char *text, void (*answer)(bool yes));        /* answer NULL: any press will do */
void wolf_ask_input(const doom_pad_t *p);
void wolf_ask_draw(void);
void wolf_hint(const char *t);
void wolf_window(const wolf_sheet_t *s, int x, int y, int w, int h);

/* wolf_page.c */
void wolf_page_open(int on, int was);
void wolf_page_tic(const doom_pad_t *p);
void wolf_page_draw(void);
void wolf_text_open(int chunk);
void wolf_text_close(void);
bool wolf_text_turn(int way);                           /* a page, or half of one; false: there is no further one */
void wolf_text_draw(void);
void wolf_scores_draw(const wolf_sheet_t *s);
int wolf_text_input(const doom_pad_t *p);               /* 1: past its last one, -1: out of it */
void wolf_big(const wolf_sheet_t *s, int x, int y, const char *t);          /* the tally's letters */
int wolf_score_in(int32_t score, int floor);            /* its place among the seven, -1 none */
void wolf_tally_end(void);                              /* the level's bonus, at once */
bool wolf_tally_shown(void);                            /* all of its rows have counted up */

/* wolf_match.c */
bool wolf_match(void);                                  /* one is on */
int wolf_match_seat(void);
int wolf_match_made(void);                              /* its page is up, and others may be there: this one's seat; -1 */
void wolf_match_open(void), wolf_match_close(void);     /* the run begins, ends */
void wolf_match_rules(doom_rules_t r[2]);               /* as they come */
void wolf_match_air(void);                              /* each time round */
void wolf_match_pass(bool away);                        /* a match: all of a turn */
void wolf_match_leave(void);                            /* the others get to know */
void wolf_match_end(bool yes);
void wolf_match_kill(int who, int whom);
int wolf_match_turned(void);                            /* degrees his view is ahead of the game */
doom_rgb_t wolf_match_colour(int seat);
void wolf_match_bar(wolf_bar_t *b);
const char *wolf_match_waits(void);                     /* "waiting for red"; NULL: it goes on */
void wolf_match_table(const wolf_sheet_t *s);           /* ON_TABLE */
/* ... its pages among the menus */
int wolf_lobby_cells(int menu);
void wolf_lobby_cell(int menu, int i, int r[4]);
void wolf_lobby_open(int kind);
void wolf_lobby_pick(int menu, int i);
void wolf_lobby_draw(int menu, const wolf_sheet_t *s);
