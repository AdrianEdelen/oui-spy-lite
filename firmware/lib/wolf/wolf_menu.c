/**
 * wolf_menu.c - Wolfenstein 3D's menus and questions on the Recon: the same pages, words, pictures and sounds, laid out
 * anew for 147 rows, with lines a finger can meet. The two buttons and a finger work them as they do DOOM's
 * (doom_ctl.h): USR1 up, USR2 down, held picks; a finger lights the line it is on, held picks; USR1 held for two
 * seconds goes back.
 *
 * WL_MENU. Wolfenstein 3D, (C) 1992 Id Software, Inc.; Wolf4SDL (C) 2007-2011 Moritz "Ripper" Kroll; Intenseflow
 * (C) 2010-2026 Fabian Greffrath. GPL, version 2 or any later one (LICENSE).
 */
#include "wolf_int.h"

/* The menus' colours. */
enum { BORD = 0x29, BORD2 = 0x23, DEACTIVE = 0x2b, BKGD = 0x2d, STRIPE = 0x2c, READC = 0x4a, READH = 0x47, VIEWC = 0x7f, TEXTC = 0x17, LIGHTC = 0x13 };

#define HINT_Y (TALL - 10)

typedef struct { int16_t x, y, w, h; } cell_t;

/* ------------------------------------------------------------------ pieces */

static void outline(const wolf_sheet_t *s, int x, int y, int w, int h, uint8_t c1, uint8_t c2) {
    wolf_fill(s, x, y, w + 1, 1, c2);
    wolf_fill(s, x, y, 1, h + 1, c2);
    wolf_fill(s, x, y + h, w + 1, 1, c1);
    wolf_fill(s, x + w, y, 1, h + 1, c1);
}

void wolf_window(const wolf_sheet_t *s, int x, int y, int w, int h) {
    wolf_fill(s, x, y, w, h, BKGD);
    outline(s, x, y, w, h, BORD2, DEACTIVE);
}

static void page(const wolf_sheet_t *s, int plate, int x) {     /* the red, and a plate with its stripe */
    wolf_fill(s, 0, 0, WOLF_W, TALL, BORD);
    if (!plate) return;
    wolf_fill(s, 0, 10, WOLF_W, 24, 0);
    wolf_fill(s, 0, 32, WOLF_W, 1, STRIPE);
    wolf_put(&G->art, s, plate, x, 0, -1);
}

static void middle(const wolf_sheet_t *s, int font, int y, uint8_t c, const char *t) {
    wolf_text(&G->art, s, font, (WOLF_W - wolf_text_wide(&G->art, font, t)) / 2, y, c, t);
}

void wolf_hint(const char *t) {                                 /* the foot of the page: what the hands can do here */
    const wolf_sheet_t s = { G->pix, TALL };
    wolf_fill(&s, 0, HINT_Y, WOLF_W, 10, 0);
    middle(&s, WOLF_FONT_SMALL, HINT_Y, 0x35, t);
}

static void lamp(const wolf_sheet_t *s, int x, int y, bool on) { wolf_put(&G->art, s, on ? WOLF_PIC_SELECTED : WOLF_PIC_NOTSELECTED, x, y, -1); }

static void slider(const wolf_sheet_t *s, int x, int y, int step, int n, int at) {
    wolf_fill(s, x, y, step * n, 10, TEXTC);
    outline(s, x, y, step * n, 10, 0, LIGHTC);
    outline(s, x + step * at, y, step, 10, 0, READC);
    wolf_fill(s, x + 1 + step * at, y + 1, step - 1, 9, READH);
}

/* ------------------------------------------------------------------ the pages: what is where */

static const char *const k_main[10] = { "New Game", "Sound", "Control", "Load Game", "Save Game", "Change View", "Read This!", "View Scores", "Back to Demo", "Quit" };
enum { I_NEW, I_SOUND, I_CONTROL, I_LOAD, I_SAVE, I_VIEW, I_READ, I_SCORES, I_BACK, I_QUIT };
static const char *const k_skill[4] = { "Can I play, Daddy?", "Don't hurt me.", "Bring 'em on!", "I am Death incarnate!" };

