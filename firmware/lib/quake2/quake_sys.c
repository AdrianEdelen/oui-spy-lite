/**
 * quake_sys.c - what Quake 2 asks of the system it runs on: its files out of the pak, its clock, its window and its
 * hands, in place of the port's files.c, q_system.c, vid_lib.c, cd_null.c. And from outside, how the engine is begun,
 * fed and looked at (quake_int.h).
 *
 * Quake 2, (C) 1997-2001 Id Software, Inc. GPL, version 2 or any later one (LICENSE).
 */
#if defined(RB_QUAKE) && RB_QUAKE

#include "q2/client/client.h"
#include "q2/client/qmenu.h"
#include "q2/other/q_arena.h"
#include "quake_int.h"

/* ------------------------------------------------------------------ memory, dice, words */

void *q2_malloc(size_t n) { return Q_Arena_Alloc((int)n); }
void *q2_calloc(size_t n, size_t m) { void *p = Q_Arena_Alloc((int)(n * m)); if (p) memset(p, 0, n * m); return p; }
void q2_free(void *p) { if (p) Q_Arena_Free(p); }
void *q2_fast(size_t n) { return H->fast ? H->fast(H->ctx, n) : NULL; }
void q2_fast_free(void *p) { if (p && H->fast_free) H->fast_free(H->ctx, p); }
char *q2_strdup(const char *s) { char *p = q2_malloc(strlen(s) + 1); if (p) strcpy(p, s); return p; }

static uint32_t s_rnd;
int q2_rand(void) { s_rnd = s_rnd * 1103515245u + 12345u; return (int)(s_rnd >> 8 & 0x7fffff) ^ (int)(s_rnd >> 24); }

int q2_print(const char *fmt, ...) {
#ifdef QUAKE_TALKS
#undef printf
    va_list v;
    va_start(v, fmt);
    vprintf(fmt, v);
    va_end(v);
#else
    (void)fmt;
#endif
    return 0;
}

/* ------------------------------------------------------------------ files */

cvar_t *fs_gamedirvar;
void FS_InitFilesystem(void) { fs_gamedirvar = Cvar_Get("game", "", CVAR_LATCH | CVAR_SERVERINFO); }
void FS_SetGamedir(char *dir) { (void)dir; }
char *FS_Gamedir(void) { return "."; }
char *FS_NextPath(char *prevpath) { return prevpath ? NULL : "."; }
void FS_ExecAutoexec(void) { }
void FS_CreatePath(char *path) { (void)path; }
char **FS_ListFiles(char *findname, int *n, unsigned must, unsigned cant) { (void)findname, (void)must, (void)cant; *n = 0; return NULL; }

int FS_FOpenFile(char *name, FILE **f) {
    char t[MAX_QPATH + 8];
    const int n = q2_pak_find(name, NULL);
    *f = NULL;
    if (n < 0 || strlen(name) >= MAX_QPATH) return -1;
    strcpy(t, "pak:");
    strcat(t, name);
    *f = fopen(t, "rb");
    return *f ? n : -1;
}
void FS_FCloseFile(FILE *f) { fclose(f); }

void FS_Read(void *to, int n, FILE *f) {
    if (n > 0 && fread(to, 1, (size_t)n, f) != (size_t)n) {
        if (H->card_failed) quake_stop(DOOM_FAILED, "the card would not read");
        Com_Error(ERR_DROP, "a file ends too soon");
    }
}
void FS_ReadAt(FILE *f, int base, int at, void *to, int n) {
    fseek(f, base + at, SEEK_SET);
    FS_Read(to, n, f);
}

