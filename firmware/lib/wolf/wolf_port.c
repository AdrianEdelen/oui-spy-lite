/**
 * wolf_port.c - wolf_port.h: the run itself. The clock, the hands, the game a step at a time, what happens in it for the
 * ears, the motor and the lights, the picture on its way to the glass, and the files on the card.
 *
 * Wolfenstein 3D, (C) 1992 Id Software, Inc.; Wolf4SDL (C) 2007-2011 Moritz "Ripper" Kroll; Intenseflow (C) 2010-2026
 * Fabian Greffrath. GPL, version 2 or any later one (LICENSE).
 */
#include "wolf_int.h"

#include <math.h>

wolf_run_t *G;
doom_host_t *H;
wolf_snd_t *wolf_s;

#define SAVE_MAGIC 0x31464c57u          /* "WLF1": another one whenever wolf_t is laid out or means anything else */
#define SET_MAGIC  0x31544553u
#define OWN_FILE   "LAST.WLF"
#define SET_FILE   "SETUP.WLF"
#define HIGH_FILE  "SCORES.WLF"

#define RUN        140                  /* a tilt all the way: the original's run, 70 a tic */

uint32_t wolf_us(void) { return H->us ? H->us(H->ctx) : H->ms(H->ctx) * 1000u; }
static uint32_t s_since;
static void spent(int on) {             /* where the time goes, for the host */
    const uint32_t t = wolf_us();
    if (on >= 0) H->spent[on] += t - s_since;
    s_since = t;
}

void wolf_stop(int why, const char *words) {
    if (words) snprintf(H->why, sizeof H->why, "%s", words);
    G->why = why;
    longjmp(G->out, 1);
}

int wolf_seat(void) { return wolf_match() ? wolf_match_seat() : 0; }

/* ------------------------------------------------------------------ the files */

static void *io_mem(void *ctx, size_t n) {
    (void)ctx;
    void *p = H->mem(H->ctx, n);
    if (!p) H->no_memory = true;
    return p;
}
static void io_free(void *ctx, void *p) { (void)ctx; H->mem_free(H->ctx, p); }
static uint32_t io_size(void *ctx, int file) { (void)ctx; return G->size[file]; }
static bool io_read(void *ctx, int file, uint32_t off, void *to, uint32_t n) {
    (void)ctx;
    if (off > G->size[file] || n > G->size[file] - off) return false;
    memcpy(to, G->file[file] + off, n);
    return true;
}

/* ... straight off the card, for wolf_files_check. */
static uint32_t card_size(void *ctx, int file) {
    doom_host_t *h = ctx;
    void *f = h->open(h->ctx, wolf_file[file], false);
    const int n = f ? h->size(h->ctx, f) : 0;
    if (f) h->close(h->ctx, f);
    return n > 0 ? (uint32_t)n : 0;
}
static bool card_read(void *ctx, int file, uint32_t off, void *to, uint32_t n) {
    doom_host_t *h = ctx;
    void *f = h->open(h->ctx, wolf_file[file], false);
    const bool ok = f && h->seek(h->ctx, f, (int)off) && h->read(h->ctx, f, to, (int)n) == (int)n;
    if (f) h->close(h->ctx, f);
    return ok;
}
static void *card_mem(void *ctx, size_t n) { doom_host_t *h = ctx; return h->mem(h->ctx, n); }
static void card_free(void *ctx, void *p) { doom_host_t *h = ctx; h->mem_free(h->ctx, p); }

int wolf_files_check(doom_host_t *h, char *name, size_t namelen) {
    const wolf_io_t io = { h, card_mem, card_free, card_size, card_read };
    wolf_data_t *d = h->mem(h->ctx, sizeof *d);
    int which = 0, r = d ? wolf_data_open(d, &io, &which) : WOLF_DATA_MEMORY;
    if (d) h->mem_free(h->ctx, d);
    if (r != WOLF_DATA_OK && namelen) snprintf(name, namelen, "%s", wolf_file[which]);
    if (r != WOLF_DATA_OK) return r == WOLF_DATA_GONE ? DOOM_WAD_SHORT : r == WOLF_DATA_NOT ? DOOM_WAD_NOT : DOOM_WAD_READ;
    if (namelen) snprintf(name, namelen, "WOLFENSTEIN 3D");
    return DOOM_WAD_OK;
}

static uint32_t sum(uint32_t h, const void *p, size_t n) {
    const uint8_t *b = p;
    while (n--) h = (h ^ *b++) * 16777619u;
    return h;
}

/* A small file of the game's own: n bytes and their sum. */
static bool put_file(const char *name, const void *a, size_t an, const void *b, size_t bn) {
    void *f = H->open(H->ctx, name, true);
    if (!f) return false;
    const uint32_t s = sum(sum(2166136261u, a, an), b, bn);
    bool ok = H->write(H->ctx, f, a, (int)an) == (int)an;
    ok = ok && (!bn || H->write(H->ctx, f, b, (int)bn) == (int)bn);
    ok = ok && H->write(H->ctx, f, &s, 4) == 4;
    return H->close(H->ctx, f) && ok;
}
/* all: every byte of it is there and right; else only its head is read, a, as big as bn says the file goes on. */
static bool get_file(const char *name, void *a, size_t an, void *b, size_t bn, bool all) {
    void *f = H->open(H->ctx, name, false);
    if (!f) return false;
    uint32_t s = 0;
    bool ok = H->size(H->ctx, f) == (int)(an + bn + 4) && H->read(H->ctx, f, a, (int)an) == (int)an;
    if (ok && all) {
        ok = (!bn || H->read(H->ctx, f, b, (int)bn) == (int)bn) && H->read(H->ctx, f, &s, 4) == 4;
        ok = ok && s == sum(sum(2166136261u, a, an), b, bn);
    }
    H->close(H->ctx, f);
    return ok;
}

void wolf_settings_save(void) { put_file(SET_FILE, &G->set, sizeof G->set, NULL, 0); }
void wolf_scores_save(void) { put_file(HIGH_FILE, G->score, sizeof G->score, NULL, 0); }