static bool in_game(void) { return G->live; }
static bool can_save(void) { return G->live && !wolf_match() && G->on == ON_PLAY; }

static int cells(int menu) {
    switch (menu) {
        case M_MAIN: return 10;
        case M_EPISODE: return 3;
        case M_SKILL: return 4;
        case M_SOUND: return 7;
        case M_CONTROL: return 2;
        case M_LOAD: return 1 + SLOTS;
        case M_SAVE: return SLOTS;
        case M_VIEW: return 2;
        case M_LOBBY: case M_LEVELS: case M_SKILLS: return wolf_lobby_cells(menu);
        default: return 0;
    }
}

static cell_t cell(int menu, int i) {
    switch (menu) {
        case M_MAIN: return (cell_t){ (int16_t)(12 + i / 5 * 148), (int16_t)(50 + i % 5 * 17), 148, 17 };
        case M_EPISODE: return (cell_t){ 12, (int16_t)(22 + i * 37), 296, 37 };
        case M_SKILL: return (cell_t){ 34, (int16_t)(44 + i * 18), 200, 18 };
        case M_SOUND:
            if (i < 3) return (cell_t){ 2, (int16_t)(21 + i * 16), 146, 16 };
            if (i < 5) return (cell_t){ 150, (int16_t)(21 + (i - 3) * 16), 168, 16 };
            return (cell_t){ 2, (int16_t)(92 + (i - 5) * 16), 146, 16 };
        case M_CONTROL: return i ? (cell_t){ 12, 121, 296, 15 } : (cell_t){ 12, 50, 296, 30 };
        case M_LOAD: if (!i) return (cell_t){ 8, 48, 304, 14 }; i--; return (cell_t){ (int16_t)(8 + i / 5 * 152), (int16_t)(63 + i % 5 * 14), 152, 14 };
        case M_SAVE: return (cell_t){ (int16_t)(8 + i / 5 * 152), (int16_t)(50 + i % 5 * 17), 152, 17 };
        case M_VIEW: return (cell_t){ 12, (int16_t)(96 + i * 20), 296, 20 };
        case M_LOBBY: case M_LEVELS: case M_SKILLS: { int r[4]; wolf_lobby_cell(menu, i, r); return (cell_t){ (int16_t)r[0], (int16_t)r[1], (int16_t)r[2], (int16_t)r[3] }; }
        default: return (cell_t){ 0, 0, 0, 0 };
    }
}

static int slides(int menu, int i) {                            /* a line with a slider: its steps; 0 none */
    if (menu == M_CONTROL && !i) return 10;
    if (menu == M_VIEW && i == 1) return WOLF_LIGHTS;
    return 0;
}

static int slide(int to) {                                      /* the one that is lit, to there (< 0: as it is) */
    uint8_t *const v = G->menu == M_VIEW ? &G->set.light : &G->set.sense;
    const int most = slides(G->menu, G->line) - 1;
    if (to > most) to = most;
    if (to >= 0 && to != *v) {
        *v = (uint8_t)to;
        wolf_snd_play(wolf_s, WOLF_SND_MOVEGUN1);
        wolf_feel(DOOM_FX_MOVE, 0);
    }
    return *v;
}

static int above(int menu) {                                    /* the page before it */
    return menu == M_MAIN ? M_NONE : menu == M_SKILL || menu == M_LOBBY ? M_EPISODE : menu == M_LEVELS || menu == M_SKILLS ? M_LOBBY : M_MAIN;
}

/* ------------------------------------------------------------------ in and out */

