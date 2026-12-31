/**
 * wolf_match.c - Wolfenstein 3D between two to four Recons, which it never had: each against all, or together against
 * the guards. How the others are found, and how all of them run the same steps at the same time, is DOOM's on the Recon
 * (doom_meet.h, doom_net.h, over the host's air); this is what is Wolfenstein's about it: its page among the menus, the
 * moves, the steps (wolf_sim.h, which is made for it), the table, what is said over the view.
 *
 * GPL, version 2 or any later one (LICENSE), as the game.
 */
#include "wolf_int.h"

#include <stdlib.h>

#define LOAD_MS  900                    /* "Get Psyched!": nobody moves until it is over on all of them */
#define SECS(s)  ((uint32_t)((s) * BEATS))
#define TURN_MOST 200                   /* a step's, as the game takes it: 100 a tic */
#define WALK_MOST 70                    /* ... half of it, so it goes into a byte: a run */
enum { GO_FIRE = 1, GO_USE = 2, GO_NEXT = 4, GO_PREV = 8 };                 /* a move's buttons */

typedef struct {
    doom_net_t net;
    doom_meet_t meet;                   /* who else has the page up, as long as this one has */
    doom_rules_t rules;                 /* what is played now */
    uint8_t packet[DOOM_NET_MOST];
    uint32_t id;                        /* the levels this Recon has, and this version of the game */
    int airs;                           /* DOOM_AIR_* */
    bool on;                            /* a match is */
    bool called;                        /* it began from the page, which is up until the first step */
    uint8_t which;                      /* the page: 0 co-op's, 1 deathmatch's */
    uint32_t strange;                   /* one near has another fleet key */
    uint32_t handAt, drawnAt;
    int there;                          /* how many were on the page */
    uint32_t over;                      /* steps since the level ended; 0: it goes on */
    uint8_t was[WOLF_SEATS];            /* ... and what each had pressed in the last one */
    bool anew;                          /* out of the castle: from the first floor again */
    doom_pad_t pad;                     /* what the hands did since the last move */
    char says[64], waits[28];
} match_t;
static match_t *A;

#ifdef WOLF_HOST
extern void (*wolf_test_stepped)(void *ctx, int tic, uint32_t sum);
const doom_net_t *wolf_test_net(void);
const doom_meet_t *wolf_test_meet(void);
const char *wolf_test_says(void);
#endif

static const char *const k_colour[WOLF_SEATS] = { "green", "violet", "yellow", "red" };
static doom_rgb_t colour(int seat) {
    static const doom_rgb_t k[WOLF_SEATS] = { { 30, 255, 20 }, { 150, 30, 255 }, { 255, 190, 0 }, { 255, 0, 0 } };
    return k[seat & 3];
}

bool wolf_match(void) { return A && A->on; }
int wolf_match_seat(void) { return A && A->on ? A->net.me : 0; }
int wolf_match_made(void) { return A && !A->on && (A->meet.is == DOOM_MEET_HOLDS || A->meet.is == DOOM_MEET_WITH) ? A->meet.seat : -1; }
doom_rgb_t wolf_match_colour(int seat) { return colour(seat); }

void wolf_match_rules(doom_rules_t r[2]) {
    r[0] = (doom_rules_t){ DOOM_COOP, 1, 1, 2, 1, 0 };
    r[1] = (doom_rules_t){ DOOM_ALTDEATH, 1, 1, 2, 0, 10 };
}

static bool good(const doom_rules_t *r) { return r->kind <= DOOM_ALTDEATH && r->map >= 1 && r->map <= WOLF_MAPS && r->skill <= 3 && r->monsters <= 1 && r->minutes <= 60; }

void wolf_match_open(void) {
    if (!H->air) return;
    A = H->mem(H->ctx, sizeof *A);
    if (!A) return;                     /* (there are no matches, then) */
    memset(A, 0, sizeof *A);
    A->id = 2166136261u ^ (WOLF_NET_VERSION << 8 | sizeof(wolf_ob_t));
    static const uint8_t k[2] = { WOLF_GAMEMAPS, WOLF_MAPHEAD };
    for (int i = 0; i < 2; i++) for (uint32_t n = 0; n < G->size[k[i]]; n++) A->id = (A->id ^ G->file[k[i]][n]) * 16777619u;
    for (int i = 0; i < 2; i++) if (!good(&G->set.rules[i]) || (G->set.rules[i].kind != DOOM_COOP) != i) wolf_match_rules(G->set.rules);
}

