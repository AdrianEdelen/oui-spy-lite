/**
 * wolf_page.c - Wolfenstein 3D's pages on the Recon: the round it goes by itself (the PC-13 page, the title, the
 * credits, the high scores), the tally of a level, "you win!", and the pages to read (Read This!, the end of the story).
 * Their words, pictures, colours and sounds are the original's; what did not fit into 147 rows is closer together, and
 * the pages to read are rolled.
 *
 * WL_INTER, WL_TEXT. Wolfenstein 3D, (C) 1992 Id Software, Inc.; Wolf4SDL (C) 2007-2011 Moritz "Ripper" Kroll;
 * Intenseflow (C) 2010-2026 Fabian Greffrath. GPL, version 2 or any later one (LICENSE).
 */
#include "wolf_int.h"

#include <ctype.h>
#include <stdlib.h>

#define SECS(s) ((uint32_t)((s) * BEATS))

/* ------------------------------------------------------------------ the big letters (Write) */

static int big_wide(char c) { return c == '!' || c == '\'' || c == ':' ? 8 : 16; }

void wolf_big(const wolf_sheet_t *s, int x, int y, const char *t) {
    for (; *t; x += big_wide(*t++)) {
        const int c = toupper((unsigned char)*t);
        const int pic = c >= '0' && c <= '9' ? WOLF_PIC_NUM0 + c - '0' : c >= 'A' && c <= 'Z' ? WOLF_PIC_A + c - 'A' :
                        c == '%' ? WOLF_PIC_PERCENT : c == '!' ? WOLF_PIC_EXPOINT : c == '\'' ? WOLF_PIC_APOSTROPHE : c == ':' ? WOLF_PIC_COLON : 0;
        if (pic) wolf_put(&G->art, s, pic, x, y, -1);
    }
}

static void big_to(const wolf_sheet_t *s, int right, int y, int32_t n) {       /* a number that ends there */
    char t[12];
    snprintf(t, sizeof t, "%ld", (long)n);
    wolf_big(s, right - 16 * (int)strlen(t), y, t);
}

/* ------------------------------------------------------------------ the high scores */

int wolf_score_in(int32_t score, int floor) {
    G->mine = -1;
    for (int i = 0; i < SCORES; i++) {
        const wolf_score_t *s = &G->score[i];
        if (score < s->score || (score == s->score && floor <= s->floor)) continue;
        memmove(&G->score[i + 1], &G->score[i], sizeof *G->score * (size_t)(SCORES - 1 - i));
        wolf_score_t *n = &G->score[i];
        memset(n, 0, sizeof *n);
        snprintf(n->name, sizeof n->name, "%s", H->name[0] ? H->name : "Recon");
        n->score = score;
        n->floor = (int16_t)floor;
        G->mine = (int8_t)i;
        wolf_scores_save();
        break;
    }
    return G->mine;
}

void wolf_scores_draw(const wolf_sheet_t *s) {
    wolf_fill(s, 0, 0, WOLF_W, s->tall, 0x29);
    wolf_fill(s, 0, 10, WOLF_W, 24, 0);
    wolf_fill(s, 0, 32, WOLF_W, 1, 0x2c);
    wolf_put(&G->art, s, WOLF_PIC_HIGHSCORES, 48, 0, -1);
    wolf_put(&G->art, s, WOLF_PIC_C_NAME, 32, 58, -1);
    wolf_put(&G->art, s, WOLF_PIC_C_LEVEL, 160, 58, -1);
    wolf_put(&G->art, s, WOLF_PIC_C_SCORE, 224, 58, -1);
    for (int i = 0; i < SCORES; i++) {
        const wolf_score_t *n = &G->score[i];
        const int y = 69 + i * 11;
        const uint8_t c = i == G->mine ? 0x47 : 15;
        char t[2][12];
        snprintf(t[0], sizeof t[0], "%d", n->floor);
        snprintf(t[1], sizeof t[1], "%ld", (long)n->score);
        for (int k = 0; k < 2; k++) for (char *p = t[k]; *p; p++) if (*p >= '0' && *p <= '9') *p = (char)(*p - '0' + 129);       /* (digits as wide as one another) */
        wolf_text(&G->art, s, WOLF_FONT_SMALL, 32, y, c, n->name);
        wolf_text(&G->art, s, WOLF_FONT_SMALL, 176 - wolf_text_wide(&G->art, WOLF_FONT_SMALL, t[0]), y, c, t[0]);
        wolf_text(&G->art, s, WOLF_FONT_SMALL, 264 - wolf_text_wide(&G->art, WOLF_FONT_SMALL, t[1]), y, c, t[1]);
    }
}