void wolf_menu_open(int menu) {
    const bool first = !G->menu;
    if (G->menu) G->lines[G->menu] = G->line;
    if (first && menu == M_MAIN && !in_game()) G->lines[M_MAIN] = G->lines[M_MAIN] == I_BACK ? I_NEW : G->lines[M_MAIN];
    if (menu == M_LOAD || menu == M_SAVE) wolf_slots();
    if (menu == M_LOAD && G->menu != M_LOAD && G->last.there) G->lines[M_LOAD] = 0;
    if (menu == M_SKILL && !G->lines[M_SKILL]) G->lines[M_SKILL] = 2;
    if (G->menu == M_READ && menu != M_READ) wolf_text_close();
    if (menu == M_READ) { wolf_text_open(WOLF_TEXT_HELP); G->set.read = 1; }
    G->menu = (uint8_t)menu;
    G->line = G->lines[menu];
    if (G->line >= cells(menu)) G->line = 0;
    G->menuAt = G->beat;
    G->finger = G->beside = false;
    G->told = NULL;
    if (menu == M_SCORES) wolf_snd_song(wolf_s, WOLF_MUS_ROSTER);
    else if (first && !wolf_match()) wolf_snd_song(wolf_s, WOLF_MUS_WONDERIN);
    else if (!wolf_match() && wolf_s->song == WOLF_MUS_ROSTER) wolf_snd_song(wolf_s, WOLF_MUS_WONDERIN);
}

void wolf_menu_close(void) {                                    /* back to the game, or to the round */
    if (G->menu == M_READ) wolf_text_close();
    if (G->menu) G->lines[G->menu] = G->line;
    G->menu = M_NONE;
    wolf_settings_save();
    if (wolf_match()) return;
    if (G->live && G->on == ON_PLAY) {
        static const int8_t song[WOLF_MAPS] = { WOLF_MUS_GETTHEM, WOLF_MUS_SEARCHN, WOLF_MUS_POW, WOLF_MUS_SUSPENSE, WOLF_MUS_GETTHEM,
                                                WOLF_MUS_SEARCHN, WOLF_MUS_POW, WOLF_MUS_SUSPENSE, WOLF_MUS_WARMARCH, WOLF_MUS_CORNER };
        wolf_snd_song(wolf_s, song[G->w.map]);
    } else if (!G->live) wolf_go(ON_TITLE);
}

static void told(const char *t) { G->told = t; G->toldAt = G->beat; }

static void no(const char *why) {
    wolf_snd_play(wolf_s, WOLF_SND_NOWAY);
    if (why) told(why);
}

static void back(void) {
    const int to = above(G->menu);
    wolf_snd_play(wolf_s, WOLF_SND_ESCPRESSED);
    if (to) wolf_menu_open(to); else wolf_menu_close();
}

static void ends(bool yes) {
    if (!yes) return;
    if (wolf_match()) { wolf_match_end(true); return; }
    wolf_score_in(G->w.man[0].score, G->w.map + 1);             /* (the original: a game that is ended counts) */
    G->live = false;
    G->menu = M_NONE;
    wolf_go(ON_SCORES);
}

static void begins(bool yes) { if (yes) { G->menu = M_NONE; wolf_game(WOLF_SINGLE, G->skill); } }

static char s_name[13];
static void saves(bool yes) {
    if (!yes) return;
    if (wolf_save(s_name)) { G->slots = false; wolf_slots(); told("saved"); wolf_snd_play(wolf_s, WOLF_SND_SHOOT); }
    else no("There is not enough space on the card");
}

static void cheats(void) {                                      /* M, L and I, all at once */
    wolf_man_t *m = &G->w.man[0];
    if (!can_save() || m->health <= 0) { no(NULL); return; }
    m->health = 100;
    m->ammo = 99;
    m->keys = 3;
    m->score = 0;
    G->w.time += 42000;
    if (m->best < WOLF_CHAIN) m->weapon = m->best = m->chosen = WOLF_CHAIN;
    wolf_ask("You now have 100% Health,\n99 Ammo and both Keys!\n\nNote that you have basically\neliminated your chances of\ngetting a high score!", NULL);
}