int FS_LoadFile(char *name, void **to) {
    FILE *f = NULL;
    int n;
    if (to) *to = NULL;
    if (!strcmp(name, "config.cfg")) {                  /* the game's own settings, off the card */
        f = fopen("./config.cfg", "rb");
        if (!f) return -1;
        fseek(f, 0, SEEK_END);
        n = (int)ftell(f);
        fseek(f, 0, SEEK_SET);
    } else {
        n = q2_pak_find(name, NULL);
        if (n < 0 || !to) return n;
        n = FS_FOpenFile(name, &f);
        if (!f) return -1;
    }
    if (to) {
        *to = Z_Malloc(n + 1);
        FS_Read(*to, n, f);
        ((byte *)*to)[n] = 0;
    }
    fclose(f);
    return n;
}
void FS_FreeFile(void *p) { Z_Free(p); }

/* The folders of its saved games hold a file or two of each level, and there are three. */
static struct { char at[MAX_OSPATH]; char kind[8]; int next; } s_find;
char *Sys_FindNext(unsigned must, unsigned cant) {
    static char path[MAX_OSPATH + 16];
    (void)must, (void)cant;
    while (s_find.next < 3) {
        Com_sprintf(path, sizeof path, "%s/demo%d%s", s_find.at, ++s_find.next, s_find.kind);
        FILE *const f = fopen(path, "rb");
        if (f) { fclose(f); return path; }
    }
    return NULL;
}
char *Sys_FindFirst(char *path, unsigned must, unsigned cant) {
    char *s;
    Com_sprintf(s_find.at, sizeof s_find.at, "%s", path);
    s_find.next = 3;
    s = strrchr(s_find.at, '/');
    if (!s || s[1] != '*' || strlen(s + 2) >= sizeof s_find.kind) return NULL;
    strcpy(s_find.kind, s + 2);
    *s = 0;
    s_find.next = 0;
    return Sys_FindNext(must, cant);
}
void Sys_FindClose(void) { s_find.next = 3; }
void Sys_Mkdir(char *path) { (void)path; }

/* ------------------------------------------------------------------ the rest of a system */

unsigned sys_frame_time;
int curtime;
static uint32_t s_from;                                 /* the clock begins with the game: the engine counts in floats here and there */
int Sys_Milliseconds(void) { return curtime = (int)(H->ms(H->ctx) - s_from); }
void Sys_Init(void) { }
void Sys_AppActivate(void) { }
void Sys_UnloadGame(void) { }
void *Sys_GetGameAPI(void *p) { extern void *GetGameAPI(void *); return GetGameAPI(p); }
char *Sys_ConsoleInput(void) { return NULL; }
void Sys_ConsoleOutput(char *s) { q2_print("%s", s); }
char *Sys_GetClipboardData(void) { return NULL; }
void Sys_CopyProtect(void) { }
/* In what takes long (a level loads): the core's other tasks have a turn now and then, or its watchdog restarts the
 * Recon after five seconds. */
void quake_breathe(void) {
    static uint32_t last;
    const uint32_t now = H->ms(H->ctx);
    if (now - last < 100) return;
    H->nap(H->ctx, 1);
    last = H->ms(H->ctx);
}

void Sys_SendKeyEvents(void) { quake_breathe(); sys_frame_time = (unsigned)Sys_Milliseconds(); }
void Sys_Quit(void) { quake_stop(DOOM_QUIT, NULL); }
void Sys_Error(char *fmt, ...) {
    char t[96];
    va_list v;
    va_start(v, fmt);
    vsnprintf(t, sizeof t, fmt, v);
    va_end(v);
    quake_stop(DOOM_FAILED, t);
}

void Mem_Report(void) {
    extern int SV_NumEdicts(void);
    extern int z_bytes, r_image_bytes, snd_cache_bytes, sc_size;
    extern int CM_MemUsed(void);
    q2_print("arena %d KB: used %d, peak %d, free %d (largest %d)\n", Q_Arena_Total() / 1024, Q_Arena_Used() / 1024, Q_Arena_Peak() / 1024,
             Q_Arena_FreeSize() / 1024, Q_Arena_Largest() / 1024);
    extern int mod_numknown, numr_images, num_sfx;
    uint32_t on[3];
    quake_shelf_is(on, on + 1, on + 2);
    q2_print("  things %d, models %d, images %d, sounds %d; in the flash %u + %u KB\n", SV_NumEdicts(), mod_numknown, numr_images, num_sfx, (unsigned)on[0] / 1024,
             (unsigned)on[1] / 1024);
    q2_print("  zone %d KB (sounds %d), models %d, images %d, map %d, surfaces %d\n", z_bytes / 1024, snd_cache_bytes / 1024, Hunk_PoolUsed() / 1024,
             r_image_bytes / 1024, CM_MemUsed() / 1024, sc_size / 1024);
}