/* ------------------------------------------------------------------ a level's tally (LevelCompleted) */

static const uint16_t k_par[8] = { 90, 120, 120, 210, 180, 180, 150, 150 };
enum { T_START, T_BONUS, T_KILL, T_SECRET, T_TREASURE, T_DONE };

static bool special(void) { return G->w.map >= 8; }                         /* the secret floor: no times, 15,000 */
static int percent(int n, int of) { return of > 0 ? n * 100 / of : 0; }

static void tally_begin(void) {
    memset(&G->tally, 0, sizeof G->tally);
    const uint32_t secs = G->w.time / 70;
    G->tally.r = (wolf_ratio_t){ (uint8_t)percent(G->w.kills, G->w.killsAll), (uint8_t)percent(G->w.secrets, G->w.secretsAll),
                                 (uint8_t)percent(G->w.treasures, G->w.treasuresAll), (uint16_t)(secs > 99 * 60 ? 99 * 60 : secs) };
    if (special()) { G->tally.bonus = 15000; G->tally.stage = T_DONE; }
    else {
        const int par = k_par[G->w.map];
        G->tally.left = G->w.time < (uint32_t)par * 70 ? par - (int)G->tally.r.secs : 0;
        G->ratio[G->w.map] = G->tally.r;
    }
    G->tally.until = G->beat + SECS(0.6);
}

static int32_t whole_bonus(void) {
    if (special()) return 15000;
    const wolf_ratio_t *r = &G->tally.r;
    return (int32_t)G->tally.left * 500 + ((r->kill == 100) + (r->secret == 100) + (r->treasure == 100)) * 10000;
}

void wolf_tally_end(void) {                             /* all at once, and the points to the man (in co-op to each of them) */
    if (G->tally.done) return;
    G->tally.done = true;
    G->tally.stage = T_DONE;
    G->tally.bonus = whole_bonus();
    for (int i = 0; i < WOLF_SEATS; i++) if (G->w.man[i].in) wolf_points(&G->w, i, G->tally.bonus);
}

bool wolf_tally_shown(void) { return G->tally.stage == T_DONE; }

static int row_to(void) {                               /* the row that counts: how far */
    switch (G->tally.stage) {
        case T_BONUS: return G->tally.left;
        case T_KILL: return G->tally.r.kill;
        case T_SECRET: return G->tally.r.secret;
        default: return G->tally.r.treasure;
    }
}

/* One row after the other counts up, with a tick every so often that has to be over before it goes on. */
static void tally_tic(const doom_pad_t *p) {
    const uint32_t in = G->beat - G->since;
    if (wolf_match() && (G->tally.stage == T_DONE || p->any)) {     /* (the points come as all of them go on) */
        if (G->tally.stage != T_DONE) wolf_feel(DOOM_FX_ROW, 0);
        G->tally.stage = T_DONE;
        G->tally.bonus = whole_bonus();
        return;
    }
    if (G->tally.stage == T_DONE) {
        if (!G->tally.done) { wolf_tally_end(); return; }
        if (p->any && in > SECS(0.5)) { wolf_next(&G->w); wolf_begin(); }
        return;
    }
    if (p->any) {
        wolf_tally_end();
        wolf_feel(DOOM_FX_ROW, 0);
        return;
    }
    if ((int32_t)(G->beat - G->tally.until) < 0) return;
    const int to = row_to();
    if (G->tally.stage == T_START || G->tally.part) {   /* the next row */
        G->tally.part = 0;
        G->tally.stage++;
        G->tally.count = 0;
        if (G->tally.stage == T_BONUS && !G->tally.left) G->tally.stage = T_KILL;
        return;
    }
    const bool bonus = G->tally.stage == T_BONUS;
    const int was = G->tally.count;
    G->tally.count = was + 2 > to ? to : was + 2;
    if (bonus) G->tally.bonus = G->tally.count * 500;
    if (G->tally.count < to) {
        if (was / 10 != G->tally.count / 10 || !was) {
            const int ms = wolf_snd_play(wolf_s, WOLF_SND_ENDBONUS1);
            wolf_feel(DOOM_FX_TICK, 0);
            G->tally.until = G->beat + (uint32_t)(ms * BEATS / 1000);
        }
        return;
    }
    int snd = WOLF_SND_ENDBONUS2;                       /* it is there */
    if (!bonus && to == 100) { G->tally.bonus += 10000; snd = WOLF_SND_PERCENT100; }
    else if (!to) snd = WOLF_SND_NOBONUS;
    const int ms = wolf_snd_play(wolf_s, snd);
    wolf_feel(to ? DOOM_FX_ROW : DOOM_FX_TICK, 0);
    G->tally.part = 1;
    G->tally.until = G->beat + (uint32_t)((ms > 250 ? ms : 250) * BEATS / 1000);
}