void wolf_match_close(void) {
    if (A) H->mem_free(H->ctx, A);
    A = NULL;
}

/* ------------------------------------------------------------------ the air */

static void net_out(void) {
    const int n = doom_net_out(&A->net, A->packet, H->ms(H->ctx));
    if (n) H->send(H->ctx, A->packet, n);
}

static void net_work(void) {            /* what came, for the match and for its page; what is to go */
    for (int n, k = 0; k < 32 && (n = H->recv(H->ctx, A->packet, sizeof A->packet)) != 0; k++) {
        if (n < 0) { A->strange = H->ms(H->ctx) | 1; continue; }
        doom_meet_in(&A->meet, A->packet, n, H->ms(H->ctx));
        if (A->net.state) doom_net_in(&A->net, A->packet, n, H->ms(H->ctx));
    }
    if (A->net.state) {
        doom_net_tick(&A->net, H->ms(H->ctx));
        net_out();
    }
    if (!A->meet.is) return;
    doom_meet_tick(&A->meet, H->ms(H->ctx));
    const int n = doom_meet_out(&A->meet, A->packet, H->ms(H->ctx));
    if (n) H->send(H->ctx, A->packet, n);
}

static void byes(void) {                /* until they all know that he left, or a second and a half is gone */
    if (A->net.state && A->net.state != DOOM_NET_PLAYS && doom_net_over(&A->net, H->ms(H->ctx))) A->net.state = DOOM_NET_OFF;
}

static void calls(void) {               /* START is said until all of them play; one who leaves says it along with his byes */
    bool all = true;
    if (!A->meet.calls || A->meet.begins) return;
    for (int i = 0; i < DOOM_SEATS; i++) all = all && (i == A->net.me || A->net.seat[i].spoke || A->net.seat[i].is != DOOM_NET_IN);
    if (all || !A->net.state) doom_meet_done(&A->meet);
}

static bool page_up(void) { return G->menu >= M_LOBBY; }

static void begin(void) {               /* it begins here: the level comes with the first step, which needs a move of everyone's */
    if (G->live && G->on == ON_PLAY && G->w.man[0].health > 0) wolf_own_save();
    G->live = false;
    G->set.rules[A->which] = A->rules = A->meet.rules;
    A->on = A->called = true;
    A->over = 0;
    A->anew = false;
    memset(&A->pad, 0, sizeof A->pad);
    A->handAt = A->drawnAt = H->ms(H->ctx);
    doom_net_begin(&A->net, A->meet.match, A->meet.seat, A->meet.n, 3, H->ms(H->ctx));
    wolf_feel(DOOM_FX_DONE, 0);
}

static void tells(void) {               /* the host's console */
    H->match.is = A->on ? 2 : A->meet.is && A->meet.is != DOOM_MEET_BYE ? 1 : 0;
    H->match.players = (uint8_t)(A->on ? doom_net_players(&A->net) : A->meet.n);
    H->match.seat = A->on ? A->net.me : A->meet.seat;
    H->match.delay = A->net.delay;
    H->match.in = A->net.in;
    H->match.out = A->net.sentN;
    H->match.stands = A->net.stalls;
    H->match.longest = A->net.stallMost;
    H->match.drifts = A->net.drifts;
}

void wolf_match_air(void) {             /* the radio, each time round, and the page where a match is made */
    if (!A) return;
    const bool up = page_up() && !A->on;
    if (!up && A->meet.is && !A->meet.calls) doom_meet_close(&A->meet);
    tells();
    if (!A->on && !up && !A->meet.is && !A->net.state) {
        if (A->airs) { H->air(H->ctx, false); A->airs = DOOM_AIR_OFF; }
        return;
    }
    A->airs = H->air(H->ctx, true);
    if (A->on) return;                  /* (wolf_match_pass does the rest) */
    if (up && A->airs != DOOM_AIR_ON) A->meet.is = DOOM_MEET_OFF;
    else if (up && (!A->meet.is || A->meet.is == DOOM_MEET_BYE)) {
        const doom_who_t me = { H->id, (uint16_t)H->dice(H->ctx) };
        doom_meet_open(&A->meet, A->which ? DOOM_DEATHMATCH : DOOM_COOP, A->id, me, H->name, &G->set.rules[A->which], H->ms(H->ctx));
        A->there = 1;
    }
    net_work();
    calls();
    byes();
    if (up && A->meet.is && A->meet.n != A->there) {
        wolf_snd_play(wolf_s, A->meet.n > A->there ? WOLF_SND_BONUS1UP : WOLF_SND_NOWAY);
        wolf_feel(A->meet.n > A->there ? DOOM_FX_TELEPORT : DOOM_FX_MOVE, 0);
        A->there = A->meet.n;
    }
    if (!doom_meet_begins(&A->meet)) return;
    if (good(&A->meet.rules)) begin();
}