static void settings(void) {
    wolf_set_t s;
    if (get_file(SET_FILE, &s, sizeof s, NULL, 0, true) && s.magic == SET_MAGIC && s.effects <= WOLF_FX_ADLIB && s.digital <= 1 && s.music <= 1 && s.sense <= 9 && s.full <= 1 && s.light < WOLF_LIGHTS) G->set = s;
    else {
        G->set = (wolf_set_t){ .magic = SET_MAGIC, .effects = WOLF_FX_ADLIB, .digital = 1, .music = 1, .sense = 5, .light = WOLF_LIGHT };
        wolf_match_rules(G->set.rules);
    }
    static const char *const who[SCORES] = { "id software-'92", "Adrian Carmack", "John Carmack", "Kevin Cloud", "Tom Hall", "John Romero", "Jay Wilbur" };
    if (!get_file(HIGH_FILE, G->score, sizeof G->score, NULL, 0, true)) for (int i = 0; i < SCORES; i++) {
        snprintf(G->score[i].name, sizeof G->score[i].name, "%s", who[i]);
        G->score[i].score = 10000;
        G->score[i].floor = 1;
    }
    for (int i = 0; i < SCORES; i++) G->score[i].name[sizeof G->score[i].name - 1] = 0;
    H->sense = G->set.sense;
}

void wolf_slot(char to[13], int slot) { snprintf(to, 13, "SAVE%d.WLF", slot); }

bool wolf_save(const char *name) {
    const wolf_man_t *m = &G->w.man[0];
    wolf_head_t h = { .magic = SAVE_MAGIC, .size = WOLF_GAME_BYTES };
    memcpy(h.ratio, G->ratio, sizeof h.ratio);
    h.score = m->score;
    h.floor = (uint8_t)(G->w.map + 1);
    h.skill = G->w.skill;
    h.health = (uint8_t)m->health;
    return put_file(name, &h, sizeof h, &G->w, WOLF_GAME_BYTES);
}

static bool head(const char *name, wolf_head_t *h) {
    return get_file(name, h, sizeof *h, NULL, WOLF_GAME_BYTES, false) && h->magic == SAVE_MAGIC && h->size == WOLF_GAME_BYTES && h->floor >= 1 && h->floor <= WOLF_MAPS;
}

/* (What is on now is gone either way: the file is as big as the game.) */
bool wolf_load(const char *name) {
    wolf_head_t h;
    if (!head(name, &h)) return false;
    G->live = false;
    if (!get_file(name, &h, sizeof h, &G->w, WOLF_GAME_BYTES, true) || G->w.seats != 1 || G->w.map >= WOLF_MAPS || G->w.play != WOLF_STILL || G->w.demo) return false;
    G->w.evs = 0;
    memcpy(G->ratio, h.ratio, sizeof G->ratio);
    G->live = true;
    return true;
}

void wolf_slots(void) {                                 /* what each line of Load Game and Save Game says */
    wolf_head_t h;
    char name[13];
    if (G->slots) return;
    G->slots = true;
    for (int i = 0; i < SLOTS; i++) {
        wolf_slot(name, i);
        G->slot[i].there = head(name, &h);
        if (G->slot[i].there) { G->slot[i].score = h.score; G->slot[i].floor = h.floor; G->slot[i].health = h.health; }
    }
}

static void own_there(void) {
    wolf_head_t h;
    G->last.there = head(OWN_FILE, &h);
    if (G->last.there) { G->last.score = h.score; G->last.floor = h.floor; }
    H->saved = G->last.there;
}

bool wolf_own_save(void) {
    const bool ok = wolf_save(OWN_FILE);
    if (ok) G->last.ours = true;
    own_there();
    return ok;
}

/* ------------------------------------------------------------------ what happens, felt */

static const doom_rgb_t DARK_ = { 0, 0, 0 };
static void feel_in(int fx, int how, doom_rgb_t tint) { if (H->fx) H->fx(H->ctx, fx, how, tint); }
void wolf_feel(int fx, int how) { feel_in(fx, how, DARK_); }

static wolf_ear_t ear(void) {
    const wolf_ob_t *o = &G->w.ob[G->w.man[wolf_seat()].ob];
    return (wolf_ear_t){ o->x, o->y, o->angle };
}

static int units(int32_t x, int32_t y) {                /* how far from him, as DOOM has it: a tile is 64 */
    const wolf_ear_t e = ear();
    const int32_t dx = x > e.x ? x - e.x : e.x - x, dy = y > e.y ? y - e.y : e.y - y;
    return (dx > dy ? dx + dy / 2 : dy + dx / 2) >> 10;
}