void S_PurgeCache(void);
void S_FlushCaches(void);
void R_PurgeImages(void);
void quake_media_gone(void);                            /* quake_vid.c */
void CL_MediaFreed(void);

static void purge(void) {                               /* the memory is full: what can be read again goes */
    S_PurgeCache();
    R_PurgeImages();
}

void Q_MapLoading(void) {                               /* another level: the last one's go before its own come */
    CL_MediaFreed();
    quake_media_gone();
    S_FlushCaches();
}

/* ------------------------------------------------------------------ the window */

viddef_t viddef;
static cvar_t *rb_light, *rb_tilt;
refexport_t re;
cvar_t *vid_ref, *vid_fullscreen, *vid_gamma, *vid_xpos, *vid_ypos;

static void say(int level, char *fmt, ...) {
    char t[256];
    va_list v;
    va_start(v, fmt);
    vsnprintf(t, sizeof t, fmt, v);
    va_end(v);
    if (level == PRINT_ALL) Com_Printf("%s", t);
}
static void wrong(int level, char *fmt, ...) {
    char t[256];
    va_list v;
    va_start(v, fmt);
    vsnprintf(t, sizeof t, fmt, v);
    va_end(v);
    Com_Error(level, "%s", t);
}
static qboolean mode(int *w, int *h, int m) { (void)m; *w = Q2_W; *h = Q2_H; return true; }
static void window(int w, int h) { viddef.width = w; viddef.height = h; }

static void there(void) { quake_leave(DOOM_THERE); }
static void leave(void) { quake_leave(DOOM_QUIT); }
void VID_MenuInit(void) { }

void VID_Init(void) {
    extern refexport_t GetRefAPI(refimport_t);
    refimport_t ri;
    vid_ref = Cvar_Get("vid_ref", "soft", 0);
    vid_fullscreen = Cvar_Get("vid_fullscreen", "0", 0);
    vid_gamma = Cvar_Get("vid_gamma", "1", 0);
    vid_ref->modified = false;
    Cmd_AddCommand("mem", Mem_Report);
    Cmd_AddCommand("there", there);
    Cmd_AddCommand("leave", leave);
    rb_light = Cvar_Get("rb_light", Q2_LIGHT, CVAR_ARCHIVE);
    rb_tilt = Cvar_Get("rb_tilt", "5", CVAR_ARCHIVE);
    ri.Cmd_AddCommand = Cmd_AddCommand;
    ri.Cmd_RemoveCommand = Cmd_RemoveCommand;
    ri.Cmd_Argc = Cmd_Argc;
    ri.Cmd_Argv = Cmd_Argv;
    ri.Cmd_ExecuteText = Cbuf_ExecuteText;
    ri.Con_Printf = say;
    ri.Sys_Error = wrong;
    ri.FS_LoadFile = FS_LoadFile;
    ri.FS_FreeFile = FS_FreeFile;
    ri.FS_Gamedir = FS_Gamedir;
    ri.Cvar_Get = Cvar_Get;
    ri.Cvar_Set = Cvar_Set;
    ri.Cvar_SetValue = Cvar_SetValue;
    ri.Vid_GetModeInfo = mode;
    ri.Vid_MenuInit = VID_MenuInit;
    ri.Vid_NewWindow = window;
    re = GetRefAPI(ri);
    Cvar_Get("sw_surfcacheoverride", H->zone >= 3500 * 1024 ? "524288" : "262144", 0);
    if (re.api_version != API_VERSION || re.Init(0, 0) == (qboolean)-1) Sys_Error("the picture would not begin");
    cls.disable_screen = false;
}
void VID_CheckChanges(void) { }
void VID_Shutdown(void) { }