/* ------------------------------------------------------------------ in it */

/* In step: every Recon does the very same with the same moves. */

static void level(int map, bool again) {                /* a level from its start */
    G->w.map = (uint8_t)(map < WOLF_MAPS ? map : 0);
    G->w.play = WOLF_STILL;
    wolf_begin();
    A->over = 0;
    memset(A->was, 0, sizeof A->was);
    (void)again;
    wolf_go(ON_PSYCHED);
}

static void fresh(int map) {                            /* the game from its start, everyone new in it */
    const doom_rules_t *r = &A->rules;
    wolf_new(&G->w, &(wolf_rules_t){ .seats = A->net.seats, .kind = (uint8_t)(WOLF_COOP + r->kind), .skill = r->skill, .map = (uint8_t)map,
                                     .monsters = r->monsters || r->kind == DOOM_COOP, .again = r->kind == DOOM_ALTDEATH, .rnd = A->net.match });
}

static void gone(int i) {
    char t[44];
    if (i >= G->w.seats || !G->w.man[i].in) return;
    wolf_out(&G->w, i);
    snprintf(t, sizeof t, "%s left the game", k_colour[i & 3]);
    wolf_say(t);
}

/* One step, with everyone's moves. True: a level begins with it, and all of them wait a moment. */
static bool step(const doom_turn_t *t) {
    const bool first = !A->net.run;
    bool loads = false;
    if (first) {
        A->called = false;
        G->menu = M_NONE;
        G->ask = NULL;
        memset(G->ratio, 0, sizeof G->ratio);
        fresh(A->rules.map - 1);
        for (int i = 0; i < A->net.seats; i++) if (!(t->plays >> i & 1)) G->w.man[i].in = false;
        level(G->w.map, false);
        loads = true;
    } else if (t->again) {                              /* the games had come apart: the level anew, with its score */
        int16_t was[WOLF_SEATS][WOLF_SEATS];
        memcpy(was, A->net.againScore, sizeof was);
        uint8_t in = 0;
        for (int i = 0; i < WOLF_SEATS; i++) if (G->w.man[i].in) in |= (uint8_t)(1 << i);
        fresh(t->level);
        for (int i = 0; i < WOLF_SEATS; i++) if (!(in >> i & 1)) G->w.man[i].in = false;
        memcpy(G->w.score, was, sizeof was);
        level(t->level, true);
        loads = true;
    }
    for (int i = 0; i < WOLF_SEATS; i++) if (t->goes >> i & 1) gone(i);

    if (!loads && A->over) {                            /* between two levels: whoever presses takes all of them on */
        bool on = ++A->over > SECS(60);
        for (int i = 0; i < WOLF_SEATS; i++) {
            const uint8_t b = t->mv[i].buttons & (GO_FIRE | GO_USE);
            if ((t->plays >> i & 1) && b && !A->was[i] && A->over > SECS(1)) on = true;
            A->was[i] = b;
        }
        if (on) {
            if (A->rules.kind == DOOM_COOP && G->on == ON_DONE) wolf_tally_end();
            if (G->w.play == WOLF_VICTORY) { fresh(0); for (int i = 0; i < WOLF_SEATS; i++) if (!(t->plays >> i & 1)) G->w.man[i].in = false; }
            else if (A->rules.kind != DOOM_COOP && G->w.map == 8) G->w.map = 0;
            else wolf_next(&G->w);
            level(G->w.map, false);
            loads = true;
        }
    } else if (!loads) {
        wolf_in_t in[WOLF_SEATS];
        for (int i = 0; i < WOLF_SEATS; i++) {
            const doom_move_t *m = &t->mv[i];
            const int ahead = m->ahead > WALK_MOST ? WALK_MOST : m->ahead < -WALK_MOST ? -WALK_MOST : m->ahead;
            const int side = m->side > WALK_MOST ? WALK_MOST : m->side < -WALK_MOST ? -WALK_MOST : m->side;
            const int turn = m->turn > TURN_MOST ? TURN_MOST : m->turn < -TURN_MOST ? -TURN_MOST : m->turn;
            in[i] = (wolf_in_t){ (int16_t)(side ? side * 2 : turn), (int16_t)(-2 * ahead),
                (uint16_t)((side ? WOLF_B_STRAFE : 0) | (m->buttons & GO_FIRE ? WOLF_B_FIRE : 0) | (m->buttons & GO_USE ? WOLF_B_USE : 0) |
                           (m->buttons & GO_NEXT ? WOLF_B_NEXT : 0) | (m->buttons & GO_PREV ? WOLF_B_PREV : 0)) };
        }
        if (G->on == ON_PSYCHED) wolf_go(ON_PLAY);
        wolf_step(&G->w, in, TICS, &G->spots, A->net.me, NULL);
        wolf_happened();
        if (A->rules.minutes && A->rules.kind != DOOM_COOP && G->w.time >= A->rules.minutes * 60u * 70u && G->w.play == WOLF_STILL) G->w.play = WOLF_COMPLETED;
        if (G->w.play != WOLF_STILL && G->w.play != WOLF_DIED) {
            A->over = 1;
            wolf_feel(DOOM_FX_DONE, 0);
            wolf_go(A->rules.kind != DOOM_COOP ? ON_TABLE : G->w.play == WOLF_VICTORY ? ON_WIN : ON_DONE);
        }
    }
#ifdef WOLF_HOST
    if (wolf_test_stepped) wolf_test_stepped(H->ctx, A->net.run, wolf_sum(&G->w) ^ A->over);
#endif
    doom_net_ran(&A->net, H->ms(H->ctx));
    if (doom_net_sums(&A->net)) doom_net_sum(&A->net, wolf_sum(&G->w) ^ A->over, G->w.map, (const int16_t (*)[DOOM_SEATS])G->w.score);
    return loads;
}