static void pick(void) {
    const int i = G->line;
    wolf_feel(DOOM_FX_PICK, 0);
    if (G->menu >= M_LOBBY) { wolf_lobby_pick(G->menu, i); return; }
    if (G->menu != M_MAIN || i != I_QUIT) wolf_snd_play(wolf_s, WOLF_SND_SHOOT);
    switch (G->menu) {
        case M_MAIN:
            switch (i) {
                case I_NEW: wolf_menu_open(M_EPISODE); break;
                case I_SOUND: wolf_menu_open(M_SOUND); break;
                case I_CONTROL: wolf_menu_open(M_CONTROL); break;
                case I_LOAD: if (wolf_match()) no("not in a match"); else wolf_menu_open(M_LOAD); break;
                case I_SAVE: if (!can_save()) no(wolf_match() ? "not in a match" : "there is no game to save"); else wolf_menu_open(M_SAVE); break;
                case I_VIEW: wolf_menu_open(M_VIEW); break;
                case I_READ: wolf_menu_open(M_READ); break;
                case I_SCORES:
                    if (!in_game() && !wolf_match()) wolf_menu_open(M_SCORES);
                    else wolf_ask(wolf_match() ? "Are you sure you want\nto leave this match?" : "Are you sure you want\nto end the game you\nare playing?", ends);
                    break;
                case I_BACK: wolf_menu_close(); break;
                default: wolf_quit(); break;
            }
            break;
        case M_EPISODE: if (!i) wolf_menu_open(M_SKILL); else wolf_lobby_open(i == 1 ? WOLF_DEATHMATCH : WOLF_COOP); break;
        case M_SKILL:
            G->skill = (uint8_t)i;
            if (in_game()) wolf_ask("You are currently in\na game. Continuing will\nerase old game. Ok?", begins);
            else begins(true);
            break;
        case M_SOUND:
            if (i < 3) G->set.effects = (uint8_t)i;
            else if (i < 5) G->set.digital = (uint8_t)(i - 3);
            else G->set.music = (uint8_t)(i - 5);
            wolf_snd_set(wolf_s, G->set.effects, G->set.digital, G->set.music);
            wolf_snd_play(wolf_s, WOLF_SND_SHOOT);
            break;
        case M_CONTROL: cheats(); break;
        case M_LOAD: {
            char name[13] = "LAST.WLF";
            if (i) wolf_slot(name, i - 1);
            if (i ? !G->slot[i - 1].there : !G->last.there) { no(NULL); break; }
            if (wolf_load(name)) { G->menu = M_NONE; G->middle = true; G->fight = 0; G->said[0] = 0; wolf_go(ON_PLAY); G->menu = M_MAIN; wolf_menu_close(); wolf_look(&G->w, 0, &G->spots, G->posts); }
            else if (!G->live) { wolf_menu_close(); wolf_ask("Your Save Game file is,\nshall we say, \"corrupted\".", NULL); }
            break;
        }
        case M_SAVE:
            wolf_slot(s_name, i);
            if (G->slot[i].there) wolf_ask("There's already a game\nsaved at this position.\n      Overwrite?", saves);
            else saves(true);
            break;
        case M_VIEW: if (!i) G->set.full ^= 1; break;
        default: break;
    }
}

/* ------------------------------------------------------------------ the hands */

int wolf_menu_place(void) {
    if (slides(G->menu, G->line) && !G->beside) return DOOM_AT_SLIDER;
    return G->menu == M_MAIN || G->menu == M_SOUND || G->menu == M_LOAD || G->menu == M_SAVE || G->menu >= M_LOBBY ? DOOM_AT_GRID : DOOM_AT_MENU;
}

int wolf_menu_lit(void) { return G->menu * 32 + G->line; }

static void light(int i) {
    if (i == G->line) return;
    G->line = (uint8_t)i;
    wolf_snd_play(wolf_s, WOLF_SND_MOVEGUN2);
    wolf_feel(DOOM_FX_MOVE, 0);
}