/* The step's events: its sounds, the motor, the lights, a word over the view. */
static void happened(void) {
    const int me = wolf_seat();
    const bool felt = G->live || wolf_match() || G->on == ON_DEMO;
    const wolf_ear_t e = ear();
    static bool pushed;                                 /* against a wall, already in the last step */
    bool pushes = false;
    wolf_snd_ear(wolf_s, &e);
    for (int i = 0; i < G->w.evs; i++) {
        const wolf_ev_t *v = &G->w.ev[i];
        const bool mine = v->who == me, all = v->who == 255;
        const int far = units(v->x, v->y);
        if (v->what == WOLF_EV_SOUND) wolf_snd_at(wolf_s, v->n, &e, v->x, v->y);
        else if (v->what == WOLF_EV_OWN && (mine || all)) wolf_snd_play(wolf_s, v->n);
        if (!felt) continue;
        switch (v->what) {
            case WOLF_EV_SOUND:
                if (v->n == WOLF_SND_OPENDOOR || v->n == WOLF_SND_CLOSEDOOR) wolf_feel(DOOM_FX_DOOR, far);
                break;
            case WOLF_EV_BUMP:
                if (!mine) break;
                if (!pushed) wolf_feel(DOOM_FX_BUMP, 0);
                wolf_feel(DOOM_FX_GRIND, v->n * 2);
                pushes = true;
                break;
            case WOLF_EV_FIRE:
                G->fight = G->beat;
                if (!mine) { feel_in(DOOM_FX_ENEMY, far, DARK_); break; }
                if (v->n == WOLF_KNIFE) wolf_feel(v->x ? DOOM_FX_PUNCH : DOOM_FX_FIST, 0);
                else wolf_feel(v->n == WOLF_PISTOL ? DOOM_FX_PISTOL : DOOM_FX_CHAINGUN, 0);
                break;
            case WOLF_EV_EMPTY:
                if (mine) { wolf_feel(DOOM_FX_EMPTY, 0); wolf_say("no ammo. swipe for another weapon"); }
                break;
            case WOLF_EV_HURT:
                if (mine) wolf_feel(DOOM_FX_HURT, v->n), G->fight = G->beat;
                break;
            case WOLF_EV_DEATH:
                if (mine) feel_in(DOOM_FX_DEATH, 0, v->by < WOLF_SEATS && v->by != me ? wolf_match_colour(v->by) : DARK_);
                break;
            case WOLF_EV_GOT:
                if (!mine) break;
                wolf_feel(v->n == WOLF_T_GOLD ? DOOM_FX_YELLOWKEY : v->n == WOLF_T_SILVER ? DOOM_FX_BLUEKEY :
                          v->n == WOLF_T_MACHINE || v->n == WOLF_T_CHAIN ? DOOM_FX_WEAPON : v->n == WOLF_T_FULL ? DOOM_FX_SPHERE : DOOM_FX_ITEM, 0);
                break;
            case WOLF_EV_LOCKED: if (mine) wolf_feel(DOOM_FX_LOCKED, 0); break;
            case WOLF_EV_SWITCH: if (mine) wolf_feel(DOOM_FX_SWITCH, 0); break;
            case WOLF_EV_PUSH: if (mine) wolf_feel(DOOM_FX_SECRET, 0); break;
            case WOLF_EV_PUSHING: wolf_feel(DOOM_FX_FLOOR, far); break;
            case WOLF_EV_SHOT: feel_in(DOOM_FX_ENEMY, far, DARK_); G->fight = G->beat; break;
            case WOLF_EV_KILL:
                if (v->n == WOLF_IS_MAN) wolf_match_kill(v->who, v->by);
                break;
            case WOLF_EV_BORN: if (mine) wolf_feel(DOOM_FX_TELEPORT, 0); break;
            case WOLF_EV_EXTRA: if (mine) wolf_feel(DOOM_FX_SPHERE, 0); break;
            default: break;
        }
    }
    pushed = pushes;
}

void wolf_say(const char *t) {
    snprintf(G->said, sizeof G->said, "%s", t);
    G->saidAt = G->beat;
}

bool wolf_fights(void) {                                /* something shot or was hit in the last second, or has him in its sight */
    if (G->beat - G->fight < BEATS && G->fight) return true;
    const int me = wolf_seat();
    for (uint16_t i = G->w.first; i != WOLF_NONE; i = G->w.ob[i].next) {
        const wolf_ob_t *o = &G->w.ob[i];
        if ((o->flags & WOLF_F_ATTACK) && (o->seen & (1 << me)) && o->hitpoints > 0) return true;
        if (wolf_match() && G->w.kind >= WOLF_DEATHMATCH && o->is == WOLF_IS_MAN && o->after != me && (o->seen & (1 << me))) return true;
    }
    return false;
}

static bool shown(void) { return G->on == ON_PLAY || G->on == ON_DYING || G->on == ON_DEMO; }       /* a level is on the glass */

/* The two lights: his health on the back, in front the room he is in; the title and its menus burn, and where a match
 * is made both are in this player's colour. */
static void lights(void) {
    static doom_glow_t was[2];
    static bool told;
    doom_glow_t g[2];
    if (!H->glow) return;
    if (!G->beat) told = false;
    const wolf_man_t *m = &G->w.man[wolf_seat()];
    const int seat = wolf_match_made();
    const bool level = (shown() || G->on == ON_DONE || G->on == ON_PSYCHED || G->on == ON_TABLE) && !(G->menu && G->on == ON_DEMO) && seat < 0;
    const doom_vitals_t l = { !level, level && m->health <= 0, m->health, 0, level ? doom_room(doom_lamp(G->room), 235) : DARK_, seat >= 0 ? wolf_match_colour(seat) : DARK_ };
    doom_vitals_glow(&l, g);
    if (told && !memcmp(g, was, sizeof g)) return;
    memcpy(was, g, sizeof g);
    told = true;
    H->glow(H->ctx, g);
}

static void look_round(void) {                          /* what the view is in, for the light in front */
    uint32_t s[3] = { 0, 0, 0 };
    for (int y = 3; y < VIEW_TALL; y += 8) for (int x = (y & 8) / 2; x < WOLF_W; x += 8) {
        const uint8_t *c = wolf_pal + 3 * G->pix[y * WOLF_W + x];
        for (int k = 0; k < 3; k++) s[k] += c[k];
    }
    memcpy(G->room, s, sizeof G->room);
}

/* ------------------------------------------------------------------ the picture */

static uint16_t swapped(int r, int g, int b) {
    const uint16_t c = (uint16_t)((r & 0xf8) << 8 | (g & 0xfc) << 3 | b >> 3);
    return (uint16_t)(c << 8 | c >> 8);
}

/* Lighter for a small screen by day: every colour goes up a soft curve by its light alone, and black stays black. How far
 * it is from grey never grows with that, and is two thirds of the card's: the Recon's glass shows its pure blues and reds
 * far stronger than a PC's tube did. Step 0: the card's own numbers. */
static void light(int step) {
    static const struct { float lift, bend; } k[WOLF_LIGHTS] = { { 0, 1 }, { 0.005f, 0.90f }, { 0.015f, 0.80f }, { 0.03f, 0.71f }, { 0.05f, 0.62f }, { 0.08f, 0.52f }, { 0.11f, 0.43f } };
    for (int i = 0; i < 256; i++) {
        int c[3];
        for (int j = 0; j < 3; j++) c[j] = wolf_pal[3 * i + j] * 255 / 63;
        if (step) {
            const float y = (77 * c[0] + 125 * c[1] + 54 * c[2]) / 65280.0f;             /* (blue counts for more than it does on a lit wall: its stones are to be seen) */
            const float up = k[step].lift * (y < 0.02f ? y / 0.02f : 1) + (1 - k[step].lift) * powf(y, k[step].bend);
            for (int j = 0; j < 3; j++) {
                const float v = 255 * up + (c[j] - 255 * y) * 0.66f;
                c[j] = v < 0 ? 0 : v > 255 ? 255 : (int)(v + 0.5f);
            }
        }
        for (int j = 0; j < 3; j++) G->lit[3 * i + j] = (uint8_t)c[j];
    }
}