/* ------------------------------------------------------------------ this player's part */

int wolf_match_turned(void) {                           /* degrees he has turned in the moves that are still to come: his view is ahead by them */
    const doom_seat_t *me = &A->net.seat[A->net.me];
    const wolf_man_t *m = &G->w.man[A->net.me];
    int32_t sum = m->anglefrac;
    if (!A->net.run || G->on != ON_PLAY || m->health <= 0 || G->w.won != 255) return 0;
    for (int32_t t = A->net.run; t < me->got; t++) if (!me->mv[t % DOOM_NET_RING].side) sum += me->mv[t % DOOM_NET_RING].turn;
    return sum / 20;
}

static void hand(void) {                                /* a look at the hands: menus at once, the man's part with his next move */
    doom_pad_t p;
    A->handAt = H->ms(H->ctx);
    const bool his = wolf_hands(&p);
    if (!A->on) return;
    if (his) {
        A->pad.walk = p.walk;
        A->pad.turn = p.turn;
        A->pad.side = p.side;
        A->pad.fire |= p.fire;
        A->pad.use = (uint8_t)(A->pad.use + p.use);
        if (p.weapon) A->pad.weapon = p.weapon;
        if (G->on == ON_DONE && p.any && !wolf_tally_shown()) p.any = 1;            /* (that only shows the rest of it) */
        else A->pad.any = (uint8_t)(A->pad.any + p.any);
        if (G->on == ON_DONE) wolf_page_tic(&p);
    } else A->pad.walk = A->pad.turn = A->pad.side = 0;
    wolf_lights();
    G->beat++;
    H->tics++;
}

static void make_move(bool his) {
    doom_move_t m = { 0, 0, 0, 0 };
    if (his && !G->menu && !G->ask) {
        if (A->pad.any) m.buttons = GO_FIRE;            /* dead, or at the table: on */
        else {
            const wolf_in_t in = wolf_steers(&A->pad);
            m.ahead = (int8_t)(-in.y / 2);
            if (in.buttons & WOLF_B_STRAFE) m.side = (int8_t)(in.x / 2); else m.turn = in.x;
            m.buttons = (uint8_t)((in.buttons & WOLF_B_FIRE ? GO_FIRE : 0) | (in.buttons & WOLF_B_USE ? GO_USE : 0) |
                                  (in.buttons & WOLF_B_NEXT ? GO_NEXT : 0) | (in.buttons & WOLF_B_PREV ? GO_PREV : 0));
        }
    }
    A->pad.fire = false;
    A->pad.use = A->pad.any = 0;
    A->pad.weapon = 0;
    doom_net_make(&A->net, &m);
}