static void finger(int x, int y) {
    const bool landed = !G->finger;
    const int n = cells(G->menu);
    G->finger = true;
    if (landed) { G->drag = false; G->fingerWas = G->line; }
    if (!G->drag) {
        const cell_t c = cell(G->menu, G->line);
        const bool by = !landed && x >= c.x - 5 && x < c.x + c.w + 5 && y >= c.y - 4 && y < c.y + c.h + 4;     /* (a little past its edge it stays) */
        int at = -1;
        for (int i = 0; i < n && !by; i++) {
            const cell_t o = cell(G->menu, i);
            if (x >= o.x && x < o.x + o.w && y >= o.y && y < o.y + o.h) at = i;
        }
        if (landed) G->beside = at < 0;
        if (at >= 0 && (at != G->line || landed)) {
            light(at);
            G->fingerX = (int16_t)x;
            G->fingerV = (int16_t)(slides(G->menu, at) ? slide(-1) : 0);
        }
    }
    if (!slides(G->menu, G->line) || G->beside) return;
    const int by = (x - G->fingerX) / 16;
    if (by) G->drag = true;
    if (G->drag) slide(G->fingerV + by < 0 ? 0 : G->fingerV + by);
}

void wolf_menu_input(const doom_pad_t *p) {
    const int n = cells(G->menu);
    if (G->menu == M_READ) { if (wolf_text_input(p)) back(); return; }
    if (G->menu == M_SCORES) { if (p->home || p->back || p->step || p->pick) back(); return; }
    if (p->x >= 0) finger(p->x, p->y);
    else {
        if (G->finger && p->back) G->line = G->fingerWas;       /* (a swipe: it only went over that line) */
        G->finger = G->beside = false;
    }
    for (int i = p->step; i && n; i += i < 0 ? 1 : -1) light(i < 0 ? (G->line ? G->line - 1 : n - 1) : G->line + 1 < n ? G->line + 1 : 0);
    if (p->home && G->menu == M_MAIN && !G->live && !wolf_match()) wolf_stop(DOOM_QUIT, NULL);               /* from the first menu with no game on: out */
    else if (p->home || p->back) back();
    else if (slides(G->menu, G->line)) {
        if (p->x < 0 && (p->pick || p->again)) { const int v = slide(-1), most = slides(G->menu, G->line) - 1; slide(v >= most ? 0 : v + 1); }
    } else if (p->pick) pick();
}

/* ------------------------------------------------------------------ what they look like */

static void line(const wolf_sheet_t *s, int i, int x, int y, int kind, const char *t) {        /* kind: 0 not to be picked, 1, 2 the yellow ones */
    static const uint8_t lit[3] = { DEACTIVE, LIGHTC, READH }, not[3] = { DEACTIVE, TEXTC, READC };
    wolf_text(&G->art, s, WOLF_FONT_BIG, x, y, (i == G->line ? lit : not)[kind], t);
}

static void gun(const wolf_sheet_t *s, int x, int y) {
    wolf_put(&G->art, s, (G->beat - G->menuAt) % 39 >= 35 ? WOLF_PIC_CURSOR2 : WOLF_PIC_CURSOR1, x, y, -1);
}

static void at_gun(const wolf_sheet_t *s, int dx, int dy) {
    const cell_t c = cell(G->menu, G->line);
    gun(s, c.x + dx, c.y + dy);
}

/* Two soldiers for the matches' lines: one against the other, or side by side. */
static void figures(const wolf_sheet_t *s, int x, int y, bool against) {
    wolf_fill(s, x, y, 48, 24, 0x1d);
    wolf_fill(s, x, y + 16, 48, 8, 0x19);
    const wolf_sheet_t in = { s->at + y * WOLF_W, 24 };
    wolf_figure(&G->d, against ? 185 : 138, x + 14, 12, 0, &in);
    wolf_figure(&G->d, against ? 178 : 138, x + 34, 12, against ? 3 : 1, &in);
    outline(s, x - 1, y - 1, 49, 25, 0, 0);
}

static const char *hint(void) {
    if (G->menu == M_READ || G->menu == M_SCORES) return NULL;
    if (G->menu == M_MAIN) return G->live || wolf_match() ? "hold: pick     usr1 2 seconds: play on" : "hold: pick     usr1 2 seconds: exit";
    return "hold: pick     usr1 2 seconds: back";
}