/* (CDAudio_*: quake_snd.c) */

/* ------------------------------------------------------------------ the hands */

#define TURN 220.0f                     /* degrees a second, tilted all the way */
#define RUN  300.0f                     /* pmove's fastest */

static struct {
    int turn, walk, side;
    bool fire, low, up, hop;            /* crouched; USR1 held; a jump to come */
    uint32_t quiet;                     /* USR2 is not the gun's until then */
} P;

void IN_Init(void) { }
void IN_Shutdown(void) { }
void IN_Commands(void) { }
void IN_Frame(void) { }
void IN_Activate(qboolean active) { (void)active; }

void IN_Move(usercmd_t *cmd) {
    if (cls.key_dest != key_game || cls.state != ca_active || cl.attractloop) return;
    cl.viewangles[YAW] -= P.turn * (TURN / 256) * cls.frametime;
    cl.viewangles[PITCH] = -SHORT2ANGLE(cl.frame.playerstate.pmove.delta_angles[PITCH]);      /* (level: who is above or below is aimed at by the game) */
    cmd->forwardmove = (short)(P.walk * RUN / 256);
    cmd->sidemove = (short)(P.side * RUN / 256);
    if (P.hop) { cmd->upmove = 300; P.hop = false; }
    else if (P.low) cmd->upmove = -300;
    else if (P.up && cl.frame.playerstate.rdflags & RDF_UNDERWATER) cmd->upmove = 300;
    if (P.fire) cmd->buttons |= BUTTON_ATTACK;
}

bool quake_fresh(void) { return cls.state == ca_active && cl.refresh_prepped; }

void quake_key(int key) {
    Key_Event(key, true, (unsigned)Sys_Milliseconds());
    Key_Event(key, false, (unsigned)Sys_Milliseconds());
}
void M_Pad(const doom_pad_t *p);
int M_Place(void), M_Lit(void);
void quake_menu(const doom_pad_t *p) { M_Pad(p); }
int quake_menu_place(void) { return M_Place(); }
int quake_menu_lit(void) { return M_Lit(); }
void M_Ask(const char *words, const char *command);
void quake_ask(const char *words, const char *command) { M_Ask(words, command); }
void quake_keep(void) {
    if (Com_ServerState() != 2 || cl.attractloop || Cvar_VariableValue("maxclients") != 1 || Cvar_VariableValue("deathmatch")) return;
    if (cl.frame.playerstate.stats[STAT_HEALTH] <= 0 || cl.frame.playerstate.pmove.pm_type == PM_FREEZE) return;
    Cbuf_AddText("save last\n");
    Cbuf_Execute();
    H->saved = true;
}
/* A level could not be, or go on: back to the title; what it was is kept for who asks (`doom` on the console). */
void quake_dropped(const char *words) { snprintf(H->why, sizeof H->why, "%s", words); }
void quake_do(const char *command) { Cbuf_AddText((char *)command); Cbuf_AddText("\n"); }

int quake_light(void) { return rb_light ? (int)rb_light->value : 3; }

static bool s_going;
void quake_going(bool on) { s_going = on; }

/* What is on top of everything, menus and all, when the picture is done (SCR_UpdateScreen). */
void QG_Over(void) {
    static const char *const t = "keep holding: exit";
    if (!s_going) return;
    re.DrawFill(0, viddef.height / 2 - 8, viddef.width, 16, 0);
    Menu_DrawString(viddef.width / 2 - (int)strlen(t) * 4, viddef.height / 2 - 4, t);
}