/* This player is out of it: back to the title. The others still get his last moves, and that he has left (byes). */
void wolf_match_end(bool yes) {
    if (!yes || !A || !A->on) return;
    A->on = A->called = false;
    doom_net_bye(&A->net, H->ms(H->ctx));
    G->menu = M_NONE;
    G->ask = NULL;
    G->live = false;
    wolf_new(&G->w, &(wolf_rules_t){ .seats = 1 });
    G->w.first = G->w.last = WOLF_NONE;
    wolf_go(ON_TITLE);
}

void wolf_match_pass(bool away) {                       /* away: the host has the screen and the hands for something else */
    const uint32_t a = wolf_us();
    bool made = false, ran = false;
    doom_turn_t t;
    net_work();
    calls();
    if (A->called && !A->net.run && !page_up()) { wolf_match_end(true); return; }           /* (he left its page before anything had begun) */
    if (A->net.state != DOOM_NET_PLAYS) {
        wolf_match_end(true);
        wolf_ask("The game went on\nwithout you.", NULL);
        return;
    }
    while (doom_net_makes(&A->net)) {
        if (!away) hand();
        if (!A->on) return;                             /* (left by the menu) */
        make_move(!away);
        made = true;
    }
    if (!away && H->ms(H->ctx) - A->handAt >= 1000 / BEATS) hand();                         /* (the match stands still: its menus do not) */
    if (!A->on) return;
    if (made) net_out();
    for (int k = 0; k < 2 * DOOM_NET_LAG && doom_net_next(&A->net, &t); k++) {
        ran = true;
        if (!step(&t)) continue;
        doom_net_hold(&A->net, LOAD_MS, H->ms(H->ctx));
        break;
    }
    const uint32_t b = wolf_us(), now = H->ms(H->ctx);
    if (!away && (ran || now - A->drawnAt >= (made || G->menu || G->ask ? 1000u / BEATS : 100u))) {
        wolf_draw();
        A->drawnAt = now;
        const uint32_t c = wolf_us();
        if (b - a > H->tic_us) H->tic_us = b - a;
        if (c - b > H->draw_us) H->draw_us = c - b;
    }
    tells();
    H->nap(H->ctx, away ? 5 : 1);
}

void wolf_match_leave(void) {                           /* the run ends: the others get to know, from the match and from its page */
    if (!A) return;
    A->on = false;
    if (A->net.state) doom_net_bye(&A->net, H->ms(H->ctx));
    if (!A->meet.calls) doom_meet_close(&A->meet);
    while (A->net.state || A->meet.is) {
        net_work();
        calls();
        byes();
        H->nap(H->ctx, 4);
    }
    A->net.state = DOOM_NET_OFF;
    tells();
}

/* ------------------------------------------------------------------ what it says */

static int frags(int seat) {
    int n = 0;
    for (int v = 0; v < WOLF_SEATS; v++) n += v == seat ? -G->w.score[seat][v] : G->w.score[seat][v];
    return n;
}

void wolf_match_kill(int who, int whom) {
    char t[44];
    const int me = A->net.me;
    if (who == me) {
        snprintf(t, sizeof t, "you got %s", k_colour[whom & 3]);
        if (H->fx) H->fx(H->ctx, DOOM_FX_FRAG, 0, colour(whom));
    } else snprintf(t, sizeof t, "%s got %s", k_colour[who & 3], whom == me ? "you" : k_colour[whom & 3]);
    if (who == me || whom == me || G->beat - G->saidAt > SECS(2)) wolf_say(t);              /* (what is not about him does not push away what is) */
}

void wolf_match_bar(wolf_bar_t *b) {
    if (A->rules.kind != DOOM_COOP) { const int n = frags(A->net.me); b->score = n > 0 ? n : 0; }
    b->lives = -1;                                      /* (there is no end of them) */
}

const char *wolf_match_waits(void) {
    uint32_t ms = 0;
    const int i = doom_net_waits(&A->net, &ms, H->ms(H->ctx));
    if (i < 0 || i == A->net.me || ms < 300 || !A->net.run) return NULL;
    snprintf(A->waits, sizeof A->waits, "waiting for %s", k_colour[i & 3]);
    return A->waits;
}

static const char *name_of(int seat) { return seat == A->net.me ? "you" : seat < A->meet.n && A->meet.names[seat][0] ? A->meet.names[seat] : k_colour[seat & 3]; }