static void breathes(const wolf_sheet_t *s, int y) { wolf_put(&G->art, s, (G->beat - G->since) * TICS / 35 & 1 ? WOLF_PIC_GUY2 : WOLF_PIC_GUY, 0, y, -1); }

static void clock(char to[8], int secs) { snprintf(to, 8, "%02d:%02d", secs / 60 % 100, secs % 60); }

static void tally_draw(const wolf_sheet_t *s) {
    char t[8];
    wolf_fill(s, 0, 0, WOLF_W, TALL, 0x7f);
    breathes(s, 2);
    if (special()) {
        wolf_big(s, 112, 24, "secret floor");
        wolf_big(s, 112, 42, " completed!");
        wolf_big(s, 120, 84, "15000 bonus!");
        return;
    }
    wolf_big(s, 112, 2, "floor");
    big_to(s, 208 + (G->w.map >= 9 ? 32 : 16), 2, G->w.map + 1);
    wolf_big(s, 112, 19, "completed");
    wolf_big(s, 112, 40, "bonus");
    big_to(s, 288, 40, G->tally.bonus);
    wolf_big(s, 128, 59, "time");
    clock(t, G->tally.r.secs);
    wolf_big(s, 208, 59, t);
    wolf_big(s, 144, 76, "par");
    clock(t, k_par[G->w.map]);
    wolf_big(s, 208, 76, t);
    static const struct { const char *name; int16_t x, y; } k[3] = { { "kill ratio", 72, 95 }, { "secret ratio", 40, 112 }, { "treasure ratio", 8, 129 } };
    const uint8_t v[3] = { G->tally.r.kill, G->tally.r.secret, G->tally.r.treasure };
    for (int i = 0; i < 3; i++) {
        const int on = T_KILL + i, n = G->tally.stage > on ? v[i] : G->tally.stage == on ? G->tally.count : 0;
        wolf_big(s, k[i].x, k[i].y, k[i].name);
        big_to(s, 296, k[i].y, n);
        wolf_big(s, 296, k[i].y, "%");
    }
}

/* ------------------------------------------------------------------ out of the castle (Victory) */

static void win_draw(const wolf_sheet_t *s) {
    int sum[3] = { 0, 0, 0 }, secs = 0;
    char t[8];
    for (int i = 0; i < 8; i++) {
        sum[0] += G->ratio[i].kill;
        sum[1] += G->ratio[i].secret;
        sum[2] += G->ratio[i].treasure;
        secs += G->ratio[i].secs;
    }
    wolf_fill(s, 0, 0, WOLF_W, TALL, 0x7f);
    wolf_put(&G->art, s, WOLF_PIC_BJWINS, 8, 2, -1);
    wolf_big(s, 144, 2, "you win!");
    wolf_big(s, 112, 24, "total time");
    if (secs >= 6000) secs = 99 * 60 + 99;
    if (secs == 99 * 60 + 99) snprintf(t, sizeof t, "99:99"); else clock(t, secs);
    wolf_big(s, 113, 42, t);
    wolf_big(s, 112, 66, "averages");
    static const struct { const char *name; int16_t x, y; } k[3] = { { "kill", 112, 92 }, { "secret", 80, 110 }, { "treasure", 48, 128 } };
    for (int i = 0; i < 3; i++) {
        wolf_big(s, k[i].x, k[i].y, k[i].name);
        big_to(s, 240, k[i].y, sum[i] / 8);
        wolf_big(s, 240, k[i].y, "%");
    }
}