/* UpdatePaletteShifts: how red (1 .. 6), how white (8 + 1 .. 3) the glass is. */
static int flash(void) {
    const wolf_man_t *m = &G->w.man[wolf_seat()];
    if (!shown() || G->menu) return 0;
    if (G->on == ON_DYING) return 0;
    if (m->damage > 0) { const int r = m->damage / 10 + 1; return r > 6 ? 6 : r; }
    if (m->bonus > 0) { const int w = m->bonus / 6 + 1; return 8 + (w > 3 ? 3 : w); }
    return 0;
}

void wolf_tint_rgb(int shift, uint8_t rgb[3], int i) {
    int c[3] = { G->lit[3 * i], G->lit[3 * i + 1], G->lit[3 * i + 2] };
    if (shift > 8) { const int n = shift - 8; c[0] += (255 - c[0]) * n / 20; c[1] += (248 - c[1]) * n / 20; c[2] += (0 - c[2]) * n / 20; }
    else if (shift) { c[0] += (255 - c[0]) * shift / 8; c[1] -= c[1] * shift / 8; c[2] -= c[2] * shift / 8; }
    for (int k = 0; k < 3; k++) rgb[k] = (uint8_t)c[k];
}

static void palette(void) {
    const int f = flash();
    if (G->light != G->set.light) { light(G->set.light); G->light = G->set.light; G->tint = -1; }
    if (f == G->tint) return;
    G->tint = (int16_t)f;
    for (int i = 0; i < 256; i++) {
        uint8_t c[3];
        wolf_tint_rgb(f, c, i);
        G->lut[i] = swapped(c[0], c[1], c[2]);
    }
}

static void row_whole(int y, uint16_t *d) {             /* the mean of the rows of a whole picture this one covers */
    const int from = y * PAGE_TALL;
    const int r0 = from / TALL, w0 = TALL - from % TALL, w1 = PAGE_TALL - w0 < TALL ? PAGE_TALL - w0 : TALL, w2 = PAGE_TALL - w0 - w1;
    const uint8_t *a = G->pix + r0 * WOLF_W, *b = w1 > 0 ? a + WOLF_W : a, *c = w2 > 0 ? b + WOLF_W : b;
    for (int x = 0; x < WOLF_W; x++) {
        const uint8_t *p = G->lit + 3 * a[x], *q = G->lit + 3 * b[x], *r = G->lit + 3 * c[x];
        int v[3];
        for (int k = 0; k < 3; k++) v[k] = (p[k] * w0 + q[k] * w1 + r[k] * w2) * 328 >> 16;
        d[x] = swapped(v[0], v[1], v[2]);
    }
}

#include "level_glass.h"
static void wolf_level_map(uint8_t *p) {
    const wolf_ob_t *me=&G->w.ob[G->w.man[wolf_seat()].ob];
    int cx=me->x*5/WOLF_TILE, cy=me->y*5/WOLF_TILE;
    for(int x=0;x<64;x++) for(int y=0;y<64;y++) {
        int a=64+x*5-cx, b=32+y*5-cy;
        if(a < -5 || a>127 || b < -5 || b>63) continue;
        int wall=G->w.tile[x][y];
        if(!wall) continue;
        if(wall&128) { lg_line(p,a,b,a+4,b+4); continue; }
        for(int j=0;j<5;j++) for(int i=0;i<5;i++) lg_pixel(p,a+i,b+j,1);
    }
    lg_player(p,me->angle*0.017453293f);
}
static void __attribute__((optimize("O2"))) emit(void) {        /* the picture to the host, the rows that changed */
    uint32_t rows[(TALL + 31) / 32] = { 0 };
    uint16_t line[WOLF_W], lut[256];
    bool any = false;
    const bool go = H->turn(H->ctx);
    spent(DOOM_T_WAIT);
    if (!go) return;
    palette();
    memcpy(lut, G->lut, sizeof lut);
    for (int y = 0; y < TALL; y++) {
        if (G->as == WHOLE) row_whole(y, line);
        else {
            const uint8_t *s = G->pix + (y + (G->as == ROLLED ? G->roll : 0)) * WOLF_W;
            for (int x = 0; x < WOLF_W; x++) line[x] = lut[s[x]];
        }
        uint16_t *o = H->out + y * WOLF_W;
        if (!memcmp(o, line, sizeof line)) continue;
        memcpy(o, line, sizeof line);
        rows[y >> 5] |= 1u << (y & 31);
        any = true;
    }
    if (H->level_map && shown()) H->level_map(H->ctx,wolf_level_map);
    if (any) H->show(H->ctx, rows);
    H->frames++;
    spent(DOOM_T_ROWS);
}

/* A whole picture under a question: its rows, the nearest ones, so that the question is at its own size. */
static void fit(void) {
    if (G->as == WHOLE) for (int y = 0; y < TALL; y++) memmove(G->pix + y * WOLF_W, G->pix + (y * PAGE_TALL + PAGE_TALL / 2) / TALL * WOLF_W, WOLF_W);
    else if (G->as == ROLLED) memmove(G->pix, G->pix + G->roll * WOLF_W, TALL * WOLF_W);
    G->as = AS_IT_IS;
}