static void figure(const wolf_sheet_t *s, int seat, int x, int y, int n) {                 /* 32 x 32, on the game's floor */
    const wolf_sheet_t in = { s->at + y * WOLF_W, 32 };
    wolf_fill(s, x, y, 32, 20, 0x1d);
    wolf_fill(s, x, y + 20, 32, 12, 0x19);
    wolf_figure(&G->d, n, x + 16, 16, seat, &in);
}

void wolf_match_table(const wolf_sheet_t *s) {          /* who got whom how often, the best one first */
    int order[WOLF_SEATS], n = 0;
    char t[24];
    wolf_fill(s, 0, 0, WOLF_W, TALL, 0x7f);
    snprintf(t, sizeof t, "floor %d", G->w.map + 1);
    wolf_big(s, 8, 2, t);
    wolf_text(&G->art, s, WOLF_FONT_SMALL, 204, 8, 0x0f, "kills");
    wolf_text(&G->art, s, WOLF_FONT_SMALL, 268, 8, 0x0f, "deaths");
    for (int i = 0; i < G->w.seats; i++) if (G->w.man[i].in || frags(i)) {
        int k = n++;
        for (; k && frags(order[k - 1]) < frags(i); k--) order[k] = order[k - 1];
        order[k] = i;
    }
    for (int k = 0; k < n; k++) {
        const int i = order[k], y = 20 + k * 32;
        int deaths = 0;
        for (int j = 0; j < WOLF_SEATS; j++) deaths += G->w.score[j][i];
        figure(s, i, 8, y, k ? 138 : 185);
        wolf_text(&G->art, s, WOLF_FONT_BIG, 48, y + 10, i == A->net.me ? 0x47 : 0x0f, name_of(i));
        snprintf(t, sizeof t, "%d", frags(i));
        wolf_big(s, 236 - 16 * (int)strlen(t), y + 8, t);
        snprintf(t, sizeof t, "%d", deaths);
        wolf_big(s, 304 - 16 * (int)strlen(t), y + 8, t);
    }
}

/* ------------------------------------------------------------------ the page where a match is made */

enum { L_START, L_FLOOR, L_GUARDS, L_SKILL, L_BACK, L_TIME, LINES };
static const uint8_t k_lines[2][LINES + 1] = { { L_START, L_FLOOR, L_SKILL, LINES }, { L_START, L_FLOOR, L_GUARDS, L_SKILL, L_BACK, L_TIME, LINES } };
static const char *const k_skill[4] = { "Can I play, Daddy?", "Don't hurt me.", "Bring 'em on!", "I am Death incarnate!" };

static const doom_rules_t *rules(void) { return A->meet.is ? &A->meet.rules : &G->set.rules[A->which]; }

static void no(const char *why) {
    wolf_snd_play(wolf_s, WOLF_SND_NOWAY);
    snprintf(A->says, sizeof A->says, "%s", why);
    G->told = A->says;
    G->toldAt = G->beat;
}

static void set(const doom_rules_t *r) {
    if (!A->meet.is || doom_meet_set(&A->meet, r)) { G->set.rules[A->which] = *r; return; }
    char t[48];
    snprintf(t, sizeof t, "%s says what is played", A->meet.n ? A->meet.names[0] : "another one");
    no(t);
}

void wolf_lobby_open(int kind) {
    if (!A) { wolf_snd_play(wolf_s, WOLF_SND_NOWAY); G->told = "there is no radio here"; G->toldAt = G->beat; return; }
    A->which = kind != WOLF_COOP;
    G->lines[M_LOBBY] = 0;
    wolf_menu_open(M_LOBBY);
}

int wolf_lobby_cells(int menu) {
    int n = 0;
    if (menu == M_LEVELS) return WOLF_MAPS;
    if (menu == M_SKILLS) return 4;
    while (A && k_lines[A->which][n] != LINES) n++;
    return n;
}

void wolf_lobby_cell(int menu, int i, int r[4]) {
    if (menu == M_LEVELS) { r[0] = 12 + i / 5 * 148; r[1] = 24 + i % 5 * 21; r[2] = 148; r[3] = 21; }
    else if (menu == M_SKILLS) { r[0] = 34; r[1] = 44 + i * 18; r[2] = 200; r[3] = 18; }
    else { r[0] = 4; r[1] = 22 + i * 16; r[2] = 196; r[3] = 16; }
}