static void slot_line(const wolf_sheet_t *s, int i, const cell_t *c, bool there, const char *first, int floor, int32_t score) {
    char t[40];
    const int x = c->x + 26, w = c->w - 30, y = c->y + (c->h - 12) / 2;
    outline(s, x, y, w, 11, i == G->line ? LIGHTC : TEXTC, i == G->line ? LIGHTC : TEXTC);
    if (!there) snprintf(t, sizeof t, "%s", "      - empty -");
    else snprintf(t, sizeof t, *first ? "%sFloor %d,  score %ld" : "%sFloor %d  %ld", first, floor, (long)score);
    wolf_text(&G->art, s, WOLF_FONT_SMALL, x + 4, y + 1, i == G->line ? LIGHTC : there ? TEXTC : DEACTIVE, t);
}

void wolf_menu_draw(void) {
    const wolf_sheet_t s = { G->pix, TALL };
    const int n = cells(G->menu);
    switch (G->menu) {
        case M_MAIN:
            page(&s, WOLF_PIC_OPTIONS, 84);
            wolf_window(&s, 8, 49, 303, 87);
            at_gun(&s, 3, 1);
            for (int i = 0; i < n; i++) {
                const cell_t c = cell(M_MAIN, i);
                const char *t = k_main[i];
                int kind = 1;
                if (i == I_SAVE && !can_save()) kind = 0;
                if (i == I_LOAD && wolf_match()) kind = 0;
                if (i == I_READ && !G->set.read) kind = 2;
                if (i == I_SCORES && in_game()) t = "End Game";
                if (i == I_SCORES && wolf_match()) t = "Leave Match";
                if (i == I_BACK && (in_game() || wolf_match())) t = "Back to Game", kind = 2;
                line(&s, i, c.x + 30, c.y + 2, kind, t);
            }
            break;
        case M_EPISODE: {
            static const char *const a[3] = { "Episode 1", "Deathmatch", "Co-op" };
            static const char *const b[3] = { "Escape from Wolfenstein", "2 to 4 Recons, each against all", "2 to 4 Recons against the guards" };
            page(&s, 0, 0);
            middle(&s, WOLF_FONT_BIG, 4, READH, "Which episode to play?");
            wolf_window(&s, 8, 20, 303, 115);
            for (int i = 0; i < n; i++) {
                const cell_t c = cell(M_EPISODE, i);
                if (i) figures(&s, c.x + 30, c.y + 7, i == 1);
                else { wolf_put(&G->art, &s, WOLF_PIC_EPISODE1, c.x + 30, c.y + 7, -1); }
                line(&s, i, c.x + 88, c.y + 4, 1, a[i]);
                wolf_text(&G->art, &s, WOLF_FONT_SMALL, c.x + 88, c.y + 20, i == G->line ? LIGHTC : TEXTC, b[i]);
            }
            at_gun(&s, 3, 10);
            break;
        }
        case M_SKILL:
            page(&s, 0, 0);
            middle(&s, WOLF_FONT_BIG, 18, READH, "How tough are you?");
            wolf_window(&s, 30, 41, 250, 78);
            for (int i = 0; i < n; i++) { const cell_t c = cell(M_SKILL, i); line(&s, i, c.x + 30, c.y + 3, 1, k_skill[i]); }
            wolf_put(&G->art, &s, WOLF_PIC_BABYMODE + G->line, 246, 64, -1);
            at_gun(&s, 3, 2);
            break;
        case M_SOUND: {
            static const char *const t[7] = { "None", "PC Speaker", "AdLib", "None", "Sound Blaster", "None", "AdLib" };
            page(&s, 0, 0);
            wolf_put(&G->art, &s, WOLF_PIC_FXTITLE, 6, 2, -1);
            wolf_window(&s, 1, 20, 147, 49);
            wolf_put(&G->art, &s, WOLF_PIC_DIGITITLE, 166, 2, -1);
            wolf_window(&s, 150, 20, 169, 33);
            wolf_put(&G->art, &s, WOLF_PIC_MUSICTITLE, 6, 73, -1);
            wolf_window(&s, 1, 91, 147, 33);
            for (int i = 0; i < n; i++) {
                const cell_t c = cell(M_SOUND, i);
                lamp(&s, c.x + 22, c.y + 4, i < 3 ? G->set.effects == i : i < 5 ? G->set.digital == i - 3 : G->set.music == i - 5);
                line(&s, i, c.x + 47, c.y + 2, 1, t[i]);
            }
            at_gun(&s, -1, 0);
            break;
        }
        case M_CONTROL: {
            static const char *const a[4] = { "tilt: walk and turn", "usr1: open a door", "usr2: fire", "swipe: next weapon" };
            static const char *const b[4] = { "usr1 held: step sideways", "usr1 2 seconds: menu", "usr1 4 seconds: exit", "usr2 2 seconds: quit" };
            page(&s, WOLF_PIC_CONTROL, 80);
            wolf_window(&s, 8, 49, 303, 87);
            wolf_text(&G->art, &s, WOLF_FONT_SMALL, 40, 52, G->line ? TEXTC : LIGHTC, "Adjust Tilt Sensitivity");
            wolf_text(&G->art, &s, WOLF_FONT_SMALL, 40, 65, TEXTC, "Slow");
            wolf_text(&G->art, &s, WOLF_FONT_SMALL, 276, 65, TEXTC, "Fast");
            slider(&s, 68, 64, 20, 10, G->set.sense);
            for (int i = 0; i < 4; i++) {
                wolf_text(&G->art, &s, WOLF_FONT_SMALL, 14, 80 + i * 10, READC, a[i]);
                wolf_text(&G->art, &s, WOLF_FONT_SMALL, 154, 80 + i * 10, READC, b[i]);
            }
            wolf_text(&G->art, &s, WOLF_FONT_SMALL, 40, 124, can_save() ? G->line ? LIGHTC : TEXTC : DEACTIVE, "Press M, L and I, all at once");
            at_gun(&s, 3, G->line ? 0 : 11);
            break;
        }
        case M_LOAD:
            page(&s, WOLF_PIC_LOADGAME, 52);
            wolf_window(&s, 4, 47, 311, 88);
            for (int i = 0; i < n; i++) {
                const cell_t c = cell(M_LOAD, i);
                if (i) slot_line(&s, i, &c, G->slot[i - 1].there, "", G->slot[i - 1].floor, G->slot[i - 1].score);
                else slot_line(&s, i, &c, G->last.there, "As you left it:  ", G->last.floor, G->last.score);
            }
            at_gun(&s, 0, -1);
            break;
        case M_SAVE:
            page(&s, WOLF_PIC_SAVEGAME, 52);
            wolf_window(&s, 4, 49, 311, 86);
            for (int i = 0; i < n; i++) { const cell_t c = cell(M_SAVE, i); slot_line(&s, i, &c, G->slot[i].there, "", G->slot[i].floor, G->slot[i].score); }
            at_gun(&s, 0, 0);
            break;
        case M_VIEW: {                                          /* the level as it is, or the title, to see what is set */
            const wolf_sheet_t top = { G->pix, 94 };
            page(&s, 0, 0);
            if (G->live || wolf_match()) wolf_view(&G->w, &G->d, wolf_seat(), &G->spots, G->posts, &top, false);
            else wolf_put(&G->art, &top, WOLF_PIC_TITLE, 0, -60, -1);
            wolf_fill(&s, 0, 94, WOLF_W, 43, BORD);
            wolf_window(&s, 8, 95, 303, 41);
            line(&s, 0, 48, 99, 1, "Whole screen");
            lamp(&s, 200, 101, G->set.full);
            line(&s, 1, 48, 118, 1, "Light");
            slider(&s, 120, 119, 24, WOLF_LIGHTS, G->set.light);
            at_gun(&s, 6, 2);
            break;
        }
        case M_READ: wolf_text_draw(); return;
        case M_SCORES: wolf_scores_draw(&s); break;
        default: wolf_lobby_draw(G->menu, &s); break;
    }
    if (G->told && G->beat - G->toldAt < 3 * BEATS) wolf_hint(G->told);
    else if (hint()) wolf_hint(hint());
}

