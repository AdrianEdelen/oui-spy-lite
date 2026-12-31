/**
 * quake_match.c - Quake 2 between two to four Recons, deathmatch or co-op. How the others are found is DOOM's on the
 * Recon (doom_meet.h); then the one who holds the match has the game's server, as it was over a cable, and the others
 * are its clients (quake_net.c). He goes: the match is over, as it was then.
 *
 * The free demo has no figure for a player, so each is the game's own soldier, in the colour of his seat (quake_man).
 *
 * Quake 2, (C) 1997-2001 Id Software, Inc. GPL, version 2 or any later one (LICENSE).
 */
#if defined(RB_QUAKE) && RB_QUAKE
#include "q2/client/client.h"
#include "q2/client/qmenu.h"
#include "quake_int.h"
#include "doom_meet.h"

#define Q2_NET_VERSION 1                /* up with any change of what is sent */
#define CALL_MS 1200                    /* START is said so long before the level is loaded: loading, nobody speaks */
#define COME_MS 90000                   /* ... and the others wait for him so long */
#define MAPS 3

static struct {
    doom_meet_t meet;
    doom_rules_t rules[2];              /* what he would play: co-op, deathmatch */
    uint8_t packet[DOOM_NET_MOST];
    int airs;
    uint8_t which, me, n;               /* the page: 0 co-op, 1 deathmatch; in the match */
    bool on, host, up, been;            /* been: it was really on, not only coming */
    uint32_t callAt, from, strange;
    int there;
    int frags;
    char tell[64];                      /* to be said once the title is back */
    char says[64];
} A;

static const char *const k_maps[MAPS] = { "outer base", "installation", "comm center" };
static const char *const k_spots[MAPS] = { "", "$base1", "$base2a" };          /* where they come in: four places side by side */
static const char *const k_skills[3] = { "easy", "medium", "hard" };

bool quake_match(void) { return A.on; }
int quake_match_seat(void) { return A.on ? A.me : A.meet.is == DOOM_MEET_HOLDS || A.meet.is == DOOM_MEET_WITH ? A.meet.seat : -1; }

static bool good(const doom_rules_t *r) { return r->kind <= DOOM_ALTDEATH && r->map >= 1 && r->map <= MAPS && r->skill <= 2 && r->minutes <= 60; }

/* ------------------------------------------------------------------ in and out of one */

static void begin(void) {
    const doom_rules_t *const r = &A.meet.rules;
    char t[200];
    quake_keep();
    A.rules[A.which] = *r;
    A.me = A.meet.seat;
    A.n = A.meet.n;
    A.host = !A.me;
    A.on = true;
    A.been = false;
    A.frags = 0;
    A.from = H->ms(H->ctx);
    quake_net_on(A.me, A.meet.match);
    Cvar_Set("name", H->name ? (char *)H->name : "recon");
    Cvar_Set("skin", va("seat/%d", A.me));
    Cvar_Set("rate", "8000");
    Cvar_Set("allow_download", "0");
    Cvar_Set("cl_timeout", "45");
    Cvar_Set("timeout", "45");
    M_ForceMenuOff();
    cls.key_dest = key_game;
    quake_feel(DOOM_FX_DONE, 0, (doom_rgb_t){ 0, 0, 0 });
    if (!A.host) { quake_do("loading; killserver; connect recon"); return; }
    cl.servercount = -1;
    Com_sprintf(t, sizeof t, "loading; killserver; wait; deathmatch %d; coop %d; maxclients %d; skill %d; timelimit %d; fraglimit 0; dmflags %d; sv_maplist \"demo1 demo2 demo3\"; map \"demo%d%s\"",
                r->kind != DOOM_COOP, r->kind == DOOM_COOP, A.n, r->skill, r->minutes, r->kind == DOOM_ALTDEATH ? 0 : 4, r->map, r->kind == DOOM_COOP ? k_spots[r->map - 1] : "");
    quake_do(t);
}

static void over(const char *words) {                   /* it is not on any more: the title, and why */
    A.on = false;
    quake_net_off();
    Com_sprintf(A.tell, sizeof A.tell, "%s", words);
    Cvar_FullSet("deathmatch", "0", CVAR_SERVERINFO | CVAR_LATCH);
    Cvar_FullSet("coop", "0", CVAR_SERVERINFO | CVAR_LATCH);
    Cvar_FullSet("maxclients", "1", CVAR_SERVERINFO | CVAR_LATCH);
    Cvar_Set("timelimit", "0");
    Cvar_Set("dmflags", "0");
    Cvar_Set("skill", "1");
    if (cls.state == ca_disconnected && !Com_ServerState()) quake_do("d1");
}