#define NUMBER_BLUE 0x97                /* what the bar's digits stand on */
static void numbers(const wolf_sheet_t *s) {            /* Change View's whole glass: what he has, over the view */
    const wolf_man_t *m = &G->w.man[wolf_seat()];
    char t[12];
    snprintf(t, sizeof t, "%d", m->health > 0 ? m->health : 0);
    int x = 6;
    for (int i = 0; t[i]; i++, x += 8) wolf_put(&G->art, s, WOLF_PIC_N0 + t[i] - '0', x, TALL - 20, NUMBER_BLUE);
    wolf_text(&G->art, s, WOLF_FONT_SMALL, x + 2, TALL - 15, 0x0f, "%");
    snprintf(t, sizeof t, "%d", m->ammo);
    for (int i = 0, n = (int)strlen(t); t[i]; i++) wolf_put(&G->art, s, WOLF_PIC_N0 + t[i] - '0', WOLF_W - 6 - (n - i) * 8, TALL - 20, NUMBER_BLUE);
    if (m->keys & 1) wolf_put(&G->art, s, WOLF_PIC_GOLDKEY, WOLF_W / 2 + 60, TALL - 20, NUMBER_BLUE);
    if (m->keys & 2) wolf_put(&G->art, s, WOLF_PIC_SILVERKEY, WOLF_W / 2 + 72, TALL - 20, NUMBER_BLUE);
}

static void shadowed(const wolf_sheet_t *s, int y, const char *t) {         /* a word over the view, in the middle */
    const int x = (WOLF_W - wolf_text_wide(&G->art, WOLF_FONT_SMALL, t)) / 2;
    wolf_text(&G->art, s, WOLF_FONT_SMALL, x + 1, y + 1, 0, t);
    wolf_text(&G->art, s, WOLF_FONT_SMALL, x, y, 0x0f, t);
}

static void draw_view(bool full);
static void draw_level(void) {
    const bool full = G->set.full;
    if (wolf_match()) {                                 /* (his own turn shows at once, its moves are still to come) */
        wolf_ob_t *const o = &G->w.ob[G->w.man[wolf_seat()].ob];
        const int16_t is = o->angle;
        o->angle = (int16_t)(((is - wolf_match_turned()) % 360 + 360) % 360);
        wolf_look(&G->w, wolf_seat(), &G->spots, G->posts);
        draw_view(full);
        o->angle = is;
    } else draw_view(full);
}

static void draw_view(bool full) {
    const wolf_sheet_t view = { G->pix, full ? TALL - 1 : VIEW_TALL }, all = { G->pix, TALL };
    const int me = wolf_seat();
    const wolf_man_t *m = &G->w.man[me];
    G->as = AS_IT_IS;
    wolf_view(&G->w, &G->d, me, &G->spots, G->posts, &view, G->on == ON_DEMO);
    if (full) {
        memcpy(G->pix + (TALL - 1) * WOLF_W, G->pix + (TALL - 2) * WOLF_W, WOLF_W);
        if (m->health > 0 || G->on != ON_DYING) numbers(&all);
    } else {
        wolf_bar_t b = { m->score, (int16_t)(G->w.map + 1), m->lives, m->health > 0 ? m->health : 0, m->ammo, m->keys, m->weapon, (uint8_t)wolf_face(m) };
        if (wolf_match()) wolf_match_bar(&b);
        wolf_bar(&G->art, &all, VIEW_TALL, &b);
    }
    look_round();
    if (G->said[0] && G->beat - G->saidAt < 3 * BEATS) shadowed(&view, 3, G->said);
    const char *const wait = wolf_match() ? wolf_match_waits() : NULL;
    if (wait) shadowed(&view, VIEW_TALL / 2 - 20, wait);
}

/* The view turns red: every pixel of it once, in the order a chain of 17 bits has them (FizzleFade). */
static void fizzle(int upTo) {
    const int tall = G->set.full ? TALL : VIEW_TALL;
    uint32_t r = 1;
    for (int i = 0; i < upTo; i++) {
        const uint32_t x = r >> 8, y = r & 255;
        r = r & 1 ? (r >> 1) ^ 0x12000 : r >> 1;
        if (x < WOLF_W && y && y <= (uint32_t)tall) G->pix[(y - 1) * WOLF_W + x] = 4;
        if (r == 1) break;
    }
}
#define FIZZ_ALL 131071

static void draw(void) {
    if (G->on == ON_PLAY || G->on == ON_DEMO || G->on == ON_DYING) {
        if (!G->menu) {
            draw_level();
            if (G->on == ON_DYING && G->fizz) fizzle(FIZZ_ALL / 35 * G->fizz + (G->fizz >= 35 ? 100 : 0));
        }
    } else if (!G->menu) wolf_page_draw();
    if (G->menu) { G->as = AS_IT_IS; wolf_menu_draw(); }
    if (G->ask) { fit(); wolf_ask_draw(); }
    if (G->going) { fit(); wolf_hint(G->live && !wolf_match() ? "keep holding: save and exit" : "keep holding: exit"); }
    spent(DOOM_T_VIEW);
    emit();
    if (H->no_memory && G->art.failed) wolf_stop(DOOM_FAILED, "out of memory");
}

/* ------------------------------------------------------------------ the game, in and out of it */

void wolf_go(int on) {
    const int was = G->on;
    G->on = (uint8_t)on;
    G->since = G->beat;
    if (on != ON_DEMO) G->demoAt = NULL;
    wolf_page_open(on, was);
}

void wolf_begin(void) {                                 /* the level from its start: "Get Psyched!" */
    static const int8_t song[WOLF_MAPS] = { WOLF_MUS_GETTHEM, WOLF_MUS_SEARCHN, WOLF_MUS_POW, WOLF_MUS_SUSPENSE, WOLF_MUS_GETTHEM,
                                            WOLF_MUS_SEARCHN, WOLF_MUS_POW, WOLF_MUS_SUSPENSE, WOLF_MUS_WARMARCH, WOLF_MUS_CORNER };
    const int r = wolf_map(&G->d, G->w.map, G->w.plane[0], G->w.plane[1]);
    if (r != WOLF_DATA_OK || !wolf_level(&G->w, G->w.plane[0], G->w.plane[1])) wolf_stop(DOOM_FAILED, "GAMEMAPS.WL1: a level is broken");
    G->fight = 0;
    G->said[0] = 0;
    G->uses = 0;
    G->usewas = G->dry = false;
    G->middle = true;
    wolf_snd_song(wolf_s, song[G->w.map]);
    wolf_look(&G->w, wolf_seat(), &G->spots, G->posts);
    if (!wolf_match()) wolf_go(G->w.demo ? ON_DEMO : ON_PSYCHED);
}