void wolf_lobby_pick(int menu, int i) {
    static const uint8_t k_minutes[] = { 0, 5, 10, 20 };
    if (!A || A->on) return;                            /* (it begins) */
    doom_rules_t r = *rules();
    unsigned k = 0;
    if (menu == M_LEVELS || menu == M_SKILLS) {
        if (menu == M_LEVELS) r.map = (uint8_t)(i + 1); else r.skill = (uint8_t)i;
        wolf_snd_play(wolf_s, WOLF_SND_SHOOT);
        wolf_menu_open(M_LOBBY);
        set(&r);
        return;
    }
    const int line = k_lines[A->which][i];
    if (A->meet.is == DOOM_MEET_WITH && line != L_START) { set(&r); return; }               /* (it is another one's to say) */
    if (line != L_START) wolf_snd_play(wolf_s, WOLF_SND_SHOOT);
    switch (line) {
        case L_START:
            if (A->meet.is == DOOM_MEET_WITH) no("the first one here starts it");
            else if (!doom_meet_start(&A->meet, (uint16_t)H->dice(H->ctx), H->ms(H->ctx))) no("nobody else is here yet");
            else wolf_snd_play(wolf_s, WOLF_SND_SHOOT);
            return;
        case L_FLOOR: G->lines[M_LEVELS] = (uint8_t)(r.map - 1); wolf_menu_open(M_LEVELS); return;
        case L_SKILL: G->lines[M_SKILLS] = r.skill; wolf_menu_open(M_SKILLS); return;
        case L_GUARDS: r.monsters = !r.monsters; break;
        case L_BACK: r.kind = r.kind == DOOM_ALTDEATH ? DOOM_DEATHMATCH : DOOM_ALTDEATH; break;
        case L_TIME:
            while (k < sizeof k_minutes && k_minutes[k] <= r.minutes) k++;
            r.minutes = k_minutes[k % sizeof k_minutes];
            break;
        default: break;
    }
    set(&r);
}

static const char *says(void) {                         /* under the lines: what keeps it, who is there, what the line does */
    char *const t = A->says;
    const size_t cap = sizeof A->says;
    const doom_rules_t *const r = rules();
    const int line = k_lines[A->which][G->line < LINES ? G->line : 0];
    uint32_t ms = 0;
    if (A->on) {
        const int i = doom_net_waits(&A->net, &ms, H->ms(H->ctx));
        if (i < 0 || i >= A->meet.n || ms < 1500) return "it begins ...";
        snprintf(t, cap, "waiting for %s", A->meet.names[i]);
        return t;
    }
    if (A->airs == DOOM_AIR_NOKEY) return "no fleet key yet: mesh > security";
    if (A->airs == DOOM_AIR_BUSY) return "the radio is in use for something else";
    if (!A->meet.is) return "the radio comes on ...";
    if (line == L_START && A->meet.odd) {
        if (A->meet.odd == DOOM_ODD_FULL) return "four are in already";
        if (A->meet.odd == DOOM_ODD_PLAYS && !A->meet.oddName[0]) return "there is a match on already";
        snprintf(t, cap, "%s %s", A->meet.oddName, A->meet.odd == DOOM_ODD_PAGE ? (A->which ? "is on co-op's page" : "is on deathmatch's page") :
                 A->meet.odd == DOOM_ODD_FILE ? "plays another game" : A->meet.odd == DOOM_ODD_BUILD ? "has another version of this" : "has a match on");
        return t;
    }
    switch (line) {
        case L_FLOOR: return r->map == 10 ? "the secret floor" : r->map == 9 ? "where Hans Grosse waits" : "where it begins";
        case L_GUARDS: return r->monsters ? "the guards are there too" : "nobody but you";
        case L_SKILL: return k_skill[r->skill & 3];
        case L_BACK: return r->kind == DOOM_ALTDEATH ? "what is taken comes back" : "guns stay, the rest is taken once";
        case L_TIME: return r->minutes ? "then comes the next floor" : "till someone takes the lift";
        default: break;
    }
    if (A->meet.n < 2 && A->strange && H->ms(H->ctx) - A->strange < 5000) return "one near has another fleet key";
    if (A->meet.is == DOOM_MEET_LOOKS) return "looking for the others ...";
    if (A->meet.is == DOOM_MEET_WITH) { snprintf(t, cap, "%s starts it", A->meet.names[0]); return t; }
    return A->meet.n > 1 ? "start it when all are here" : "open this page on another Recon";
}