static void leave(void) {                               /* (from its menu) */
    if (!A.on) return;
    if (!A.host) CL_Disconnect();
    SV_Shutdown("the match is over\n", false);
    CL_Drop();
    over("");
}

void quake_match_out(void) {
    if (A.on) leave();
    doom_meet_close(&A.meet);
    for (int i = 0; i < 12 && A.meet.is; i++) {         /* (said a few times, for whom missed it) */
        doom_meet_tick(&A.meet, H->ms(H->ctx));
        const int n = doom_meet_out(&A.meet, A.packet, H->ms(H->ctx));
        if (n && H->send) H->send(H->ctx, A.packet, n);
        H->nap(H->ctx, 20);
    }
}

static void watch(void) {                               /* is it still on, for him */
    if (cls.state == ca_active) A.been = true;
    if (A.host) {
        if (H->ms(H->ctx) - A.from < CALL_MS + 3000) return;
        if (!Com_ServerState() || Cvar_VariableValue("maxclients") < 2) over("");
        return;
    }
    if (Com_ServerState()) { if (H->ms(H->ctx) - A.from > 3000) over(""); return; }        /* (he began a game of his own) */
    if (cls.state == ca_disconnected && H->ms(H->ctx) - A.from > 1000) { over(va("%s ended the match", A.meet.names[0][0] ? A.meet.names[0] : "the other one")); return; }
    if (cls.state == ca_connecting && H->ms(H->ctx) - A.from > COME_MS && !A.been) {
        CL_Disconnect();
        over(va("%s does not answer", A.meet.names[0]));
    }
}

/* ------------------------------------------------------------------ the air */

static void meet_out(void) {
    if (!A.meet.is) return;
    doom_meet_tick(&A.meet, H->ms(H->ctx));
    const int n = doom_meet_out(&A.meet, A.packet, H->ms(H->ctx));
    if (n) H->send(H->ctx, A.packet, n);
}

void quake_match_heard(const uint8_t *p, int n) { doom_meet_in(&A.meet, p, n, H->ms(H->ctx)); }

void quake_match_alive(void) { if (A.airs && H->air) H->air(H->ctx, true); }

static menuframework_s s_lobby;
static bool page_up(void) { return cls.key_dest == key_menu && menu_drawn == &s_lobby; }

static void tells(void) {                               /* the host's console */
    uint32_t got, mended, lost;
    quake_net_is(&got, &mended, &lost);
    H->match.is = A.on ? 2 : A.meet.is && A.meet.is != DOOM_MEET_BYE ? 1 : 0;
    H->match.players = A.on ? A.n : A.meet.n;
    H->match.seat = A.on ? A.me : A.meet.seat;
    H->match.in = got;
    H->match.drifts = mended;
    H->match.stands = lost;
}