/* ------------------------------------------------------------------ questions */

void wolf_ask(const char *text, void (*answer)(bool yes)) {
    snprintf(G->words, sizeof G->words, "%s", text);
    G->ask = G->words;
    G->answer = answer;
    G->askedAt = G->beat;
    G->over = -1;
}

static void box(int *x, int *y, int *w, int *h) {               /* Message()'s, with two lines for the answers under it */
    int lines = 1, most = 0, n = 0;
    char t[64];
    for (const char *c = G->ask;; c++) {
        if (*c && *c != '\n' && n < (int)sizeof t - 1) { t[n++] = *c; continue; }
        if (*c && *c != '\n') continue;
        t[n] = 0;
        n = wolf_text_wide(&G->art, WOLF_FONT_BIG, t);
        if (n > most) most = n;
        n = 0;
        if (!*c) break;
        lines++;
    }
    if (most < 190) most = 190;
    *w = most + 20;
    *h = lines * 13 + 12 + (G->answer ? 22 : 14);
    *x = (WOLF_W - *w) / 2;
    *y = (TALL - *h) / 2;
}

static int answer_at(int px, int py) {
    int x, y, w, h;
    box(&x, &y, &w, &h);
    if (!G->answer || py < y + h - 30 || py > y + h + 10 || px < x - 10 || px > x + w + 10) return -1;
    return px < WOLF_W / 2 ? 0 : 1;
}