/* ------------------------------------------------------------------ pages to read (WL_TEXT) */

#define ROWS    15
#define ROW     10
#define TOP     16
#define EDGE    16
#define BLANK   7
#define BACK    0x11

static const char *find_page(const char *from, int way) {       /* the next ^P from there on, or the one before it */
    if (way > 0) {
        for (const char *c = from; c + 1 < G->textEnd; c++) {
            if (*c != '^') continue;
            if (toupper((unsigned char)c[1]) == 'P') return c;
            if (toupper((unsigned char)c[1]) == 'E') return NULL;
        }
        return NULL;
    }
    for (const char *c = from; c >= G->text; c--) if (*c == '^' && c + 1 < G->textEnd && toupper((unsigned char)c[1]) == 'P') return c;
    return NULL;
}

void wolf_text_open(int chunk) {
    uint32_t n = 0;
    wolf_text_close();
    G->textChunk = wolf_chunk(&G->d, chunk, &n);
    if (!G->textChunk) wolf_stop(DOOM_FAILED, G->d.io.mem && H->no_memory ? "out of memory" : "VGAGRAPH.WL1: a text is broken");
    G->text = (const char *)G->textChunk;
    G->textEnd = G->text + n;
    G->page = find_page(G->text, 1);
    G->pageNo = 1;
    G->pagesN = 0;
    for (const char *c = G->page; c; c = find_page(c + 2, 1)) G->pagesN++;
    G->roll = 0;
    G->pageAt = G->beat;
}

void wolf_text_close(void) {
    if (G->textChunk) H->mem_free(H->ctx, G->textChunk);
    G->textChunk = NULL;
    G->text = G->textEnd = G->page = NULL;
}

#define ROLL (PAGE_TALL - TALL)
bool wolf_text_turn(int way) {
    if (!G->page) return false;
    if (way > 0 && !G->roll) { G->roll = ROLL; return true; }
    if (way < 0 && G->roll) { G->roll = 0; return true; }
    const char *to = way > 0 ? find_page(G->page + 2, 1) : G->page > G->text ? find_page(G->page - 1, -1) : NULL;
    if (!to) return false;
    G->page = to;
    G->pageNo = (uint8_t)(G->pageNo + (way > 0 ? 1 : -1));
    G->roll = way > 0 ? 0 : ROLL;
    G->pageAt = G->beat;
    return true;
}

/* What the hands do on such a page. 1: past its last one, -1: out of it. */
int wolf_text_input(const doom_pad_t *p) {
    int way = p->step;
    if (p->x >= 0 && !G->finger) way = p->y >= TALL / 2 ? 1 : -1;       /* a touch low down: on; high up: back */
    G->finger = p->x >= 0;
    if (p->home || p->back) return -1;
    if (!way && p->pick) way = 1;
    if (!way) return 0;
    if (!wolf_text_turn(way > 0 ? 1 : -1)) return way > 0 ? 1 : 0;
    wolf_feel(DOOM_FX_MOVE, 0);
    return 0;
}

static int number(const char **c) {
    const char *p = *c;
    int n = 0;
    while (p < G->textEnd && !isdigit((unsigned char)*p)) p++;
    while (p < G->textEnd && isdigit((unsigned char)*p)) n = n < 10000 ? n * 10 + *p++ - '0' : (p++, n);
    *c = p;
    return n;
}
static void to_line_end(const char **c) { while (*c < G->textEnd && *(*c)++ != '\n') { } }
static int hex(char c) { c = (char)toupper((unsigned char)c); return c >= '0' && c <= '9' ? c - '0' : c >= 'A' && c <= 'F' ? c - 'A' + 10 : 0; }
static bool a_pic(int n) { return n >= WOLF_PICS && n < WOLF_PICS + 144; }