void quake_match_air(void) {
    if (!H->air) return;
    const bool up = page_up() && !A.on;
    if (A.tell[0] && !A.on && cl.attractloop && cls.state == ca_active && !cls.disable_screen && cls.key_dest == key_game) {
        quake_ask(A.tell, NULL);
        A.tell[0] = 0;
    }
    if (!up && A.meet.is && !A.meet.calls && !A.on) doom_meet_close(&A.meet);
    tells();
    if (!A.on && !up && !A.meet.is) {
        if (A.airs) { H->air(H->ctx, false); A.airs = DOOM_AIR_OFF; }
        return;
    }
    A.airs = H->air(H->ctx, true);
    if (A.on) {
        if (A.meet.calls && H->ms(H->ctx) - A.callAt > CALL_MS) doom_meet_done(&A.meet);
        meet_out();
        watch();
        if (cls.state == ca_active) {
            const int f = cl.frame.playerstate.stats[STAT_FRAGS];
            if (f > A.frags) quake_feel(DOOM_FX_FRAG, 0, doom_marine(A.me));
            A.frags = f;
        }
        return;
    }
    if (up && A.airs != DOOM_AIR_ON) A.meet.is = DOOM_MEET_OFF;
    else if (up && (!A.meet.is || A.meet.is == DOOM_MEET_BYE || A.meet.kind != A.which)) {
        const doom_who_t me = { H->id, (uint16_t)H->dice(H->ctx) };
        doom_meet_open(&A.meet, A.which ? DOOM_DEATHMATCH : DOOM_COOP, 0x51320000u | Q2_NET_VERSION, me, H->name, &A.rules[A.which], H->ms(H->ctx));
        A.there = 1;
    }
    for (int n, k = 0; k < 32 && (n = H->recv(H->ctx, A.packet, sizeof A.packet)) != 0; k++) {
        if (n < 0) { A.strange = H->ms(H->ctx) | 1; continue; }
        if (A.packet[0] == Q2_NET_PACKET) A.packet[0] = DOOM_NET_PACKET, n = 1;       /* (a match's) */
        doom_meet_in(&A.meet, A.packet, n, H->ms(H->ctx));
    }
    meet_out();
    if (up && A.meet.is && A.meet.n != A.there) {
        S_StartLocalSound(A.meet.n > A.there ? "misc/pc_up.wav" : "misc/menu3.wav");
        quake_feel(A.meet.n > A.there ? DOOM_FX_TELEPORT : DOOM_FX_MOVE, 0, (doom_rgb_t){ 0, 0, 0 });
        A.there = A.meet.n;
    }
    if (!doom_meet_begins(&A.meet)) return;
    if (!good(&A.meet.rules)) return;
    A.callAt = H->ms(H->ctx);
    begin();
    if (A.host) {                                       /* (all of them hear it before the level keeps him) */
        for (uint32_t t = H->ms(H->ctx); H->ms(H->ctx) - t < CALL_MS; H->nap(H->ctx, 10)) meet_out();
        doom_meet_done(&A.meet);
    }
}

/* ------------------------------------------------------------------ the pages */

static const doom_rules_t *rules(void) { return A.meet.is ? &A.meet.rules : &A.rules[A.which]; }

static menulist_s s_map, s_skill, s_stay, s_time;
static menuaction_s s_start;
static const int k_minutes[] = { 0, 5, 10, 20 };

static void show(void) {                                /* what is played now, on the lines */
    const doom_rules_t *const r = rules();
    s_map.curvalue = r->map - 1;
    s_skill.curvalue = r->skill;
    s_stay.curvalue = r->kind != DOOM_ALTDEATH;
    s_time.curvalue = r->minutes >= 20 ? 3 : r->minutes >= 10 ? 2 : r->minutes >= 5;
}

static void no(const char *t) { Com_sprintf(A.says, sizeof A.says, "%s", t); A.from = H->ms(H->ctx) | 1; }

static void set(void *unused) {
    doom_rules_t r = *rules();
    (void)unused;
    r.map = (uint8_t)(s_map.curvalue + 1);
    r.skill = (uint8_t)s_skill.curvalue;
    r.kind = !A.which ? DOOM_COOP : s_stay.curvalue ? DOOM_DEATHMATCH : DOOM_ALTDEATH;
    r.minutes = A.which ? (uint8_t)k_minutes[s_time.curvalue] : 0;
    if (!A.meet.is || doom_meet_set(&A.meet, &r)) A.rules[A.which] = r;
    else no(va("%s says what is played", A.meet.names[0]));
    show();
}

static void start(void *unused) {
    (void)unused;
    if (A.meet.is == DOOM_MEET_WITH) no(va("%s starts it", A.meet.names[0]));
    else if (!doom_meet_start(&A.meet, (uint16_t)H->dice(H->ctx), H->ms(H->ctx))) no("nobody else is here yet");
}