void wolf_game(int kind, int skill) {
    (void)kind;
    wolf_new(&G->w, &(wolf_rules_t){ .seats = 1, .kind = WOLF_SINGLE, .skill = (uint8_t)skill, .monsters = true, .rnd = H->dice ? H->dice(H->ctx) : H->ms(H->ctx) });
    memset(G->ratio, 0, sizeof G->ratio);
    G->live = true;
    wolf_begin();
}

void wolf_end(void) {                                   /* the game that is on is over */
    G->live = false;
    G->menu = M_NONE;
    wolf_go(ON_TITLE);
}

static void demo_begin(void) {                          /* one of the four, by itself */
    uint32_t n = 0;
    if (G->demoChunk) { io_free(NULL, G->demoChunk); G->demoChunk = NULL; }
    G->demoChunk = wolf_chunk(&G->d, WOLF_DEMO0 + G->demo, &n);
    G->demo = (uint8_t)((G->demo + 1) % 4);
    const uint8_t *d = G->demoChunk;
    const uint32_t len = d && n > 8 ? d[1] | (uint32_t)d[2] << 8 : 0;
    if (len < 8 || len > n || d[0] >= WOLF_MAPS) { wolf_go(ON_TITLE); return; }
    G->demoAt = d + 4;
    G->demoEnd = d + len;
    wolf_new(&G->w, &(wolf_rules_t){ .seats = 1, .skill = 3, .map = d[0], .monsters = true, .demo = true });
    wolf_begin();
}

static void demo_tic(void) {                            /* its steps are twice as long: every second beat */
    if ((G->beat - G->since) & 1) return;
    if (G->demoAt + 3 > G->demoEnd || G->w.play != WOLF_STILL) { wolf_go(ON_TITLE); return; }
    const wolf_in_t in[WOLF_SEATS] = { { (int16_t)((int8_t)G->demoAt[1] * 4), (int16_t)((int8_t)G->demoAt[2] * 4), G->demoAt[0] } };
    G->demoAt += 3;
    wolf_step(&G->w, in, 4, &G->spots, 0, NULL);
    wolf_look(&G->w, 0, &G->spots, G->posts);
    happened();
}

/* What his hands do in this step. */
static wolf_in_t hands(const doom_pad_t *p) {
    wolf_in_t in = { 0, 0, 0 };
    in.y = (int16_t)(-p->walk * RUN / 256);
    if (p->side) { in.x = (int16_t)(p->side * RUN / 256); in.buttons |= WOLF_B_STRAFE; }
    else in.x = (int16_t)(p->turn * RUN / 256);
    if (p->fire) in.buttons |= WOLF_B_FIRE;
    if (p->weapon) in.buttons |= p->weapon > 0 ? WOLF_B_NEXT : WOLF_B_PREV;
    G->uses = (uint8_t)(G->uses + p->use > 4 ? 4 : G->uses + p->use);
    const bool use = G->uses && !G->usewas;             /* down for a step, up for one: each press opens once */
    if (use) { G->uses--; in.buttons |= WOLF_B_USE; }
    G->usewas = use;
    return in;
}

static void died(void) {                                /* Died(): one man alone */
    G->live = true;
    wolf_go(ON_DYING);
    G->fizz = 0;
    wolf_snd_song(wolf_s, WOLF_MUS_NONE);
}

static void dying(const doom_pad_t *p) {
    wolf_ob_t *const o = &G->w.ob[G->w.man[0].ob];
    const wolf_ob_t *const k = &G->w.ob[G->w.man[0].killerOb];
    if (!G->fizz) {                                     /* he turns to who it was, by the shorter way */
        const float a = atan2f((float)(o->y - k->y), (float)(k->x - o->x)) * 57.29578f;
        int to = (int)(a < 0 ? a + 360 : a) % 360, left = to - o->angle;
        if (k == o) left = 0;
        left += left < -180 ? 360 : left > 180 ? -360 : 0;
        const int by = left > 4 ? 4 : left < -4 ? -4 : left;
        o->angle = (int16_t)((o->angle + by + 360) % 360);
        wolf_look(&G->w, 0, &G->spots, G->posts);
        if (by) return;
    }
    if (++G->fizz < 35 + 50 && !(G->fizz > 35 && p->any)) return;           /* 70 tics to red, 100 more at most */
    if (wolf_dies(&G->w)) { wolf_begin(); return; }
    G->live = false;                                    /* that was the last one */
    wolf_snd_play(wolf_s, WOLF_SND_GAMEOVER);
    wolf_score_in(G->w.man[0].score, G->w.map + 1);
    wolf_go(ON_SCORES);
}

static void play_tic(const doom_pad_t *p) {
    wolf_in_t in[WOLF_SEATS] = { hands(p) };
    wolf_step(&G->w, in, TICS, &G->spots, 0, G->posts);
    happened();
    switch (G->w.play) {
        case WOLF_DIED: died(); break;
        case WOLF_COMPLETED: case WOLF_SECRET: wolf_feel(DOOM_FX_DONE, 0); wolf_go(ON_DONE); break;
        case WOLF_VICTORY: wolf_feel(DOOM_FX_DONE, 0); wolf_go(ON_WIN); break;
        default: break;
    }
}

/* ------------------------------------------------------------------ the hands */

static void leaves(bool yes) {                          /* "whether to leave", answered */
    if (!yes) return;
    if (G->held && !wolf_match()) G->w.man[0].ammo = G->ammo;               /* (the shots it took to ask are not the game's) */
    G->bye = wolf_us() | 1;
    wolf_stop(DOOM_QUIT, NULL);
}