void wolf_text_draw(void) {
    const wolf_sheet_t s = { G->pix, PAGE_TALL };
    int16_t left[ROWS], right[ROWS];
    int x = EDGE, row = 0;
    uint8_t colour = 0;
    G->as = ROLLED;
    wolf_fill(&s, 0, 0, WOLF_W, PAGE_TALL, BACK);
    wolf_put(&G->art, &s, WOLF_PIC_TOP, 0, 0, -1);
    wolf_put(&G->art, &s, WOLF_PIC_LEFT, 0, 8, -1);
    wolf_put(&G->art, &s, WOLF_PIC_RIGHT, 312, 8, -1);
    wolf_put(&G->art, &s, WOLF_PIC_BOTTOM, 8, 176, -1);
    for (int i = 0; i < ROWS; i++) { left[i] = EDGE; right[i] = WOLF_W - EDGE; }
    const char *c = G->page, *const end = G->textEnd;
    if (!c) return;
    to_line_end(&c);                                    /* ^P */
    while (c < end && row < ROWS) {
        const unsigned char k = (unsigned char)*c;
        if (k == '^' && c + 1 < end) {
            const int what = toupper((unsigned char)c[1]);
            c += 2;
            if (what == 'P' || what == 'E') break;
            else if (what == ';') to_line_end(&c);
            else if (what == 'C') { if (c + 2 <= end) { colour = (uint8_t)(hex(c[0]) << 4 | hex(c[1])); c += 2; } }
            else if (what == '>') x = 160;
            else if (what == 'L') {
                const int y = number(&c);
                row = y < TOP ? 0 : (y - TOP) / ROW;
                x = number(&c);
                to_line_end(&c);
            } else if (what == 'B') {
                const int y = number(&c), bx = number(&c), w = number(&c), h = number(&c);
                wolf_fill(&s, bx, y, w, h, BACK);
                to_line_end(&c);
            } else if (what == 'T') {
                const int y = number(&c), px = number(&c), pic = number(&c), wait = number(&c);
                if (a_pic(pic) && (G->beat - G->pageAt) * TICS >= (uint32_t)wait) wolf_put(&G->art, &s, pic, px & ~7, y, -1);
                to_line_end(&c);
            } else if (what == 'G') {
                const int y = number(&c), px = number(&c), pic = number(&c);
                int w = 0, h = 0;
                to_line_end(&c);
                if (!a_pic(pic) || !wolf_pic(&G->art, pic, &w, &h)) continue;
                wolf_put(&G->art, &s, pic, px & ~7, y, -1);
                const bool rightSide = px + w / 2 > WOLF_W / 2;
                int from = (y - TOP) / ROW, to = (y + h - TOP) / ROW;
                from = from < 0 ? 0 : from;
                to = to >= ROWS ? ROWS - 1 : to;
                for (int i = from; i <= to; i++) if (rightSide) right[i] = (int16_t)(px - 8); else left[i] = (int16_t)(px + w + 8);
                if (x < left[row]) x = left[row];
            }
            continue;
        }
        if (k == '\t') { x = (x + 8) & ~7; c++; continue; }
        if (k <= ' ') {
            if (k == '\n' && ++row < ROWS) x = left[row];
            c++;
            continue;
        }
        char word[81];
        int n = 0;
        while (c < end && (unsigned char)*c > ' ' && n < 80 && !(n && *c == '^')) word[n++] = *c++;
        word[n] = 0;
        const int wide = wolf_text_wide(&G->art, WOLF_FONT_SMALL, word);
        while (x + wide > right[row] && x > left[row]) {
            if (++row == ROWS) break;
            x = left[row];
        }
        if (row == ROWS) break;
        x = wolf_text(&G->art, &s, WOLF_FONT_SMALL, x, TOP + row * ROW, colour, word);
        while (c < end && *c == ' ') { x += BLANK; c++; }
    }
    char t[20];
    snprintf(t, sizeof t, "pg %d of %d", G->pageNo, G->pagesN);
    wolf_text(&G->art, &s, WOLF_FONT_SMALL, 213, 183, 0x4f, t);
}

/* ------------------------------------------------------------------ which one is up */