void quake_hands(const doom_pad_t *p, int at) {
    const uint32_t now = H->ms(H->ctx) | 1;
    const bool play = at == DOOM_AT_PLAY;
    if (rb_tilt) H->sense = (uint8_t)rb_tilt->value;
    P.turn = play ? p->turn : 0, P.walk = play ? p->walk : 0, P.side = play ? (p->rest ? p->rest * 256 : p->side) : 0;     /* (a finger held at a side: a step that way) */
    P.fire = play && p->fire;
    if (!play) {
        P.low = P.hop = P.up = false;
        if (at == DOOM_AT_DEAD || at == DOOM_AT_BETWEEN) P.fire = p->any;       /* (the level again, the next one) */
        return;
    }
    // The shared input queue timestamps both edges, even across a slow frame.
    // the user's: USR1 tapped jumps, held crouches while it is; a finger held on either side steps that way (doom_pad_t.rest)
    if (p->useTap) P.hop = true;
    P.low = p->low;
    const bool list = cl.frame.playerstate.stats[STAT_LAYOUTS] & 2;
    if (list) {                         /* what he carries: swipes go through it, USR2 uses it */
        static bool was;
        if (p->fire && !was) quake_do("invuse; putaway");
        was = p->fire;
        P.fire = false;
        P.quiet = now + 300;
    } else if (P.quiet && (int32_t)(now - P.quiet) < 0) P.fire = false;
    if (p->weapon) quake_do(list ? (p->weapon > 0 ? "invnext" : "invprev") : p->weapon > 0 ? "weapnext" : "weapprev");
    if (p->map) {                       /* a swipe up: what he carries, his orders, nothing */
        const int on = cl.frame.playerstate.stats[STAT_LAYOUTS];
        quake_do(on & 1 ? "putaway" : on & 2 ? "help" : "inven");
    }
}

/* ------------------------------------------------------------------ from outside */

void quake_begin(void *arena, int size, void *more, int moreSize) {
    // Skip the attract demo's full map load before the player can choose a game.
    static char *argv[] = { "quake2", "+menu_main", NULL };
    s_rnd = H->dice ? H->dice(H->ctx) : H->ms(H->ctx);
    s_from = H->ms(H->ctx) - 1000;
    Q_Arena_InitAt(arena, size);
    if (more) Q_Arena_More(more, moreSize);
    Hunk_Init();
    Qcommon_Init(2, argv);
    CDAudio_Play(7, true);
    q_arena_purge = purge;
}

// The shell must know before the engine clears its picture or starts a blocking read.
void quake_loading(void) { H->state = DOOM_ST_LOADING; }
void quake_frame(int ms) { Qcommon_Frame(ms); }

void quake_look(quake_is_t *is) {
    const player_state_t *const ps = &cl.frame.playerstate;
    memset(is, 0, sizeof *is);
    is->own = !cl.attractloop && cl.configstrings[CS_MAXCLIENTS][0];
    is->health = ps->stats[STAT_HEALTH];
    is->armor = ps->stats[STAT_ARMOR];
    is->ammo = ps->stats[STAT_AMMO];
    is->level = (uint32_t)cl.servercount;
    is->invuln = cls.state == ca_active && cl_entities[cl.playernum + 1].current.effects & EF_PENT;
    if (cls.disable_screen) is->is = Q2_IS_LOADING;
    else if (cls.key_dest == key_menu) is->is = Q2_IS_MENU;
    else if (cls.state != ca_active) {                  /* (nothing on at all, and for long: the title) */
        static int idle;
        idle = cls.state == ca_disconnected ? idle + 1 : 0;
        if (idle > 100) idle = 0, quake_do("d1");
        is->is = Q2_IS_LOADING;
    }
    else if (cl.attractloop) is->is = Q2_IS_TITLE;
    else if (ps->pmove.pm_type == PM_FREEZE) is->is = Q2_IS_BETWEEN;
    else if (is->health <= 0) is->is = Q2_IS_DEAD;
    else is->is = Q2_IS_PLAY;
}

void CL_WriteConfiguration(void);
void quake_end(void) {
    quake_match_out();
    CL_WriteConfiguration();
    S_Shutdown();
}

#endif
