/** quake_int.h - what the port's own files (quake_*.c) have from each other. */
#pragma once
#include "q2_plat.h"
#include "quake_port.h"

#define Q2_W DOOM_W
#define Q2_H DOOM_H

extern doom_host_t *H;

/* quake_files.c */
bool quake_files_open(void);
void quake_files_close(void);                   /* ... and all that is still open */

/* quake_shelf.c */
int quake_shelf_open(void (*tell)(int done, int of));       /* DOOM_LEFT: it is all there */
void quake_shelf_close(void);
void quake_shelf_is(uint32_t *models, uint32_t *level, uint32_t *wrote);
const void *QG_FindAsset(const char *name, int *size);

/* quake_port.c */
void quake_stop(int why, const char *words) __attribute__((noreturn));      /* out of the engine, from anywhere in it */
void quake_leave(int why);                      /* ... after this frame, his game kept */
bool quake_frame_out(const uint8_t *pix);       /* the engine's picture is ready; true: it is still being read, the next one
                                                 * goes elsewhere (QG_Settle waits for it) */
void quake_palette(const uint8_t *rgba);
bool quake_fresh(void);                         /* a level is up: every picture is drawn whole (quake_sys.c) */
uint32_t quake_us(void);

/* quake_sys.c: the engine from outside, for those that do not have its headers */
enum { Q2_IS_TITLE, Q2_IS_MENU, Q2_IS_LOADING, Q2_IS_PLAY, Q2_IS_DEAD, Q2_IS_BETWEEN };
typedef struct {
    uint8_t is;
    bool own;                                   /* a game he plays, by himself or in a match; not the title's */
    bool invuln;
    int health, armor, ammo;
    uint32_t level;                             /* another number for each level begun */
} quake_is_t;
void quake_begin(void *arena, int size, void *more, int moreSize);     /* the engine, up to its title; more: a second piece of memory, or NULL */
void quake_frame(int ms);
void quake_look(quake_is_t *is);
void quake_hands(const doom_pad_t *p, int at);
void quake_going(bool on);                      /* USR1 is held on its way out: says so */
int quake_light(void);                          /* OPTIONS' brightness */
void quake_menu(const doom_pad_t *p);            /* ... in its menus, */
int quake_menu_place(void);                     /* what is lit there is: DOOM_AT_*, */
int quake_menu_lit(void);                       /* ... and another number for each line of each menu */
void quake_ask(const char *words, const char *command);         /* a question over the game: the command if it is yes */
void quake_keep(void);                          /* his game, as it is now, into LAST GAME */
void quake_key(int key);                        /* pressed and let go */
void quake_do(const char *command);
void quake_end(void);                           /* its settings, saved; sound off */

#define Q2_VOLUME "0.7"
#define Q2_LIGHT "3"
#define Q2_LEAST  (2850 * 1024)         /* what every level loads in; 2700 is not enough */
#define Q2_LIGHTS 7

/* quake_match.c */
int quake_match_seat(void);                     /* this Recon's place in a match that is made, -1 none */
bool quake_match(void);                         /* one is on */
void quake_match_air(void);                     /* the radio and the page, each time round */
void quake_match_heard(const uint8_t *p, int n);        /* something from the air that is none of the engine's */
void quake_match_out(void);                     /* out of the game: the others are told */

/* quake_net.c */
#define Q2_NET_PACKET 0xD4
void quake_net_on(int me, uint16_t match);
void quake_net_off(void);
void quake_net_is(uint32_t *got, uint32_t *mended, uint32_t *lost);

/* quake_snd.c */
void quake_pack_open(void (*tell)(int done, int of));        /* sounds.q2s, made if it is not there */
void quake_pack_close(void);
void quake_snd_halt(void);                      /* nothing is read off the card for it any more */

/* quake_feel.c */
void quake_feel_sound(const char *name, int ent, const float *at);
void quake_feel_frame(void);                    /* ... and what is seen by looking, after each frame */
bool quake_feel_fights(void);                   /* a shot or a hit in the last second and a half */
void quake_feel(int fx, int how, doom_rgb_t tint);