void wolf_page_open(int on, int was) {
    switch (on) {
        case ON_PC13: case ON_TITLE: case ON_CREDITS: wolf_snd_song(wolf_s, on == ON_PC13 ? WOLF_MUS_NONE : WOLF_MUS_NAZI_NOR); break;
        case ON_SCORES:
            G->ended = was != ON_CREDITS;               /* a game was played */
            if (!G->ended) G->mine = -1;
            wolf_snd_song(wolf_s, G->ended ? WOLF_MUS_ROSTER : WOLF_MUS_NAZI_NOR);
            break;
        case ON_DONE: wolf_snd_song(wolf_s, WOLF_MUS_ENDLEVEL); tally_begin(); break;
        case ON_WIN: wolf_snd_song(wolf_s, WOLF_MUS_URAHERO); break;
        case ON_STORY: wolf_text_open(WOLF_TEXT_END); G->finger = true; break;
        case ON_TABLE: wolf_snd_song(wolf_s, WOLF_MUS_ENDLEVEL); break;
        default: break;
    }
}

void wolf_page_tic(const doom_pad_t *p) {
    const uint32_t in = G->beat - G->since;
    switch (G->on) {
        case ON_PC13: if (in > SECS(2.5)) wolf_go(ON_TITLE); break;
        case ON_TITLE:
            if (!G->started && in > SECS(2.5)) { G->started = true; wolf_menu_open(M_MAIN); }
            else if (in > SECS(15)) wolf_go(ON_CREDITS);
            break;
        case ON_CREDITS: if (in > SECS(10)) wolf_go(ON_SCORES); break;
        case ON_SCORES: if (in > SECS(G->ended ? 20 : 10)) wolf_go(G->ended ? ON_TITLE : ON_DEMO); break;
        case ON_DONE: tally_tic(p); break;
        case ON_WIN: if (p->any && in > SECS(1)) wolf_go(ON_STORY); break;
        case ON_STORY:
            if (wolf_text_input(p) > 0) {               /* (past the last one; a hold goes to the menu as everywhere) */
                wolf_text_close();
                G->live = false;
                wolf_score_in(G->w.man[0].score, G->w.map + 1);
                wolf_go(ON_SCORES);
            }
            break;
        default: break;
    }
}

void wolf_page_draw(void) {
    const wolf_sheet_t whole = { G->pix, PAGE_TALL }, s = { G->pix, TALL };
    G->as = AS_IT_IS;
    switch (G->on) {
        case ON_PC13:
            G->as = WHOLE;
            wolf_fill(&whole, 0, 0, WOLF_W, PAGE_TALL, 0x82);
            wolf_put(&G->art, &whole, WOLF_PIC_PC13, 216, 110, -1);
            break;
        case ON_TITLE: G->as = WHOLE; wolf_put(&G->art, &whole, WOLF_PIC_TITLE, 0, 0, -1); break;
        case ON_CREDITS: G->as = WHOLE; wolf_put(&G->art, &whole, WOLF_PIC_CREDITS, 0, 0, -1); break;
        case ON_SCORES: wolf_scores_draw(&s); break;
        case ON_PSYCHED: {                              /* "Get Psyched!", and its bar */
            int n = (int)(G->beat - G->since) * 214 / 22;
            n = n > 214 ? 214 : n;
            wolf_fill(&s, 0, 0, WOLF_W, TALL, 0x7f);
            const int x = (WOLF_W - 224) / 2, y = (TALL - 48) / 2;
            wolf_put(&G->art, &s, WOLF_PIC_PSYCHED, x, y, -1);
            wolf_fill(&s, x + 5, y + 45, 214, 2, 0);
            wolf_fill(&s, x + 5, y + 45, n, 2, 0x37);
            wolf_fill(&s, x + 5, y + 45, n > 1 ? n - 1 : 0, 1, 0x32);
            break;
        }
        case ON_DONE: tally_draw(&s); break;
        case ON_WIN: win_draw(&s); break;
        case ON_STORY: wolf_text_draw(); break;
        case ON_TABLE: wolf_match_table(&s); break;
        default: wolf_fill(&s, 0, 0, WOLF_W, TALL, 0); break;
    }
}