void wolf_quit(void) {                                  /* the game's own ways to ask it, one after the other */
    static const char *const k[9] = {
        "Dost thou wish to\nleave with such hasty\nabandon?", "Chickening out...\nalready?", "Press USR2 for more carnage.\nPress USR1 to be a weenie.",
        "So, you think you can\nquit this easily, huh?", "Press USR2 to save the world.\nPress USR1 to abandon it in\nits hour of need.",
        "Press USR2 if you are brave.\nPress USR1 to cower in shame.", "Heroes, press USR2.\nWimps, press USR1.",
        "You are at an intersection.\nA sign says, 'Press USR1 to quit.'", "For guns and glory, press USR2.\nFor work and worry, press USR1.",
    };
    const uint32_t r = H->ms(H->ctx) / 7;
    wolf_snd_play(wolf_s, WOLF_SND_SHOOT);
    wolf_ask(k[r % 9], leaves);
}

static void there(bool yes) { if (yes) wolf_stop(DOOM_THERE, NULL); }       /* what the Recon's bar said was tapped */

static int place(void) {
    if (G->ask) return DOOM_AT_ASK;
    if (G->menu) return wolf_menu_place();
    switch (G->on) {
        case ON_PSYCHED: return DOOM_AT_NOWHERE;
        case ON_PLAY: return G->w.man[wolf_seat()].health <= 0 ? DOOM_AT_DEAD : G->w.won != 255 ? DOOM_AT_BETWEEN : DOOM_AT_PLAY;
        case ON_DYING: return DOOM_AT_DEAD;
        case ON_DONE: case ON_WIN: case ON_TABLE: return DOOM_AT_BETWEEN;
        case ON_STORY: return DOOM_AT_MENU;
        case ON_SCORES: return G->live ? DOOM_AT_BETWEEN : DOOM_AT_TITLE;
        default: return DOOM_AT_TITLE;
    }
}

/* A look at the hands. What they do to menus, questions and pages is done at once; true: the rest (p) is the game's. */
bool wolf_hands(doom_pad_t *p) {
    memset(p, 0, sizeof *p);
    const int at = place();
    H->sense = G->set.sense;
    H->pad(H->ctx, at, G->ask ? 0 : G->menu ? wolf_menu_lit() : 0, p);
    G->going = p->going;
    if (p->leave) wolf_stop(DOOM_QUIT, NULL);
    const char *const asks = p->news && H->news ? H->news(H->ctx) : NULL;
    if (asks) {
        wolf_snd_play(wolf_s, WOLF_SND_MOVEGUN2);
        wolf_ask(asks, there);
        return false;
    }
    p->any = (uint8_t)(p->any + p->news);
    if (at != DOOM_AT_PLAY) G->middle = G->middle || G->menu || at == DOOM_AT_TITLE;
    else if (G->middle) {
        G->middle = false;
        H->centre(H->ctx);
        p->walk = p->turn = p->side = 0;                /* (read against the old middle) */
    }
    if (at != DOOM_AT_ASK) {
        G->held = false;
        if (!p->held) G->ammo = G->w.man[wolf_seat()].ammo;
        else if (p->held >= DOOM_QUIT_MS && !(G->on == ON_PLAY && wolf_fights())) {
            G->held = at == DOOM_AT_PLAY;
            wolf_quit();
            return false;
        }
    }
    if (at == DOOM_AT_ASK) { wolf_ask_input(p); return false; }
    if (G->menu) { wolf_menu_input(p); return false; }
    if (at == DOOM_AT_TITLE) {
        if (p->home) wolf_stop(DOOM_QUIT, NULL);
        if (p->any) { wolf_snd_play(wolf_s, WOLF_SND_ESCPRESSED); wolf_menu_open(M_MAIN); }
        return false;
    }
    if ((p->menu || p->home) && G->on != ON_STORY) { wolf_snd_play(wolf_s, WOLF_SND_ESCPRESSED); wolf_menu_open(M_MAIN); return false; }
    return true;
}

/* ------------------------------------------------------------------ a beat */

static void tic(void) {
    doom_pad_t p;
    const bool his = wolf_hands(&p);
    if (G->ask || (G->menu && G->on != ON_PSYCHED)) { G->beat++; H->tics++; if (!(G->beat % 3)) lights(); return; }      /* everything waits */
    switch (G->on) {
        case ON_DEMO: if (G->demoAt) demo_tic(); else demo_begin(); break;
        case ON_PSYCHED:
            if (G->beat == G->since + 2) H->save_failed = !wolf_own_save();      /* (its picture is up while that takes its time) */
            if (G->beat - G->since > 24) wolf_go(ON_PLAY);
            break;
        case ON_PLAY: if (his) play_tic(&p); break;
        case ON_DYING: dying(&p); break;
        default: wolf_page_tic(&p); break;
    }
    if (!(G->beat % 3)) lights();
    G->beat++;
    H->tics++;
}

static void tell(void) {
    H->state = G->menu || G->ask ? DOOM_ST_MENU : G->on == ON_PLAY || G->on == ON_DYING || G->on == ON_PSYCHED ? DOOM_ST_PLAY
             : G->on == ON_DONE || G->on == ON_WIN || G->on == ON_STORY || G->on == ON_TABLE ? DOOM_ST_BETWEEN : DOOM_ST_TITLE;
    H->playing = G->live;
}

static void play(void) {
    uint32_t t0 = H->ms(H->ctx), done = 0;
    for (;;) {
        const int want = H->want(H->ctx);
        if (want == DOOM_LEAVE) return;
        wolf_match_air();
        if (wolf_match()) {
            wolf_match_pass(want == DOOM_HOLD);
            tell();
            t0 = H->ms(H->ctx), done = 0;
            continue;
        }
        const uint32_t now = H->ms(H->ctx), due = (now - t0) * BEATS / 1000;
        if (want == DOOM_HOLD || due <= done) {
            if (want == DOOM_HOLD) t0 = now, done = 0;
            H->nap(H->ctx, want == DOOM_HOLD ? 20 : 2);
            continue;
        }
        uint32_t n = due - done;
        if (n > 4) n = 4;                               /* behind: the time lost stays lost */
        done = due;
        while (done >= BEATS) done -= BEATS, t0 += 1000;
        wolf_turn((int)n);
        H->nap(H->ctx, 1);                              /* the core's idle task too */
    }
}