void wolf_lobby_draw(int menu, const wolf_sheet_t *s) {
    static const char *const k[LINES] = { "Start", "Floor", "Guards", "Skill", "Things return", "Time" };
    if (!A) return;
    const doom_rules_t *const r = rules();
    const int n = wolf_lobby_cells(menu);
    const char *const title = menu == M_LEVELS ? "Which floor?" : menu == M_SKILLS ? "How tough are you?" : A->which ? "Deathmatch" : "Co-op";
    int c[4];
    char t[24];
    wolf_fill(s, 0, 0, WOLF_W, TALL, 0x29);
    wolf_text(&G->art, s, WOLF_FONT_BIG, (WOLF_W - wolf_text_wide(&G->art, WOLF_FONT_BIG, title)) / 2, 4, 0x47, title);
    if (menu == M_LOBBY) wolf_window(s, 2, 20, 198, 100);
    else if (menu == M_LEVELS) wolf_window(s, 8, 20, 303, 113);
    else wolf_window(s, 30, 41, 250, 78);
    for (int i = 0; i < n; i++) {
        const uint8_t lit = i == G->line ? 0x13 : 0x17;
        wolf_lobby_cell(menu, i, c);
        const int x = c[0] + 28, y = c[1] + (c[3] - 13) / 2, end = c[0] + c[2] - 4;
        if (menu == M_SKILLS) { wolf_text(&G->art, s, WOLF_FONT_BIG, x, y, lit, k_skill[i]); continue; }
        if (menu == M_LEVELS) {
            snprintf(t, sizeof t, i == 9 ? "Secret" : "Floor %d", i + 1);
            wolf_text(&G->art, s, WOLF_FONT_BIG, x, y, lit, t);
            continue;
        }
        const int line = k_lines[A->which][i];
        const char *v = t;
        t[0] = 0;
        switch (line) {
            case L_FLOOR: snprintf(t, sizeof t, "%d", r->map); break;
            case L_SKILL: snprintf(t, sizeof t, "%d", r->skill + 1); break;
            case L_TIME: if (r->minutes) snprintf(t, sizeof t, "%d min", r->minutes); else v = "off"; break;
            case L_GUARDS: v = r->monsters ? "on" : "off"; break;
            case L_BACK: v = r->kind == DOOM_ALTDEATH ? "on" : "off"; break;
            default: break;
        }
        wolf_text(&G->art, s, WOLF_FONT_BIG, x, y, lit, k[line]);
        wolf_text(&G->art, s, WOLF_FONT_BIG, end - wolf_text_wide(&G->art, WOLF_FONT_BIG, v), y, lit, v);
    }
    wolf_lobby_cell(menu, G->line < n ? G->line : 0, c);
    wolf_put(&G->art, s, (G->beat - G->menuAt) % 39 >= 35 ? WOLF_PIC_CURSOR2 : WOLF_PIC_CURSOR1, c[0] + 2, c[1] + (c[3] - 16) / 2, -1);
    if (menu == M_SKILLS) wolf_put(&G->art, s, WOLF_PIC_BABYMODE + G->line, 246, 64, -1);
    if (menu != M_LOBBY) return;
    const bool met = A->meet.is || A->on;
    for (int i = 0; i < (met ? A->meet.n : 1) && i < WOLF_SEATS; i++) {
        const char *const who = met && i != A->meet.seat ? A->meet.names[i] : "you";
        const int x = 216 + i % 2 * 54, y = 22 + i / 2 * 50;
        figure(s, i, x, y, 138);
        wolf_text(&G->art, s, WOLF_FONT_SMALL, x + 16 - wolf_text_wide(&G->art, WOLF_FONT_SMALL, who) / 2, y + 35, 0x0f, who);
    }
    const char *const it = says();
    wolf_text(&G->art, s, WOLF_FONT_SMALL, (WOLF_W - wolf_text_wide(&G->art, WOLF_FONT_SMALL, it)) / 2, 124, 0x47, it);
}

#ifdef WOLF_HOST                        /* the tests look on */
void (*wolf_test_stepped)(void *ctx, int tic, uint32_t sum);
const doom_net_t *wolf_test_net(void) { return &A->net; }
const doom_meet_t *wolf_test_meet(void) { return &A->meet; }
const char *wolf_test_says(void) { return A ? says() : ""; }
#endif