static const char *says(void) {
    char *const t = A.says;
    if (A.from && H->ms(H->ctx) - A.from < 2500) return t;
    A.from = 0;
    if (A.airs == DOOM_AIR_NOKEY) return "no fleet key yet: mesh > security";
    if (A.airs == DOOM_AIR_BUSY) return "the radio is used by something else";
    if (!A.meet.is) return "the radio comes on ...";
    if (A.meet.odd) {
        if (A.meet.odd == DOOM_ODD_FULL) return "four are in already";
        if (A.meet.odd == DOOM_ODD_PLAYS && !A.meet.oddName[0]) return "there is a match on already";
        Com_sprintf(t, sizeof A.says, "%s %s", A.meet.oddName, A.meet.odd == DOOM_ODD_PAGE ? (A.which ? "is on co-op's page" : "is on deathmatch's") :
                    A.meet.odd == DOOM_ODD_FILE ? "plays another game" : A.meet.odd == DOOM_ODD_BUILD ? "has another version" : "has a match on");
        return t;
    }
    if (A.meet.n < 2 && A.strange && H->ms(H->ctx) - A.strange < 5000) return "one near has another fleet key";
    if (A.meet.is == DOOM_MEET_LOOKS) return "looking for the others ...";
    if (A.meet.is == DOOM_MEET_WITH) { Com_sprintf(t, sizeof A.says, "%s starts it", A.meet.names[0]); return t; }
    return A.meet.n > 1 ? "start it when all are here" : "open this page on another recon";
}

static int s_inks[4] = { -1 };
static int ink(int seat) {                              /* the seat's colour in the game's palette */
    extern unsigned d_8to24table[256];
    if (s_inks[0] < 0) for (int i = 0; i < 4; i++) {
        const doom_rgb_t c = doom_marine(i);
        int best = 0, least = 1 << 30;
        for (int k = 0; k < 255; k++) {
            const byte *const p = (const byte *)&d_8to24table[k];
            const int d = (p[0] - c.r) * (p[0] - c.r) + (p[1] - c.g) * (p[1] - c.g) + (p[2] - c.b) * (p[2] - c.b);
            if (d < least) least = d, best = k;
        }
        s_inks[i] = best;
    }
    return s_inks[seat & 3];
}

void quake_match_mark(int seat, int x, int y, int size) { re.DrawFill(x, y, size, size, ink(seat)); }

#define WHO_Y (Q2_H - 34)
static void lobby_draw(void) {
    const bool met = A.meet.is;
    show();
    M_Banner("m_banner_multiplayer");
    s_lobby.foot = Q2_H - WHO_Y + 2;
    Menu_AdjustCursor(&s_lobby, 1);
    Menu_Draw(&s_lobby);
    for (int i = 0; i < (met ? A.meet.n : 1); i++) {
        const int x = 34 + i % 2 * 136, y = WHO_Y + i / 2 * 11;
        quake_match_mark(met ? i : 0, x, y, 8);
        Menu_DrawString(x + 12, y, met && i != A.meet.seat ? A.meet.names[i] : "you");
    }
    const char *const t = says();
    Menu_DrawStringDark(Q2_W / 2 - (int)strlen(t) * 4, Q2_H - 9, t);
}
static const char *lobby_key(int key) { return Default_MenuKey(&s_lobby, key); }

static void spin(menulist_s *s, int row, const char *name, const char **items) {
    memset(s, 0, sizeof *s);
    s->generic.type = MTYPE_SPINCONTROL;
    s->generic.y = row * 10;
    s->generic.name = name;
    s->generic.callback = set;
    s->itemnames = items;
    Menu_AddItem(&s_lobby, s);
}

static void lobby(int which) {
    static const char *maps[MAPS + 1], *skills[4], *stay[] = { "they come back", "they stay", NULL }, *times[] = { "no end", "5 minutes", "10 minutes", "20 minutes", NULL };
    memcpy(maps, k_maps, sizeof k_maps);
    memcpy(skills, k_skills, sizeof k_skills);
    A.which = (uint8_t)which;
    A.from = 0;
    if (!good(&A.rules[0])) A.rules[0] = (doom_rules_t){ DOOM_COOP, 1, 1, 1, 1, 0 };
    if (!good(&A.rules[1])) A.rules[1] = (doom_rules_t){ DOOM_DEATHMATCH, 1, 1, 1, 0, 10 };
    memset(&s_lobby, 0, sizeof s_lobby);
    s_lobby.x = Q2_W / 2 - 10;
    memset(&s_start, 0, sizeof s_start);
    s_start.generic.type = MTYPE_ACTION;
    s_start.generic.name = which ? "start the deathmatch" : "start the co-op game";
    s_start.generic.flags = QMF_LEFT_JUSTIFY;
    s_start.generic.x = -60;
    s_start.generic.callback = start;
    Menu_AddItem(&s_lobby, &s_start);
    spin(&s_map, 1, "level", maps);
    if (which) {
        spin(&s_stay, 2, "weapons", stay);
        spin(&s_time, 3, "time", times);
    } else spin(&s_skill, 2, "skill", skills);
    show();
    M_PushMenu(lobby_draw, lobby_key);
}