void wolf_turn(int n) {                                 /* n beats, and the picture after them */
    const uint32_t a = wolf_us();
    spent(-1);
    while (n-- > 0) {
        const uint8_t was = G->on;
        tic();
        if (G->on != was) break;
    }
    const uint32_t b = wolf_us();
    spent(DOOM_T_TICS);
    draw();
    const uint32_t c = wolf_us();
    if (b - a > H->tic_us) H->tic_us = b - a;
    if (c - b > H->draw_us) H->draw_us = c - b;
    tell();
}

void wolf_draw(void) { draw(); }
void wolf_lights(void) { if (!(G->beat % 3)) lights(); }
void wolf_happened(void) { happened(); }
wolf_in_t wolf_steers(const doom_pad_t *p) { return hands(p); }

/* ------------------------------------------------------------------ in and out */

static void load(void) {
    for (int i = 0; i < WOLF_FILES; i++) {
        void *f = H->open(H->ctx, wolf_file[i], false);
        const int n = f ? H->size(H->ctx, f) : 0;
        if (f) H->close(H->ctx, f);
        if (n <= 0 || n > 2000000) { H->card_failed = !f; wolf_stop(DOOM_FAILED, wolf_file[i]); }
        G->size[i] = (uint32_t)n;
    }
    for (int i = 0; i < WOLF_FILES; i++) {
        G->file[i] = H->mem(H->ctx, G->size[i]);
        if (!G->file[i]) { H->no_memory = true; wolf_stop(DOOM_FAILED, "out of memory"); }
        void *f = H->open(H->ctx, wolf_file[i], false);
        bool ok = f != NULL;
        for (uint32_t at = 0; ok && at < G->size[i];) {
            const uint32_t n = G->size[i] - at < 32768 ? G->size[i] - at : 32768;
            ok = H->read(H->ctx, f, G->file[i] + at, (int)n) == (int)n;
            at += n;
            H->read_bytes += n;
            H->reads++;
            if (H->want(H->ctx) == DOOM_LEAVE) { H->close(H->ctx, f); wolf_stop(DOOM_LEFT, NULL); }
            H->nap(H->ctx, 1);
        }
        if (f) H->close(H->ctx, f);
        if (!ok) { H->card_failed = true; wolf_stop(DOOM_FAILED, wolf_file[i]); }
    }
    const wolf_io_t io = { NULL, io_mem, io_free, io_size, io_read };
    int which = 0;
    const int r = wolf_data_open(&G->d, &io, &which);
    if (r != WOLF_DATA_OK) wolf_stop(DOOM_FAILED, wolf_file[which]);
    G->d.swap = G->file[WOLF_VSWAP];
    G->art.d = &G->d;
    if (!wolf_figures_ok(&G->d)) wolf_stop(DOOM_FAILED, wolf_file[WOLF_VSWAP]);
}

/* The way out: the game as it stands, saved. Dying, or between two levels: the level again, or the next one, from its
 * start. */
static void leave(void) {
    wolf_match_leave();
    wolf_settings_save();
    H->save_failed = false;
    if (!G->live) return;
    if (G->on == ON_DYING || G->w.play == WOLF_DIED) {
        if (!wolf_dies(&G->w)) return;
        wolf_begin();
    } else if (G->on == ON_DONE) {
        wolf_tally_end();
        wolf_next(&G->w);
        wolf_begin();
    } else if (G->on == ON_WIN || G->on == ON_STORY || G->on == ON_SCORES || G->w.play != WOLF_STILL || G->w.won != 255) return;
    H->save_failed = !wolf_own_save();
}

static void last_word(void) {                           /* what was still to be heard, for a second and a half at most */
    doom_pad_t p;
    H->pad(H->ctx, DOOM_AT_BETWEEN, 0, &p);
    while (G->bye && H->snd && wolf_snd_on(wolf_s) && (int32_t)(wolf_us() - G->bye) < 1500000 && H->want(H->ctx) == DOOM_GO) {
        H->nap(H->ctx, 20);
        H->pad(H->ctx, DOOM_AT_BETWEEN, 0, &p);
        if (p.any || p.menu || p.home) break;
    }
}

int wolf_port_run(doom_host_t *h) {
    H = h;
    h->why[0] = 0;
    h->card_failed = h->no_memory = h->saved = h->save_failed = false;
    h->state = DOOM_ST_LOADING;
    G = h->mem(h->ctx, sizeof *G);
    wolf_s = G ? h->mem(h->ctx, sizeof *wolf_s) : NULL;
    if (!wolf_s) {
        if (G) h->mem_free(h->ctx, G);
        G = NULL;
        h->no_memory = true;
        snprintf(h->why, sizeof h->why, "out of memory");
        return DOOM_FAILED;
    }
    memset(G, 0, sizeof *G);
    G->mine = -1;
    memset(wolf_s, 0, sizeof *wolf_s);
    G->why = DOOM_LEFT;
    G->light = G->tint = -1;
    G->w.won = 255;
    G->w.first = G->w.last = WOLF_NONE;
    if (!setjmp(G->out)) {
        settings();
        load();
        own_there();
        wolf_match_open();
        wolf_snd_open(wolf_s, H->snd, H->snd_hold, H->ctx, &G->d, G->file[WOLF_AUDIOT]);
        wolf_snd_set(wolf_s, G->set.effects, G->set.digital, G->set.music);
        wolf_go(ON_PC13);
        play();
    }
    const int why = G->why;
    if (why != DOOM_FAILED) {
        if (!setjmp(G->out)) leave();
        else h->save_failed = true;
        h->why[0] = 0;
        if (why == DOOM_QUIT) last_word();
    } else if (!setjmp(G->out)) wolf_match_leave();
    wolf_match_close();
    if (h->air) h->air(h->ctx, false);
    wolf_snd_close(wolf_s);
    wolf_text_close();
    if (G->demoChunk) io_free(NULL, G->demoChunk);
    wolf_art_free(&G->art);
    for (int i = 0; i < WOLF_FILES; i++) if (G->file[i]) h->mem_free(h->ctx, G->file[i]);
    h->mem_free(h->ctx, wolf_s);
    h->mem_free(h->ctx, G);
    G = NULL;
    wolf_s = NULL;
    return why;
}