void wolf_ask_draw(void) {
    const wolf_sheet_t s = { G->pix, TALL };
    int x, y, w, h, n = 0;
    char t[64];
    box(&x, &y, &w, &h);
    wolf_fill(&s, x, y, w, h, TEXTC);
    outline(&s, x, y, w, h, 0, LIGHTC);
    int at = y + 6;
    for (const char *c = G->ask;; c++) {
        if (*c && *c != '\n') { if (n < (int)sizeof t - 1) t[n++] = *c; continue; }
        t[n] = 0;
        wolf_text(&G->art, &s, WOLF_FONT_BIG, x + 10, at, 0, t);
        at += 13;
        n = 0;
        if (!*c) break;
    }
    if (!G->answer) { middle(&s, WOLF_FONT_SMALL, y + h - 13, 0x2b, "usr1 or usr2"); return; }
    for (int i = 0; i < 2; i++) {
        const int half = w / 2 - 12, cx = x + 8 + i * (w / 2);
        wolf_fill(&s, cx, y + h - 22, half, 16, G->over == i ? 0x13 : 0x1a);
        outline(&s, cx, y + h - 22, half, 16, 0, LIGHTC);
        const char *const a = i ? "usr2  No" : "usr1  Yes";
        wolf_text(&G->art, &s, WOLF_FONT_BIG, cx + (half - wolf_text_wide(&G->art, WOLF_FONT_BIG, a)) / 2, y + h - 20, G->over == i ? 0 : 0x0f, a);
    }
}

void wolf_ask_input(const doom_pad_t *p) {
    G->over = (int8_t)(p->x >= 0 ? answer_at(p->x, p->y) : -1);
    if (G->beat - G->askedAt < BEATS / 5) return;               /* (what was pressed as it came was for the game) */
    const int over = p->pick ? answer_at(p->x, p->y) : -1;
    const bool any = p->no || p->yes || p->back || p->pick;
    int said = p->no || p->back ? 1 : p->yes ? 0 : over;
    if (!G->answer && any) said = 1;
    if (said < 0) return;
    void (*const answer)(bool) = G->answer;
    G->ask = NULL;
    G->answer = NULL;
    G->askedAt = G->beat;
    wolf_snd_play(wolf_s, said ? WOLF_SND_ESCPRESSED : WOLF_SND_SHOOT);
    if (answer) answer(!said);
}