static menuframework_s s_multi;
static menuaction_s s_do[2];
static void multi_draw(void) {
    M_Banner("m_banner_multiplayer");
    Menu_AdjustCursor(&s_multi, 1);
    Menu_Draw(&s_multi);
}
static const char *multi_key(int key) { return Default_MenuKey(&s_multi, key); }
static void act(void *self) {
    const int i = self == &s_do[1];
    if (!A.on) { if (H->air) lobby(!i); return; }
    M_ForceMenuOff();
    if (!i) quake_do("leavematch");
}

void M_Menu_Multiplayer_f(void) {
    static const char *const k[2][2] = { { "deathmatch", "co-op" }, { "leave the match", "back to the match" } };
    Cmd_AddCommand("leavematch", leave);
    memset(&s_multi, 0, sizeof s_multi);
    memset(s_do, 0, sizeof s_do);
    s_multi.x = Q2_W / 2 - 40;
    for (int i = 0; i < 2; i++) {
        s_do[i].generic.type = MTYPE_ACTION;
        s_do[i].generic.flags = QMF_LEFT_JUSTIFY;
        s_do[i].generic.y = i * 10;
        s_do[i].generic.name = k[A.on][i];
        s_do[i].generic.callback = act;
        Menu_AddItem(&s_multi, &s_do[i]);
    }
    M_PushMenu(multi_draw, multi_key);
}

/* ------------------------------------------------------------------ the figure */

/* A player's frame (game/m_player.h) as the soldier has it (game/m_soldier.h). */
int quake_man(int f) {
    if (f < 40) return 146 + f % 30;                    /* stands */
    if (f < 46) return 99 + f - 40;                     /* runs */
    if (f < 54) return f - 46 + 1;                      /* shoots */
    if (f < 58) return 50 + f - 54;                     /* is hit, three ways */
    if (f < 62) return 55 + f - 58;
    if (f < 66) return 50 + f - 62;
    if (f < 72) return 99 + f - 66;                     /* jumps */
    if (f < 135) return 146 + f % 30;                   /* waves and the like */
    if (f < 160) return 47;                             /* is down, or goes so */
    if (f < 169) return 30 + f - 160;                   /* ... and shoots */
    if (f < 173) return 47;
    if (f < 178) return 441 + (f - 173) * 23 / 4;       /* falls, in four ways */
    if (f < 184) return 272 + (f - 178) * 7;
    if (f < 190) return 308 + (f - 184) * 34 / 5;
    if (f < 198) return 465 + (f - 190) * 9 / 7;
    return 146;
}

/* The lighting table (vid.colormap: 64 steps of 256) with all of a man's colours as shades of his seat's. */
const uint8_t *quake_dye(int seat, const uint8_t *map) {
    extern unsigned d_8to24table[256];
    static uint8_t *made[4];
    seat &= 3;
    if (made[seat]) return made[seat];
    uint8_t *const t = Z_Malloc(64 * 256);
    const doom_rgb_t c = doom_marine(seat);
    for (int i = 0; i < 256; i++) {
        const byte *const p = (const byte *)&d_8to24table[i];
        const int y = (p[0] * 77 + p[1] * 150 + p[2] * 29) >> 8, up = y * 2 > 255 ? 255 : y * 2;
        const int w[3] = { (p[0] + 3 * (c.r * up >> 8)) / 4, (p[1] + 3 * (c.g * up >> 8)) / 4, (p[2] + 3 * (c.b * up >> 8)) / 4 };
        int best = 0, least = 1 << 30;
        for (int k = 0; k < 255; k++) {
            const byte *const q = (const byte *)&d_8to24table[k];
            const int d = (q[0] - w[0]) * (q[0] - w[0]) + (q[1] - w[1]) * (q[1] - w[1]) + (q[2] - w[2]) * (q[2] - w[2]);
            if (d < least) least = d, best = k;
        }
        for (int l = 0; l < 64; l++) t[l * 256 + i] = map[l * 256 + best];
    }
    return made[seat] = t;
}
#endif
